/* TFFScores (runtime.h), after limen123's fork: a new best's musicBackup.inf, song and results
 * picture go to /api/game/submit-score, and leaderboards come from /api/game/leaderboard. Everything
 * runs on one background thread, so the game never waits for the network, and a failed upload shows
 * one notice per session. */
#include "runtime.h"
#include "cloud_save.h"
#include "runtime_custom_charts.h"
#include "gpu/theatrhythm_gpu.h"
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define TFF_BOUNDARY "----TheatrhythmFBLPCFormBoundary7MA4YWxkTrZu0gW"
enum { TFF_RESPONSE=4096, TFF_BOARD_RESPONSE=512*1024 };
#ifndef TFF_PROOF_DELAY_MS /* the waits; tests/test_tffscores.c shortens them */
#define TFF_PROOF_DELAY_MS 7250 /* results to picture: the count-ups have settled */
#define TFF_PROOF_EARLY_MS 1300 /* a press on the results to picture, before the next screen */
#define TFF_PROOF_WAIT_MS 5000  /* for the presenter's picture */
#define TFF_SAVE_WAIT_MS 15000  /* for the game's save after the picture */
#endif

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake=PTHREAD_COND_INITIALIZER;
static char token[TFFSCORES_TOKEN_MAX+1];
static char server[256];
static int worker_started, failure_shown, unsent_shown;

/* A server reply for the log, with the token taken out (runtime_tffscores_token.c). */
static void log_text(const char *reply, char *out, size_t size) { runtime_tffscores_redact(reply,token,out,size); }

/* --- multipart/form-data --------------------------------------------------------------------- */

typedef struct { char *data; size_t size, cap; int failed; } TffBody;
static void body_append(TffBody *b, const void *bytes, size_t n) {
    if (b->failed) return;
    if (b->size+n>b->cap) {
        size_t cap=b->cap ? b->cap : 4096;
        while (cap<b->size+n) cap*=2;
        char *grown=realloc(b->data,cap);
        if (!grown) { b->failed=1; return; }
        b->data=grown; b->cap=cap;
    }
    memcpy(b->data+b->size,bytes,n);
    b->size+=n;
}
static void body_field(TffBody *b, const char *name, const char *value) {
    char head[256];
    snprintf(head,sizeof(head),"--" TFF_BOUNDARY "\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n",name);
    body_append(b,head,strlen(head));
    body_append(b,value,strlen(value));
    body_append(b,"\r\n",2);
}
static void body_file(TffBody *b, const char *name, const char *filename, const char *type, const void *bytes, size_t n) {
    char head[320];
    snprintf(head,sizeof(head),"--" TFF_BOUNDARY "\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
             "Content-Type: %s\r\n\r\n",name,filename,type);
    body_append(b,head,strlen(head));
    body_append(b,bytes,n);
    body_append(b,"\r\n",2);
}
static void body_finish(TffBody *b) { body_append(b,"--" TFF_BOUNDARY "--\r\n",strlen("--" TFF_BOUNDARY "--\r\n")); }
static void body_free(TffBody *b) { free(b->data); memset(b,0,sizeof(*b)); }

/* --- jobs ------------------------------------------------------------------------------------ */

/* The game's song ids are 160000000 + the number TFFScores uses. */
static uint32_t site_song(uint32_t music) {
    return music>=160000000u && music<161000000u ? music-160000000u : music;
}
static const char *style_key(int style) { return style==1 ? "simple" : style==2 ? "pair" : "standard"; }

static uint64_t now_ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;
}
static void sleep_ms(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms*1000u);
#endif
}

typedef struct { int pending; uint32_t music; int difficulty, style; char title[128]; } Song;
static struct {
    Song song;
    int score_best, damage_best;
    uint64_t at;            /* when the results came (now_ms) */
    unsigned saves_at;      /* saves_written then */
    int proof_early;        /* a button pressed on the results: take the picture now */
} upload;
static Song board_request;  /* the leaderboard to fetch */
static Song selected;       /* the song select's selection (music 0: not on song select) */
static unsigned saves_written;
static char save_dir[700];  /* the save folder holding musicBackup.inf, as last written */

/* What a request that went wrong means for the player, by its HTTP status (-1: no answer came; a
 * 2xx here is a reply the game could not read). runtime_http never follows a redirect. */
static const char *upload_trouble(int status) {
    if (status<=0) return "TFFScores: no answer (offline?), the new best stays on this PC (log has more)";
    if (status==401 || status==403) return "TFFScores refused the login: sign in again in the setup (log has more)";
    if (status==429) return "TFFScores: too many uploads right now, the new best stays on this PC";
    if (status==413) return "TFFScores: the upload was too large for the site (log has more)";
    if (status>=500) return "TFFScores: the site had a problem, the new best stays on this PC (log has more)";
    if (status>=300 && status<400) return "TFFScores: the site sent the upload elsewhere, nothing sent (log has more)";
    return "TFFScores refused the new best (log has more)";
}
static const char *board_trouble(int status, int signed_in) {
    if (status<=0) return "No answer from tffscores.com (offline, or the site is down).";
    if (status==401 || status==403)
        return signed_in ? "TFFScores refused your sign-in: sign in again from the setup."
                         : "TFFScores wants a sign-in for this leaderboard: sign in from the setup.";
    if (status==404) return "TFFScores has no leaderboard for this song.";
    if (status==429) return "TFFScores is getting too many requests: try again in a minute.";
    if (status>=500) return "tffscores.com is having trouble: try again later.";
    if (status>=300 && status<400) return "tffscores.com sent the game elsewhere (a redirect), which it does not follow.";
    if (status>=200 && status<300) return "TFFScores' answer was not a leaderboard (the site may have changed).";
    return "TFFScores refused the request (the log has its answer).";
}

/* Once per session: the player hears about a failure, the log keeps each one. */
static void failed(const char *what, int status, const char *error, const char *reply) {
    char text[300];
    log_text(reply,text,sizeof(text));
    if (status==401 || status==403)
        printf("TFFScores: %s refused (HTTP %d): the token in tffscores_token.txt was not accepted (sign in again in the setup). %s\n",what,status,text);
    else if (status>0)
        printf("TFFScores: %s failed (HTTP %d) %s\n",what,status,text);
    else
        printf("TFFScores: %s failed: %s\n",what,error && *error ? error : "no answer");
    fflush(stdout);
    pthread_mutex_lock(&lock);
    const int show=!failure_shown;
    failure_shown=1;
    pthread_mutex_unlock(&lock);
    if (show) theatrhythm_gpu_notice(upload_trouble(status),6000);
}

/* The leaderboard reply: a JSON array of flat objects (rank, username, score, badge, damage, or
 * their alternative key names). */
static const char *json_value(const char *obj, const char *key) {
    const size_t klen=strlen(key);
    int in_str=0;
    for (const char *p=obj;*p;++p) {
        if (in_str && *p=='\\' && p[1]) { ++p; continue; }
        if (*p!='"') continue;
        if (!in_str && !strncmp(p+1,key,klen) && p[1+klen]=='"') {
            const char *q=p+2+klen;
            while (isspace((unsigned char)*q)) ++q;
            if (*q==':') { ++q; while (isspace((unsigned char)*q)) ++q; return q; }
        }
        in_str=!in_str;
    }
    return NULL;
}
static void json_string(const char *obj, const char *key, char *out, size_t size) {
    out[0]=0;
    const char *v=json_value(obj,key);
    if (!v || *v!='"') return;
    size_t n=0;
    for (++v;*v && *v!='"';++v) {
        if (*v=='\\' && v[1]) ++v;
        if (n+1<size) out[n++]=*v;
    }
    out[n]=0;
}
static uint32_t json_uint(const char *obj, const char *key) {
    const char *v=json_value(obj,key);
    return v && isdigit((unsigned char)*v) ? (uint32_t)strtoul(v,NULL,10) : 0;
}
/* Returns the rows read (at most `cap`), or -1 when the reply is not a JSON array. */
static int parse_board(const char *json, TheatrhythmBoardRow *rows, int cap) {
    const char *p=json;
    while (isspace((unsigned char)*p)) ++p;
    if (*p!='[') return -1;
    int count=0;
    for (++p;*p && *p!=']' && count<cap;) {
        while (*p && *p!='{' && *p!=']') ++p;
        if (*p!='{') break;
        const char *start=p;
        int depth=0, in_str=0;
        for (;*p;++p) {
            if (in_str && *p=='\\' && p[1]) { ++p; continue; }
            if (*p=='"') in_str=!in_str;
            else if (!in_str && *p=='{') ++depth;
            else if (!in_str && *p=='}' && !--depth) break;
        }
        if (*p!='}') break;
        char obj[1024];
        size_t len=(size_t)(p-start+1);
        if (len>=sizeof(obj)) len=sizeof(obj)-1;
        memcpy(obj,start,len); obj[len]=0;
        ++p;
        TheatrhythmBoardRow *r=&rows[count];
        memset(r,0,sizeof(*r));
        r->rank=(int)json_uint(obj,"rank");
        if (r->rank<=0) r->rank=count+1;
        static const char *const names[]={"username","player_name","name","user"};
        for (size_t i=0;i<4 && !r->name[0];++i) json_string(obj,names[i],r->name,sizeof(r->name));
        r->score=json_uint(obj,"score");
        json_string(obj,"badge",r->badge,sizeof(r->badge));
        if (!r->badge[0]) json_string(obj,"clear_mark",r->badge,sizeof(r->badge));
        r->damage=json_uint(obj,"damage");
        if (!r->damage) r->damage=json_uint(obj,"total_damage");
        if (r->name[0] && r->score) ++count;
    }
    return count;
}

/* The board last shown, for the results page (runtime_tffscores_board_view); under `lock`. */
static TffBoardView shown;
static TheatrhythmBoardRow shown_rows[TFF_BOARD_ROWS];

static void show_board(const Song *song, int state, const TheatrhythmBoardRow *rows, int count, int status) {
    const TheatrhythmBoard board={song->title,song->music,song->difficulty,song->style,state,rows,(uint32_t)(count>0 ? count : 0),
                                  status,state==TFF_BOARD_ERROR ? board_trouble(status,token[0]!=0) : NULL};
    pthread_mutex_lock(&lock);
    ++shown.revision;
    shown.music=song->music; shown.difficulty=song->difficulty; shown.style=song->style;
    shown.state=state; shown.status=status; shown.count=(int)board.count;
    snprintf(shown.problem,sizeof(shown.problem),"%s",board.problem ? board.problem : "");
    if (board.count) memcpy(shown_rows,rows,board.count*sizeof(*rows));
    pthread_mutex_unlock(&lock);
    theatrhythm_gpu_leaderboard(&board);
}

static void fetch_board(const Song *song) {
    char url[512];
    snprintf(url,sizeof(url),"%s/api/game/leaderboard?music_id=%u&difficulty=%d&slot=%d&style=%s",server,
             site_song(song->music),song->difficulty,song->difficulty,style_key(song->style));
    show_board(song,TFF_BOARD_LOADING,NULL,0,0);
    char *reply=malloc(TFF_BOARD_RESPONSE);
    TheatrhythmBoardRow *rows=calloc(TFF_BOARD_ROWS,sizeof(*rows));
    char error[128]="";
    const int status=reply && rows ? runtime_http("GET",url,token,NULL,NULL,0,reply,TFF_BOARD_RESPONSE,error,sizeof(error)) : -1;
    const int count=status>=200 && status<300 ? parse_board(reply,rows,TFF_BOARD_ROWS) : -1;
    if (count<0) {
        char text[200];
        log_text(status>0 && reply ? reply : error,text,sizeof(text));
        printf("TFFScores: leaderboard for song %u unavailable (%s%d%s) %s\n",site_song(song->music),status>0 ? "HTTP " : "",status,
               status>=200 && status<300 ? ", not a leaderboard" : "",text);
    } else {
        printf("TFFScores: leaderboard for song %u: %d entries\n",site_song(song->music),count);
    }
    show_board(song,count<0 ? TFF_BOARD_ERROR : count ? TFF_BOARD_READY : TFF_BOARD_EMPTY,rows,count,status);
    free(reply); free(rows);
}

/* The results screen as PNG: TFF_PROOF_DELAY_MS after the results came, or sooner once a button is
 * pressed there. */
static unsigned char *take_proof(uint64_t at, size_t *size) {
    *size=0;
    for (;;) {
        pthread_mutex_lock(&lock);
        const int early=upload.proof_early;
        pthread_mutex_unlock(&lock);
        const uint64_t due=at+TFF_PROOF_DELAY_MS;
        if (early || now_ms()>=due) break;
        sleep_ms(50);
    }
    pthread_mutex_lock(&lock);
    const int early=upload.proof_early;
    pthread_mutex_unlock(&lock);
    if (early) sleep_ms(TFF_PROOF_EARLY_MS);
    theatrhythm_gpu_request_proof();
    unsigned char *png=NULL;
    for (const uint64_t until=now_ms()+TFF_PROOF_WAIT_MS;now_ms()<until;sleep_ms(50))
        if (theatrhythm_gpu_take_proof(&png,size)) return png;
    return NULL;
}

static void submit(void) {
    pthread_mutex_lock(&lock);
    const Song song=upload.song;
    const int score_best=upload.score_best, damage_best=upload.damage_best;
    const uint64_t at=upload.at;
    const unsigned saves_at=upload.saves_at;
    pthread_mutex_unlock(&lock);

    size_t png_size=0;
    unsigned char *png=take_proof(at,&png_size);
    /* The game writes the save around the results: wait (at most TFF_SAVE_WAIT_MS more) for a save
     * closed since them and for no save to be open; else send the file as it is. */
    const uint64_t until=now_ms()+TFF_SAVE_WAIT_MS;
    char dir[700];
    for (;;) {
        pthread_mutex_lock(&lock);
        const int written=saves_written!=saves_at;
        snprintf(dir,sizeof(dir),"%s",save_dir);
        pthread_mutex_unlock(&lock);
        if ((written && !runtime_savedata_busy()) || now_ms()>=until) {
            if (!written) printf("TFFScores: no save written since the results, sending the save as it is\n");
            break;
        }
        sleep_ms(100);
    }
    if (!dir[0]) snprintf(dir,sizeof(dir),"%s/savedata/1/" CLOUD_TITLE_ID "/SaveData",runtime_file_user_dir());
    char path[760];
    snprintf(path,sizeof(path),"%s/musicBackup.inf",dir);
    size_t save_size=0;
    unsigned char *save=runtime_read_file(path,&save_size,64u<<20);
    if (!save || !save_size) {
        free(save);
        printf("TFFScores: cannot read %s, nothing sent\n",path);
        free(png);
        return;
    }
    if (!cloud_scores_sendable(save,save_size)) {
        free(save); free(png);
        printf("TFFScores: musicBackup.inf not sent\n");
        if (!unsent_shown) { unsent_shown=1; theatrhythm_gpu_notice("TFFScores: new best not sent",4000); }
        fetch_board(&song);
        return;
    }
    const char *proof=score_best && damage_best ? "both" : damage_best ? "damage" : "score";
    char number[32];
    TffBody body={0};
    body_field(&body,"title_id",CLOUD_TITLE_ID);
    snprintf(number,sizeof(number),"%u",site_song(song.music));
    body_field(&body,"song_id",number);
    snprintf(number,sizeof(number),"%d",song.difficulty);
    body_field(&body,"difficulty_index",number);
    body_field(&body,"slot",number);
    body_field(&body,"style_key",style_key(song.style));
    body_field(&body,"proof_type",proof);
    body_file(&body,"music_backup","musicBackup.inf","application/octet-stream",save,save_size);
    unsigned char sent_sha[32]; /* see CloudManifest.sent */
    runtime_sha256(save,save_size,sent_sha);
    if (png) body_file(&body,"screenshot","result.png","image/png",png,png_size);
    body_finish(&body);
    free(save); free(png);
    if (body.failed) { body_free(&body); printf("TFFScores: out of memory, nothing sent\n"); return; }
    printf("TFFScores: sending song %u (difficulty %d, %s, new best %s, %s, %zu bytes)\n",site_song(song.music),
           song.difficulty,style_key(song.style),proof,png ? "with the results picture" : "no results picture",body.size);
    fflush(stdout);
    char url[300], reply[TFF_RESPONSE], error[128];
    snprintf(url,sizeof(url),"%s/api/game/submit-score",server);
    const int status=runtime_http("POST",url,token,"multipart/form-data; boundary=" TFF_BOUNDARY,body.data,body.size,
                                  reply,sizeof(reply),error,sizeof(error));
    body_free(&body);
    if (status>=200 && status<300) {
        char text[300];
        log_text(reply,text,sizeof(text));
        printf("TFFScores: score sent (HTTP %d) %s\n",status,text);
        cloud_note_sent(runtime_file_user_dir(),sent_sha);
        theatrhythm_gpu_notice(strstr(reply,"\"proof_attached\":true") ? "TFFScores: new best and its picture sent"
                                                                      : "TFFScores: new best sent",4000);
    } else {
        failed("score upload",status,error,reply);
    }
    fetch_board(&song);
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!upload.song.pending && !board_request.pending) pthread_cond_wait(&wake,&lock);
        const int send=upload.song.pending;
        Song board=board_request;
        upload.song.pending=0;
        board_request.pending=0;
        pthread_mutex_unlock(&lock);
        if (board.pending) fetch_board(&board);
        if (send) submit();
    }
    return NULL;
}

/* --- the runtime's side ---------------------------------------------------------------------- */

/* The background thread, once (with `lock` held): at start with a token, else at the first F7. */
static void start_worker(void) {
    if (worker_started) return;
    pthread_t thread;
    worker_started=!pthread_create(&thread,NULL,worker,NULL);
    if (worker_started) pthread_detach(thread);
}

void runtime_tffscores_configure(const char *user_dir) {
    const int r=runtime_tffscores_read_token(user_dir,token,sizeof(token));
    if (r<0) memset(token,0,sizeof(token));
    if (runtime_tffscores_server(server,sizeof(server)))
        printf("TFFScores: THEATRHYTHM_TFFSCORES_URL ignored (https://, or http:// on this PC only)\n");
    if (r>0) printf("TFFScores: token set, new bests go to %s (F7: leaderboard)\n",server);
    else if (r<0) printf("TFFScores: tffscores_token.txt holds no usable token (one word of letters and digits): no uploads\n");
    else printf("TFFScores: no token, no uploads (F7 on song select still shows leaderboards)\n");
    if (r>0) {
        pthread_mutex_lock(&lock);
        start_worker();
        pthread_mutex_unlock(&lock);
    }
}

int runtime_tffscores_online(void) { return token[0]!=0 && worker_started; }

/* A scored song's results (runtime_judgement_hooks.c): its new bests go up, and its leaderboard is
 * fetched for F7 either way. */
void runtime_tffscores_result(uint32_t music, int difficulty, int style, const char *title, int score_best, int damage_best) {
    if (!runtime_tffscores_online() || !music) return;
    if (runtime_custom_charts_is_custom_id(music)) { /* not a song of the game: never sent */
        printf("TFFScores: song %u is a custom song: nothing sent\n",music);
        return;
    }
    Song song={1,music,difficulty,style,""};
    snprintf(song.title,sizeof(song.title),"%s",title ? title : "");
    show_board(&song,TFF_BOARD_LOADING,NULL,0,0); /* F7: this song's, not the last one's (before the
                                                   worker can answer, so never over its answer) */
    pthread_mutex_lock(&lock);
    if (score_best || damage_best) {
        upload.song=song;
        upload.score_best=score_best;
        upload.damage_best=damage_best;
        upload.at=now_ms();
        upload.saves_at=saves_written;
        upload.proof_early=0;
    } else {
        board_request=song;
    }
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
}

/* The selection (game thread): a new song, difficulty or style, or none, closes F7's board. */
void runtime_tffscores_song_select(uint32_t music, int difficulty, int style, const char *title) {
    if (runtime_custom_charts_is_custom_id(music)) music=0; /* custom songs have no board */
    pthread_mutex_lock(&lock);
    const int moved=music!=selected.music || (music && (difficulty!=selected.difficulty || style!=selected.style));
    selected.music=music;
    selected.difficulty=difficulty;
    selected.style=style;
    snprintf(selected.title,sizeof(selected.title),"%s",music && title ? title : "");
    pthread_mutex_unlock(&lock);
    if (moved) theatrhythm_gpu_leaderboard_close();
}

int runtime_tffscores_board_selected(void) {
    pthread_mutex_lock(&lock);
    Song song=selected;
    pthread_mutex_unlock(&lock);
    if (!song.music) return 0;
    song.pending=1;
    show_board(&song,TFF_BOARD_LOADING,NULL,0,0); /* before the worker can answer */
    pthread_mutex_lock(&lock);
    start_worker();
    board_request=song; /* a newer press replaces one not fetched yet */
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
    printf("TFFScores: F7 on song select: song %u (difficulty %d, %s)\n",site_song(song.music),song.difficulty,style_key(song.style));
    fflush(stdout);
    return 1;
}

/* Triangle to the results' third page (runtime_results_page.c, the game thread): the played song's
 * board, fetched unless the board shown is that song's and in or on its way (a failed one is asked
 * again). */
void runtime_tffscores_board_song(uint32_t music, int difficulty, int style, const char *title) {
    if (!music || runtime_custom_charts_is_custom_id(music)) return;
    Song song={1,music,difficulty,style,""};
    snprintf(song.title,sizeof(song.title),"%s",title ? title : "");
    pthread_mutex_lock(&lock);
    const int have=shown.music==music && shown.difficulty==difficulty && shown.style==style && shown.state!=TFF_BOARD_ERROR;
    pthread_mutex_unlock(&lock);
    if (have) return;
    show_board(&song,TFF_BOARD_LOADING,NULL,0,0);
    pthread_mutex_lock(&lock);
    start_worker();
    board_request=song;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
    printf("TFFScores: results page: leaderboard of song %u (difficulty %d, %s)\n",site_song(music),difficulty,style_key(style));
    fflush(stdout);
}

void runtime_tffscores_board_view(TffBoardView *view) {
    pthread_mutex_lock(&lock);
    *view=shown;
    pthread_mutex_unlock(&lock);
}

int runtime_tffscores_board_rows(int first, TheatrhythmBoardRow *rows, int n) {
    pthread_mutex_lock(&lock);
    int count=0;
    for (;count<n && first+count>=0 && first+count<shown.count;++count) rows[count]=shown_rows[first+count];
    pthread_mutex_unlock(&lock);
    return count;
}

/* Cross or Circle pressed on the results (runtime_pad.c; a press, not a button still held from the
 * song): the picture is taken now, before the next screen comes. */
void runtime_tffscores_buttons(int down) {
    static int was_down;
    const int pressed=down && !was_down;
    was_down=down;
    if (!worker_started || !pressed) return;
    pthread_mutex_lock(&lock);
    if (upload.at && !upload.proof_early && now_ms()-upload.at<TFF_PROOF_DELAY_MS) upload.proof_early=1;
    pthread_mutex_unlock(&lock);
}

/* A save closed (runtime_savedata.c): the folder holding musicBackup.inf is the one to send. */
void runtime_tffscores_save_written(const char *host) {
    if (!worker_started || !host) return;
    char path[760];
    snprintf(path,sizeof(path),"%s/musicBackup.inf",host);
    FILE *f=fopen(path,"rb");
    if (!f) return;
    fclose(f);
    pthread_mutex_lock(&lock);
    snprintf(save_dir,sizeof(save_dir),"%s",host);
    ++saves_written;
    pthread_mutex_unlock(&lock);
}
