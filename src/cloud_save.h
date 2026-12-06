/* Cloud save sync with tffscores.com (cloud_sync.c): the files it moves, how it checks them and the
 * record of the last sync (cloud_save.c). Host code of the launcher, never the guest's. */
#ifndef THEATRHYTHM_CLOUD_SAVE_H
#define THEATRHYTHM_CLOUD_SAVE_H

#include <stddef.h>
#include <stdint.h>

/* The progress files, and nothing else (no settings, logs, token or pictures): the game's three
 * save files and the timing records (runtime_judgements.c). `dir` 0: <save>/savedata/1/CUSA32853/
 * SaveData (the game's save, user 1 as runtime_services.c reports it); 1: <save> itself. `field` is
 * the upload's form field and `json` the download's member, as tffscores.com names them. */
enum { CLOUD_FILES=4, CLOUD_MUSIC=1, CLOUD_JUDGEMENTS=3, CLOUD_SENT_KEPT=32,
       CLOUD_CLOCK_SLACK=300 /* seconds: two changes closer than this ask which is newer */ };
typedef struct { const char *name, *field, *json; int dir; } CloudFileSpec;
extern const CloudFileSpec cloud_files[CLOUD_FILES];
#define CLOUD_SAVE_DIR "savedata/1/CUSA32853/SaveData"
#define CLOUD_TITLE_ID "CUSA32853"

/* One copy of the files: each one's size and SHA-256, and what its check found. */
typedef struct { int present; uint64_t size; unsigned char sha[32]; } CloudFile;
typedef struct {
    CloudFile f[CLOUD_FILES];
    int scores;          /* songs, difficulties and play styles with a score; -1 unknown */
    int64_t last_played; /* the newest score's date (Unix seconds), 0 unknown */
    int64_t changed;     /* when this copy last changed (Unix seconds): the newest file time on this PC,
                          * updated_at on tffscores.com; 0 unknown. Only ever compared when both
                          * copies changed since the last sync, to pick the newer one. */
} CloudSet;

/* What was last in step with tffscores.com: <save>/cloud-sync/state.txt. */
typedef struct {
    int valid;           /* a last sync is known */
    CloudSet base;       /* the files as they were then, on both sides */
    char device[128];    /* the computer that did it */
    int64_t time;        /* when (Unix seconds) */
    unsigned char keep_local_over[32]; /* a cloud copy the player chose to replace with this PC's */
    int has_keep;
    /* musicBackup.inf as this PC's own score uploads sent it (cloud-sync/sent.txt, newest last):
     * tffscores.com keeps the one submit-score sends as the cloud copy's, so a cloud copy that differs
     * from the last sync by one of these alone did not change elsewhere. */
    unsigned char sent[CLOUD_SENT_KEPT][32];
    int sent_count;
} CloudManifest;

void cloud_hex(const unsigned char *bytes, size_t n, char *out); /* 2n+1 chars */

/* Checks one file's bytes as what it is named (cloud_files): a save file must decrypt, inflate and
 * read as MessagePack to its end; judgements.dat must have its header and entries. 0 when it does,
 * -1 when not. For musicBackup.inf, *scores and *last_played (when not NULL) get its score count and
 * newest score date. */
int cloud_check_file(int index, const unsigned char *data, size_t size, int *scores, int64_t *last_played);
/* musicBackup.inf's bytes: 1 when its new bests may go to TFFScores, 0 when not, -1 when it does not
 * read. */
int cloud_scores_sendable(const unsigned char *data, size_t size);

/* Adds a file's bytes to a set (size, hash and, for musicBackup.inf, its score count). */
void cloud_set_file(CloudSet *set, int index, const unsigned char *data, size_t size);
void cloud_set_clear(CloudSet *set);
int cloud_set_empty(const CloudSet *set);                 /* none of the game's save files */
/* All three of the game's save files: a whole save. A cloud copy of musicBackup.inf alone (see
 * CloudManifest.sent) is not one to restore: the game starts a new save without backup.inf. */
int cloud_set_complete(const CloudSet *set);
int cloud_set_equal(const CloudSet *a, const CloudSet *b); /* the same files, byte for byte */
void cloud_set_digest(const CloudSet *set, unsigned char out[32]);

/* state.txt: 0 on success. A missing or unreadable one reads as no last sync (valid 0). */
int cloud_manifest_read(const char *path, CloudManifest *m);
int cloud_manifest_write(const char *path, const CloudManifest *m);
/* cloud-sync/sent.txt: one SHA-256 (hex) a line, the newest CLOUD_SENT_KEPT. cloud_sent_read adds
 * them to *m; cloud_note_sent (runtime_tffscores.c, after a score upload the site took) adds one to
 * <save>/cloud-sync/sent.txt when that folder exists (the sync is on). */
void cloud_sent_read(const char *path, CloudManifest *m);
void cloud_note_sent(const char *save, const unsigned char sha[32]);

/* What to do before the game starts, from this PC's files, the cloud copy (NULL: tffscores.com has
 * none) and the last sync. The newer copy wins without a question: the one that changed since the last
 * sync, or, when both did, the one that changed last (each loser is backed up first). The player is
 * asked only when this PC has no save, when this PC never synced and the two differ, when both
 * changed and which last is unknown (or within CLOUD_CLOCK_SLACK), and when the newer one has fewer
 * scores. */
typedef enum {
    CLOUD_KEEP,          /* nothing to download (or no whole save to download) */
    CLOUD_RECORD,        /* both are the same: only the record of the last sync changes */
    CLOUD_ASK_RESTORE,   /* no save on this PC, one on tffscores.com */
    CLOUD_DOWNLOAD,      /* tffscores.com's is newer: only it changed, or both did and it changed last */
    CLOUD_ASK_FEWER,     /* tffscores.com's is newer but has fewer scores than this PC's */
    CLOUD_KEEP_NEWER,    /* both changed and this PC's changed last: it goes up after the game */
    CLOUD_ASK_CONFLICT,  /* this PC never synced and they differ, or both changed at unknown times */
} CloudBefore;
CloudBefore cloud_decide_before(const CloudSet *local, const CloudSet *cloud, const CloudManifest *m);

/* What to do after the game, from this PC's files, the cloud copy as it is now (NULL: none) and the
 * last sync. */
typedef enum {
    CLOUD_UP_NOTHING,    /* nothing changed here, or no save to send */
    CLOUD_UP_RECORD,     /* the cloud copy already holds these files */
    CLOUD_UP_SEND,
    CLOUD_UP_SEND_OVER,  /* replaces a cloud copy that changed elsewhere, but before this PC's last
                          * change: it is backed up on this PC first */
    CLOUD_UP_LATER,      /* tffscores.com's changed elsewhere after this PC's last change: not sent,
                          * the next start downloads it */
    CLOUD_UP_ASK_FEWER,  /* this PC's has fewer scores than tffscores.com's */
    CLOUD_UP_ASK_CONFLICT, /* this PC never synced and they differ, or both changed at unknown times */
} CloudAfter;
CloudAfter cloud_decide_after(const CloudSet *local, const CloudSet *cloud, const CloudManifest *m);

/* Base64 of tffscores.com's download (standard alphabet, padding optional, JSON's \/ allowed):
 * malloc'd bytes, NULL when it is not base64. */
unsigned char *cloud_base64_decode(const char *text, size_t length, size_t *size);
/* A string member of a JSON object: a pointer to its first character and its length (escapes kept);
 * NULL when missing, null or not a string. Searches the object's top level only. */
const char *cloud_json_string(const char *json, const char *member, size_t *length);
/* An ISO 8601 time as tffscores.com writes updated_at ("2026-12-05T18:20:41Z"; fractions and +hh:mm
 * allowed, none means UTC): Unix seconds, 0 when it is not one. */
int64_t cloud_iso_time(const char *text, size_t length);

#endif
