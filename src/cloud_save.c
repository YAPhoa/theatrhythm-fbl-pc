/* Cloud save sync's files (cloud_save.h): the game's save format, read only to check a file before it
 * goes up or comes down, the hashes that decide what changed, and the record of the last sync.
 *
 * A save file (backup.inf, musicBackup.inf, proficaBackup.inf) is what Gummi.Backup writes: a u32
 * length, then BackupCryptography's block (salt[0:8], iv[8:16], iv[0:8], salt[8:16], then AES-128-CBC
 * with PKCS#7 padding, its key PBKDF2-HMAC-SHA1 of the game's password, 1000 rounds) around raw
 * Deflate around MessagePack. musicBackup.inf's scores are its PlayStyleRecordDictionary arrays:
 * [high score, date, ...]. The crypto is here, small and portable, so Windows and Linux check the
 * same way without a library the release does not already ship (Deflate is stb_image's). */
#include "cloud_save.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "third_party/stb/stb_image.h"
#pragma clang diagnostic pop

const CloudFileSpec cloud_files[CLOUD_FILES]={
    {"backup.inf","file_backup","backup_b64",0},
    {"musicBackup.inf","file_music_backup","music_backup_b64",0},
    {"proficaBackup.inf","file_profica_backup","profica_backup_b64",0},
    {"judgements.dat","file_judgements_backup","judgements_backup_b64",1},
};

/* --- HMAC-SHA1, PBKDF2 ----------------------------------------------------------------------- */

static void put_be32(unsigned char *p, uint32_t v) { p[0]=(unsigned char)(v>>24); p[1]=(unsigned char)(v>>16); p[2]=(unsigned char)(v>>8); p[3]=(unsigned char)v; }

/* HMAC-SHA1 of a message of at most 64 bytes (all PBKDF2 needs here) with a key of at most 64. */
static void hmac_sha1(const unsigned char *key, size_t key_size, const unsigned char *msg, size_t size, unsigned char out[20]) {
    unsigned char pad[64+64], inner[20];
    memset(pad,0x36,64); for (size_t i=0;i<key_size;++i) pad[i]^=key[i];
    memcpy(pad+64,msg,size);
    runtime_sha1(pad,64+size,inner);
    memset(pad,0x5c,64); for (size_t i=0;i<key_size;++i) pad[i]^=key[i];
    memcpy(pad+64,inner,20);
    runtime_sha1(pad,64+20,out);
}

/* PBKDF2-HMAC-SHA1, first block only (16 bytes are asked for). */
static void pbkdf2_sha1(const unsigned char *password, size_t password_size, const unsigned char *salt, size_t salt_size,
                        int rounds, unsigned char *out, size_t out_size) {
    unsigned char msg[64], u[20], t[20];
    memcpy(msg,salt,salt_size);
    put_be32(msg+salt_size,1);
    hmac_sha1(password,password_size,msg,salt_size+4,u);
    memcpy(t,u,20);
    for (int r=1;r<rounds;++r) {
        hmac_sha1(password,password_size,u,20,u);
        for (int i=0;i<20;++i) t[i]^=u[i];
    }
    memcpy(out,t,out_size);
}

/* --- AES-128 decryption ---------------------------------------------------------------------------- */

static unsigned char sbox[256], inv_sbox[256];
static unsigned char rotl8(unsigned char x, int n) { return (unsigned char)(x<<n | x>>(8-n)); }
static void aes_tables(void) {
    if (sbox[0]) return;
    unsigned char p=1, q=1;
    do { /* p walks the field's multiplicative group by 3, q by its inverse */
        p=(unsigned char)(p^(p<<1)^(p&0x80 ? 0x1b : 0));
        q^=(unsigned char)(q<<1); q^=(unsigned char)(q<<2); q^=(unsigned char)(q<<4);
        if (q&0x80) q^=0x09;
        sbox[p]=(unsigned char)(q^rotl8(q,1)^rotl8(q,2)^rotl8(q,3)^rotl8(q,4)^0x63);
    } while (p!=1);
    sbox[0]=0x63;
    for (int i=0;i<256;++i) inv_sbox[sbox[i]]=(unsigned char)i;
}
static unsigned char gmul(unsigned char a, unsigned char b) {
    unsigned char r=0;
    for (;b;b>>=1) { if (b&1) r^=a; a=(unsigned char)(a<<1 ^ (a&0x80 ? 0x1b : 0)); }
    return r;
}
static void aes_expand(const unsigned char key[16], unsigned char rk[176]) {
    memcpy(rk,key,16);
    unsigned char rcon=1;
    for (int i=16;i<176;i+=4) {
        unsigned char t[4]={rk[i-4],rk[i-3],rk[i-2],rk[i-1]};
        if (i%16==0) {
            const unsigned char first=t[0];
            t[0]=(unsigned char)(sbox[t[1]]^rcon); t[1]=sbox[t[2]]; t[2]=sbox[t[3]]; t[3]=sbox[first];
            rcon=gmul(rcon,2);
        }
        for (int j=0;j<4;++j) rk[i+j]=(unsigned char)(rk[i-16+j]^t[j]);
    }
}
static void aes_decrypt_block(const unsigned char rk[176], unsigned char s[16]) {
    for (int i=0;i<16;++i) s[i]^=rk[160+i];
    for (int round=9;;--round) {
        unsigned char t[16]; /* InvShiftRows and InvSubBytes: column c row r comes from column c-r */
        for (int c=0;c<4;++c) for (int r=0;r<4;++r) t[4*c+r]=inv_sbox[s[4*((c-r+4)%4)+r]];
        for (int i=0;i<16;++i) s[i]=(unsigned char)(t[i]^rk[16*round+i]);
        if (!round) return;
        for (int c=0;c<4;++c) {
            unsigned char *col=s+4*c, a0=col[0], a1=col[1], a2=col[2], a3=col[3];
            col[0]=(unsigned char)(gmul(a0,14)^gmul(a1,11)^gmul(a2,13)^gmul(a3,9));
            col[1]=(unsigned char)(gmul(a0,9)^gmul(a1,14)^gmul(a2,11)^gmul(a3,13));
            col[2]=(unsigned char)(gmul(a0,13)^gmul(a1,9)^gmul(a2,14)^gmul(a3,11));
            col[3]=(unsigned char)(gmul(a0,11)^gmul(a1,13)^gmul(a2,9)^gmul(a3,14));
        }
    }
}

/* --- The save file --------------------------------------------------------------------------------- */

/* BackupCryptography's default password (the literal its callers pass when they have none). */
static const char password[]="\xe3\x83\x8b\xe3\x81\xbb\xe3\x83\xb7\xe3\x83\x9c\xe3\x82\x84\xe3\x81\x9e\xe3\x82\xa1"
                             "\xe3\x81\x92\xe3\x83\xa9" "1Ql" "\xe3\x82\xa5\xe3\x83\x9e\xe3\x83\xab\xe3\x82\xb3"
                             "\xe3\x83\x99\xe3\x82\x8a" "v" "\xe3\x81\xae\xe3\x82\xa7\xe3\x83\x8f\xe3\x83\xa4" "M";

/* The MessagePack inside a save file (malloc'd), NULL when it does not decrypt or inflate. */
static unsigned char *open_save(const unsigned char *file, size_t size, size_t *out_size) {
    if (size<4+32+16) return NULL;
    const uint32_t n=(uint32_t)file[0] | (uint32_t)file[1]<<8 | (uint32_t)file[2]<<16 | (uint32_t)file[3]<<24;
    if (n<32+16 || n>size-4 || (n-32)%16) return NULL;
    const unsigned char *blob=file+4;
    unsigned char salt[16], iv[16], key[16], rk[176];
    memcpy(salt,blob,8); memcpy(salt+8,blob+24,8);
    memcpy(iv,blob+16,8); memcpy(iv+8,blob+8,8);
    pbkdf2_sha1((const unsigned char *)password,sizeof(password)-1,salt,16,1000,key,16);
    aes_tables();
    aes_expand(key,rk);
    const size_t length=n-32;
    unsigned char *plain=malloc(length);
    if (!plain) return NULL;
    unsigned char prev[16];
    memcpy(prev,iv,16);
    for (size_t i=0;i<length;i+=16) {
        unsigned char block[16];
        memcpy(block,blob+32+i,16);
        memcpy(plain+i,block,16);
        aes_decrypt_block(rk,plain+i);
        for (int j=0;j<16;++j) plain[i+j]^=prev[j];
        memcpy(prev,block,16);
    }
    const unsigned pad=plain[length-1];
    int ok=pad>=1 && pad<=16;
    for (unsigned i=0;ok && i<pad;++i) ok=plain[length-1-i]==pad;
    int inflated=0;
    char *msgpack=ok && length-pad<0x7fffffff ? stbi_zlib_decode_noheader_malloc((const char *)plain,(int)(length-pad),&inflated) : NULL;
    free(plain);
    if (!msgpack || inflated<=0) { free(msgpack); return NULL; }
    *out_size=(size_t)inflated;
    return (unsigned char *)msgpack;
}

/* A MessagePack walk that checks every value and, in musicBackup.inf, counts the scores. */
typedef struct { const unsigned char *p, *end; int scores; int64_t newest, selects; } Walk;
enum { MP_ANY, MP_PLAY_STYLES, MP_PLAY_STYLE, MP_SONGS, MP_UNLISTED_SONG };

static int take(Walk *w, size_t n, const unsigned char **at) {
    if ((size_t)(w->end-w->p)<n) return -1;
    *at=w->p; w->p+=n;
    return 0;
}
static uint64_t be(const unsigned char *p, int n) { uint64_t v=0; for (int i=0;i<n;++i) v=v<<8|p[i]; return v; }

enum { V_ARRAY=1, V_MAP, V_STRING, V_BINARY, V_EXTENSION, V_INT }; /* walk's value kinds */
/* One value; `mode` says where it sits. *number gets an int's value, *text a string's bytes. */
static int walk(Walk *w, int depth, int mode, int64_t *number, const unsigned char **text, size_t *text_size) {
    const unsigned char *at;
    if (depth>64 || take(w,1,&at)) return -1;
    const unsigned t=*at;
    uint64_t count=0;
    int kind=0;
    int ext_type=0;
    int64_t value=0;
    if (t<=0x7f) { kind=V_INT; value=t; }
    else if (t<=0x8f) { kind=V_MAP; count=t&15; }
    else if (t<=0x9f) { kind=V_ARRAY; count=t&15; }
    else if (t<=0xbf) { kind=V_STRING; count=t&31; }
    else if (t>=0xe0) { kind=V_INT; value=(int8_t)t; }
    else {
        static const signed char lengths[32]={ /* 0xc0..0xdf: bytes of the length or value after the tag */
            0,-1,0,0, 1,2,4, 1,2,4, 4,8, 1,2,4,8, 1,2,4,8, 1,2,4,8,16, 1,2,4, 2,4, 2,4};
        const int n=lengths[t-0xc0];
        if (n<0 || take(w,(size_t)n,&at)) return -1;
        if (t==0xc0 || t==0xc2 || t==0xc3) return 0;
        if (t>=0xc4 && t<=0xc6) { kind=V_BINARY; count=be(at,n); }
        else if (t>=0xc7 && t<=0xc9) { kind=V_EXTENSION; count=be(at,n); }
        else if (t==0xca || t==0xcb) return 0;
        else if (t>=0xcc && t<=0xcf) { kind=V_INT; value=(int64_t)be(at,n); }
        else if (t>=0xd0 && t<=0xd3) { kind=V_INT; value=(int64_t)(be(at,n)<<(64-8*n))>>(64-8*n); }
        else if (t>=0xd4 && t<=0xd8) { kind=V_EXTENSION; count=(uint64_t)n; w->p-=n; } /* fixext: n data bytes after the type */
        else if (t>=0xd9 && t<=0xdb) { kind=V_STRING; count=be(at,n); }
        else if (t==0xdc || t==0xdd) { kind=V_ARRAY; count=be(at,n); }
        else { kind=V_MAP; count=be(at,n); }
    }
    if (kind==V_INT) { if (number) *number=value; return 0; }
    if (kind==V_STRING || kind==V_BINARY) {
        if (count>(uint64_t)(w->end-w->p) || take(w,(size_t)count,&at)) return -1;
        if (kind==V_STRING && text) { *text=at; *text_size=(size_t)count; }
        return 0;
    }
    if (kind==V_EXTENSION) {
        if (take(w,1,&at)) return -1;
        ext_type=(int8_t)*at;
        if (count>(uint64_t)(w->end-w->p) || take(w,(size_t)count,&at)) return -1;
        if (ext_type==-1 && number) { /* a timestamp: seconds (4), nanoseconds<<34|seconds (8), or 4+8 */
            if (count==4) *number=(int64_t)be(at,4);
            else if (count==8) *number=(int64_t)(be(at,8)&0x3ffffffffull);
            else if (count==12) *number=(int64_t)be(at+4,8);
        }
        return 0;
    }
    if (count>(uint64_t)(w->end-w->p)) return -1; /* every element takes a byte at least */
    for (uint64_t i=0;i<count;++i) {
        if (kind==V_ARRAY) {
            int64_t element=0;
            if (walk(w,depth+1,MP_ANY,mode==MP_PLAY_STYLE && i<2 ? &element : NULL,NULL,NULL)) return -1;
            if (mode==MP_PLAY_STYLE && i==0 && element>0) ++w->scores;
            if (mode==MP_PLAY_STYLE && i==1 && element>w->newest) w->newest=element;
        } else {
            const unsigned char *key=NULL;
            size_t key_size=0;
            int64_t id=0;
            if (walk(w,depth+1,MP_ANY,&id,&key,&key_size)) return -1;
            int inner=mode==MP_PLAY_STYLES ? MP_PLAY_STYLE : MP_ANY;
            if (key && key_size==25 && !memcmp(key,"PlayStyleRecordDictionary",25)) inner=MP_PLAY_STYLES;
            if (key && key_size==21 && !memcmp(key,"MusicRecordDictionary",21)) inner=MP_SONGS;
            if (mode==MP_SONGS && !key && id==160000551) inner=MP_UNLISTED_SONG; /* a song the game lists nowhere */
            const int selects=mode==MP_UNLISTED_SONG && key && key_size==27 && !memcmp(key,"TotalMultiBattleSelectCount",27);
            int64_t value=0;
            if (walk(w,depth+1,inner,selects ? &value : NULL,NULL,NULL)) return -1;
            if (selects) w->selects=value;
        }
    }
    return 0;
}

/* judgements.dat (runtime_judgements.c): "JUDG", version 2, entry count, 0; then each entry's 16
 * bytes and its notes, 12 bytes each. */
static int check_judgements(const unsigned char *d, size_t size) {
    uint32_t v[4];
    if (size<16) return -1;
    for (int i=0;i<4;++i) v[i]=(uint32_t)d[4*i] | (uint32_t)d[4*i+1]<<8 | (uint32_t)d[4*i+2]<<16 | (uint32_t)d[4*i+3]<<24;
    if (v[0]!=0x4744554au || v[1]!=2u || v[2]>4096) return -1;
    size_t at=16;
    for (uint32_t e=0;e<v[2];++e) {
        if (size-at<16) return -1;
        const uint32_t notes=(uint32_t)d[at+12] | (uint32_t)d[at+13]<<8 | (uint32_t)d[at+14]<<16 | (uint32_t)d[at+15]<<24;
        at+=16;
        if (notes>(size-at)/12) return -1;
        at+=(size_t)notes*12;
    }
    return at==size ? 0 : -1;
}

int cloud_check_file(int index, const unsigned char *data, size_t size, int *scores, int64_t *last_played) {
    if (index<0 || index>=CLOUD_FILES || !data) return -1;
    if (index==CLOUD_JUDGEMENTS) return check_judgements(data,size);
    size_t n=0;
    unsigned char *msgpack=open_save(data,size,&n);
    if (!msgpack) return -1;
    Walk w={msgpack,msgpack+n,0,0,0};
    int r=walk(&w,0,MP_ANY,NULL,NULL,NULL);
    if (!r && w.p!=w.end) r=-1;
    free(msgpack);
    if (!r && scores) *scores=w.scores;
    if (!r && last_played) *last_played=w.newest>0 ? w.newest : 0; /* never played: year 1, negative */
    return r;
}

int cloud_scores_sendable(const unsigned char *data, size_t size) {
    size_t n=0;
    unsigned char *msgpack=data ? open_save(data,size,&n) : NULL;
    if (!msgpack) return -1;
    Walk w={msgpack,msgpack+n,0,0,0};
    int r=walk(&w,0,MP_ANY,NULL,NULL,NULL);
    if (!r && w.p!=w.end) r=-1;
    free(msgpack);
    return r ? -1 : !w.selects;
}

/* --- Sets ------------------------------------------------------------------------------------------ */

void cloud_set_clear(CloudSet *set) { memset(set,0,sizeof(*set)); set->scores=-1; }

void cloud_set_file(CloudSet *set, int index, const unsigned char *data, size_t size) {
    CloudFile *f=&set->f[index];
    f->present=1;
    f->size=size;
    runtime_sha256(data,size,f->sha);
    if (index==CLOUD_MUSIC) {
        int scores=-1;
        int64_t newest=0;
        if (!cloud_check_file(index,data,size,&scores,&newest)) { set->scores=scores; set->last_played=newest; }
    }
}

int cloud_set_empty(const CloudSet *set) {
    for (int i=0;i<CLOUD_FILES;++i) if (set->f[i].present && i!=CLOUD_JUDGEMENTS) return 0;
    return 1;
}

int cloud_set_complete(const CloudSet *set) {
    for (int i=0;i<CLOUD_FILES;++i) if (!set->f[i].present && i!=CLOUD_JUDGEMENTS) return 0;
    return 1;
}

int cloud_set_equal(const CloudSet *a, const CloudSet *b) {
    for (int i=0;i<CLOUD_FILES;++i) {
        const CloudFile *x=&a->f[i], *y=&b->f[i];
        if (x->present!=y->present) return 0;
        if (x->present && (x->size!=y->size || memcmp(x->sha,y->sha,32))) return 0;
    }
    return 1;
}

void cloud_set_digest(const CloudSet *set, unsigned char out[32]) {
    unsigned char all[CLOUD_FILES*41]={0};
    for (int i=0;i<CLOUD_FILES;++i) {
        const CloudFile *f=&set->f[i];
        unsigned char *p=all+41*i;
        if (!f->present) continue;
        p[0]=1;
        for (int j=0;j<8;++j) p[1+j]=(unsigned char)(f->size>>(8*j));
        memcpy(p+9,f->sha,32);
    }
    runtime_sha256(all,sizeof(all),out);
}

void cloud_hex(const unsigned char *bytes, size_t n, char *out) {
    static const char digits[]="0123456789abcdef";
    for (size_t i=0;i<n;++i) { out[2*i]=digits[bytes[i]>>4]; out[2*i+1]=digits[bytes[i]&15]; }
    out[2*n]=0;
}
static int unhex(const char *text, unsigned char *out, size_t n) {
    for (size_t i=0;i<n;++i) {
        unsigned v=0;
        for (int j=0;j<2;++j) {
            const char c=text[2*i+j];
            v<<=4;
            if (c>='0' && c<='9') v|=(unsigned)(c-'0');
            else if (c>='a' && c<='f') v|=(unsigned)(c-'a'+10);
            else return -1;
        }
        out[i]=(unsigned char)v;
    }
    return text[2*n] && text[2*n]!='\r' && text[2*n]!='\n' && text[2*n]!=' ' ? -1 : 0;
}

/* --- state.txt ------------------------------------------------------------------------------------- */

int cloud_manifest_read(const char *path, CloudManifest *m) {
    memset(m,0,sizeof(*m));
    cloud_set_clear(&m->base);
    FILE *f=fopen(path,"rb");
    if (!f) return -1;
    char line[512];
    int files=0, bad=0, synced=0;
    while (fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        if (!line[0] || line[0]=='#') continue;
        char *eq=strchr(line,'=');
        if (!eq) { bad=1; continue; }
        *eq=0;
        const char *key=line, *value=eq+1;
        if (!strcmp(key,"device")) snprintf(m->device,sizeof(m->device),"%s",value);
        else if (!strcmp(key,"time")) { m->time=strtoll(value,NULL,10); synced=1; }
        else if (!strcmp(key,"scores")) m->base.scores=atoi(value);
        else if (!strcmp(key,"last_played")) m->base.last_played=strtoll(value,NULL,10);
        else if (!strcmp(key,"keep_local_over")) m->has_keep=value[0] && !unhex(value,m->keep_local_over,32);
        else if (!strcmp(key,"file")) {
            char name[64], sha[80];
            unsigned long long size=0;
            if (sscanf(value,"%63s %llu %79s",name,&size,sha)!=3) { bad=1; continue; }
            int index=-1;
            for (int i=0;i<CLOUD_FILES;++i) if (!strcmp(name,cloud_files[i].name)) index=i;
            if (index<0 || unhex(sha,m->base.f[index].sha,32)) { bad=1; continue; }
            m->base.f[index].present=1;
            m->base.f[index].size=size;
            ++files;
        }
    }
    fclose(f);
    m->valid=synced && files>0 && !bad;
    if (!m->valid) cloud_set_clear(&m->base);
    return m->valid ? 0 : -1;
}

int cloud_manifest_write(const char *path, const CloudManifest *m) {
    char temp[1024];
    snprintf(temp,sizeof(temp),"%s.new",path);
    FILE *f=fopen(temp,"wb");
    if (!f) return -1;
    fprintf(f,"# Cloud save sync with tffscores.com: this PC's save as it was at the last sync, on both\n"
              "# sides. Deleting this file makes the next start ask again whenever the two differ.\n");
    fprintf(f,"device=%s\ntime=%lld\nscores=%d\nlast_played=%lld\n",m->device,(long long)m->time,m->base.scores,
            (long long)m->base.last_played);
    char hex[65];
    if (m->has_keep) { cloud_hex(m->keep_local_over,32,hex); fprintf(f,"keep_local_over=%s\n",hex); }
    for (int i=0;i<CLOUD_FILES;++i) {
        const CloudFile *c=&m->base.f[i];
        if (!c->present) continue;
        cloud_hex(c->sha,32,hex);
        fprintf(f,"file=%s %llu %s\n",cloud_files[i].name,(unsigned long long)c->size,hex);
    }
    const int failed=fflush(f)!=0;
    fclose(f);
    if (failed) { remove(temp); return -1; }
#ifdef _WIN32
    remove(path); /* rename does not replace on Windows; a crash between keeps the .new */
#endif
    return rename(temp,path) ? -1 : 0;
}

/* --- sent.txt -------------------------------------------------------------------------------------- */

void cloud_sent_read(const char *path, CloudManifest *m) {
    m->sent_count=0;
    FILE *f=fopen(path,"rb");
    if (!f) return;
    char line[128];
    while (fgets(line,sizeof(line),f)) {
        unsigned char sha[32];
        if (unhex(line,sha,32)) continue;
        if (m->sent_count==CLOUD_SENT_KEPT) {
            memmove(m->sent[0],m->sent[1],(CLOUD_SENT_KEPT-1)*32);
            --m->sent_count;
        }
        memcpy(m->sent[m->sent_count++],sha,32);
    }
    fclose(f);
}

void cloud_note_sent(const char *save, const unsigned char sha[32]) {
    char dir[1024], path[1100], temp[1110];
    snprintf(dir,sizeof(dir),"%s/cloud-sync",save);
    snprintf(temp,sizeof(temp),"%s/sent.txt.new",dir);
    /* Only with the sync on: cloud_sync_setup makes cloud-sync/ before the game. */
    FILE *probe=fopen(temp,"wb");
    if (!probe) return;
    snprintf(path,sizeof(path),"%s/sent.txt",dir);
    CloudManifest m;
    m.sent_count=0;
    cloud_sent_read(path,&m);
    char hex[65];
    for (int i=m.sent_count==CLOUD_SENT_KEPT ? 1 : 0;i<m.sent_count;++i) { cloud_hex(m.sent[i],32,hex); fprintf(probe,"%s\n",hex); }
    cloud_hex(sha,32,hex);
    fprintf(probe,"%s\n",hex);
    const int failed=fflush(probe)!=0;
    fclose(probe);
    if (failed) { remove(temp); return; }
#ifdef _WIN32
    remove(path);
#endif
    if (rename(temp,path)) remove(temp);
}

/* --- Decisions ------------------------------------------------------------------------------------- */

/* The cloud copy is one the player already chose to replace with this PC's. */
static int kept_over(const CloudSet *cloud, const CloudManifest *m) {
    unsigned char d[32];
    if (!m->has_keep) return 0;
    cloud_set_digest(cloud,d);
    return !memcmp(d,m->keep_local_over,32);
}
/* The cloud copy changed since the last sync (and is not one the player already chose to replace). */
static int cloud_changed(const CloudSet *cloud, const CloudManifest *m) {
    if (kept_over(cloud,m)) return 0;
    if (!m->valid) return 1;
    if (cloud_set_equal(cloud,&m->base)) return 0;
    /* Only musicBackup.inf differs, and this PC's own score upload sent it (see CloudManifest.sent). */
    CloudSet same=*cloud;
    same.f[CLOUD_MUSIC]=m->base.f[CLOUD_MUSIC];
    if (!cloud->f[CLOUD_MUSIC].present || !cloud_set_equal(&same,&m->base)) return 1;
    for (int i=0;i<m->sent_count;++i) if (!memcmp(m->sent[i],cloud->f[CLOUD_MUSIC].sha,32)) return 0;
    return 1;
}

/* Both changed since the last sync: 1 when tffscores.com's changed last, 0 when this PC's did, -1
 * when that is unknown: a time is missing, or the two are closer than clocks can be trusted. A cloud
 * musicBackup.inf this PC's score upload sent (see CloudManifest.sent) dates from that upload, after
 * whatever changed elsewhere, so this PC's is the newer. */
static int cloud_is_newer(const CloudSet *local, const CloudSet *cloud, const CloudManifest *m) {
    if (cloud->f[CLOUD_MUSIC].present)
        for (int i=0;i<m->sent_count;++i) if (!memcmp(m->sent[i],cloud->f[CLOUD_MUSIC].sha,32)) return 0;
    if (local->changed<=0 || cloud->changed<=0) return -1;
    const int64_t apart=cloud->changed-local->changed;
    if (apart>-CLOUD_CLOCK_SLACK && apart<CLOUD_CLOCK_SLACK) return -1;
    return apart>0;
}
static int fewer(const CloudSet *a, const CloudSet *b) { return a->scores>=0 && b->scores>=0 && a->scores<b->scores; }

CloudBefore cloud_decide_before(const CloudSet *local, const CloudSet *cloud, const CloudManifest *m) {
    if (!cloud || cloud_set_empty(cloud)) return CLOUD_KEEP;
    if (cloud_set_equal(local,cloud)) return m->valid && cloud_set_equal(local,&m->base) && !m->has_keep ? CLOUD_KEEP : CLOUD_RECORD;
    if (!cloud_set_complete(cloud)) return CLOUD_KEEP; /* scores only: nothing to restore from */
    if (cloud_set_empty(local)) return CLOUD_ASK_RESTORE;
    if (!cloud_changed(cloud,m)) return CLOUD_KEEP; /* only this PC's changed: it goes up after the game */
    if (!m->valid) return CLOUD_ASK_CONFLICT;       /* this PC never synced: which one is its own? */
    const int newer=cloud_set_equal(local,&m->base) ? 1 : cloud_is_newer(local,cloud,m);
    if (newer<0) return CLOUD_ASK_CONFLICT;
    if (!newer) return CLOUD_KEEP_NEWER;
    return fewer(cloud,local) ? CLOUD_ASK_FEWER : CLOUD_DOWNLOAD;
}

CloudAfter cloud_decide_after(const CloudSet *local, const CloudSet *cloud, const CloudManifest *m) {
    if (cloud_set_empty(local)) return CLOUD_UP_NOTHING; /* never a delete */
    const int has_cloud=cloud && !cloud_set_empty(cloud);
    if (has_cloud && cloud_set_equal(local,cloud))
        return m->valid && cloud_set_equal(local,&m->base) && !m->has_keep ? CLOUD_UP_NOTHING : CLOUD_UP_RECORD;
    if (m->valid && cloud_set_equal(local,&m->base) && !m->has_keep) return CLOUD_UP_NOTHING; /* the newer one is the cloud's */
    if (!has_cloud || kept_over(cloud,m)) return CLOUD_UP_SEND; /* the player chose this PC's already */
    int over=0;
    if (cloud_set_complete(cloud) && cloud_changed(cloud,m)) { /* scores only: not a save from elsewhere */
        if (!m->valid) return CLOUD_UP_ASK_CONFLICT;
        const int newer=cloud_is_newer(local,cloud,m);
        if (newer<0) return CLOUD_UP_ASK_CONFLICT;
        if (newer) return CLOUD_UP_LATER;
        over=1;
    }
    if (fewer(local,cloud)) return CLOUD_UP_ASK_FEWER;
    return over ? CLOUD_UP_SEND_OVER : CLOUD_UP_SEND;
}

/* --- The download's JSON --------------------------------------------------------------------------- */

static int digits(const char *p, int n, int *out) {
    *out=0;
    for (int i=0;i<n;++i) { if (p[i]<'0' || p[i]>'9') return 0; *out=*out*10+(p[i]-'0'); }
    return 1;
}
/* Days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's days_from_civil). */
static int64_t days_from_civil(int y, int m, int d) {
    y-=m<=2;
    const int era=(y>=0 ? y : y-399)/400;
    const int yoe=y-era*400;
    const int doy=(153*(m>2 ? m-3 : m+9)+2)/5+d-1;
    const int doe=yoe*365+yoe/4-yoe/100+doy;
    return (int64_t)era*146097+doe-719468;
}

int64_t cloud_iso_time(const char *text, size_t length) {
    char t[48];
    if (!text || length<19 || length>=sizeof(t)) return 0;
    memcpy(t,text,length); t[length]=0;
    int y, mo, d, h, mi, s;
    if (!digits(t,4,&y) || t[4]!='-' || !digits(t+5,2,&mo) || t[7]!='-' || !digits(t+8,2,&d) ||
        (t[10]!='T' && t[10]!=' ') || !digits(t+11,2,&h) || t[13]!=':' || !digits(t+14,2,&mi) || t[16]!=':' ||
        !digits(t+17,2,&s)) return 0;
    if (mo<1 || mo>12 || d<1 || d>31 || h>23 || mi>59 || s>60) return 0;
    const char *p=t+19;
    if (*p=='.') { ++p; while (*p>='0' && *p<='9') ++p; }
    int offset=0;
    if (*p=='+' || *p=='-') {
        int oh, om;
        if (!digits(p+1,2,&oh) || p[3]!=':' || !digits(p+4,2,&om)) return 0;
        offset=(oh*60+om)*60*(*p=='-' ? -1 : 1);
        p+=6;
    } else if (*p=='Z' || *p=='z') ++p;
    if (*p) return 0;
    return days_from_civil(y,mo,d)*86400+h*3600+mi*60+s-offset;
}

const char *cloud_json_string(const char *json, const char *member, size_t *length) {
    const size_t n=strlen(member);
    int depth=0;
    for (const char *p=json;*p;++p) {
        if (*p=='{' || *p=='[') { ++depth; continue; }
        if (*p=='}' || *p==']') { --depth; continue; }
        if (*p!='"') continue;
        const char *start=++p;
        while (*p && *p!='"') { if (*p=='\\' && p[1]) ++p; ++p; }
        if (!*p) return NULL;
        const int is_key=depth==1 && (size_t)(p-start)==n && !memcmp(start,member,n);
        const char *q=p+1;
        while (*q==' ' || *q=='\t' || *q=='\r' || *q=='\n') ++q;
        if (*q!=':') continue; /* a value, not a key */
        if (!is_key) continue;
        ++q;
        while (*q==' ' || *q=='\t' || *q=='\r' || *q=='\n') ++q;
        if (*q!='"') return NULL;
        const char *value=++q;
        while (*q && *q!='"') { if (*q=='\\' && q[1]) ++q; ++q; }
        if (!*q) return NULL;
        *length=(size_t)(q-value);
        return value;
    }
    return NULL;
}

unsigned char *cloud_base64_decode(const char *text, size_t length, size_t *size) {
    unsigned char *out=malloc(length/4*3+3);
    if (!out) return NULL;
    size_t n=0;
    uint32_t acc=0;
    int bits=0, ended=0;
    for (size_t i=0;i<length;++i) {
        const char c=text[i];
        int v;
        if (c>='A' && c<='Z') v=c-'A';
        else if (c>='a' && c<='z') v=c-'a'+26;
        else if (c>='0' && c<='9') v=c-'0'+52;
        else if (c=='+') v=62;
        else if (c=='/') v=63;
        else if (c=='\\' && i+1<length && text[i+1]=='/') continue; /* JSON's \/ */
        else if (c=='=') { ended=1; continue; }
        else if (c=='\\' && i+1<length && text[i+1]=='n') { ++i; continue; }
        else if (c=='\r' || c=='\n' || c==' ') continue;
        else { free(out); return NULL; }
        if (ended) { free(out); return NULL; }
        acc=acc<<6 | (uint32_t)v;
        bits+=6;
        if (bits>=8) { bits-=8; out[n++]=(unsigned char)(acc>>bits); }
    }
    *size=n;
    return out;
}
