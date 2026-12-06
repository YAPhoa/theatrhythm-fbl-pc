/* Host helpers (host.h): SHA-1 and SHA-256 (FIPS 180-4), a folder with its parents, and a whole
 * file read into memory. */
#include "host.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_one_dir(path) _mkdir(path)
#else
#define make_one_dir(path) mkdir(path,0755)
#endif

static uint32_t rotr(uint32_t x, int n) { return x>>n | x<<(32-n); }
static uint32_t rotl(uint32_t x, int n) { return x<<n | x>>(32-n); }
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }

/* Merkle-Damgard padding around a block function; `state` words out big-endian. */
typedef void (*Block)(uint32_t *state, const unsigned char *block);
static void md_hash(Block block, uint32_t *state, int words, const void *data, size_t size, unsigned char *out) {
    const unsigned char *p=data;
    size_t left=size;
    for (;left>=64;left-=64,p+=64) block(state,p);
    unsigned char tail[128]={0};
    memcpy(tail,p,left);
    tail[left]=0x80;
    const size_t n=left<56 ? 64 : 128;
    const uint64_t bits=(uint64_t)size*8;
    for (int i=0;i<8;++i) tail[n-1-i]=(unsigned char)(bits>>(8*i));
    block(state,tail);
    if (n==128) block(state,tail+64);
    for (int i=0;i<words;++i)
        for (int j=0;j<4;++j) out[4*i+j]=(unsigned char)(state[i]>>(24-8*j));
}

static void sha256_block(uint32_t *h, const unsigned char *b) {
    static const uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (int i=0;i<16;++i) w[i]=be32(b+4*i);
    for (int i=16;i<64;++i)
        w[i]=w[i-16]+(rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3))+w[i-7]+(rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10));
    uint32_t a=h[0],bb=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i=0;i<64;++i) {
        const uint32_t t1=hh+(rotr(e,6)^rotr(e,11)^rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        const uint32_t t2=(rotr(a,2)^rotr(a,13)^rotr(a,22))+((a&bb)^(a&c)^(bb&c));
        hh=g; g=f; f=e; e=d+t1; d=c; c=bb; bb=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=bb; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
}

void runtime_sha256(const void *data, size_t size, unsigned char out[32]) {
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    md_hash(sha256_block,h,8,data,size,out);
}

static void sha1_block(uint32_t *h, const unsigned char *b) {
    uint32_t w[80];
    for (int i=0;i<16;++i) w[i]=be32(b+4*i);
    for (int i=16;i<80;++i) w[i]=rotl(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
    uint32_t a=h[0],bb=h[1],c=h[2],d=h[3],e=h[4];
    for (int i=0;i<80;++i) {
        const uint32_t f=i<20 ? (bb&c)|(~bb&d) : i<40 ? bb^c^d : i<60 ? (bb&c)|(bb&d)|(c&d) : bb^c^d;
        const uint32_t k=i<20 ? 0x5a827999 : i<40 ? 0x6ed9eba1 : i<60 ? 0x8f1bbcdc : 0xca62c1d6;
        const uint32_t t=rotl(a,5)+f+e+k+w[i];
        e=d; d=c; c=rotl(bb,30); bb=a; a=t;
    }
    h[0]+=a; h[1]+=bb; h[2]+=c; h[3]+=d; h[4]+=e;
}

void runtime_sha1(const void *data, size_t size, unsigned char out[20]) {
    uint32_t h[5]={0x67452301,0xefcdab89,0x98badcfe,0x10325476,0xc3d2e1f0};
    md_hash(sha1_block,h,5,data,size,out);
}

int runtime_make_dirs(const char *path) {
    char part[4400];
    if (snprintf(part,sizeof(part),"%s",path)>=(int)sizeof(part)) return -1;
    for (char *p=part+1;*p;++p) {
        if ((*p!='/' && *p!='\\') || p[-1]==':') continue; /* not past a drive's "C:" */
        const char c=*p;
        *p=0;
        make_one_dir(part);
        *p=c;
    }
    return make_one_dir(part) && errno!=EEXIST ? -1 : 0;
}

unsigned char *runtime_read_file(const char *path, size_t *size, size_t cap) {
    *size=0;
    FILE *f=fopen(path,"rb");
    if (!f) return NULL;
    unsigned char *data=NULL;
    size_t n=0, room=0;
    for (;;) {
        if (n==room) {
            room=room ? room*2 : 65536;
            unsigned char *grown=n<cap ? realloc(data,room) : NULL;
            if (!grown) { free(data); fclose(f); return NULL; }
            data=grown;
        }
        const size_t got=fread(data+n,1,room-n,f);
        n+=got;
        if (!got) break;
    }
    const int failed=ferror(f) || n>cap;
    fclose(f);
    if (failed) { free(data); return NULL; }
    *size=n;
    return data;
}
