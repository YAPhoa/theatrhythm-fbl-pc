/* TFFScores (runtime_tffscores.c): the token file, the multipart body, the leaderboard reply, F7's
 * leaderboard on song select without a token, and a whole upload through a stand-in for
 * runtime_http, whose log must never hold the token. A marked musicBackup.inf is never sent
 * (fixture_unlisted_marked, from tests/test_cloud_sync.c). */
#undef NDEBUG /* the checks are asserts; release builds define NDEBUG */
#define TFF_PROOF_DELAY_MS 100
#define TFF_PROOF_EARLY_MS 10
#define TFF_PROOF_WAIT_MS 500
#define TFF_SAVE_WAIT_MS 500
#include "../src/runtime_host.c"
#include "../src/runtime_tffscores.c"
#include "../src/runtime_tffscores_token.c"
#include "../src/cloud_save.c"
#include <assert.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#define make_dir(p) _mkdir(p)
#define remove_dir(p) _rmdir(p)
#define process_id() _getpid()
#else
#define make_dir(p) mkdir(p,0755)
#define remove_dir(p) rmdir(p)
#define process_id() getpid()
#endif

static char user[300];
const char *runtime_file_user_dir(void) { return user; }
int runtime_savedata_busy(void) { return 0; }
static int notices, boards, last_board_state, last_board_count, proof_requests, board_closes;
static char last_board_first[64], last_board_title[128], last_board_problem[160];
static int last_board_difficulty, last_board_style, last_board_status;
void theatrhythm_gpu_notice(const char *text, int milliseconds) { (void)text; (void)milliseconds; ++notices; }
void theatrhythm_gpu_leaderboard(const TheatrhythmBoard *b) {
    pthread_mutex_lock(&lock);
    ++boards; last_board_state=b->state; last_board_count=(int)b->count;
    last_board_difficulty=b->difficulty; last_board_style=b->style;
    snprintf(last_board_first,sizeof(last_board_first),"%s",b->count ? b->rows[0].name : "");
    snprintf(last_board_title,sizeof(last_board_title),"%s",b->title ? b->title : "");
    snprintf(last_board_problem,sizeof(last_board_problem),"%s",b->problem ? b->problem : "");
    last_board_status=b->status;
    pthread_mutex_unlock(&lock);
}
void theatrhythm_gpu_leaderboard_close(void) { ++board_closes; }
void theatrhythm_gpu_request_proof(void) { ++proof_requests; }
int theatrhythm_gpu_take_proof(unsigned char **png, size_t *size) {
    *png=malloc(4); memcpy(*png,"\x89PNG",4); *size=4;
    return 1;
}

/* The stand-in server: answers each request with the next of `replies`, and keeps what it got. */
typedef struct { int status; const char *body; } Reply;
static const Reply *replies;
static int requests;
static char got_method[12][8], got_url[12][300], got_bearer[12][300];
static char *got_body[12];
static size_t got_size[12];
int runtime_http(const char *method, const char *url, const char *bearer, const char *content_type,
                 const void *body, size_t body_size, char *out, size_t cap, char *error, size_t error_size) {
    (void)content_type;
    pthread_mutex_lock(&lock);
    const int i=requests;
    snprintf(got_method[i],8,"%s",method); snprintf(got_url[i],300,"%s",url); snprintf(got_bearer[i],300,"%s",bearer ? bearer : "");
    got_body[i]=malloc(body_size+1); memcpy(got_body[i],body ? body : "",body_size); got_body[i][body_size]=0; got_size[i]=body_size;
    const Reply r=replies[i];
    ++requests;
    pthread_mutex_unlock(&lock);
    snprintf(out,cap,"%s",r.body);
    snprintf(error,error_size,"%s",r.status<0 ? "cannot connect (offline?)" : "");
    return r.status;
}
static int board_state(void) {
    pthread_mutex_lock(&lock);
    const int state=last_board_state;
    pthread_mutex_unlock(&lock);
    return state;
}
static void wait_requests(int n) {
    for (int i=0;i<400;++i) {
        pthread_mutex_lock(&lock);
        const int done=requests>=n && boards>=1;
        pthread_mutex_unlock(&lock);
        if (done) { sleep_ms(50); return; }
        sleep_ms(25);
    }
    assert(!"the upload thread did not send what it should");
}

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

static void write_file(const char *path, const char *text) {
    FILE *f=fopen(path,"wb"); assert(f); fputs(text,f); fclose(f);
}
static int read_token_text(const char *text, char *out, size_t size) {
    char folder[400], path[440];
    snprintf(folder,sizeof(folder),"%s/token-case",user);
    runtime_make_dirs(folder);
    snprintf(path,sizeof(path),"%s/tffscores_token.txt",folder);
    write_file(path,text);
    return runtime_tffscores_read_token(folder,out,size);
}

static void test_token_file(void) {
    char t[300];
    char folder[400]; snprintf(folder,sizeof(folder),"%s/no-token",user);
    assert(runtime_tffscores_read_token(folder,t,sizeof(t))==0 && !t[0]);
    assert(read_token_text("",t,sizeof(t))==0);
    assert(read_token_text(" \r\n\t\n",t,sizeof(t))==0);
    assert(read_token_text("abc123XYZ",t,sizeof(t))==1 && !strcmp(t,"abc123XYZ"));
    assert(read_token_text("  tff_9f8e7d6c5b4a|token.part-2  \r\n",t,sizeof(t))==1 && !strcmp(t,"tff_9f8e7d6c5b4a|token.part-2"));
    assert(read_token_text("\xef\xbb\xbftoken-after-bom\n",t,sizeof(t))==1 && !strcmp(t,"token-after-bom"));
    assert(read_token_text("two words",t,sizeof(t))==-1 && !t[0]);
    assert(read_token_text("line1\nline2",t,sizeof(t))==1 && !strcmp(t,"line1")); /* line 2: the setup's name */
    assert(read_token_text("\r\n  tok-2 \r\nann ace\r\n",t,sizeof(t))==1 && !strcmp(t,"tok-2"));
    assert(read_token_text("two words\nname",t,sizeof(t))==-1);
    assert(read_token_text("\n\nname-only-after-blank-lines\n",t,sizeof(t))==1); /* the first line with anything */
    char named[700];
    memset(named,'n',sizeof(named)-1);
    named[sizeof(named)-1]=0;
    memcpy(named,"tok-3\n",6);
    assert(read_token_text(named,t,sizeof(t))==1 && !strcmp(t,"tok-3")); /* a long line 2 is not read */
    assert(read_token_text("caf\xc3\xa9",t,sizeof(t))==-1);
    char longer[400]; memset(longer,'a',300); longer[300]=0;
    assert(read_token_text(longer,t,sizeof(t))==-1);
    longer[256]=0;
    assert(read_token_text(longer,t,sizeof(t))==1 && strlen(t)==256);
    assert(read_token_text("abcdef",t,4)==-1); /* no room: never cut short */
}

static void test_multipart(void) {
    TffBody b={0};
    body_field(&b,"song_id","42");
    body_file(&b,"music_backup","musicBackup.inf","application/octet-stream","\0\1\2",3);
    body_finish(&b);
    static const char expect[]=
        "--" TFF_BOUNDARY "\r\nContent-Disposition: form-data; name=\"song_id\"\r\n\r\n42\r\n"
        "--" TFF_BOUNDARY "\r\nContent-Disposition: form-data; name=\"music_backup\"; filename=\"musicBackup.inf\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n\0\1\2\r\n"
        "--" TFF_BOUNDARY "--\r\n";
    assert(!b.failed && b.size==sizeof(expect)-1 && !memcmp(b.data,expect,b.size));
    body_free(&b);
    assert(!b.data && !b.size);
    /* a file larger than the first block grows the body */
    unsigned char *big=malloc(100000); memset(big,0x5a,100000);
    body_file(&b,"f","f.bin","application/octet-stream",big,100000);
    assert(!b.failed && b.size>100000 && !memcmp(b.data+b.size-100002,big,100000));
    body_free(&b); free(big);
}

static void test_board(void) {
    TheatrhythmBoardRow rows[4];
    assert(parse_board("{\"error\":\"x\"}",rows,4)==-1);
    assert(parse_board(" [ ] ",rows,4)==0);
    const char *json="[{\"rank\":1,\"username\":\"Ann \\\"Ace\\\"\",\"score\":9999999,\"badge\":\"All Critical\",\"damage\":123456},"
                     "{\"player_name\":\"Bo\",\"score\":9000000,\"clear_mark\":\"Full Chain\",\"total_damage\":99},"
                     "{\"name\":\"no score\"},"
                     "{\"rank\":4,\"user\":\"Cy\",\"score\":5}]";
    assert(parse_board(json,rows,4)==3);
    assert(rows[0].rank==1 && !strcmp(rows[0].name,"Ann \"Ace\"") && rows[0].score==9999999 &&
           !strcmp(rows[0].badge,"All Critical") && rows[0].damage==123456);
    assert(rows[1].rank==2 && !strcmp(rows[1].name,"Bo") && !strcmp(rows[1].badge,"Full Chain") && rows[1].damage==99);
    assert(rows[2].rank==4 && !strcmp(rows[2].name,"Cy"));
    assert(parse_board(json,rows,1)==1);
    assert(site_song(160000123u)==123 && site_song(77)==77 && !strcmp(style_key(2),"pair") && !strcmp(style_key(0),"standard"));
}

static void test_log_text(void) {
    snprintf(token,sizeof(token),"%s","s3cr3t");
    char out[64];
    log_text("{\"detail\":\"bad s3cr3t token s3cr3t\"}\n",out,sizeof(out));
    assert(!strcmp(out,"{\"detail\":\"bad <token> token <token>\"} "));
    log_text("s3cr3",out,sizeof(out));
    assert(!strcmp(out,"s3cr3"));
    log_text("0123456789",out,5);
    assert(!strcmp(out,"0123"));
    memset(token,0,sizeof(token));
}

/* Each kind of trouble says something of its own, for the leaderboard and for an upload. */
static void test_trouble(void) {
    assert(strstr(board_trouble(-1,0),"No answer") && strstr(board_trouble(0,1),"No answer"));
    assert(strstr(board_trouble(401,0),"sign in from the setup") && strstr(board_trouble(403,1),"sign in again"));
    assert(strstr(board_trouble(404,1),"no leaderboard for this song"));
    assert(strstr(board_trouble(429,0),"too many requests"));
    assert(strstr(board_trouble(500,0),"having trouble") && strstr(board_trouble(503,0),"having trouble"));
    assert(strstr(board_trouble(302,0),"redirect"));
    assert(strstr(board_trouble(200,0),"not a leaderboard"));
    assert(strstr(board_trouble(400,0),"refused") && strstr(board_trouble(418,0),"refused"));
    assert(strstr(upload_trouble(-1),"no answer") && strstr(upload_trouble(401),"sign in again"));
    assert(strstr(upload_trouble(429),"too many uploads") && strstr(upload_trouble(413),"too large"));
    assert(strstr(upload_trouble(502),"site had a problem") && strstr(upload_trouble(301),"elsewhere"));
    assert(strstr(upload_trouble(422),"refused the new best"));
}

/* F7 on song select, before any token: the public leaderboard of the selection, asked without an
 * Authorization header, and nothing anywhere else. */
static void test_song_select_board(void) {
    static const Reply script[]={
        {200,"[{\"rank\":1,\"username\":\"Sel\",\"score\":77}]"}, /* first F7 */
        {-1,""},                                                    /* second F7: offline */
        {404,"{\"detail\":\"Not found\"}"},                         /* a song the site does not know */
        {200,"<html>maintenance</html>"},                           /* not a leaderboard */
    };
    replies=script;
    runtime_tffscores_configure(user); /* no tffscores_token.txt yet */
    assert(!token[0] && !runtime_tffscores_online() && !worker_started);
    assert(!runtime_tffscores_board_selected() && !worker_started); /* not on song select */
    runtime_tffscores_song_select(160000024u,3,2,"Selected Song");
    assert(board_closes==1); /* a new song: F7's board (if open) closes */
    runtime_tffscores_song_select(160000024u,3,2,"Selected Song"); /* shown again: stays */
    assert(board_closes==1);
    const int before=boards;
    assert(runtime_tffscores_board_selected());
    pthread_mutex_lock(&lock);
    assert(boards>before && !strcmp(last_board_title,"Selected Song") && last_board_difficulty==3 && last_board_style==2);
    pthread_mutex_unlock(&lock);
    wait_requests(1);
    for (int i=0;i<100 && board_state()!=TFF_BOARD_READY;++i) sleep_ms(10);
    assert(!strcmp(got_method[0],"GET") && strstr(got_url[0],"https://tffscores.com/api/game/leaderboard?music_id=24&difficulty=3&slot=3&style=pair"));
    assert(!got_bearer[0][0] && board_state()==TFF_BOARD_READY && last_board_count==1 && !strcmp(last_board_first,"Sel"));
    runtime_tffscores_song_select(160000024u,0,0,"Selected Song"); /* the difficulty row moved */
    assert(board_closes==2 && runtime_tffscores_board_selected());
    wait_requests(2);
    for (int i=0;i<100 && board_state()!=TFF_BOARD_ERROR;++i) sleep_ms(10);
    assert(strstr(got_url[1],"music_id=24&difficulty=0&slot=0&style=standard") && board_state()==TFF_BOARD_ERROR);
    assert(last_board_status==-1 && strstr(last_board_problem,"No answer"));
    static const struct { int status; const char *says; } troubles[]={{404,"no leaderboard for this song"},{200,"not a leaderboard"}};
    for (int t=0;t<2;++t) {
        pthread_mutex_lock(&lock); last_board_state=TFF_BOARD_LOADING; pthread_mutex_unlock(&lock);
        assert(runtime_tffscores_board_selected());
        wait_requests(3+t);
        for (int i=0;i<100 && board_state()!=TFF_BOARD_ERROR;++i) sleep_ms(10);
        assert(board_state()==TFF_BOARD_ERROR && last_board_status==troubles[t].status && strstr(last_board_problem,troubles[t].says));
    }
    runtime_tffscores_song_select(169082420u,0,0,"Custom Song"); /* custom songs have no board */
    assert(!runtime_tffscores_board_selected());
    runtime_tffscores_song_select(160090001u,0,0,"Verified Custom Song");
    assert(!runtime_tffscores_board_selected());
    runtime_tffscores_board_song(169082420u,0,0,"Custom Song"); /* nor on the results' third page */
    runtime_tffscores_song_select(0,0,0,NULL); /* song select left */
    assert(board_closes==3 && !runtime_tffscores_board_selected());
    runtime_tffscores_song_select(0,0,0,NULL);
    assert(board_closes==3);
    sleep_ms(100);
    pthread_mutex_lock(&lock);
    assert(requests==4 && notices==0); /* a leaderboard that fails shows its state, no notice */
    requests=0; /* the next test's script starts over */
    pthread_mutex_unlock(&lock);
}

/* The results' third page (still no token): the played song's board unless it is the one shown and
 * in (a failed one is asked again), and the board as the page reads it. */
static void test_results_board(void) {
    static const Reply script[]={
        {200,"[{\"rank\":1,\"username\":\"R1\",\"score\":60},{\"rank\":2,\"username\":\"R2\",\"score\":50},"
             "{\"rank\":3,\"username\":\"R3\",\"score\":40},{\"rank\":4,\"username\":\"R4\",\"score\":30,\"badge\":\"Full Chain\"},"
             "{\"rank\":5,\"username\":\"R5\",\"score\":20},{\"rank\":6,\"username\":\"R6\",\"score\":10,\"damage\":7}]"},
        {503,"{\"detail\":\"busy\"}"},
    };
    replies=script;
    TffBoardView view;
    runtime_tffscores_board_view(&view);
    assert(view.music==160000024u && view.state==TFF_BOARD_ERROR); /* song select's last, which failed */
    const unsigned revision=view.revision;
    runtime_tffscores_board_song(160000024u,0,0,"Selected Song"); /* the same song, failed: asked again */
    wait_requests(1);
    for (int i=0;i<100 && board_state()!=TFF_BOARD_READY;++i) sleep_ms(10);
    runtime_tffscores_board_view(&view);
    assert(view.state==TFF_BOARD_READY && view.count==6 && view.revision>=revision+2 && !view.problem[0]);
    TheatrhythmBoardRow rows[5];
    assert(runtime_tffscores_board_rows(3,rows,5)==3 && rows[0].rank==4 && !strcmp(rows[0].badge,"Full Chain"));
    assert(rows[2].damage==7 && runtime_tffscores_board_rows(6,rows,5)==0 && runtime_tffscores_board_rows(-1,rows,5)==0);
    runtime_tffscores_board_song(160000024u,0,0,"Selected Song"); /* in already: no request */
    runtime_tffscores_board_song(0,0,0,NULL);                     /* no scored run: nothing */
    runtime_tffscores_board_song(160000030u,1,1,"Played");        /* another song */
    wait_requests(2);
    for (int i=0;i<100 && board_state()!=TFF_BOARD_ERROR;++i) sleep_ms(10);
    assert(strstr(got_url[1],"music_id=30&difficulty=1&slot=1&style=simple") && !got_bearer[1][0]);
    runtime_tffscores_board_view(&view);
    assert(view.music==160000030u && view.state==TFF_BOARD_ERROR && view.status==503 && strstr(view.problem,"trouble"));
    assert(view.count==0 && runtime_tffscores_board_rows(0,rows,5)==0);
    sleep_ms(100);
    pthread_mutex_lock(&lock);
    assert(requests==2 && notices==0);
    requests=0;
    pthread_mutex_unlock(&lock);
}

/* A new best with the token set: the request carries it, the log never does, even when the server
 * echoes it back or refuses it. */
static void test_upload_never_logs_token(void) {
    static const char secret[]="TFF-test-token-0123456789abcdef";
    char path[400], log_path[400], save[400];
    snprintf(path,sizeof(path),"%s/tffscores_token.txt",user);
    write_file(path,"\xef\xbb\xbf" "TFF-test-token-0123456789abcdef\r\n");
    snprintf(save,sizeof(save),"%s/SaveData",user);
    make_dir(save);
    snprintf(path,sizeof(path),"%s/musicBackup.inf",save);
    write_file(path,"MUSICBACKUP");
    static const Reply script[]={
        {200,"[{\"rank\":1,\"username\":\"A\",\"score\":10}]"},                         /* leaderboard (no best) */
        {401,"{\"detail\":\"Invalid token TFF-test-token-0123456789abcdef\"}"},           /* first upload */
        {200,"[]"},                                                                       /* its leaderboard */
        {-1,""},                                                                          /* second: offline */
        {-1,""},                                                                          /* its leaderboard */
        {200,"{\"ok\":true,\"proof_attached\":true,\"echo\":\"TFF-test-token-0123456789abcdef\"}"}, /* third */
        {200,"[]"},                                                                       /* its leaderboard */
        {200,"[]"}, {200,"[]"},                         /* marked: the leaderboards alone, twice */
    };
    replies=script;
    snprintf(log_path,sizeof(log_path),"%s/log.txt",user);
    fflush(stdout);
    assert(freopen(log_path,"w",stdout));
    runtime_tffscores_configure(user);
    assert(runtime_tffscores_online() && !strcmp(token,secret));
    runtime_tffscores_result(160000001u,2,1,"Song",0,0);   /* no best: the leaderboard only */
    wait_requests(1);
    assert(!strcmp(got_method[0],"GET") && strstr(got_url[0],"/api/game/leaderboard?music_id=1&difficulty=2&slot=2&style=simple"));
    assert(last_board_state==TFF_BOARD_READY && last_board_count==1 && !strcmp(last_board_first,"A"));
    for (int run=0;run<3;++run) {
        runtime_tffscores_result(160000001u,2,1,"Song",1,run==2);
        runtime_tffscores_buttons(0);
        runtime_tffscores_buttons(1); /* a press on the results: the picture at once */
        runtime_tffscores_save_written(save);
        wait_requests(3+2*run);
    }
    /* Custom songs (CustomCharts/, runtime_custom_charts.c), verified or not, are never sent. */
    pthread_mutex_lock(&lock);
    const int sent=requests;
    const uint64_t upload_at=upload.at;
    pthread_mutex_unlock(&lock);
    runtime_tffscores_result(169082420u,0,0,"Custom Song",1,1);
    runtime_tffscores_result(160090001u,0,0,"Verified Custom Song",1,0);
    runtime_tffscores_save_written(save);
    sleep_ms(200);
    pthread_mutex_lock(&lock);
    assert(requests==sent && upload.at==upload_at);
    pthread_mutex_unlock(&lock);
    /* A marked save: nothing sent, one notice however many bests. */
    FILE *marked=fopen(path,"wb"); assert(marked);
    fwrite(fixture_unlisted_marked,1,sizeof(fixture_unlisted_marked),marked); fclose(marked);
    for (int run=0;run<2;++run) {
        runtime_tffscores_result(160000001u,2,1,"Song",1,0);
        runtime_tffscores_buttons(1);
        runtime_tffscores_save_written(save);
        wait_requests(8+run);
        assert(!strcmp(got_method[7+run],"GET") && strstr(got_url[7+run],"/api/game/leaderboard?"));
    }
    fflush(stdout);
    FILE *f=fopen(log_path,"rb"); assert(f);
    static char logged[16384];
    const size_t n=fread(logged,1,sizeof(logged)-1,f); logged[n]=0; fclose(f);
    assert(n>0 && !strstr(logged,secret) && !strstr(logged,"0123456789abcdef"));
    assert(strstr(logged,"TFFScores: token set") && strstr(logged,"refused (HTTP 401)") && strstr(logged,"<token>"));
    assert(strstr(logged,"cannot connect (offline?)") && strstr(logged,"score sent (HTTP 200)"));
    assert(strstr(logged,"musicBackup.inf not sent"));
    for (int i=0;i<9;++i) assert(!strcmp(got_bearer[i],secret));
    assert(!strcmp(got_method[2],"GET") && !strcmp(got_method[4],"GET") && !strcmp(got_method[6],"GET"));
    assert(last_board_state==TFF_BOARD_EMPTY);
    const char *body=got_body[1];
    assert(!strcmp(got_method[1],"POST") && strstr(got_url[1],"https://tffscores.com/api/game/submit-score"));
    assert(strstr(body,"name=\"title_id\"\r\n\r\nCUSA32853\r\n") && strstr(body,"name=\"song_id\"\r\n\r\n1\r\n") &&
           strstr(body,"name=\"difficulty_index\"\r\n\r\n2\r\n") && strstr(body,"name=\"slot\"\r\n\r\n2\r\n") &&
           strstr(body,"name=\"style_key\"\r\n\r\nsimple\r\n") && strstr(body,"name=\"proof_type\"\r\n\r\nscore\r\n") &&
           strstr(body,"filename=\"musicBackup.inf\"\r\nContent-Type: application/octet-stream\r\n\r\nMUSICBACKUP\r\n") &&
           strstr(body,"filename=\"result.png\"\r\nContent-Type: image/png\r\n\r\n\x89PNG\r\n"));
    assert(!strstr(body,secret));
    assert(strstr(got_body[5],"name=\"proof_type\"\r\n\r\nboth\r\n"));
    assert(requests==9);
    assert(notices==3 && failure_shown && unsent_shown); /* one for the failures, one for the upload, one for the marked save */
    assert(proof_requests==5); /* the picture is taken before the save is written and read */
}

int main(void) {
    const char *tmp=getenv("TMPDIR");
    if (!tmp || !*tmp) tmp=getenv("TEMP");
    snprintf(user,sizeof(user),"%s/tffscores-test-%ld-%ld",tmp && *tmp ? tmp : "/tmp",(long)time(NULL),(long)process_id());
    assert(!make_dir(user));
    test_token_file();
    test_multipart();
    test_board();
    test_log_text();
    test_trouble();
    test_song_select_board();
    test_results_board();
    test_upload_never_logs_token();
    fclose(stdout); /* the log file, which Windows cannot remove while open */
    static const char *const files[]={"token-case.txt","tffscores_token.txt","SaveData/musicBackup.inf","log.txt"};
    char path[400];
    for (size_t i=0;i<sizeof(files)/sizeof(*files);++i) { snprintf(path,sizeof(path),"%s/%s",user,files[i]); remove(path); }
    snprintf(path,sizeof(path),"%s/SaveData",user); remove_dir(path);
    remove_dir(user);
    fprintf(stderr,"tffscores: ok\n");
    return 0;
}
