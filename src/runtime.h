#ifndef THEATRHYTHM_RUNTIME_H
#define THEATRHYTHM_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#ifdef _WIN32
#include "compat_win.h"
/* No signals on Windows: the exception handler resumes the thread in theatrhythm_longjmp
 * (gpu/shim/theatrhythm_toggles.h uses the same buffer type). */
typedef theatrhythm_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) theatrhythm_setjmp(buffer)
#define runtime_replace_file compat_replace_file
#else
#include <setjmp.h>
#define runtime_replace_file rename
#endif
/* runtime_replace_file(from, to): moves a finished temp file over the only copy, so a crash leaves
 * the old file or the new one, never a cut-short one: 0, or -1 and errno. */
#include "host.h"
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
/* Restarts the game (in-game settings menu, render resolution change). */
void runtime_restart(void);
/* THEATRHYTHM_SLOW_WAITS=<ms>: log guest blocking calls (locks, waits, reads) longer than that.
 * runtime_wait_begin() returns 0 when it is off; runtime_wait_end() then does nothing. */
uint64_t runtime_wait_begin(void);
void runtime_wait_end(const char *what,uint64_t start,const char *detail,long long arg);
/* The floating-point state a PS4 gives its threads (runtime_thread.c). */
void runtime_orbis_fpu(void);
/* Run by runtime_orbis_fpu on each guest thread before its first code (Windows; NULL: none). */
extern void (*runtime_thread_start_hook)(void);
#define ABI __attribute__((sysv_abi))
typedef void (ABI *GuestCallback)(void);
/* Calls guest entry(arg0, arg1) with rbp 0, so unwinding and frame walks end there (runtime_thread.c). */
ABI void *runtime_enter_guest(void *entry, void *arg0, void *arg1);
/* Host code (the runner, its DLLs, the OS) at this address: no guest frame data there. */
int runtime_host_code(uint64_t address);
/* libc.prx's thread-local destructor runner (_sceKernelSetThreadDtors); NULL until it registers. */
extern GuestCallback runtime_guest_thread_dtors, runtime_guest_thread_atexit_count, runtime_guest_thread_atexit_report;
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
/* Called at the end of runtime_report (the loader adds its own counters). */
void runtime_set_report_hook(void (*hook)(void));
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
void runtime_mutex_report(void);
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
/* Non-zero when host code can read [address, address+size) without faulting (runtime_memory.c). */
int runtime_host_is_readable(const void *address, size_t size);
/* Host access to guest memory past page protection, through the backing view: write_backing
 * returns 0 when part of the range is unmapped, and skips GPU tracking (runtime_memory_invalidate). */
int runtime_memory_write_backing(uintptr_t address, const void *data, uint64_t size);
void runtime_memory_read_backing(uintptr_t address, void *data, uint64_t size);
void runtime_memory_visit_mapped(void (*visit)(uintptr_t address, const unsigned char *bytes, uint64_t size,
                                               void *context), void *context);
void runtime_memory_invalidate(uintptr_t address, uint64_t size);
/* Button prompt icons and the Live Info pad (runtime_button_icons.c): mode "ps4", "xbox", "switch",
 * "keyboard" or "auto" (follows the device the player last used, reported by the pad code); the
 * folders hold prepare's icon and pad files. runtime_button_icons_pad: the pad drawing the atlas
 * shows now (BUTTON_ICONS_PS4, _XBOX or _SWITCH; keyboard players keep the DualShock 4). */
enum { BUTTON_ICONS_PS4, BUTTON_ICONS_XBOX, BUTTON_ICONS_SWITCH, BUTTON_ICONS_KEYBOARD, BUTTON_ICONS_SETS };
void runtime_button_icons_configure(const char *icons, const char *pad, const char *mode);
void runtime_button_icons_input(int set);
int runtime_button_icons_pad(void);
/* The game code the runner patches, found by name and bytes in any game version
 * (runtime_game_code.c, tools/game_code.py). A site: `method` "Namespace.Type/Nested::Method" in
 * the IL2CPP metadata, and a pattern at its entry or (`inside`) once in its first 64 KiB; or method
 * NULL, a pattern in the whole code that matches `instances` times (the site: match `instance` by
 * address, entries 16-byte aligned unless `inside`). Patterns, the first that matches is used: hex
 * bytes, ?? any byte, | the end of the (fixed) bytes a hook moves. */
typedef struct {
    const char *method;
    unsigned char inside, instances, instance;
    const char *patterns[3];
} GameSite;
typedef struct { uint64_t offset; unsigned moved; int pattern; } GameCode; /* module offset; bytes before |; which pattern */
/* Logs "Game: ..." (param.sfo TITLE_ID and APP_VER, and the module's size and SHA-256 from
 * link.json beside the image), and keeps the version for runtime_game_version (bug reports). */
void runtime_game_identify(const char *title_id, const char *app_version, const char *app0, const char *image_path);
const char *runtime_game_version(void);
/* The known build of Il2CppUserAssemblies.prx ("01.00", "01.04") by its SHA-256, or NULL. */
const char *runtime_game_build(void);
/* Il2CppUserAssemblies as mapped and relocated (base, size, code segment size) and the dump folder
 * (its global-metadata.dat): before runtime_game_code_find; close frees the metadata. */
void runtime_game_code_open(unsigned char *module, uint64_t size, uint64_t code_size, const char *app0);
void runtime_game_code_close(void);
/* Every site of `sites` into `found`: 0, or -1 after logging "<who>: <site> not found in game ...". */
int runtime_game_code_find(const GameSite *sites, size_t count, GameCode *found, const char *who);
/* Patching game code (runtime_hook.c). Every runtime_*_install below patches the image (still
 * writable), writes its stubs to `stubs` (`size` bytes, within rel32 reach of the image) and returns
 * 0 when installed. code_emit: `size` bytes at `p`, returning their end. code_jump: jmp [rip] to
 * `target` (14 bytes). code_resume: `site`'s `moved` bytes, then a jump to the code after them.
 * code_redirect: a jmp rel32 at `site` to `stub`, the rest of its `moved` bytes nops (never run:
 * the stub jumps past them). */
static inline unsigned char *code_emit(unsigned char *p, const void *bytes, size_t size) {
    __builtin_memcpy(p,bytes,size);
    return p+size;
}
enum { CODE_RESUME_SIZE=30 }; /* the most code_resume writes */
unsigned char *code_jump(unsigned char *p, const void *target);
unsigned char *code_resume(unsigned char *p, const unsigned char *site, unsigned moved);
void code_redirect(unsigned char *site, const unsigned char *stub, unsigned moved);
/* What a hook sees at its function's entry: the six argument registers (changes are passed on), and
 * what the function returns when the hook returns 1 (0 runs the function). */
typedef struct { uint64_t rdi, rsi, rdx, rcx, r8, r9, rax, rdx_out; } HookRegs;
typedef int (ABI *HookFn)(HookRegs *regs);
/* A hook on `function`, whose first `moved` bytes (5 to 16, no rip-relative operands) move to its
 * stub; `floats`: the xmm argument registers the function takes, kept for it. GameHook: the same
 * for site `site` of a GameCode table. */
typedef struct { unsigned char *function; unsigned moved; HookFn fn; unsigned char floats; } HookAt;
typedef struct { int site; HookFn fn; unsigned char floats; } GameHook;
/* Every hook's stub from *p (advanced past them) up to `end`, and a jump to it at its function's
 * entry; all or none: -1, nothing patched, when a hook's moved bytes are not 5 to 16, the stubs do
 * not fit or one is out of rel32 reach. _sites: the functions are `module` + at[site]. */
int runtime_hooks_install(const HookAt *hooks, size_t count, unsigned char **p, const unsigned char *end);
int runtime_hooks_install_sites(unsigned char *module, const GameCode *at, const GameHook *hooks, size_t count,
                                unsigned char **p, const unsigned char *end);
/* A stub at `p` that calls fn(rdi) with the argument registers kept, then resumes `site` (code_resume). */
unsigned char *code_call_stub(unsigned char *p, void (ABI *fn)(unsigned char *), unsigned char *site, unsigned moved);
/* Display Settings and Cheats in the game's Options menu, and all nine display languages on its
 * Language page (runtime_display_page.c). `monitor_icon`: the Config atlas bundle with the buttons'
 * icons is mounted. */
int runtime_display_page_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size, int monitor_icon);
/* The party's walk on field stages at any frame rate (runtime_field_walk.c): StageCharacter's
 * motion check measures movement in 60ths of a second. */
int runtime_field_walk_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* Scrolling lists that end on their item at any frame rate (runtime_list_scroll.c): UIList's
 * easing sets the target when a step no longer moves the position. */
int runtime_list_scroll_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* The results' characters at 4K (runtime_camera_textures.c): a camera's 1920x1080 target texture
 * becomes 3840x2160 when its FixCameraAspect is enabled. Installed with render_resolution=4k. */
int runtime_camera_textures_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* The "DLC songs added" window without an empty bonus row (runtime_dlc_bonus.c): BonusItemDisplay
 * hides itself for a count of 0. */
int runtime_dlc_bonus_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* The Live Info pad fitted to the Xbox drawing when the pad atlas shows it (runtime_xbox_pad.c):
 * hooks MSGamePad's per-frame calls. */
int runtime_xbox_pad_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* settings.ini switch_confirm_swap (runtime_confirm_layout.c, after limen123's fork): a Nintendo pad
 * confirms with A (Circle) and goes back with B (Cross) while it is the device last used; hooks
 * InputImplementBase::Update. _swapped: 1 while the game confirms with Circle (menu_confirm_swap when
 * not installed). _settled: 0 while the game's layout is not yet the one the device wants; 1 when not
 * installed. */
int runtime_confirm_layout_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
int runtime_confirm_layout_swapped(void);
int runtime_confirm_layout_settled(void);
/* The cheat skip_opening, settings.ini [cheats] (runtime_skip_opening.c): the start-up logo scene jumps to its end on its
 * second frame and the first Opening scene after each start ends before its movie plays, so the start
 * goes to the title screen. */
int runtime_skip_opening_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* The cheat unlock_songs, settings.ini [cheats] (runtime_unlock_songs.c): Music Stages and the
 * Museum's Music Player list every song of the game, with the save's own unlocks left as they are;
 * patched in place, no stubs. */
int runtime_unlock_songs_install(unsigned char *image, uint64_t module_base);
/* F4 opens the game's own Yes/No window asking "Exit the game?", and Yes ends the game
 * (runtime_exit_prompt.c). Its text comes through the Display page's translation hook, so it
 * installs only with `display_page` (that install returned 0). */
int runtime_exit_prompt_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size, int display_page);
/* The text the exit prompt shows for an I2 term while it is open, else NULL (translation hook). */
const char *runtime_exit_prompt_translation(const char *term);
/* 1 while the exit prompt's window is open (the pad answers No there: exit_prompt_no). */
int runtime_exit_prompt_open(void);
/* For Escape (runtime_pad.c): _escape_ready, 1 while the main menu shows past its title screen with
 * no window or other screen over it; _escape (the pad's thread), the game thread opens the prompt;
 * _song_ready, 1 while a song plays with no window over it. */
int runtime_exit_prompt_escape_ready(void);
void runtime_exit_prompt_escape(void);
int runtime_exit_prompt_song_ready(void);
/* Trophy cards name the feat that earned the trophy, in the game's language
 * (runtime_trophy_feat.c): hooks the game's trophy unlock and table lookup. */
int runtime_trophy_feat_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* Game thread, just before the game unlocks `trophy`: the name (UTF-8) of the feat that earned it,
 * for its card (runtime_services.c; a trophy_names.txt line still wins), and the game's language
 * code ("en", "ja"...) for the card's heading and font. */
void runtime_trophy_feat_name(int32_t trophy, const char *name, const char *language);
/* Timing records (runtime_judgements.c, after limen123's fork): each note of a scored song, its
 * judgement and how early (negative) or late it was hit, and the best run per song, difficulty and
 * play style in one file. Judges follow the game's own order; a Miss has no offset, and an untimed
 * note (judged with another, not hit) counts only in the judge totals. */
enum { JUDGE_CRITICAL=1, JUDGE_GREAT, JUDGE_GOOD, JUDGE_BAD, JUDGE_MISS };
enum { JUDGE_RAINBOW=1, JUDGE_UNTIMED=2, JUDGEMENT_NOTES=4096 };
typedef struct { int32_t target_ms, offset_ms; uint8_t judge, lane; uint16_t flags; } JudgementNote;
typedef struct {
    uint32_t notes, timed, early, late, judges[JUDGE_MISS+1];
    float mean_ms, deviation_ms; /* over the timed hits; deviation: sample standard deviation */
} JudgementSummary;
/* The records file (<user>/judgements.dat); an empty path keeps no records. */
void runtime_judgements_configure(const char *path);
/* A scored run starts (music 0: an unscored one, which records nothing). */
void runtime_judgements_begin(uint32_t music, int difficulty, int style);
void runtime_judgements_record(int32_t target_ms, int32_t offset_ms, int judge, int lane, unsigned flags);
/* 1 between begin and finish; the latest timed note's target (INT32_MIN: none yet). */
int runtime_judgements_recording(void);
int32_t runtime_judgements_last_target(void);
/* The run ends: its notes into `notes` (at most `cap`), saved as the best when `new_best`; returns the
 * run's note count (0: no run open). */
size_t runtime_judgements_finish(uint32_t score, int new_best, JudgementNote *notes, size_t cap);
void runtime_judgements_summary(const JudgementNote *notes, size_t count, JudgementSummary *out);
/* The game hooks that feed it (runtime_judgement_hooks.c). */
int runtime_judgement_hooks_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* The results' third page (runtime_results_page.c, after limen123's fork): Triangle on the
 * results' details turns to the played song's TFFScores leaderboard and a graph of its timing. The
 * scored run it shows (runtime_judgement_hooks.c, the game thread): music 0 while a song plays or
 * after an unscored one; `notes` stay valid until the next call. */
void runtime_results_page_run(uint32_t music, int difficulty, int style, const char *title, const JudgementNote *notes, size_t count);
int runtime_results_page_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size);
/* Its parts without game code (runtime_results_graph.c): the timing graph as RGBA rows bottom-up
 * (RESULTS_GRAPH_W x RESULTS_GRAPH_H, the plot from RESULTS_GRAPH_PLOT_X0, RESULTS_GRAPH_PLOT_Y0),
 * the game's clear mark (_clearMarkData index) for a site badge (-1: none), and a name cut to 16
 * characters. */
enum { RESULTS_GRAPH_W=1024, RESULTS_GRAPH_H=336, RESULTS_GRAPH_PLOT_X0=78, RESULTS_GRAPH_PLOT_Y0=46 };
enum { RESULTS_MARK_ALL_CRITICAL, RESULTS_MARK_PERFECT_CHAIN, RESULTS_MARK_CLEAR, RESULTS_MARK_FAILED };
void runtime_results_graph(unsigned char *rgba, const JudgementNote *notes, size_t count);
int runtime_results_badge(const char *badge);
void runtime_results_name(const char *name, char *out, size_t size);
/* The TFFScores token (runtime_tffscores_token.c): <folder>/tffscores_token.txt's, 1 with it in
 * `out`, 0 none, -1 unusable (runtime_tffscores_read_token has the file's format). The server:
 * tffscores.com, or THEATRHYTHM_TFFSCORES_URL (tests' local stand-in) when it is https:// or http://
 * on this PC; -1 when that variable is set but refused. A reply for the log with `secret` replaced
 * by <token>. */
enum { TFFSCORES_TOKEN_MAX=256 };
int runtime_tffscores_read_token(const char *folder, char *out, size_t size);
int runtime_tffscores_server(char *out, size_t size);
void runtime_tffscores_redact(const char *reply, const char *secret, char *out, size_t size);
/* TFFScores (runtime_tffscores.c, after limen123's fork): with the token, new bests go to
 * tffscores.com and the song's leaderboard comes back. Without one no score is sent, and the only
 * requests are the public leaderboards F7 and the results' third page ask for. The token is never
 * logged. */
/* Reads the token from the user folder and, with one, starts the upload thread. */
void runtime_tffscores_configure(const char *user_dir);
int runtime_tffscores_online(void);
/* A scored song's results: what it set as new bests (score, damage). Never blocks. */
void runtime_tffscores_result(uint32_t music, int difficulty, int style, const char *title, int score_best, int damage_best);
/* Whether Cross or Circle is down, at each pad read (runtime_pad.c); a save folder closed after
 * writing (runtime_savedata.c). */
void runtime_tffscores_buttons(int down);
void runtime_tffscores_save_written(const char *host);
/* The song select's selection (runtime_judgement_hooks.c, on the game thread): the song, difficulty
 * and style its jacket shows, and the song's title; music 0 when song select is left. */
void runtime_tffscores_song_select(uint32_t music, int difficulty, int style, const char *title);
/* F7 (the overlay's thread): on song select, fetches the selected song's leaderboard in the
 * background and returns 1 (the overlay has its loading state at once); 0 elsewhere. */
int runtime_tffscores_board_selected(void);
/* The leaderboard last shown (F7's, the results page's), any thread: its song, TFF_BOARD_* state,
 * HTTP status and problem (an error's, for the player), row count, and a revision that changes with
 * each board shown; and up to `n` of its rows from `first` (returns how many). */
typedef struct {
    unsigned revision;
    uint32_t music;
    int difficulty, style, state, status, count;
    char problem[160];
} TffBoardView;
struct TheatrhythmBoardRow;
void runtime_tffscores_board_view(TffBoardView *view);
int runtime_tffscores_board_rows(int first, struct TheatrhythmBoardRow *rows, int n);
/* The results' third page (the game thread): the played song's leaderboard, fetched in the
 * background unless the board shown is that song's (a failed one is asked again). No token needed. */
void runtime_tffscores_board_song(uint32_t music, int difficulty, int style, const char *title);
/* One HTTP(S) request (runtime_http.c): `bearer` as an Authorization header (never logged),
 * `content_type` with `body` for a POST. The reply's body goes to `out` (at most `cap`-1 bytes,
 * NUL-terminated). Returns the HTTP status, or -1 with a reason in `error` when none came. */
int runtime_http(const char *method, const char *url, const char *bearer, const char *content_type,
                 const void *body, size_t body_size, char *out, size_t cap, char *error, size_t error_size);
/* 1 while a save is mounted, backed up or written (runtime_savedata.c). */
int runtime_savedata_busy(void);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
/* TLS module ids 2..RUNTIME_TLS_MODULES-1 (link_modules.py numbers every module with TLS). */
#define RUNTIME_TLS_MODULES 32
/* A module of the linked image (TFPROBE6, link_modules.py). Addresses are image offsets. Deferred
 * modules are mapped and relocated at boot but start only when the game loads them. */
#define RUNTIME_MODULE_DEFERRED 1
typedef struct { char nid[16]; uint64_t address, kind; } RuntimeModuleExport;
typedef struct {
    uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module, flags, procparam;
    char name[64];
    uint64_t export_count;
    RuntimeModuleExport *exports;
    int started;
    /* sceKernelGetModuleInfoForUnwind, image offsets (TFPROBE7): .eh_frame_hdr (0: none),
     * .eh_frame and its size, first segment and its size. */
    uint64_t eh_frame_hdr, eh_frame, eh_frame_size, seg0, seg0_size;
} RuntimeModule;
/* The probe hands over its module table once the image is mapped (runtime_module.c), and the
 * eboot's record (base 0, size up to the first module, name and unwind fields). */
void runtime_module_register(unsigned char *image, RuntimeModule *modules, uint64_t count);
void runtime_module_set_main(const RuntimeModule *main);
/* Candidate guest return addresses on this thread's stack as "Module.prx+0xoffset" (traces). */
void runtime_guest_backtrace(char *out, size_t size, int max);
/* THEATRHYTHM_THROW_TRACE=1: log guest C++ throws (after runtime_module_set_main). */
void runtime_throw_trace_install(void);
/* THEATRHYTHM_VERBOSE=1: log routine events too (runtime.c). */
int runtime_verbose(void);
uintptr_t runtime_module_resolve(const char *name);
void runtime_module_report(void);
/* Starts a linked module by file name ("libSceNpToolkit2.prx") unless it already runs: its
 * handle (>0) and, for a new start, the start routine's result; or a negative SCE error. */
int32_t runtime_module_start(const char *file, uint64_t args, const void *argp, int32_t *result);
/* A linked module's export by name ("il2cpp_object_new" in "Il2CppUserAssemblies.prx"), or NULL. */
void *runtime_module_export(const char *file, const char *name);
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
/* Counts a guest sched_yield (zero_sleep 0) or a zero-length sleep (1) for the report. */
void runtime_thread_count_yield(int zero_sleep);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
/* The stack the calling thread runs guest code on, when it is not the one the host gave it (Linux:
 * the guest main stack below 1 TiB): scePthreadAttrGet reports it, and the IL2CPP collector scans it. */
void runtime_thread_set_stack(void *low, uint64_t size);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
void runtime_sema_report(void);
uintptr_t runtime_eventflag_resolve(const char *name);
void runtime_eventflag_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
/* An extra folder of add-ons next to <user>/addcont/ (its <title_id>/ subfolder when it has one). */
void runtime_content_extra_dir(const char *folder,const char *title_id,const char *game);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
typedef struct { const char *name; void *function; } RuntimeExport;
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
/* param.sfo ATTRIBUTE of the title (sceKernelGetCpumode). */
void runtime_kernel_set_psf_attributes(uint32_t attributes);
void runtime_kernel_set_neo_mode(int enabled);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
/* Offline networking (POSIX sockets, libSceHttp extras), PSN libraries and their dialogs, and
 * devices the PC lacks (camera, Audio3d, social screen): runtime_net.c, runtime_np.c, runtime_devices.c. */
uintptr_t runtime_net_resolve(const char *name);
uintptr_t runtime_np_resolve(const char *name);
uintptr_t runtime_devices_resolve(const char *name);
void runtime_file_report(void);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_unmount(const char *guest);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
/* Zeroed, 64-byte aligned host records the guest sees by address, below 1 TiB (THEATRHYTHM_LOW_HANDLES). */
void *runtime_low_alloc(size_t size);
void runtime_low_free(void *pointer);
/* Windows: reserves the PS4 user address range as a placeholder (no-op elsewhere). */
void runtime_memory_reserve(void);
uintptr_t runtime_ajm_resolve(const char *name);
void runtime_ajm_report(void);
/* AjmDecMp3ParseFrame (guest layout). */
typedef struct {
    uint64_t frame_size;
    uint32_t num_channels, samples_per_channel, bitrate, sample_rate, encoder_delay, num_frames, total_samples, ofl_type;
} Mp3Frame;
typedef struct Mp3Decoder Mp3Decoder;
int runtime_mp3_parse(const unsigned char *data, uint32_t size, int parse_ofl, int layer3_only, Mp3Frame *frame);
Mp3Decoder *runtime_mp3_open(void);
void runtime_mp3_close(Mp3Decoder *decoder);
void runtime_mp3_reset(Mp3Decoder *decoder);
int runtime_mp3_decode(Mp3Decoder *decoder, const unsigned char *data, int size, float *pcm, int max_samples, int *channels);
uintptr_t runtime_videodec_resolve(const char *name);
uintptr_t runtime_audio_resolve(const char *name);
void runtime_audio_report(void);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
/* The device the player last used, as its prompt icons (BUTTON_ICONS_PS4 ... _KEYBOARD), -1 none yet. */
int runtime_pad_device_last(void);
/* probe --gamepad: prints one "Gamepad:" line for the first pad found (returns 1) or none (0). */
int runtime_pad_describe(void);
uintptr_t runtime_rtc_resolve(const char *name);
const char *runtime_file_user_dir(void);
void runtime_savedata_configure(const char *title);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
/* OrbisSaveDataParam (1328 bytes) of a save directory of the current title. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
int64_t runtime_savedata_mtime(int32_t user, const char *dir);
void runtime_savedata_preview_path(const char *path);
void runtime_thread_attach_host(const char *name);
#endif
