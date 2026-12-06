/* Cloud save sync with tffscores.com (cloud_sync.c), run by the launcher (launch.c) around the game:
 * once before it starts and once after it ends, never while it runs. */
#ifndef THEATRHYTHM_CLOUD_SYNC_H
#define THEATRHYTHM_CLOUD_SYNC_H

#include <stddef.h>

/* A question for the player: the index of the button picked, `fallback` when the window is closed or
 * cannot be shown. */
typedef int (*CloudAsk)(const char *text, const char *const *buttons, int count, int fallback);
/* A notice while it talks to tffscores.com ("Checking tffscores.com for the latest save..."), shown
 * only once that takes a moment; NULL takes it away. */
typedef void (*CloudNotice)(const char *text);

typedef struct {
    char save[4096];   /* the save folder (paths.ini's save=) */
    char server[256];  /* https://tffscores.com, or THEATRHYTHM_TFFSCORES_URL's stand-in */
    char token[1024];  /* the game's TFFScores token: never logged */
    CloudAsk ask;
    CloudNotice notice;
    int deferred;      /* the player chose "Decide later" before the game: no question after it */
} CloudSync;

/* Whether cloud sync is on for this save folder: tffscores_cloud_sync=1 in <save>/settings.ini, or in
 * <exe_dir>/settings.ini while the save folder has none, as the game reads it
 * (THEATRHYTHM_TFFSCORES_CLOUD_SYNC overrides both), and a token in <save>
 * (runtime_tffscores_read_token). Fills *sync (ask: SDL message boxes) and returns 1 when it is; says
 * why not in the log when it is asked for but cannot run. */
int cloud_sync_setup(CloudSync *sync, const char *save, const char *exe_dir);

/* Before the game: finishes an interrupted restore, then applies cloud_decide_before. Offline or a
 * failed download changes nothing. */
void cloud_sync_before(CloudSync *sync);

/* After the game: sends this PC's save as one set when it changed since the last sync and is the
 * newer one, after checking it, and asks first when it would replace a cloud copy with more scores.
 * A failed upload is tried again after the next game. */
void cloud_sync_after(CloudSync *sync);

#endif
