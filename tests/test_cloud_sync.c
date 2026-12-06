/* Cloud save sync (cloud_save.c, cloud_sync.c): the hashes and the save check, the record of the last
 * sync, the decisions, and whole syncs before and after a game against a stand-in for tffscores.com
 * (runtime_http), whose questions are answered by a stand-in player. The token must never reach the
 * log, and nothing is ever deleted on the server.
 *
 * The fixtures are made-up saves (no game data) in the game's format, made with Python:
 *   msgpack.packb({'MusicInfo': {'MusicRecordDictionary': {100+i: {'Unlocked': True,
 *       'DifficultyRecordDictionary': {0: {'PlayStyleRecordDictionary': {0: [score, Timestamp(t), 9, 0, 3,
 *       [0.0]*20, 1, 1, 0, 0], 1: [0, Timestamp(-62135596800), ...]}}}}}, 'Version': '1.00'}, 'Version': '1.00'})
 *   then raw Deflate, PKCS#7, AES-128-CBC with key PBKDF2-HMAC-SHA1(password, salt=00..0f, 1000, 16),
 *   iv=10..1f, and the u32 length + salt[0:8] + iv[8:16] + iv[0:8] + salt[8:16] head.
 * music2: scores 812345 (t=1764980000) and 905000 (t=1764990000); music1: 700000 (1764970000);
 * music3: music2 and 999999 (1765000000). backup and profica: small maps.
 * unlisted_*: song 100 (812345) and song 160000551, which the game lists nowhere, made the same way:
 * clean as the game writes it, marked, battle with a Multi Battle count on song 100 alone. */
#undef NDEBUG
#define CLOUD_SYNC_NO_SDL
#include "../src/runtime_host.c"
#include "../src/cloud_save.c"
#include "../src/cloud_sync.c"
#include "../src/runtime_tffscores_token.c"
#include <assert.h>
#ifdef _WIN32
#include <process.h>
#define process_id() _getpid()
#else
#define process_id() getpid()
#endif

static const unsigned char fixture_music2[196]={
    0xc0, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x18, 0x19, 0x1a, 0x1b,
    0x1c, 0x1d, 0x1e, 0x1f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x08, 0x09, 0x0a, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x37, 0x2e, 0x0f, 0xf9, 0x64, 0xff, 0x99, 0x26, 0xba, 0x49, 0x1d, 0xec,
    0xd9, 0x00, 0x4a, 0xa1, 0xe2, 0xb9, 0x94, 0xae, 0x1e, 0x16, 0xd2, 0xc3, 0x3b, 0xf1, 0xec, 0xa1,
    0xa3, 0x38, 0x3d, 0x4c, 0x4e, 0x6a, 0xef, 0x54, 0x23, 0x27, 0xa1, 0x09, 0xb0, 0x59, 0x72, 0xee,
    0xa8, 0x78, 0x69, 0x5b, 0xf6, 0x38, 0xe8, 0x7f, 0x0d, 0x55, 0xa3, 0x50, 0x58, 0xc5, 0x41, 0xe4,
    0x52, 0xe1, 0x2b, 0x21, 0x95, 0x52, 0x15, 0x0b, 0x0f, 0x9f, 0x98, 0xe9, 0x63, 0xea, 0x5a, 0x01,
    0xd9, 0x8a, 0x15, 0x83, 0x4b, 0x3c, 0xbd, 0x25, 0x40, 0xb3, 0xad, 0xbb, 0x6b, 0xfe, 0xc2, 0xd0,
    0xd0, 0x26, 0x66, 0xdc, 0x0d, 0xf5, 0xa4, 0xaa, 0x42, 0x79, 0xd2, 0x36, 0xf1, 0xa8, 0x77, 0xe3,
    0xa9, 0xd0, 0x7b, 0x5d, 0x0f, 0xfd, 0x43, 0x05, 0xdc, 0x07, 0xaa, 0x8a, 0xc7, 0xcd, 0x7d, 0x4e,
    0xda, 0x1b, 0x94, 0x75, 0x04, 0x5e, 0x4d, 0xbb, 0xab, 0x87, 0x4e, 0x26, 0xe0, 0x94, 0x00, 0xbe,
    0xf3, 0x4b, 0x25, 0x72, 0xd9, 0x02, 0x14, 0x34, 0xd2, 0x62, 0xbe, 0xdd, 0x6b, 0xdd, 0x6e, 0x83,
    0x41, 0x08, 0xa7, 0x42};
static const unsigned char fixture_music1[180]={
    0xb0, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x18, 0x19, 0x1a, 0x1b,
    0x1c, 0x1d, 0x1e, 0x1f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x08, 0x09, 0x0a, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x37, 0x2e, 0x0f, 0xf9, 0x64, 0xff, 0x99, 0x26, 0xba, 0x49, 0x1d, 0xec,
    0xd9, 0x00, 0x4a, 0xa1, 0xe2, 0xb9, 0x94, 0xae, 0x1e, 0x16, 0xd2, 0xc3, 0x3b, 0xf1, 0xec, 0xa1,
    0xa3, 0x38, 0x3d, 0x4c, 0x3c, 0xb3, 0x65, 0x6c, 0x6d, 0x98, 0x97, 0xb9, 0xbb, 0x8d, 0x3e, 0xd5,
    0x80, 0xeb, 0x93, 0xe8, 0x4c, 0x4f, 0xa1, 0x8f, 0x3b, 0xc5, 0x25, 0x7e, 0xab, 0x9d, 0xaa, 0x43,
    0x4f, 0x16, 0x77, 0x55, 0xf6, 0x54, 0x0f, 0x5f, 0x71, 0x49, 0x66, 0x6c, 0x79, 0x20, 0xe5, 0x13,
    0x9a, 0xa0, 0xd0, 0x3d, 0xce, 0x76, 0x81, 0x74, 0x69, 0xf9, 0xf0, 0xa0, 0xe6, 0xfa, 0x0e, 0x0d,
    0x27, 0x10, 0x39, 0x62, 0x18, 0xe1, 0x86, 0x72, 0x1a, 0xa2, 0xfa, 0x28, 0x1e, 0x2e, 0x18, 0xea,
    0x7c, 0xfb, 0x5e, 0x7c, 0xb8, 0x76, 0x3e, 0xf3, 0x4a, 0xa7, 0x02, 0xac, 0x82, 0x5d, 0x96, 0x61,
    0xa1, 0x3b, 0xb1, 0x71, 0x43, 0x9c, 0x5b, 0x28, 0xd3, 0x70, 0x00, 0x3d, 0xb2, 0xd9, 0x21, 0xdf,
    0x76, 0x84, 0x94, 0x08};
static const unsigned char fixture_music3[212]={
    0xd0, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x18, 0x19, 0x1a, 0x1b,
    0x1c, 0x1d, 0x1e, 0x1f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x08, 0x09, 0x0a, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x37, 0x2e, 0x0f, 0xf9, 0x64, 0xff, 0x99, 0x26, 0xba, 0x49, 0x1d, 0xec,
    0xd9, 0x00, 0x4a, 0xa1, 0xe2, 0xb9, 0x94, 0xae, 0x1e, 0x16, 0xd2, 0xc3, 0x3b, 0xf1, 0xec, 0xa1,
    0xa3, 0x38, 0x3d, 0x4c, 0x6b, 0x74, 0xf8, 0xf4, 0x08, 0x90, 0x9b, 0x62, 0x19, 0x7c, 0x96, 0x5f,
    0x72, 0x1c, 0x7d, 0xcc, 0x29, 0x43, 0x57, 0xf5, 0x3a, 0xb9, 0x54, 0xd2, 0x5d, 0x1b, 0x6d, 0xc4,
    0x9d, 0x06, 0xaf, 0x9b, 0x10, 0x7a, 0xaa, 0x40, 0x6e, 0x92, 0xaa, 0x58, 0x60, 0xb3, 0x00, 0xf4,
    0x30, 0xcd, 0x7d, 0x99, 0xf9, 0xa5, 0x46, 0xb9, 0xff, 0x17, 0x42, 0x49, 0x54, 0x41, 0xca, 0xe6,
    0x48, 0xe2, 0xca, 0x08, 0xb1, 0x14, 0xe6, 0xd0, 0xff, 0x69, 0x14, 0xb7, 0x65, 0x51, 0x80, 0x8b,
    0x07, 0x4e, 0xcf, 0x70, 0x3d, 0x75, 0x32, 0x1c, 0xd8, 0x97, 0xce, 0x76, 0x53, 0xf3, 0xdc, 0xb9,
    0x9c, 0x59, 0xc0, 0x97, 0x5e, 0x5d, 0xa3, 0x78, 0x7b, 0x8a, 0x9c, 0x7c, 0x5d, 0x3f, 0x24, 0xa1,
    0x71, 0xe8, 0x05, 0x64, 0x18, 0x99, 0xff, 0xe1, 0x82, 0x50, 0xc1, 0xb0, 0x30, 0x4f, 0x3d, 0xd8,
    0x4b, 0x2b, 0xf5, 0xf2, 0x53, 0xc7, 0xbd, 0x04, 0x10, 0x88, 0x7c, 0x63, 0xd6, 0xbc, 0xd3, 0x6f,
    0x71, 0xdd, 0x92, 0x61};
static const unsigned char fixture_backup[84]={
    0x50, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x18, 0x19, 0x1a, 0x1b,
    0x1c, 0x1d, 0x1e, 0x1f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x08, 0x09, 0x0a, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0xa9, 0x1f, 0x5b, 0x6b, 0xd0, 0x29, 0xf0, 0x4e, 0xae, 0x77, 0x65, 0x26,
    0x2f, 0x45, 0xd2, 0xf9, 0xb0, 0x7e, 0x26, 0xd2, 0x7a, 0xc7, 0x0a, 0xaa, 0x9a, 0x09, 0x57, 0x7b,
    0xa6, 0x90, 0x7a, 0xd6, 0xec, 0x2d, 0x56, 0xd6, 0x04, 0xa6, 0x20, 0x7c, 0xf8, 0xda, 0xc1, 0x08,
    0xfb, 0x79, 0x09, 0x22};
static const unsigned char fixture_profica[84]={
    0x50, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x18, 0x19, 0x1a, 0x1b,
    0x1c, 0x1d, 0x1e, 0x1f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x08, 0x09, 0x0a, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x2f, 0x82, 0x9f, 0xcb, 0xe6, 0x57, 0x34, 0x86, 0x82, 0x57, 0xcb, 0xb6,
    0x3c, 0x50, 0xe1, 0x05, 0x83, 0xd8, 0x6b, 0x3f, 0x97, 0xf6, 0xdc, 0x78, 0xd4, 0x91, 0xea, 0x74,
    0xea, 0x6b, 0xb5, 0x02, 0x46, 0x64, 0x4c, 0xbf, 0x81, 0x3c, 0xbd, 0x46, 0xc1, 0x07, 0xe8, 0x7c,
    0x4d, 0x79, 0xcd, 0x93};

static const char token_text[]="tok3nSECRETvalue123";

/* --- The stand-in tffscores.com ------------------------------------------------------------------- */

static unsigned char *server_file[CLOUD_FILES];
static size_t server_size[CLOUD_FILES];
static int server_down, server_upload_status=200, downloads, uploads, others, bad_bearer;
static char last_fields[256];

static char *b64(const unsigned char *d, size_t n) {
    static const char a[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o=malloc(n/3*4+8), *p=o;
    for (size_t i=0;i<n;i+=3) {
        const uint32_t v=(uint32_t)d[i]<<16 | (i+1<n ? (uint32_t)d[i+1]<<8 : 0) | (i+2<n ? d[i+2] : 0);
        *p++=a[v>>18&63]; *p++=a[v>>12&63];
        *p++=i+1<n ? a[v>>6&63] : '='; *p++=i+2<n ? a[v&63] : '=';
    }
    *p=0;
    return o;
}
static const unsigned char *find(const unsigned char *h, size_t n, const char *needle, size_t m) {
    for (size_t i=0;i+m<=n;++i) if (!memcmp(h+i,needle,m)) return h+i;
    return NULL;
}
static void server_put(int i, const unsigned char *d, size_t n) {
    free(server_file[i]);
    server_file[i]=NULL; server_size[i]=0;
    if (!d) return;
    server_file[i]=malloc(n); memcpy(server_file[i],d,n); server_size[i]=n;
}
static void server_clear(void) { for (int i=0;i<CLOUD_FILES;++i) server_put(i,NULL,0); }
static int64_t server_time; /* updated_at; 0: not sent */

int runtime_http(const char *method, const char *url, const char *bearer, const char *content_type,
                 const void *body, size_t body_size, char *out, size_t cap, char *error, size_t error_size) {
    if (out && cap) out[0]=0;
    if (!bearer || strcmp(bearer,token_text)) ++bad_bearer;
    if (server_down) { snprintf(error,error_size,"cannot connect (offline?)"); return -1; }
    if (!strcmp(method,"GET") && strstr(url,"/api/game/cloud-save/download?title_id=CUSA32853")) {
        ++downloads;
        int any=0;
        size_t at=0;
        at+=(size_t)snprintf(out+at,cap-at,"{\"title_id\":\"CUSA32853\",\"nested\":{\"backup_b64\":\"x\"}");
        for (int i=0;i<CLOUD_FILES;++i) {
            if (!server_file[i]) { at+=(size_t)snprintf(out+at,cap-at,",\"%s\":null",cloud_files[i].json); continue; }
            char *t=b64(server_file[i],server_size[i]);
            /* JSON as PHP writes it: every / as \/ */
            at+=(size_t)snprintf(out+at,cap-at,",\"%s\":\"",cloud_files[i].json);
            for (char *c=t;*c;++c) { if (*c=='/') out[at++]='\\'; out[at++]=*c; }
            at+=(size_t)snprintf(out+at,cap-at,"\"");
            free(t);
            any=1;
        }
        if (server_time>0) {
            const time_t t=(time_t)server_time;
            char when[32];
            strftime(when,sizeof(when),"%Y-%m-%dT%H:%M:%SZ",gmtime(&t));
            at+=(size_t)snprintf(out+at,cap-at,",\"updated_at\":\"%s\"",when);
        }
        snprintf(out+at,cap-at,"}");
        if (!any) { snprintf(out,cap,"{\"error\":\"not_found\"}"); return 404; }
        return 200;
    }
    if (!strcmp(method,"POST") && strstr(url,"/api/game/cloud-save/upload")) {
        ++uploads;
        assert(content_type && strstr(content_type,"multipart/form-data; boundary=" CLOUD_BOUNDARY));
        if (server_upload_status!=200) { snprintf(out,cap,"{\"error\":\"server_error\",\"echo\":\"%s\"}",bearer); return server_upload_status; }
        const unsigned char *b=body;
        const char *title="name=\"title_id\"\r\n\r\nCUSA32853\r\n";
        assert(find(b,body_size,title,strlen(title)));
        last_fields[0]=0;
        for (int i=0;i<CLOUD_FILES;++i) {
            char head[128];
            snprintf(head,sizeof(head),"name=\"%s\"; filename=\"%s\"",cloud_files[i].field,cloud_files[i].name);
            const unsigned char *h=find(b,body_size,head,strlen(head));
            if (!h) continue; /* not sent: the server keeps what it has */
            const unsigned char *start=find(h,body_size-(size_t)(h-b),"\r\n\r\n",4)+4;
            const unsigned char *end=find(start,body_size-(size_t)(start-b),"\r\n--" CLOUD_BOUNDARY,strlen("\r\n--" CLOUD_BOUNDARY));
            assert(end);
            server_put(i,start,(size_t)(end-start));
            strcat(last_fields,cloud_files[i].field); strcat(last_fields," ");
        }
        server_time=(int64_t)time(NULL);
        snprintf(out,cap,"{\"ok\":true}");
        return 200;
    }
    ++others;
    return 400;
}

/* --- The stand-in player --------------------------------------------------------------------------- */

static int answers[8], answer_count, asked;
static char last_question[2048];
static int answer(const char *text, const char *const *buttons, int count, int fallback) {
    (void)buttons; (void)count;
    snprintf(last_question,sizeof(last_question),"%s",text);
    /* Short lines, no indents: SDL's box is as wide as the longest line. */
    for (const char *line=text;*line;) {
        const char *end=strchr(line,'\n');
        const size_t n=end ? (size_t)(end-line) : strlen(line);
        assert(n<=80 && line[0]!=' ');
        line+=n+(end!=NULL);
    }
    return asked<answer_count ? answers[asked++] : fallback;
}
static int notices, notice_shown;
static void fake_notice(const char *text) {
    assert((text!=NULL)!=notice_shown); /* never two at once, never closed twice */
    notice_shown=text!=NULL;
    if (text) ++notices;
}
static void will_answer(int n, ...) {
    va_list a; va_start(a,n);
    for (int i=0;i<n;++i) answers[i]=va_arg(a,int);
    va_end(a);
    answer_count=n; asked=0; last_question[0]=0;
}

/* --- A save folder --------------------------------------------------------------------------------- */

static char root[600];
static CloudSync sync_for(const char *save) {
    CloudSync s;
    memset(&s,0,sizeof(s));
    snprintf(s.save,sizeof(s.save),"%s",save);
    snprintf(s.server,sizeof(s.server),"http://127.0.0.1:9");
    snprintf(s.token,sizeof(s.token),"%s",token_text);
    s.ask=answer;
    s.notice=fake_notice;
    snprintf(log_path,sizeof(log_path),"%s/log/cloud-sync.log",save);
    char dir[700]; snprintf(dir,sizeof(dir),"%s/log",save); runtime_make_dirs(dir);
    return s;
}
static void put_local(const char *save, int i, const unsigned char *d, size_t n) {
    char p[800];
    if (cloud_files[i].dir) snprintf(p,sizeof(p),"%s/%s",save,cloud_files[i].name);
    else { snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR,save); runtime_make_dirs(p); snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR "/%s",save,cloud_files[i].name); }
    if (d) assert(!write_file(p,d,n)); else remove(p);
}
static int local_is(const char *save, int i, const unsigned char *d, size_t n) {
    char p[800];
    if (cloud_files[i].dir) snprintf(p,sizeof(p),"%s/%s",save,cloud_files[i].name);
    else snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR "/%s",save,cloud_files[i].name);
    size_t m=0;
    unsigned char *got=runtime_read_file(p,&m,CLOUD_DOWNLOAD_CAP);
    const int same=got && m==n && !memcmp(got,d,n);
    free(got);
    return same;
}
static int server_is(int i, const unsigned char *d, size_t n) { return server_file[i] && server_size[i]==n && !memcmp(server_file[i],d,n); }
static int count_dir(const char *path) {
    DIR *d=opendir(path);
    int n=0;
    struct dirent *e;
    while (d && (e=readdir(d))) if (e->d_name[0]!='.') ++n;
    if (d) closedir(d);
    return n;
}
static int log_has(const char *save, const char *text) {
    char p[800]; snprintf(p,sizeof(p),"%s/log/cloud-sync.log",save);
    size_t n=0;
    unsigned char *d=runtime_read_file(p,&n,CLOUD_DOWNLOAD_CAP);
    if (!d) return 0;
    char *t=malloc(n+1); memcpy(t,d,n); t[n]=0; free(d);
    const int has=strstr(t,text)!=NULL;
    free(t);
    return has;
}
static const unsigned char fixture_unlisted_clean[196]={
    0xc0, 0x00, 0x00, 0x00, 0x90, 0xe9, 0xf7, 0xd6, 0x7b, 0x3a, 0x1b, 0xa7, 0xe5, 0xb1, 0x26, 0xf7,
    0x0d, 0xc2, 0xe6, 0x2c, 0x4a, 0x9f, 0x9a, 0x2a, 0xcb, 0xa0, 0x10, 0xe0, 0x29, 0x0d, 0xeb, 0x3f,
    0x5d, 0xe4, 0xf3, 0xab, 0x13, 0x8e, 0x7b, 0xcf, 0x5c, 0xcd, 0xa5, 0xc0, 0xfc, 0x0b, 0x51, 0xc4,
    0x1e, 0xbd, 0x94, 0x13, 0x22, 0xae, 0x06, 0x6f, 0xc7, 0x23, 0xd9, 0xfe, 0xd1, 0x4b, 0xbe, 0xfb,
    0x39, 0x34, 0x09, 0xfe, 0xe9, 0xcc, 0x73, 0xa7, 0x2f, 0xc3, 0xa2, 0xce, 0xf9, 0x8a, 0x5f, 0x99,
    0x19, 0xcd, 0x9c, 0x0b, 0x15, 0x48, 0x1c, 0x13, 0x01, 0x9e, 0x59, 0xfc, 0x47, 0x06, 0xcc, 0x1b,
    0x9f, 0xbb, 0x3c, 0x62, 0x1a, 0x8c, 0x03, 0xb4, 0x1b, 0x3b, 0xaf, 0x06, 0xca, 0xee, 0xb0, 0xac,
    0x78, 0xad, 0x43, 0xb6, 0xa3, 0xa6, 0x3d, 0xd7, 0xe1, 0xb1, 0x70, 0x65, 0xc7, 0x5e, 0x0e, 0x05,
    0xea, 0x9a, 0x93, 0x88, 0x33, 0x05, 0xcf, 0x41, 0x4e, 0xeb, 0xee, 0xa4, 0x4e, 0xfd, 0xeb, 0x23,
    0xb7, 0x4f, 0x07, 0x72, 0x03, 0xcc, 0x94, 0xc6, 0x84, 0x94, 0xab, 0xc8, 0xea, 0x9b, 0xad, 0x05,
    0x3b, 0x1b, 0xa2, 0x37, 0x74, 0x85, 0x67, 0xd9, 0x4b, 0x90, 0x45, 0x0f, 0xdf, 0x42, 0xc0, 0x0b,
    0xcb, 0x8f, 0xfd, 0xf2, 0x14, 0xbe, 0xaa, 0xa2, 0x46, 0x9c, 0x67, 0x47, 0x6a, 0x23, 0xc3, 0xd5,
    0x59, 0xa7, 0x4c, 0x5d};

static const unsigned char fixture_unlisted_marked[196]={
    0xc0, 0x00, 0x00, 0x00, 0xc0, 0xae, 0x7f, 0x51, 0x79, 0x4a, 0xa9, 0x3a, 0x9a, 0x82, 0x91, 0x68,
    0x72, 0x9e, 0x28, 0x64, 0xe5, 0x80, 0x8b, 0x45, 0x36, 0x05, 0x0d, 0x53, 0x9e, 0x8d, 0xbd, 0x9f,
    0x8a, 0x69, 0x9d, 0x08, 0x88, 0x4f, 0x1d, 0x09, 0x61, 0x80, 0x4c, 0x72, 0x6f, 0xda, 0x33, 0xdc,
    0x79, 0x96, 0xdd, 0x6a, 0x25, 0x73, 0x08, 0x3e, 0x48, 0x17, 0x8d, 0x5e, 0xf2, 0xa9, 0x75, 0x1e,
    0x46, 0x97, 0x78, 0x65, 0x03, 0x9f, 0xba, 0xbe, 0xa0, 0x74, 0x51, 0x66, 0xa9, 0x97, 0x5a, 0xc0,
    0x00, 0x41, 0x81, 0xd6, 0x29, 0xa3, 0xc3, 0xba, 0x75, 0xc9, 0x1f, 0xc7, 0xa0, 0x95, 0xf5, 0x55,
    0xdd, 0xb6, 0xf1, 0xd5, 0xa2, 0x2c, 0x2a, 0x55, 0x24, 0xf4, 0xd5, 0x2a, 0xad, 0xba, 0x93, 0x4e,
    0x5e, 0xba, 0x4a, 0x4e, 0xb9, 0x8f, 0xe7, 0x09, 0x60, 0x63, 0xb1, 0xd6, 0x52, 0x77, 0xd1, 0x78,
    0x05, 0x6a, 0x9e, 0x85, 0x9c, 0x64, 0x7b, 0x49, 0xbe, 0x5d, 0xdc, 0x50, 0x7a, 0x5d, 0x6f, 0x82,
    0x02, 0xf7, 0x4e, 0xf1, 0xff, 0x8f, 0x1c, 0x65, 0xcf, 0x63, 0xf2, 0x76, 0x17, 0x28, 0xdd, 0x39,
    0xbe, 0x7c, 0xfb, 0x86, 0x92, 0x4e, 0x44, 0x3d, 0xf7, 0xcd, 0x0b, 0x01, 0xd3, 0x62, 0x08, 0x6d,
    0x2d, 0xa9, 0x8c, 0xf7, 0x92, 0xa2, 0xf3, 0x91, 0x0a, 0x60, 0x56, 0xf9, 0xa2, 0xfd, 0x05, 0x5a,
    0x6e, 0x95, 0x47, 0x8d};

static const unsigned char fixture_unlisted_battle[196]={
    0xc0, 0x00, 0x00, 0x00, 0x2f, 0x3d, 0xe7, 0xce, 0xf3, 0x9e, 0x39, 0x12, 0x75, 0xb2, 0xf2, 0x60,
    0xcf, 0xc6, 0xa5, 0x92, 0xbe, 0xb6, 0x43, 0x3d, 0xe4, 0xa6, 0x2e, 0x0f, 0xa5, 0xf9, 0x62, 0x11,
    0x02, 0xb9, 0x79, 0xd4, 0x1f, 0x4b, 0x66, 0x23, 0x66, 0x63, 0x88, 0x23, 0xdc, 0x85, 0x95, 0xc7,
    0x85, 0xb5, 0x68, 0xac, 0x95, 0x5c, 0x1c, 0xde, 0xa1, 0x1f, 0x4f, 0xf8, 0x62, 0x2e, 0x56, 0xec,
    0xff, 0x06, 0x95, 0xd3, 0xf2, 0xf9, 0x41, 0xaa, 0x1a, 0xd2, 0x5d, 0x0c, 0x81, 0x27, 0x27, 0x13,
    0xd2, 0xfb, 0x57, 0xba, 0xb6, 0x92, 0x0d, 0x33, 0xa0, 0xf7, 0x37, 0x5e, 0x12, 0x39, 0x25, 0xfa,
    0xc4, 0x27, 0xa1, 0xaa, 0xc8, 0x53, 0x11, 0x90, 0xdf, 0x3b, 0x30, 0x9c, 0x1b, 0xdc, 0x01, 0x2d,
    0x3e, 0xaf, 0x5d, 0xff, 0x67, 0x0e, 0xf0, 0xdf, 0x84, 0x1e, 0x8c, 0xf5, 0xb5, 0xd7, 0x93, 0x81,
    0x35, 0x62, 0x86, 0x67, 0x15, 0x36, 0x9d, 0x6f, 0x9d, 0xf9, 0x15, 0x61, 0x87, 0xbe, 0xdf, 0x69,
    0xf0, 0xf2, 0x5b, 0xc0, 0x5a, 0x02, 0x16, 0x9b, 0x94, 0x7e, 0x99, 0x74, 0x5d, 0x0d, 0x7f, 0x43,
    0x86, 0xd6, 0x4f, 0x4a, 0x67, 0xa5, 0x27, 0x56, 0xc0, 0x65, 0x48, 0xf3, 0x47, 0xd1, 0xc4, 0x2a,
    0xb6, 0x94, 0xca, 0x6a, 0x04, 0x2e, 0xcc, 0x64, 0x01, 0x8d, 0xf2, 0x07, 0xe7, 0xaf, 0x09, 0xe7,
    0xa6, 0xf3, 0x69, 0xb2};

static const unsigned char judgements_v2[16]={'J','U','D','G',2,0,0,0,0,0,0,0,0,0,0,0};
static const unsigned char judgements_v1[16]={'J','U','D','G',1,0,0,0,0,0,0,0,0,0,0,0};
#define FX(name) fixture_##name,sizeof(fixture_##name)

/* --- Tests ----------------------------------------------------------------------------------------- */

static void test_hashes(void) {
    unsigned char h[32]; char hex[65];
    runtime_sha256("abc",3,h); cloud_hex(h,32,hex);
    assert(!strcmp(hex,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    runtime_sha256("",0,h); cloud_hex(h,32,hex);
    assert(!strcmp(hex,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    unsigned char s[20]; runtime_sha1("abc",3,s); cloud_hex(s,20,hex);
    assert(!strcmp(hex,"a9993e364706816aba3e25717850c26c9cd0d89d"));
    unsigned char k[16]; pbkdf2_sha1((const unsigned char *)"password",8,(const unsigned char *)"salt",4,2,k,16); cloud_hex(k,16,hex);
    assert(!strcmp(hex,"ea6c014dc72d6f8ccd1ed92ace1d41f0")); /* RFC 6070, 2 rounds */
    unsigned char key[16], rk[176], block[16]={0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    for (int i=0;i<16;++i) key[i]=(unsigned char)i;
    aes_tables(); aes_expand(key,rk); aes_decrypt_block(rk,block); cloud_hex(block,16,hex);
    assert(!strcmp(hex,"00112233445566778899aabbccddeeff")); /* FIPS-197 C.1 */
}

static void test_check(void) {
    int scores=-1; int64_t newest=0;
    assert(!cloud_check_file(1,FX(music2),&scores,&newest) && scores==2 && newest==1764990000);
    assert(!cloud_check_file(1,FX(music3),&scores,&newest) && scores==3 && newest==1765000000);
    assert(!cloud_check_file(0,FX(backup),&scores,NULL) && scores==0);
    assert(!cloud_check_file(2,FX(profica),NULL,NULL));
    assert(!cloud_check_file(1,FX(unlisted_marked),&scores,NULL) && scores==1);
    assert(cloud_scores_sendable(FX(unlisted_clean))==1);
    assert(cloud_scores_sendable(FX(unlisted_battle))==1);
    assert(cloud_scores_sendable(FX(unlisted_marked))==0);
    assert(cloud_scores_sendable(FX(music2))==1); /* no such song */
    assert(cloud_scores_sendable(fixture_unlisted_marked,sizeof(fixture_unlisted_marked)-16)==-1);
    assert(cloud_scores_sendable(NULL,0)==-1);
    unsigned char bad[sizeof(fixture_music2)];
    for (size_t at=0;at<sizeof(bad);++at) {
        /* A damaged length, salt (the key) or ciphertext fails the padding, the Deflate or the
         * MessagePack. The format has no checksum: a damaged IV changes only the first block, which
         * may still read. */
        if (at>=12 && at<28) continue;
        memcpy(bad,fixture_music2,sizeof(bad)); bad[at]^=0x40;
        assert(cloud_check_file(1,bad,sizeof(bad),NULL,NULL));
    }
    assert(cloud_check_file(1,fixture_music2,sizeof(fixture_music2)-16,NULL,NULL));
    assert(cloud_check_file(1,fixture_music2,10,NULL,NULL));
    assert(!cloud_check_file(CLOUD_JUDGEMENTS,judgements_v2,16,NULL,NULL));
    assert(cloud_check_file(CLOUD_JUDGEMENTS,judgements_v1,16,NULL,NULL));
    unsigned char one[16+16+12]={'J','U','D','G',2,0,0,0,1,0,0,0,0,0,0,0, 7,0,0,0, 1,0, 0,0, 1,0,0,0, 1,0,0,0};
    assert(!cloud_check_file(CLOUD_JUDGEMENTS,one,sizeof(one),NULL,NULL));
    assert(cloud_check_file(CLOUD_JUDGEMENTS,one,sizeof(one)-1,NULL,NULL));
}

static void test_json(void) {
    size_t n=0;
    const char *j="{\"a\":{\"music_backup_b64\":\"no\"},\"x\":\"music_backup_b64\",\"music_backup_b64\" : \"QUJD\\/\\/8=\",\"b\":null}";
    const char *v=cloud_json_string(j,"music_backup_b64",&n);
    assert(v && n==10);
    size_t got=0;
    unsigned char *d=cloud_base64_decode(v,n,&got);
    assert(d && got==5 && !memcmp(d,"ABC\xff\xff",5));
    free(d);
    assert(!cloud_json_string(j,"b",&n));
    assert(!cloud_json_string(j,"missing",&n));
    assert(!cloud_base64_decode("QU*D",4,&got));
    const char *t="2026-12-05T18:20:41Z";
    assert(cloud_iso_time(t,strlen(t))==1796494841);
    t="2026-12-06T02:20:41.123456+08:00"; assert(cloud_iso_time(t,strlen(t))==1796494841);
    t="2000-02-29 00:00:00"; assert(cloud_iso_time(t,strlen(t))==951782400);
    t="1969-12-31T23:59:59Z"; assert(cloud_iso_time(t,strlen(t))==-1);
    t="2026-13-01T00:00:00Z"; assert(!cloud_iso_time(t,strlen(t)));
    t="yesterday"; assert(!cloud_iso_time(t,strlen(t)));
    t="2026-12-05T18:20:41Zjunk"; assert(!cloud_iso_time(t,strlen(t)));
}

static void test_manifest(void) {
    char path[700]; snprintf(path,sizeof(path),"%s/state.txt",root);
    CloudManifest m, r;
    memset(&m,0,sizeof(m));
    cloud_set_clear(&m.base);
    cloud_set_file(&m.base,1,FX(music2));
    cloud_set_file(&m.base,CLOUD_JUDGEMENTS,judgements_v2,16);
    m.valid=1; m.time=1765000123; snprintf(m.device,sizeof(m.device),"DESKTOP-1");
    m.has_keep=1; memset(m.keep_local_over,0xab,32);
    assert(!cloud_manifest_write(path,&m));
    assert(!cloud_manifest_read(path,&r));
    assert(r.valid && r.time==m.time && !strcmp(r.device,"DESKTOP-1") && r.has_keep && !memcmp(r.keep_local_over,m.keep_local_over,32));
    assert(cloud_set_equal(&r.base,&m.base) && r.base.scores==2 && r.base.last_played==1764990000);
    FILE *f=fopen(path,"ab"); fputs("file=musicBackup.inf 12 nothex\n",f); fclose(f);
    assert(cloud_manifest_read(path,&r) && !r.valid); /* damaged: as if there were no last sync */
    remove(path);
    assert(cloud_manifest_read(path,&r) && !r.valid);
}

static void test_decisions(void) {
    CloudSet empty, a, b, a_j;
    CloudManifest none, at_a;
    cloud_set_clear(&empty);
    cloud_set_clear(&a); cloud_set_file(&a,0,FX(backup)); cloud_set_file(&a,1,FX(music2)); cloud_set_file(&a,2,FX(profica));
    cloud_set_clear(&b); cloud_set_file(&b,0,FX(backup)); cloud_set_file(&b,1,FX(music3)); cloud_set_file(&b,2,FX(profica));
    a_j=a; cloud_set_file(&a_j,CLOUD_JUDGEMENTS,judgements_v2,16);
    memset(&none,0,sizeof(none)); cloud_set_clear(&none.base);
    memset(&at_a,0,sizeof(at_a)); at_a.valid=1; at_a.base=a;
    assert(cloud_set_empty(&empty) && !cloud_set_empty(&a));
    /* before */
    assert(cloud_decide_before(&a,NULL,&none)==CLOUD_KEEP);
    assert(cloud_decide_before(&a,&empty,&none)==CLOUD_KEEP);
    assert(cloud_decide_before(&a,&a,&none)==CLOUD_RECORD);
    assert(cloud_decide_before(&a,&a,&at_a)==CLOUD_KEEP);
    assert(cloud_decide_before(&empty,&a,&none)==CLOUD_ASK_RESTORE);
    assert(cloud_decide_before(&empty,&a,&at_a)==CLOUD_ASK_RESTORE);
    assert(cloud_decide_before(&a,&b,&none)==CLOUD_ASK_CONFLICT);
    assert(cloud_decide_before(&a,&b,&at_a)==CLOUD_DOWNLOAD);   /* only tffscores.com's changed */
    assert(cloud_decide_before(&b,&a,&at_a)==CLOUD_KEEP);       /* only this PC's changed: it goes up after */
    assert(cloud_decide_before(&a_j,&b,&at_a)==CLOUD_ASK_CONFLICT); /* both, times unknown */
    CloudSet a_jt=a_j, bt=b;
    a_jt.changed=1765000100; bt.changed=1765002000;
    assert(cloud_decide_before(&a_jt,&bt,&at_a)==CLOUD_DOWNLOAD);   /* both, tffscores.com's last */
    bt.changed=1764990000;
    assert(cloud_decide_before(&a_jt,&bt,&at_a)==CLOUD_KEEP_NEWER); /* both, this PC's last */
    assert(cloud_decide_before(&a_jt,&bt,&none)==CLOUD_ASK_CONFLICT); /* never synced: times do not decide */
    bt.changed=a_jt.changed+CLOUD_CLOCK_SLACK-1;
    assert(cloud_decide_before(&a_jt,&bt,&at_a)==CLOUD_ASK_CONFLICT); /* too close to trust the clocks */
    bt.changed=a_jt.changed-CLOUD_CLOCK_SLACK+1;
    assert(cloud_decide_before(&a_jt,&bt,&at_a)==CLOUD_ASK_CONFLICT);
    /* Newer there, but fewer scores than here: asked, both when only it changed and when both did. */
    CloudManifest at_b0; memset(&at_b0,0,sizeof(at_b0)); at_b0.valid=1; at_b0.base=b;
    assert(cloud_decide_before(&b,&a,&at_b0)==CLOUD_ASK_FEWER);
    CloudSet b_jt=b; cloud_set_file(&b_jt,CLOUD_JUDGEMENTS,judgements_v2,16); b_jt.changed=1765000000;
    CloudSet at2=a; cloud_set_file(&at2,0,FX(profica)); at2.changed=1765009999;
    assert(cloud_decide_before(&b_jt,&at2,&at_b0)==CLOUD_ASK_FEWER);
    /* tffscores.com's newest change is this PC's own score upload: this PC's is the newer. */
    CloudManifest sent_b=at_b0; memcpy(sent_b.sent[0],at2.f[1].sha,32); sent_b.sent_count=1;
    assert(cloud_decide_before(&b_jt,&at2,&sent_b)==CLOUD_KEEP_NEWER);
    CloudManifest kept=at_a; kept.has_keep=1; cloud_set_digest(&b,kept.keep_local_over);
    assert(cloud_decide_before(&a,&b,&kept)==CLOUD_KEEP);
    /* after */
    assert(cloud_decide_after(&empty,&a,&at_a)==CLOUD_UP_NOTHING);
    assert(cloud_decide_after(&a,NULL,&none)==CLOUD_UP_SEND);
    assert(cloud_decide_after(&a,&a,&none)==CLOUD_UP_RECORD);
    assert(cloud_decide_after(&a,&a,&at_a)==CLOUD_UP_NOTHING);
    assert(cloud_decide_after(&b,&a,&at_a)==CLOUD_UP_SEND);
    assert(cloud_decide_after(&a_j,&b,&at_a)==CLOUD_UP_ASK_CONFLICT); /* both, times unknown */
    CloudSet bt2=b, a_jt2=a_j; /* both changed: this PC's music3 against a judgements-only change there */
    bt2.changed=1765002000; a_jt2.changed=1765000100;
    assert(cloud_decide_after(&bt2,&a_jt2,&at_a)==CLOUD_UP_SEND_OVER);
    a_jt2.changed=1765009000;
    assert(cloud_decide_after(&bt2,&a_jt2,&at_a)==CLOUD_UP_LATER);
    bt.changed=1764990000;
    assert(cloud_decide_after(&a_jt,&bt,&at_a)==CLOUD_UP_ASK_FEWER);  /* newer here, but fewer scores */
    CloudManifest sent_a=at_a; memcpy(sent_a.sent[0],a_jt2.f[1].sha,32); sent_a.sent_count=1;
    assert(cloud_decide_after(&bt2,&a_jt2,&sent_a)==CLOUD_UP_SEND_OVER); /* its time is this PC's upload */
    assert(cloud_decide_after(&a,&b,&none)==CLOUD_UP_ASK_CONFLICT);
    assert(cloud_decide_after(&a,&b,&kept)==CLOUD_UP_SEND);
    CloudManifest at_b; memset(&at_b,0,sizeof(at_b)); at_b.valid=1; at_b.base=b;
    assert(cloud_decide_after(&a,&b,&at_b)==CLOUD_UP_ASK_FEWER); /* 2 scores here, 3 there */
    /* Scores only (what tffscores.com keeps from submit-score): never a save to restore, never a
     * save from elsewhere; the fewer-scores question still guards it. */
    CloudSet scores_only; cloud_set_clear(&scores_only); cloud_set_file(&scores_only,1,FX(music3));
    CloudSet full=b; cloud_set_file(&full,2,FX(profica));
    CloudSet full_a=a; cloud_set_file(&full_a,2,FX(profica));
    assert(!cloud_set_complete(&scores_only) && cloud_set_complete(&full) && cloud_set_complete(&a));
    assert(cloud_decide_before(&empty,&scores_only,&none)==CLOUD_KEEP);
    assert(cloud_decide_before(&full_a,&scores_only,&none)==CLOUD_KEEP);
    assert(cloud_decide_after(&full_a,&scores_only,&none)==CLOUD_UP_ASK_FEWER);
    assert(cloud_decide_after(&full,&scores_only,&none)==CLOUD_UP_SEND);
    /* This PC's own score upload changed the cloud copy's musicBackup.inf: not a change elsewhere. */
    CloudManifest at_full_a; memset(&at_full_a,0,sizeof(at_full_a)); at_full_a.valid=1; at_full_a.base=full_a;
    CloudSet full_j=full; cloud_set_file(&full_j,CLOUD_JUDGEMENTS,judgements_v2,16);
    assert(cloud_decide_before(&full_a,&full,&at_full_a)==CLOUD_DOWNLOAD);
    assert(cloud_decide_after(&full_j,&full,&at_full_a)==CLOUD_UP_ASK_CONFLICT);
    memcpy(at_full_a.sent[0],full.f[1].sha,32); at_full_a.sent_count=1;
    assert(cloud_decide_before(&full_a,&full,&at_full_a)==CLOUD_KEEP);
    assert(cloud_decide_after(&full_j,&full,&at_full_a)==CLOUD_UP_SEND);
    /* backup.inf changed too: elsewhere, but before this PC's own score upload, so this PC's is newer */
    CloudSet other=full; cloud_set_file(&other,0,FX(profica));
    assert(cloud_decide_after(&full_j,&other,&at_full_a)==CLOUD_UP_SEND_OVER);
    other.f[1]=full_a.f[1]; /* and a score file this PC never sent: the times decide (unknown: asked) */
    assert(cloud_decide_after(&full_j,&other,&at_full_a)==CLOUD_UP_ASK_CONFLICT);
}

static void test_sent(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/sent",root);
    runtime_make_dirs(save);
    unsigned char sha[32];
    runtime_sha256("x",1,sha);
    cloud_note_sent(save,sha); /* no cloud-sync folder: the sync is off, nothing noted */
    snprintf(p,sizeof(p),"%s/cloud-sync/sent.txt",save);
    assert(!is_file(p));
    snprintf(p,sizeof(p),"%s/cloud-sync",save); runtime_make_dirs(p);
    for (int i=0;i<CLOUD_SENT_KEPT+5;++i) { sha[0]=(unsigned char)i; cloud_note_sent(save,sha); }
    CloudManifest m;
    snprintf(p,sizeof(p),"%s/cloud-sync/sent.txt",save);
    cloud_sent_read(p,&m);
    assert(m.sent_count==CLOUD_SENT_KEPT && m.sent[0][0]==5 && m.sent[CLOUD_SENT_KEPT-1][0]==CLOUD_SENT_KEPT+4);
}

static void reset(void) { server_clear(); server_time=0; server_down=0; server_upload_status=200; downloads=uploads=others=0; notices=0; will_answer(0); }

static void test_first_sync_and_no_change(void) {
    char save[700]; snprintf(save,sizeof(save),"%s/first",root);
    reset();
    put_local(save,0,FX(backup)); put_local(save,1,FX(music2)); put_local(save,2,FX(profica));
    put_local(save,CLOUD_JUDGEMENTS,judgements_v2,16);
    CloudSync s=sync_for(save);
    cloud_sync_before(&s);
    assert(downloads==1 && uploads==0 && !asked && notices==1 && !notice_shown);
    cloud_sync_after(&s);
    assert(downloads==2 && uploads==1 && !asked && notices==2 && !notice_shown);
    assert(server_is(0,FX(backup)) && server_is(1,FX(music2)) && server_is(2,FX(profica)) && server_is(3,judgements_v2,16));
    char p[800]; snprintf(p,sizeof(p),"%s/cloud-sync/state.txt",save);
    CloudManifest m; assert(!cloud_manifest_read(p,&m) && m.valid && m.base.scores==2);
    /* No change: no download, no upload. */
    cloud_sync_before(&s);
    assert(downloads==3 && uploads==1 && !asked);
    cloud_sync_after(&s);
    assert(downloads==3 && uploads==1);
    /* A new score here: up after the game, without a question. */
    put_local(save,1,FX(music3));
    cloud_sync_after(&s);
    assert(uploads==2 && !asked && server_is(1,FX(music3)));
    assert(!log_has(save,token_text));
}

static void test_restore_when_missing(void) {
    char save[700]; snprintf(save,sizeof(save),"%s/fresh",root);
    reset();
    server_put(0,FX(backup)); server_put(1,FX(music3)); server_put(2,FX(profica)); server_put(3,judgements_v2,16);
    CloudSync s=sync_for(save);
    will_answer(1,1); /* Start without it */
    cloud_sync_before(&s);
    assert(asked==1 && strstr(last_question,"3 scores"));
    char p[800]; snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR "/musicBackup.inf",save);
    assert(!is_file(p));
    will_answer(1,0); /* Download */
    cloud_sync_before(&s);
    assert(asked==1);
    assert(local_is(save,0,FX(backup)) && local_is(save,1,FX(music3)) && local_is(save,2,FX(profica)) && local_is(save,3,judgements_v2,16));
    snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR ".sce_sys/param.bin",save);
    assert(is_file(p));
    snprintf(p,sizeof(p),"%s/cloud-sync/incoming",save); assert(!is_dir(p));
    snprintf(p,sizeof(p),"%s/cloud-sync/restore.txt",save); assert(!is_file(p));
    snprintf(p,sizeof(p),"%s/cloud-sync/backups",save); assert(count_dir(p)==1);
    /* Then nothing to send: the game did not change it. */
    cloud_sync_after(&s);
    assert(uploads==0);
}

/* A backup of tffscores.com's copy (a folder named <time>-tffscores.com) holding `name` as `d`. */
static int cloud_backup_has(const char *save, const char *name, const unsigned char *d, size_t n) {
    char dir[800], p[1200];
    snprintf(dir,sizeof(dir),"%s/cloud-sync/backups",save);
    DIR *in=opendir(dir);
    struct dirent *e;
    int found=0;
    while (in && !found && (e=readdir(in))) {
        if (!strstr(e->d_name,"-tffscores.com")) continue;
        snprintf(p,sizeof(p),"%s/%s/%s",dir,e->d_name,name);
        size_t m=0;
        unsigned char *got=runtime_read_file(p,&m,CLOUD_DOWNLOAD_CAP);
        found=got && m==n && !memcmp(got,d,n);
        free(got);
    }
    if (in) closedir(in);
    return found;
}

static void test_newest_wins(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/two",root);
    reset();
    put_local(save,0,FX(backup)); put_local(save,1,FX(music2)); put_local(save,2,FX(profica));
    snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR ".sce_backup/data",save); runtime_make_dirs(p);
    CloudSync s=sync_for(save);
    cloud_sync_after(&s); /* first sync */
    assert(uploads==1);
    const int64_t now=(int64_t)time(NULL);
    /* Another device sends music3, this PC unchanged: downloaded without a question. */
    server_put(1,FX(music3)); server_time=now+60;
    cloud_sync_before(&s);
    assert(!asked && local_is(save,1,FX(music3)) && log_has(save,"is newer"));
    snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR ".sce_backup/data/musicBackup.inf",save);
    size_t n=0; unsigned char *d=runtime_read_file(p,&n,CLOUD_DOWNLOAD_CAP);
    assert(d && n==sizeof(fixture_music3) && !memcmp(d,fixture_music3,n)); free(d); /* the game's backup agrees */
    snprintf(p,sizeof(p),"%s/cloud-sync/backups",save); assert(count_dir(p)==1);
    cloud_sync_after(&s);
    assert(uploads==1); /* nothing changed in the game */
    /* Both change, tffscores.com's last, but with fewer scores: asked; downloaded, this PC's backed
     * up first. */
    put_local(save,CLOUD_JUDGEMENTS,judgements_v2,16);
    server_put(1,FX(music1)); server_time=now+3600;
    will_answer(1,0); /* Download */
    cloud_sync_before(&s);
    assert(asked==1 && strstr(last_question,"fewer scores") && !notice_shown);
    assert(local_is(save,1,FX(music1)) && local_is(save,CLOUD_JUDGEMENTS,judgements_v2,16)); /* not on the server: kept */
    assert(count_dir(p)==2);
    will_answer(0);
    /* Both change, this PC's last: kept, and after the game it replaces the older cloud copy, which is
     * backed up here first. */
    put_local(save,1,FX(music3));
    server_put(2,FX(backup)); server_time=now-3600;
    cloud_sync_before(&s);
    assert(!asked && local_is(save,1,FX(music3)) && log_has(save,"this PC's last"));
    cloud_sync_after(&s);
    assert(!asked && uploads==2 && server_is(1,FX(music3)) && server_is(CLOUD_JUDGEMENTS,judgements_v2,16));
    assert(cloud_backup_has(save,"proficaBackup.inf",FX(backup)) && cloud_backup_has(save,"musicBackup.inf",FX(music1)));
    assert(server_is(2,FX(profica)));
    /* tffscores.com's changes during the game, after this PC's last change: not sent; the next start
     * downloads it. */
    put_local(save,2,FX(backup));
    server_put(1,FX(music1)); server_time=(int64_t)time(NULL)+3600;
    cloud_sync_after(&s);
    assert(!asked && uploads==2 && server_is(1,FX(music1)) && log_has(save,"the next start downloads it"));
    will_answer(1,0); /* fewer scores there (1, here 3): Download */
    cloud_sync_before(&s);
    assert(asked==1 && local_is(save,1,FX(music1)) && local_is(save,2,FX(profica)));
    will_answer(0);
    /* Both change and tffscores.com sends no time: asked; decided later, nothing up or down. */
    put_local(save,1,FX(music3));
    server_put(0,FX(profica)); server_time=0;
    will_answer(1,2);
    cloud_sync_before(&s);
    assert(asked==1 && strstr(last_question,"not clear which one is newer") && s.deferred && !notice_shown);
    const int before=uploads;
    cloud_sync_after(&s);
    assert(uploads==before && asked==1);
    s.deferred=0;
    will_answer(1,1); /* Download */
    cloud_sync_before(&s);
    assert(local_is(save,1,FX(music1)) && local_is(save,0,FX(profica)));
    assert(!notice_shown);
}

static void test_keep_local_backs_up_cloud(void) {
    char save[700]; snprintf(save,sizeof(save),"%s/keep",root);
    reset();
    put_local(save,0,FX(backup)); put_local(save,1,FX(music2)); put_local(save,2,FX(profica));
    CloudSync s=sync_for(save);
    cloud_sync_after(&s); /* first sync */
    /* Both change, no time from the server: asked; Keep Local goes up after the game, and the cloud
     * copy it replaces is kept here first. */
    put_local(save,CLOUD_JUDGEMENTS,judgements_v2,16);
    server_put(1,FX(music3)); server_time=0;
    will_answer(1,0); /* Keep Local */
    cloud_sync_before(&s);
    assert(asked==1 && strstr(last_question,"Keep Local overwrites"));
    cloud_sync_after(&s);
    assert(asked==1 && uploads==2 && server_is(1,FX(music2)) && cloud_backup_has(save,"musicBackup.inf",FX(music3)));
}

static void test_scores_only_cloud(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/scoresonly",root);
    reset();
    server_put(1,FX(music3)); /* what submit-score leaves */
    CloudSync s=sync_for(save);
    will_answer(1,0);
    cloud_sync_before(&s);
    assert(!asked);
    snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR "/musicBackup.inf",save); assert(!is_file(p));
    assert(log_has(save,"not a whole save"));
}

static void test_fewer_scores(void) {
    char save[700]; snprintf(save,sizeof(save),"%s/fewer",root);
    reset();
    server_put(0,FX(backup)); server_put(1,FX(music3)); server_put(2,FX(profica));
    put_local(save,0,FX(backup)); put_local(save,1,FX(music3)); put_local(save,2,FX(profica));
    CloudSync s=sync_for(save);
    cloud_sync_before(&s); /* the same: recorded */
    assert(!asked);
    put_local(save,1,FX(music1));
    will_answer(1,1); /* Don't upload */
    cloud_sync_after(&s);
    assert(asked==1 && strstr(last_question,"fewer") && uploads==0 && server_is(1,FX(music3)));
    will_answer(1,0); /* Upload */
    cloud_sync_after(&s);
    assert(uploads==1 && server_is(1,FX(music1)));
    assert(cloud_backup_has(save,"musicBackup.inf",FX(music3))); /* the copy it replaced */
}

static void test_offline_and_failures(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/offline",root);
    reset();
    put_local(save,0,FX(backup)); put_local(save,1,FX(music2)); put_local(save,2,FX(profica));
    CloudSync s=sync_for(save);
    server_down=1;
    cloud_sync_before(&s);
    cloud_sync_after(&s);
    assert(!uploads && !asked);
    snprintf(p,sizeof(p),"%s/cloud-sync/state.txt",save); assert(!is_file(p));
    server_down=0; server_upload_status=500;
    cloud_sync_after(&s);
    assert(uploads==1 && !is_file(p) && !server_file[1]);
    assert(!log_has(save,token_text)); /* the reply echoed it */
    server_upload_status=200;
    cloud_sync_after(&s); /* tried again */
    assert(uploads==2 && is_file(p) && server_is(1,FX(music2)));
    /* A damaged file never goes up. */
    unsigned char bad[sizeof(fixture_music3)]; memcpy(bad,fixture_music3,sizeof(bad)); bad[60]^=1;
    put_local(save,1,bad,sizeof(bad));
    cloud_sync_after(&s);
    assert(uploads==2 && server_is(1,FX(music2)));
    /* A damaged cloud copy is never restored. */
    char other[700]; snprintf(other,sizeof(other),"%s/offline2",root);
    server_put(1,bad,sizeof(bad));
    CloudSync t=sync_for(other);
    will_answer(1,0);
    cloud_sync_before(&t);
    assert(!asked);
    snprintf(p,sizeof(p),"%s/" CLOUD_SAVE_DIR "/musicBackup.inf",other); assert(!is_file(p));
}

static void test_interrupted_restore_and_backups(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/crash",root);
    reset();
    put_local(save,0,FX(backup)); put_local(save,1,FX(music2)); put_local(save,2,FX(profica));
    snprintf(p,sizeof(p),"%s/cloud-sync/incoming",save); runtime_make_dirs(p);
    snprintf(p,sizeof(p),"%s/cloud-sync/incoming/musicBackup.inf",save); write_file(p,FX(music3));
    snprintf(p,sizeof(p),"%s/cloud-sync/restore.txt",save); write_file(p,"x",1);
    CloudSync s=sync_for(save);
    server_down=1;
    cloud_sync_before(&s);
    assert(local_is(save,1,FX(music3)) && !is_file(p));
    for (int i=0;i<7;++i) { char where[800]; assert(!backup(&s,where,sizeof(where))); }
    snprintf(p,sizeof(p),"%s/cloud-sync/backups",save);
    assert(count_dir(p)==CLOUD_BACKUPS_KEPT);
    /* tffscores.com's copies count on their own, and the one just made stays even when an earlier
     * clock names it oldest. */
    unsigned char *cd[CLOUD_FILES]={0}; size_t cs[CLOUD_FILES]={0};
    cd[1]=(unsigned char *)fixture_music2; cs[1]=sizeof(fixture_music2);
    char made[800], q[900];
    assert(!backup_cloud(&s,cd,cs,made,sizeof(made)));
    assert(count_dir(p)==CLOUD_BACKUPS_KEPT+1);
    for (int i=0;i<CLOUD_BACKUPS_KEPT;++i) { snprintf(q,sizeof(q),"%s/29991231-00000%d-tffscores.com",p,i); runtime_make_dirs(q); }
    prune_backups(&s,made);
    assert(is_dir(made) && count_dir(p)==2*CLOUD_BACKUPS_KEPT);
}

static void test_setup(void) {
    char save[700], p[800]; snprintf(save,sizeof(save),"%s/setup",root);
    runtime_make_dirs(save);
    CloudSync s;
    snprintf(p,sizeof(p),"%s/settings.ini",save);
    write_file(p,"skip_opening=1\n",15);
    assert(!cloud_sync_setup(&s,save,root)); /* off unless asked for */
    write_file(p,"tffscores_cloud_sync = Yes\n",27);
    assert(!cloud_sync_setup(&s,save,root)); /* not signed in */
    snprintf(p,sizeof(p),"%s/tffscores_token.txt",save);
    write_file(p,token_text,strlen(token_text));
    assert(cloud_sync_setup(&s,save,root) && !strcmp(s.token,token_text) && !strcmp(s.server,"https://tffscores.com"));
    assert(!log_has(save,token_text));
}

int main(void) {
    snprintf(root,sizeof(root),"cloud-sync-test-%d",(int)process_id());
    remove_tree(root);
    assert(!runtime_make_dirs(root));
    test_hashes();
    test_check();
    test_json();
    test_manifest();
    test_decisions();
    test_sent();
    test_first_sync_and_no_change();
    test_restore_when_missing();
    test_newest_wins();
    test_keep_local_backs_up_cloud();
    test_scores_only_cloud();
    test_fewer_scores();
    test_offline_and_failures();
    test_interrupted_restore_and_backups();
    test_setup();
    assert(!others && !bad_bearer); /* only the two routes, never a delete, always the token */
    server_clear();
    remove_tree(root);
    puts("cloud sync tests passed");
    return 0;
}
