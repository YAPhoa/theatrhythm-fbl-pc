/* Cloud save sync with tffscores.com, opt-in (the setup's "Sync save data from tffscores.com", which
 * needs the game's sign-in): the launcher's watching process (launch.c) runs it before the game
 * starts and after it ends, so the game never waits for it. What moves and when is cloud_save.c's
 * (cloud_decide_before, cloud_decide_after); this file does the rest. The routes are limen123's
 * fork's (/api/game/cloud-save/upload, every file in one upload, and /download?title_id=), with the
 * token the setup's sign-in wrote. A download goes to cloud-sync/incoming and is checked there,
 * this PC's save is backed up to cloud-sync/backups/<time>, and then each file replaces this PC's by
 * a rename; cloud-sync/restore.txt marks the swap, so a crash during it is finished at the next
 * start. Offline, or a failed upload, leaves it for the next time; nothing is ever deleted on
 * tffscores.com. Everything it does goes to stdout and <save>/log/cloud-sync.log; the token never
 * does. */
#include "cloud_sync.h"
#include "cloud_save.h"
#include "runtime.h"
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifndef CLOUD_SYNC_NO_SDL
#include <SDL3/SDL.h>
#endif

#define CLOUD_BOUNDARY "----TheatrhythmFBLPCCloudSave7MA4YWxkTrZu0gW"
#define CLOUD_TITLE "Theatrhythm Final Bar Line"
enum { CLOUD_PATH=4400, CLOUD_DOWNLOAD_CAP=64<<20, CLOUD_BACKUPS_KEPT=5, CLOUD_LOG_CAP=256<<10 };

/* --- Log ------------------------------------------------------------------------------------------- */

static char log_path[CLOUD_PATH];

static void say(const char *format, ...) {
    char line[1200];
    va_list args;
    va_start(args,format);
    vsnprintf(line,sizeof(line),format,args);
    va_end(args);
    printf("Cloud sync: %s\n",line);
    fflush(stdout);
    if (!log_path[0]) return;
    struct stat st;
    if (!stat(log_path,&st) && st.st_size>CLOUD_LOG_CAP) remove(log_path);
    FILE *f=fopen(log_path,"ab");
    if (!f) return;
    char stamp[32];
    time_t now=time(NULL);
    struct tm local;
#ifdef _WIN32
    localtime_s(&local,&now);
#else
    localtime_r(&now,&local);
#endif
    strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",&local);
    fprintf(f,"%s %s\n",stamp,line);
    fclose(f);
}

/* --- Files ----------------------------------------------------------------------------------------- */

static int is_dir(const char *path) { struct stat st; return !stat(path,&st) && S_ISDIR(st.st_mode); }
static int is_file(const char *path) { struct stat st; return !stat(path,&st) && S_ISREG(st.st_mode); }

static int write_file(const char *path, const void *data, size_t size) {
    FILE *f=fopen(path,"wb");
    if (!f) return -1;
    int failed=size && fwrite(data,1,size,f)!=size;
    failed|=fflush(f)!=0;
    fclose(f);
    if (failed) remove(path);
    return failed ? -1 : 0;
}

/* `from` takes `to`'s place in one step (the old `to` is gone only once `from` is there). */
static int replace_file(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from,to,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from,to) ? -1 : 0;
#endif
}

/* Writes `data` next to `path` and then puts it in its place. */
static int write_in_place(const char *path, const void *data, size_t size) {
    char temp[CLOUD_PATH+8];
    snprintf(temp,sizeof(temp),"%s.sync",path);
    if (write_file(temp,data,size)) return -1;
    if (replace_file(temp,path)) { remove(temp); return -1; }
    return 0;
}

static void remove_tree(const char *path) {
    DIR *d=opendir(path);
    if (!d) { remove(path); return; }
    struct dirent *e;
    char child[CLOUD_PATH];
    while ((e=readdir(d))) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        snprintf(child,sizeof(child),"%s/%s",path,e->d_name);
        if (is_dir(child)) remove_tree(child); else remove(child);
    }
    closedir(d);
    rmdir(path);
}

/* Copies a folder and everything in it; 0 when every file was copied. */
static int copy_tree(const char *from, const char *to) {
    DIR *d=opendir(from);
    if (!d) return -1;
    int r=runtime_make_dirs(to);
    struct dirent *e;
    char a[CLOUD_PATH], b[CLOUD_PATH];
    while (!r && (e=readdir(d))) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        snprintf(a,sizeof(a),"%s/%s",from,e->d_name);
        snprintf(b,sizeof(b),"%s/%s",to,e->d_name);
        if (is_dir(a)) { r=copy_tree(a,b); continue; }
        size_t n=0;
        unsigned char *data=runtime_read_file(a,&n,CLOUD_DOWNLOAD_CAP);
        r=!data || write_file(b,data,n) ? -1 : 0;
        free(data);
    }
    closedir(d);
    return r;
}

/* Where a synced file lives. */
static void file_path(const CloudSync *s, int index, char *out, size_t size) {
    if (cloud_files[index].dir) snprintf(out,size,"%s/%s",s->save,cloud_files[index].name);
    else snprintf(out,size,"%s/" CLOUD_SAVE_DIR "/%s",s->save,cloud_files[index].name);
}
static void sync_path(const CloudSync *s, const char *name, char *out, size_t size) {
    snprintf(out,size,"%s/cloud-sync%s%s",s->save,name[0] ? "/" : "",name);
}

/* This PC's files and their bytes (when `data` is not NULL; the caller frees them). */
static void local_set(const CloudSync *s, CloudSet *set, unsigned char **data, size_t *sizes) {
    cloud_set_clear(set);
    for (int i=0;i<CLOUD_FILES;++i) {
        char path[CLOUD_PATH];
        file_path(s,i,path,sizeof(path));
        size_t n=0;
        unsigned char *bytes=is_file(path) ? runtime_read_file(path,&n,CLOUD_DOWNLOAD_CAP) : NULL;
        if (bytes) {
            cloud_set_file(set,i,bytes,n);
            struct stat st;
            if (!stat(path,&st) && (int64_t)st.st_mtime>set->changed) set->changed=(int64_t)st.st_mtime;
        }
        if (data) { data[i]=bytes; sizes[i]=n; } else free(bytes);
    }
}
static void free_files(unsigned char **data) { for (int i=0;i<CLOUD_FILES;++i) { free(data[i]); data[i]=NULL; } }

/* --- Text for the player --------------------------------------------------------------------------- */

static void device_name(char *out, size_t size) {
    out[0]=0;
#ifdef _WIN32
    wchar_t wide[256];
    DWORD n=256;
    if (GetComputerNameExW(ComputerNamePhysicalDnsHostname,wide,&n) || (n=256,GetComputerNameW(wide,&n)))
        WideCharToMultiByte(CP_UTF8,0,wide,-1,out,(int)size,NULL,NULL);
#else
    if (gethostname(out,size)) out[0]=0;
    out[size-1]=0;
#endif
    for (char *p=out;*p;++p) if (*p=='\r' || *p=='\n') *p=' ';
    if (!out[0]) snprintf(out,size,"this PC");
}

static void date_text(int64_t when, char *out, size_t size) {
    if (when<=0) { snprintf(out,size,"unknown"); return; }
    time_t t=(time_t)when;
    struct tm local;
#ifdef _WIN32
    localtime_s(&local,&t);
#else
    localtime_r(&t,&local);
#endif
    strftime(out,size,"%Y-%m-%d %H:%M",&local);
}

/* "40 scores, newest from 2026-12-06 02:15" */
static void describe(const CloudSet *set, char *out, size_t size) {
    char date[32];
    date_text(set->last_played,date,sizeof(date));
    if (set->scores<0) snprintf(out,size,"its scores cannot be read");
    else if (!set->scores) snprintf(out,size,"no scores yet");
    else snprintf(out,size,"%d score%s, newest from %s",set->scores,set->scores==1 ? "" : "s",date);
}

/* For a question: "3 scores (latest: 2026-12-06 02:15, uploaded 2026-12-06 05:38)"; `uploaded` 0 leaves
 * that out. */
static void summary(const CloudSet *set, int64_t uploaded, char *out, size_t size) {
    char date[32], when[48]="";
    if (uploaded>0) { date_text(uploaded,date,sizeof(date)); snprintf(when,sizeof(when),"uploaded %s",date); }
    date_text(set->last_played,date,sizeof(date));
    if (set->scores<0) snprintf(out,size,"scores cannot be read%s%s%s",when[0] ? " (" : "",when,when[0] ? ")" : "");
    else if (!set->scores) snprintf(out,size,"no scores%s%s%s",when[0] ? " (" : "",when,when[0] ? ")" : "");
    else snprintf(out,size,"%d score%s (latest: %s%s%s)",set->scores,set->scores==1 ? "" : "s",date,when[0] ? ", " : "",when);
}

/* Shows the notice (a second one while it is up changes nothing) or takes it away. */
static int notice_up;
static void notice(CloudSync *s, const char *text) {
    if (!s->notice || (text!=NULL)==notice_up) return;
    notice_up=text!=NULL;
    s->notice(text);
}

static int ask(CloudSync *s, const char *text, const char *const *buttons, int count, int fallback) {
    notice(s,NULL);
    say("asking: %.200s",text);
    const int answer=s->ask ? s->ask(text,buttons,count,fallback) : fallback;
    say("answer: %s",answer>=0 && answer<count ? buttons[answer] : "none");
    return answer;
}

/* --- tffscores.com --------------------------------------------------------------------------------- */

/* The cloud copy: 1 with its files (each one checked; one that fails is left out and *broken set),
 * 0 when tffscores.com has none, -1 when it could not be asked. */
static int download(CloudSync *s, CloudSet *cloud, unsigned char **data, size_t *sizes, int *broken) {
    cloud_set_clear(cloud);
    *broken=0;
    for (int i=0;i<CLOUD_FILES;++i) { data[i]=NULL; sizes[i]=0; }
    char url[512], error[160], text[300];
    snprintf(url,sizeof(url),"%s/api/game/cloud-save/download?title_id=" CLOUD_TITLE_ID,s->server);
    char *reply=malloc(CLOUD_DOWNLOAD_CAP);
    if (!reply) return -1;
    const int status=runtime_http("GET",url,s->token,NULL,NULL,0,reply,CLOUD_DOWNLOAD_CAP,error,sizeof(error));
    if (status==404) { free(reply); say("tffscores.com has no cloud save yet"); return 0; }
    if (status!=200) {
        runtime_tffscores_redact(reply,s->token,text,sizeof(text));
        if (status<0) say("cannot reach tffscores.com (%s): nothing synced, tried again next time",error);
        else if (status==401 || status==403) say("tffscores.com refused the sign-in (HTTP %d): sign in again in the setup",status);
        else say("download answered HTTP %d (%s)",status,text);
        free(reply);
        return -1;
    }
    int any=0;
    for (int i=0;i<CLOUD_FILES;++i) {
        size_t length=0, n=0;
        const char *b64=cloud_json_string(reply,cloud_files[i].json,&length);
        if (!b64 || !length) continue;
        unsigned char *bytes=cloud_base64_decode(b64,length,&n);
        if (!bytes || cloud_check_file(i,bytes,n,NULL,NULL)) {
            say("tffscores.com's %s does not read as one (%zu bytes): left out",cloud_files[i].name,n);
            free(bytes);
            if (i!=CLOUD_JUDGEMENTS) *broken=1;
            continue;
        }
        cloud_set_file(cloud,i,bytes,n);
        data[i]=bytes; sizes[i]=n;
        any=1;
    }
    size_t length=0;
    const char *when=cloud_json_string(reply,"updated_at",&length);
    cloud->changed=when ? cloud_iso_time(when,length) : 0;
    free(reply);
    if (!any) say("tffscores.com has no cloud save yet");
    return any;
}

typedef struct { char *data; size_t size, cap; int failed; } Body;
static void append(Body *b, const void *bytes, size_t n) {
    if (b->failed) return;
    if (b->size+n>b->cap) {
        size_t cap=b->cap ? b->cap : 65536;
        while (cap<b->size+n) cap*=2;
        char *grown=realloc(b->data,cap);
        if (!grown) { b->failed=1; return; }
        b->data=grown; b->cap=cap;
    }
    memcpy(b->data+b->size,bytes,n);
    b->size+=n;
}
static void append_text(Body *b, const char *text) { append(b,text,strlen(text)); }

/* Sends this PC's files as one set: 0 when tffscores.com took them. */
static int upload(CloudSync *s, unsigned char **data, const size_t *sizes) {
    Body b={0};
    char head[400];
    append_text(&b,"--" CLOUD_BOUNDARY "\r\nContent-Disposition: form-data; name=\"title_id\"\r\n\r\n" CLOUD_TITLE_ID "\r\n");
    for (int i=0;i<CLOUD_FILES;++i) {
        if (!data[i]) continue; /* a missing file is not sent, never deleted */
        snprintf(head,sizeof(head),"--" CLOUD_BOUNDARY "\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
                 "Content-Type: application/octet-stream\r\n\r\n",cloud_files[i].field,cloud_files[i].name);
        append_text(&b,head);
        append(&b,data[i],sizes[i]);
        append_text(&b,"\r\n");
    }
    append_text(&b,"--" CLOUD_BOUNDARY "--\r\n");
    if (b.failed) { free(b.data); say("out of memory for the upload"); return -1; }
    char url[512], reply[1024], error[160], text[300];
    snprintf(url,sizeof(url),"%s/api/game/cloud-save/upload",s->server);
    const int status=runtime_http("POST",url,s->token,"multipart/form-data; boundary=" CLOUD_BOUNDARY,b.data,b.size,
                                  reply,sizeof(reply),error,sizeof(error));
    free(b.data);
    if (status>=200 && status<300) return 0;
    runtime_tffscores_redact(reply,s->token,text,sizeof(text));
    if (status<0) say("cannot reach tffscores.com (%s): the upload waits for the next time",error);
    else if (status==401 || status==403) say("tffscores.com refused the sign-in (HTTP %d): sign in again in the setup; the upload waits",status);
    else say("upload answered HTTP %d (%s): it waits for the next time",status,text);
    return -1;
}

/* --- Record, backup, restore ----------------------------------------------------------------------- */

static void record(CloudSync *s, const CloudSet *both, int keep_over, const CloudSet *cloud) {
    CloudManifest m;
    char path[CLOUD_PATH];
    sync_path(s,"state.txt",path,sizeof(path));
    cloud_manifest_read(path,&m);
    if (both) {
        m.valid=1;
        m.base=*both;
        m.has_keep=0;
        device_name(m.device,sizeof(m.device));
        m.time=(int64_t)time(NULL);
    }
    if (keep_over) { m.has_keep=1; cloud_set_digest(cloud,m.keep_local_over); }
    if (!m.valid && !m.has_keep) return;
    if (!m.device[0]) device_name(m.device,sizeof(m.device));
    sync_path(s,"",path,sizeof(path));
    runtime_make_dirs(path);
    sync_path(s,"state.txt",path,sizeof(path));
    if (cloud_manifest_write(path,&m)) say("cannot write %s",path);
}

static void backup_stamp(char *out, size_t size) {
    time_t now=time(NULL);
    struct tm local;
#ifdef _WIN32
    localtime_s(&local,&now);
#else
    localtime_r(&now,&local);
#endif
    strftime(out,size,"%Y%m%d-%H%M%S",&local);
}
static void prune_backups(CloudSync *s, const char *made);

/* The save folder's synced parts into cloud-sync/backups/<time>. */
static int backup(CloudSync *s, char *where, size_t where_size) {
    char stamp[32], dir[CLOUD_PATH], from[CLOUD_PATH], to[CLOUD_PATH];
    backup_stamp(stamp,sizeof(stamp));
    snprintf(dir,sizeof(dir),"%s/cloud-sync/backups/%s",s->save,stamp);
    for (int n=2;is_dir(dir);++n) snprintf(dir,sizeof(dir),"%s/cloud-sync/backups/%s-%d",s->save,stamp,n);
    if (runtime_make_dirs(dir)) return -1;
    static const char *const parts[]={CLOUD_SAVE_DIR,CLOUD_SAVE_DIR ".sce_sys",CLOUD_SAVE_DIR ".sce_backup"};
    int r=0;
    for (size_t i=0;i<sizeof(parts)/sizeof(*parts) && !r;++i) {
        snprintf(from,sizeof(from),"%s/%s",s->save,parts[i]);
        snprintf(to,sizeof(to),"%s/%s",dir,parts[i]);
        if (is_dir(from)) r=copy_tree(from,to);
    }
    for (int i=0;i<CLOUD_FILES && !r;++i) {
        if (!cloud_files[i].dir) continue;
        file_path(s,i,from,sizeof(from));
        snprintf(to,sizeof(to),"%s/%s",dir,cloud_files[i].name);
        size_t n=0;
        unsigned char *data=is_file(from) ? runtime_read_file(from,&n,CLOUD_DOWNLOAD_CAP) : NULL;
        if (data) r=write_file(to,data,n);
        else if (is_file(from)) r=-1;
        free(data);
    }
    if (r) { remove_tree(dir); return -1; }
    snprintf(where,where_size,"%s",dir);
    prune_backups(s,dir);
    return 0;
}

/* tffscores.com's copy, before an upload replaces it: cloud-sync/backups/<time>-tffscores.com. */
static int backup_cloud(CloudSync *s, unsigned char **data, const size_t *sizes, char *where, size_t where_size) {
    char stamp[32], dir[CLOUD_PATH], to[CLOUD_PATH];
    backup_stamp(stamp,sizeof(stamp));
    snprintf(dir,sizeof(dir),"%s/cloud-sync/backups/%s-tffscores.com",s->save,stamp);
    if (runtime_make_dirs(dir)) return -1;
    for (int i=0;i<CLOUD_FILES;++i) {
        if (!data[i]) continue;
        snprintf(to,sizeof(to),"%s/%s",dir,cloud_files[i].name);
        if (write_file(to,data[i],sizes[i])) { remove_tree(dir); return -1; }
    }
    snprintf(where,where_size,"%s",dir);
    prune_backups(s,dir);
    return 0;
}

static int name_order(const void *a, const void *b) { return strcmp(a,b); } /* qsort: backup names */
/* Only the newest CLOUD_BACKUPS_KEPT of each kind (this PC's saves, tffscores.com's copies): names
 * are times, so they sort by age. The one just made (`made`, its path) is never removed, even when a clock set
 * back makes its name sort first. */
static void prune_backups(CloudSync *s, const char *made) {
    char from[CLOUD_PATH], backups[CLOUD_PATH];
    snprintf(backups,sizeof(backups),"%s/cloud-sync/backups",s->save);
    const char *keep=made+strlen(made);
    while (keep>made && keep[-1]!='/' && keep[-1]!='\\') --keep;
    for (int kind=0;kind<2;++kind) {
        char names[64][64];
        int count=0;
        DIR *d=opendir(backups);
        struct dirent *e;
        while (d && (e=readdir(d)) && count<64) {
            if (e->d_name[0]=='.' || strlen(e->d_name)>=64) continue;
            if ((strstr(e->d_name,"-tffscores.com")!=NULL)!=kind) continue;
            snprintf(names[count++],64,"%s",e->d_name);
        }
        if (d) closedir(d);
        qsort(names,(size_t)count,sizeof(*names),name_order);
        for (int i=0, extra=count-CLOUD_BACKUPS_KEPT;i<count && extra>0;++i) {
            if (!strcmp(names[i],keep)) continue;
            snprintf(from,sizeof(from),"%s/%s",backups,names[i]);
            remove_tree(from);
            --extra;
        }
    }
}

/* The game's save holder's metadata (runtime_savedata.c's Param), for a save folder a restore made. */
static void ensure_param(CloudSync *s) {
    char meta[CLOUD_PATH], path[CLOUD_PATH];
    snprintf(meta,sizeof(meta),"%s/" CLOUD_SAVE_DIR ".sce_sys",s->save);
    snprintf(path,sizeof(path),"%s/param.bin",meta);
    if (is_file(path)) return;
    unsigned char param[1328]={0};
    snprintf((char *)param,128,"THEATRHYTHM FINAL BAR LINE");
    const int64_t now=(int64_t)time(NULL);
    memcpy(param+128+128+1024+8,&now,8);
    if (!runtime_make_dirs(meta)) write_file(path,param,sizeof(param));
}

/* Puts cloud-sync/incoming's files in their places (and in the game's own backup of its save, so the
 * two agree); restore.txt says this is under way until every one is in. */
static int apply_incoming(CloudSync *s) {
    char incoming[CLOUD_PATH], from[CLOUD_PATH], to[CLOUD_PATH], journal[CLOUD_PATH];
    sync_path(s,"incoming",incoming,sizeof(incoming));
    sync_path(s,"restore.txt",journal,sizeof(journal));
    snprintf(to,sizeof(to),"%s/" CLOUD_SAVE_DIR,s->save);
    if (runtime_make_dirs(to)) return -1;
    int r=0;
    for (int i=0;i<CLOUD_FILES && !r;++i) {
        snprintf(from,sizeof(from),"%s/%s",incoming,cloud_files[i].name);
        if (!is_file(from)) continue;
        size_t n=0;
        unsigned char *data=runtime_read_file(from,&n,CLOUD_DOWNLOAD_CAP);
        if (!data || cloud_check_file(i,data,n,NULL,NULL)) { free(data); r=-1; break; }
        file_path(s,i,to,sizeof(to));
        r=write_in_place(to,data,n);
        if (!r && !cloud_files[i].dir) {
            snprintf(to,sizeof(to),"%s/" CLOUD_SAVE_DIR ".sce_backup/data",s->save);
            if (is_dir(to)) {
                snprintf(to,sizeof(to),"%s/" CLOUD_SAVE_DIR ".sce_backup/data/%s",s->save,cloud_files[i].name);
                r=write_in_place(to,data,n);
            }
        }
        free(data);
    }
    if (r) return -1;
    ensure_param(s);
    remove(journal);
    remove_tree(incoming);
    return 0;
}

/* tffscores.com's copy becomes this PC's save, this PC's backed up first. */
static int restore(CloudSync *s, const CloudSet *cloud, unsigned char **data, const size_t *sizes) {
    char incoming[CLOUD_PATH], path[CLOUD_PATH], journal[CLOUD_PATH], saved[CLOUD_PATH];
    sync_path(s,"incoming",incoming,sizeof(incoming));
    remove_tree(incoming);
    if (runtime_make_dirs(incoming)) { say("cannot create %s: nothing restored",incoming); return -1; }
    for (int i=0;i<CLOUD_FILES;++i) {
        if (!data[i]) continue;
        snprintf(path,sizeof(path),"%s/%s",incoming,cloud_files[i].name);
        size_t n=0;
        unsigned char *back=NULL;
        if (write_file(path,data[i],sizes[i]) || !(back=runtime_read_file(path,&n,CLOUD_DOWNLOAD_CAP)) || n!=sizes[i] || memcmp(back,data[i],n)) {
            free(back);
            remove_tree(incoming);
            say("cannot write %s: nothing restored",path);
            return -1;
        }
        free(back);
    }
    if (backup(s,saved,sizeof(saved))) {
        remove_tree(incoming);
        say("cannot back up this PC's save: nothing restored");
        return -1;
    }
    say("backed up this PC's save to %s",saved);
    sync_path(s,"restore.txt",journal,sizeof(journal));
    static const char journal_text[]="restoring tffscores.com's save from incoming/\n";
    if (write_file(journal,journal_text,strlen(journal_text))) { remove_tree(incoming); return -1; }
    if (apply_incoming(s)) {
        say("restore stopped: the next start finishes it (this PC's save is in %s)",saved);
        return -1;
    }
    record(s,cloud,0,NULL);
    char what[160];
    describe(cloud,what,sizeof(what));
    say("restored tffscores.com's save (%s)",what);
    return 0;
}

/* --- Before and after the game --------------------------------------------------------------------- */

/* A restore that did not happen leaves this PC's older save in place: nothing goes up after the game,
 * so it cannot replace the newer one; the next start tries again. */
static void restore_or_hold(CloudSync *s, const CloudSet *cloud, unsigned char **data, const size_t *sizes) {
    if (!restore(s,cloud,data,sizes)) return;
    s->deferred=1;
    say("nothing is sent after this game: the next start tries the download again");
}

void cloud_sync_before(CloudSync *s) {
    char journal[CLOUD_PATH], text[2048], here[160], there[160], device[128], synced[32], changed[32], hq[160], tq[160];
    sync_path(s,"restore.txt",journal,sizeof(journal));
    if (is_file(journal)) {
        say("finishing a restore a crash interrupted");
        if (apply_incoming(s)) say("cannot finish the restore: this PC's save is in cloud-sync/backups");
    }
    CloudSet local, cloud;
    unsigned char *data[CLOUD_FILES];
    size_t sizes[CLOUD_FILES];
    int broken=0;
    local_set(s,&local,NULL,NULL);
    notice(s,"Checking tffscores.com for the latest save\xE2\x80\xA6");
    const int got=download(s,&cloud,data,sizes,&broken);
    if (got<0) { notice(s,NULL); return; }
    CloudManifest m;
    sync_path(s,"state.txt",text,sizeof(text));
    cloud_manifest_read(text,&m);
    sync_path(s,"sent.txt",text,sizeof(text));
    cloud_sent_read(text,&m);
    const CloudBefore what=cloud_decide_before(&local,got ? &cloud : NULL,&m);
    describe(&local,here,sizeof(here));
    describe(&cloud,there,sizeof(there));
    summary(&local,0,hq,sizeof(hq));
    summary(&cloud,cloud.changed,tq,sizeof(tq));
    device_name(device,sizeof(device));
    date_text(m.time,synced,sizeof(synced));
    if (broken && what!=CLOUD_KEEP && what!=CLOUD_RECORD) {
        say("tffscores.com's save is damaged: not downloaded");
    } else if (what==CLOUD_RECORD) {
        say("this PC's save and tffscores.com's are the same");
        record(s,&cloud,0,NULL);
    } else if (what==CLOUD_ASK_RESTORE) {
        snprintf(text,sizeof(text),"There is no save on this PC, and tffscores.com has one.\n\n"
                 "\xE2\x80\xA2 tffscores.com: %s\n\nDownload the cloud save to this PC?",tq);
        const char *const buttons[]={"Download","Start Without It"};
        if (ask(s,text,buttons,2,1)==0) restore_or_hold(s,&cloud,data,sizes);
    } else if (what==CLOUD_DOWNLOAD) {
        date_text(cloud.changed,changed,sizeof(changed));
        say("tffscores.com's save is newer (%s, uploaded %s; this PC: %s, last synced %s): downloading it",
            there,changed,here,synced);
        restore_or_hold(s,&cloud,data,sizes);
    } else if (what==CLOUD_ASK_FEWER) {
        date_text(cloud.changed,changed,sizeof(changed));
        snprintf(text,sizeof(text),"Your tffscores.com save is newer, but has fewer scores than your local save.\n\n"
                 "\xE2\x80\xA2 tffscores.com: %s\n\xE2\x80\xA2 This PC: %s\n\n"
                 "Download the cloud save anyway? Your local save will be backed up first.\n"
                 "Keeping your local save will overwrite tffscores.com after you exit the game.",tq,hq);
        const char *const buttons[]={"Download Anyway","Keep Local Save"};
        if (ask(s,text,buttons,2,1)==0) restore_or_hold(s,&cloud,data,sizes);
        else record(s,NULL,1,&cloud);
    } else if (what==CLOUD_KEEP_NEWER) {
        say("both changed since the last sync, this PC's last (this PC: %s; tffscores.com: %s): it goes up after the game",
            here,there);
    } else if (what==CLOUD_ASK_CONFLICT) {
        snprintf(text,sizeof(text),"%s\n\n\xE2\x80\xA2 This PC (%s): %s\n\xE2\x80\xA2 tffscores.com: %s\n\n"
                 "Keep Local overwrites tffscores.com when you exit the game.\n"
                 "Download backs up your local save first.\n"
                 "Decide Later skips syncing for now.",
                 m.valid ? "Your local save and your tffscores.com save both changed since the last sync,\n"
                           "and it is not clear which one is newer."
                         : "This PC has not synced before, and your local save differs from tffscores.com.",
                 device,hq,tq);
        const char *const buttons[]={"Keep Local","Download","Decide Later"};
        const int answer=ask(s,text,buttons,3,2);
        if (answer==0) record(s,NULL,1,&cloud);
        else if (answer==1) restore_or_hold(s,&cloud,data,sizes);
        else { s->deferred=1; say("left as it is: asked again at the next start"); }
    } else if (got && !cloud_set_complete(&cloud)) {
        say("tffscores.com has the scores its uploads sent (%s), not a whole save: nothing to download",there);
    } else if (got) {
        say("nothing to download (this PC: %s; tffscores.com: %s)",here,there);
    }
    notice(s,NULL);
    free_files(data);
}

void cloud_sync_after(CloudSync *s) {
    char path[CLOUD_PATH], text[2048], here[160], there[160], hq[160], tq[160];
    CloudSet local, cloud;
    unsigned char *data[CLOUD_FILES], *cloud_data[CLOUD_FILES];
    size_t sizes[CLOUD_FILES], cloud_sizes[CLOUD_FILES];
    CloudManifest m;
    sync_path(s,"state.txt",path,sizeof(path));
    cloud_manifest_read(path,&m);
    sync_path(s,"sent.txt",path,sizeof(path));
    cloud_sent_read(path,&m);
    local_set(s,&local,data,sizes);
    if (cloud_set_empty(&local) || (m.valid && cloud_set_equal(&local,&m.base) && !m.has_keep)) {
        say("this PC's save did not change: nothing to send");
        free_files(data);
        return;
    }
    for (int i=0;i<CLOUD_FILES;++i) {
        if (data[i] && cloud_check_file(i,data[i],sizes[i],NULL,NULL)) {
            say("%s does not read as a save file (%zu bytes): nothing sent, tried again after the next game",cloud_files[i].name,sizes[i]);
            free_files(data);
            return;
        }
    }
    if (s->deferred) {
        say("not sent: which save to keep is settled at the next start");
        free_files(data);
        return;
    }
    int broken=0;
    notice(s,"Syncing your save with tffscores.com\xE2\x80\xA6");
    const int got=download(s,&cloud,cloud_data,cloud_sizes,&broken);
    if (got<0) { notice(s,NULL); free_files(data); return; }
    describe(&local,here,sizeof(here));
    describe(&cloud,there,sizeof(there));
    summary(&local,0,hq,sizeof(hq));
    summary(&cloud,cloud.changed,tq,sizeof(tq));
    CloudAfter what=cloud_decide_after(&local,got ? &cloud : NULL,&m);
    if (broken && what!=CLOUD_UP_NOTHING && what!=CLOUD_UP_RECORD) what=CLOUD_UP_SEND; /* replaces a damaged copy */
    int send=what==CLOUD_UP_SEND || what==CLOUD_UP_SEND_OVER;
    if (what==CLOUD_UP_RECORD) {
        say("tffscores.com already has this PC's save");
        record(s,&local,0,NULL);
    } else if (what==CLOUD_UP_ASK_FEWER) {
        snprintf(text,sizeof(text),"Your local save has fewer scores than your tffscores.com save.\n\n"
                 "\xE2\x80\xA2 This PC: %s\n\xE2\x80\xA2 tffscores.com: %s\n\n"
                 "Upload your local save anyway? It will overwrite tffscores.com.\n"
                 "The tffscores.com save will be backed up on this PC first.",hq,tq);
        const char *const buttons[]={"Upload Anyway","Don't Upload"};
        send=ask(s,text,buttons,2,1)==0;
    } else if (what==CLOUD_UP_ASK_CONFLICT) {
        snprintf(text,sizeof(text),"%s\n\n\xE2\x80\xA2 This PC: %s\n\xE2\x80\xA2 tffscores.com: %s\n\n"
                 "Upload your local save? It will overwrite tffscores.com.\n"
                 "The tffscores.com save will be backed up on this PC first.\n"
                 "If you don't, the next start asks which one to keep.",
                 m.valid ? "Your local save and your tffscores.com save both changed since the last sync,\n"
                           "and it is not clear which one is newer."
                         : "This PC has not synced before, and your local save differs from tffscores.com.",
                 hq,tq);
        const char *const buttons[]={"Upload","Don't Upload"};
        send=ask(s,text,buttons,2,1)==0;
    } else if (what==CLOUD_UP_LATER) {
        say("tffscores.com's save changed on another device after this PC's (this PC: %s; tffscores.com: %s): "
            "not sent, the next start downloads it (this PC's is backed up first)",here,there);
    } else if (what==CLOUD_UP_SEND_OVER) {
        say("tffscores.com's save changed on another device, but before this PC's");
    } else if (what==CLOUD_UP_NOTHING) {
        say("nothing to send");
    }
    /* The cloud copy an upload replaces is backed up first. */
    if (send && got) {
        char saved[CLOUD_PATH];
        if (backup_cloud(s,cloud_data,cloud_sizes,saved,sizeof(saved))) {
            say("cannot back up tffscores.com's save: not sent, tried again after the next game");
            send=0;
        } else {
            say("backed up tffscores.com's save to %s",saved);
        }
    }
    free_files(cloud_data);
    if (send) notice(s,"Syncing your save with tffscores.com\xE2\x80\xA6"); /* again after a question */
    if (!send) {
        if (what==CLOUD_UP_ASK_FEWER) say("not sent: asked again after the next game");
        else if (what==CLOUD_UP_ASK_CONFLICT) say("not sent: the next start asks which one to keep");
    } else if (!upload(s,data,sizes)) {
        record(s,&local,0,NULL);
        say("sent this PC's save to tffscores.com (%s)",here);
    }
    notice(s,NULL);
    free_files(data);
}

/* --- Setup ----------------------------------------------------------------------------------------- */

/* tffscores_cloud_sync in a settings.ini: 1 on, 0 off, -1 not there. */
static int setting(const char *ini) {
    FILE *f=fopen(ini,"rb");
    if (!f) return -1;
    char line[512];
    int value=-1;
    while (fgets(line,sizeof(line),f)) {
        char *p=line;
        if (!memcmp(p,"\xEF\xBB\xBF",3)) p+=3;
        while (*p==' ' || *p=='\t') ++p;
        if (strncmp(p,"tffscores_cloud_sync",20)) continue;
        p+=20;
        while (*p==' ' || *p=='\t') ++p;
        if (*p++!='=') continue;
        while (*p==' ' || *p=='\t') ++p;
        char word[8]={0}; /* 1, true, yes or on, as the game and the setup read a yes */
        for (size_t i=0;i<sizeof(word)-1 && p[i] && !strchr(" \t\r\n#;",p[i]);++i) word[i]=(char)(p[i]|0x20);
        value=!strcmp(word,"1") || !strcmp(word,"true") || !strcmp(word,"yes") || !strcmp(word,"on");
    }
    fclose(f);
    return value;
}

#ifndef CLOUD_SYNC_NO_SDL
static int ask_window(const char *text, const char *const *buttons, int count, int fallback) {
    SDL_MessageBoxButtonData data[4];
    for (int i=0;i<count && i<4;++i) {
        /* Enter, Escape and closing the window all take the answer that replaces nothing */
        data[i].flags=i==fallback ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT|SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT : 0;
        data[i].buttonID=i;
        data[i].text=buttons[i]; /* Windows: a task dialog (the exe's manifest asks for common controls 6) */
    }
    const SDL_MessageBoxData box={SDL_MESSAGEBOX_INFORMATION|SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT,NULL,CLOUD_TITLE,text,
                                  count<4 ? count : 4,data,NULL};
    int answer=-1;
    if (!SDL_ShowMessageBox(&box,&answer) || answer<0 || answer>=count) return fallback;
    return answer;
}

/* The notice: a small window with one line and no buttons, shown only when the talk with tffscores.com
 * takes longer than NOTICE_DELAY_MS, so a quick check flashes nothing. Windows: a plain window on a
 * thread of its own. Linux: zenity's pulsing progress window (none without zenity). */
enum { NOTICE_DELAY_MS=400 };
#ifdef _WIN32
static HANDLE notice_done, notice_thread;
static wchar_t notice_text[256];

static DWORD WINAPI notice_main(void *unused) {
    (void)unused;
    if (WaitForSingleObject(notice_done,NOTICE_DELAY_MS)==WAIT_OBJECT_0) return 0;
    HINSTANCE self=GetModuleHandleW(NULL);
    WNDCLASSW wc={0};
    wc.lpfnWndProc=DefWindowProcW;
    wc.hInstance=self;
    wc.hCursor=LoadCursorW(NULL,(LPCWSTR)IDC_ARROW);
    wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    wc.lpszClassName=L"TheatrhythmCloudSyncNotice";
    RegisterClassW(&wc);
    wchar_t title[128];
    MultiByteToWideChar(CP_UTF8,0,CLOUD_TITLE,-1,title,128);
    RECT r={0,0,420,90};
    AdjustWindowRectEx(&r,WS_CAPTION,FALSE,0);
    const int w=r.right-r.left, h=r.bottom-r.top;
    HWND window=CreateWindowExW(0,wc.lpszClassName,title,WS_CAPTION, /* no close button: it goes by itself */
                                (GetSystemMetrics(SM_CXSCREEN)-w)/2,(GetSystemMetrics(SM_CYSCREEN)-h)/2,w,h,NULL,NULL,self,NULL);
    if (!window) return 0;
    HWND label=CreateWindowExW(0,L"STATIC",notice_text,WS_CHILD|WS_VISIBLE|SS_CENTER|SS_CENTERIMAGE,0,0,420,90,window,NULL,self,NULL);
    NONCLIENTMETRICSW metrics={0};
    metrics.cbSize=sizeof(metrics);
    HFONT font=SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0) ? CreateFontIndirectW(&metrics.lfMessageFont) : NULL;
    if (font && label) SendMessageW(label,WM_SETFONT,(WPARAM)font,TRUE);
    ShowWindow(window,SW_SHOWNORMAL);
    for (;;) {
        if (MsgWaitForMultipleObjects(1,&notice_done,FALSE,INFINITE,QS_ALLINPUT)==WAIT_OBJECT_0) break;
        MSG msg;
        while (PeekMessageW(&msg,NULL,0,0,PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    DestroyWindow(window);
    if (font) DeleteObject(font);
    return 0;
}

static void notice_window(const char *text) {
    if (notice_thread) {
        SetEvent(notice_done);
        WaitForSingleObject(notice_thread,INFINITE); /* a moment longer while the player drags it */
        CloseHandle(notice_thread); CloseHandle(notice_done);
        notice_thread=notice_done=NULL;
    }
    if (!text) return;
    MultiByteToWideChar(CP_UTF8,0,text,-1,notice_text,256);
    notice_done=CreateEventW(NULL,TRUE,FALSE,NULL);
    notice_thread=notice_done ? CreateThread(NULL,0,notice_main,NULL,0,NULL) : NULL;
    if (!notice_thread && notice_done) { CloseHandle(notice_done); notice_done=NULL; }
}
#else
static pid_t notice_pid;
static int notice_pipe=-1;

static void notice_window(const char *text) {
    if (notice_pid>0) {
        kill(notice_pid,SIGTERM);
        waitpid(notice_pid,NULL,0);
        notice_pid=0;
    }
    if (notice_pipe>=0) { close(notice_pipe); notice_pipe=-1; }
    if (!text) return;
    int fds[2];
    if (pipe(fds)) return;
    const pid_t parent=getpid();
    const pid_t pid=fork();
    if (pid==0) {
        /* zenity's progress window reads its stdin, held open until the notice goes */
        close(fds[1]);
        prctl(PR_SET_PDEATHSIG,SIGTERM); /* gone with the sync, whatever ends it */
        if (getppid()!=parent) _exit(0);
        dup2(fds[0],0);
        const int null=open("/dev/null",O_WRONLY);
        if (null>=0) { dup2(null,1); dup2(null,2); }
        const struct timespec wait={0,NOTICE_DELAY_MS*1000000L};
        nanosleep(&wait,NULL);
        char *const argv[]={"zenity","--progress","--pulsate","--no-cancel","--auto-close","--width=440","--title=" CLOUD_TITLE,"--text",(char *)text,NULL};
        execvp("zenity",argv);
        _exit(127);
    }
    close(fds[0]);
    if (pid<0) { close(fds[1]); return; }
    notice_pid=pid;
    notice_pipe=fds[1];
}
#endif
#endif

int cloud_sync_setup(CloudSync *s, const char *save, const char *exe_dir) {
    memset(s,0,sizeof(*s));
    char path[CLOUD_PATH];
    int on;
    const char *env=getenv("THEATRHYTHM_TFFSCORES_CLOUD_SYNC");
    if (env && *env) on=!strcmp(env,"1");
    else {
        snprintf(path,sizeof(path),"%s/settings.ini",save); /* as the game: the save folder's once it has one */
        if (!is_file(path)) snprintf(path,sizeof(path),"%s/settings.ini",exe_dir);
        on=setting(path)>0;
    }
    if (!on) return 0;
    snprintf(s->save,sizeof(s->save),"%s",save);
    snprintf(log_path,sizeof(log_path),"%s/log",save);
    runtime_make_dirs(log_path);
    snprintf(log_path,sizeof(log_path),"%s/log/cloud-sync.log",save);
    if (runtime_tffscores_read_token(save,s->token,sizeof(s->token))<=0) {
        memset(s->token,0,sizeof(s->token));
        say("on in settings.ini, but not signed in to TFFScores (the setup's Sign in...): off");
        return 0;
    }
    sync_path(s,"",path,sizeof(path));
    runtime_make_dirs(path); /* where the game notes its own score uploads (cloud_note_sent) */
    runtime_tffscores_server(s->server,sizeof(s->server));
#ifndef CLOUD_SYNC_NO_SDL
    s->ask=ask_window;
    s->notice=notice_window;
#endif
    return 1;
}
