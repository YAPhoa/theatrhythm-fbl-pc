# Development

How the runner works and how to work on it. Building, tests and packaging are in
[building.md](building.md).

## How it works

The PS4 and the PC are both x86-64, so nothing is recompiled. The game's own machine code is
mapped into memory and run directly. What differs is everything that code calls:

| The game calls | Replaced by |
|---|---|
| PS4 system libraries (kernel, POSIX, threads, files, pad, audio, save data, ...) | C reimplementations in `src/runtime_*.c` |
| GNM GPU command buffers | shadPS4's video core in `gpu/`, GCN shaders translated to Vulkan |

The pipeline (`run.py`):

1. `scripts/prepare.py` strips the SELF wrapper from `eboot.bin` (the dump must be decrypted).
2. `scripts/link_modules.py` links the modules the eboot needs at boot into one image:
   `libc.prx`, `libSceFios2.prx` (from `sce_module`), then `PS4Util.prx` and
   `Il2CppUserAssemblies.prx` (from `Media/Modules`; the latter is the game's IL2CPP code).
   Symbols match by NID, never by name.
3. `theatrhythm-fbl` maps the image, resolves every import against the C runtime (by symbol
   name, from `src/import_names.inc`) or the GPU core (by NID), runs each module's initializer
   and enters the game. An import with no implementation becomes a trap that prints
   `STOP: first unsupported PS4 import: <name>` and exits.

Guest code runs on host thread stacks, so the bottom of every guest stack is a host frame. IL2CPP
walks the whole stack with libc's unwinder for each managed exception's trace, and that unwinder
follows rbp wherever it finds no frame data. So the game's `_start` and every guest thread are
entered with rbp 0 (`runtime_enter_guest`, `enter_on_stack`), and `sceKernelGetModuleInfoForUnwind`
reports host code as a module without frame data. The walk then ends at the host boundary instead
of reading host locals as frames.
On Windows the main thread and each guest thread keep 64 KiB for the handlers after a stack
overflow (`SetThreadStackGuarantee`; Windows leaves about a page), so an overflow still gets its
`Fault:` report.

Guest code follows the SysV ABI, whose leaf functions keep locals in the 128 bytes below rsp (the
red zone). Windows has no red zone: an exception's frame (CONTEXT plus the thread's live XSAVE
state) is written directly below the faulting rsp. The GPU's page tracker write-protects guest
memory, so when a guest leaf function's store or load takes a tracking fault, Windows overwrites
that function's locals. The game then reads a zeroed pointer a few instructions later (FMOD at
0x17433fc, and 0xdb797e). How much is overwritten depends on the CPU: on AVX2-only CPUs whenever the
upper ymm halves are in use, on AVX-512 CPUs only when zmm16-31 are. At load the runner therefore
runs shadPS4's static red-zone pass (`gpu/shadps4/core/redzone_patches.cpp`, called from
`redzone_protect` in probe.c). It finds functions from each module's `.eh_frame_hdr`, works out
where red-zone data is live, and moves each memory access made then to a trampoline after the image
that runs it with rsp 128 bytes lower. Code reached only through a `switch` jump table is found by
reading the table: a `jmp reg` after `movsxd reg, [table + index*4]` and `add reg, table`, with the
index bounded by `cmp index, imm` and `ja`/`jae`, or by `and r32, imm` and shifts right. On top of
upstream's adjacent pattern the pass skips unrelated instructions between the load and the add
(eboot 0xd34790), follows copies of the index (`mov`, `movzx`, a spill through a stack slot) and
flag-keeping instructions between the `cmp` and its branch (Il2Cpp, FMOD). The table register is its
one reaching definition over the function's edges, a `lea reg, [rip+d]` (eboot 0x16a9ff0 sets
several in earlier blocks); upstream's nearest `lea` by address must be that one too. With all edges
known each table must come out the same again (its register, no way into the path from the bounds
check to the jump, as later tables can add), or the function is decoded again with that jump left
unresolved; a function with an unresolved jump is decoded without reaching definitions, where only a
path the edges cannot settle falls back to upstream's choice. The table's targets are the jump's
successors in the liveness analysis (upstream gives it none, so data read again in a case of a loop
through the table counted as dead: 0xd34790's `[rsp-0x10]`, whose loss crashed at 0xd34962). A
pointer jump (`jmp [reg]`, or `jmp reg` right after `mov reg, [reg+d]`, IL2CPP's method thunks) is a
tail call, not a table, unless a known way in lands between the pointer load and the jump. A
function whose table the pass still cannot read would keep those blocks unprotected; the log line
counts these functions (`with an unresolved jump table`, 0 in 1.00 and 1.04). Functions the loader's
own hooks or the ISA rewrite changed are left alone, and so are calls (a return address in a
trampoline would have no unwind data). The log line `Red zone: N of M memory accesses ... moved`
gives the counts; `THEATRHYTHM_REDZONE=2` lists the accesses it could not move and the jumps it
could not follow, `=3` also every access it moved, each table with its targets, the tail calls and
the patched spans (to check against another disassembler: no jump may land inside a span), and `=0`
turns the pass off. `THEATRHYTHM_REDZONE_PROBE=<offset>[,...]` (tests, up to 4) puts a hardware
execute breakpoint on guest instructions, on the trampoline copy of a moved one, and prints the
hits: its debug exception writes the exception frame there as a tracking fault would. With
`THEATRHYTHM_DIRTY_ZMM=1` each hit puts zmm31 back in use, so every exception writes the full frame;
it ends at rsp rounded down to 64 (rsp-0x10 is reached when rsp % 64 is 8). On a thread where zmm31
was not in use yet, that first write into the frame is the probe's own, so list the function's entry
first: its hit puts zmm31 in use before any probed access runs. Never probe a stack-relative access:
those are not moved, so the probe clobbers their red zone in any build. Linux needs none of this:
the kernel skips the red zone when it delivers a signal. To test on an AVX-512 PC the way AVX2-only
CPUs behave, set `THEATRHYTHM_DIRTY_ZMM=1` (zmm31 stays in use on guest threads).
`THEATRHYTHM_FAULT_SITES=1` prints each guest instruction that takes a tracking fault.
`tests/test_redzone.cpp` (`redzone-test`, run by `build.sh --test` on Windows) patches small leaf
functions that store into a write-protected page, one per table shape above and a tail call, and
checks that their red-zone locals survive the fault; an unpatched copy shows the overwrite.

Movies play through shadPS4's AvPlayer on host threads (`Kernel::Thread`,
`gpu/shim/core/libraries/kernel/threads.h`). Each decoder joins its own handle as it exits, the
demuxer joins both decoders at the end of the stream and `Stop()` joins all three, so at every
movie end, stop or skip two threads could join and detach the same `std::thread` at once (undefined
behaviour; on Windows a "HLE thread: join failed" line). `Join()` takes the handle out under a
mutex: exactly one caller joins it (or detaches it, on the thread itself), and every other caller
waits at most 5 s for the thread's function to return before it goes on. `tests/test_hle_thread.cpp`
(`hle-thread-test`, run by `build.sh --test`) runs that join pattern a few thousand times.

The renderer draws at the game's own resolution (2160p in PS4 Pro mode with `render_resolution=4k`,
the default: `sceKernelIsNeoMode` returns 1, the video out is 3840x2160 and probe.c serves
`boot.config` with `platform-ps4-videoout-width=3840`; or 1080p) and scales the picture to the
window (borderless by default, at the desktop resolution). A larger frame is filtered down over each
output pixel's footprint in `post_process.frag`: no upscaler, TAA, motion vectors or post-process
hooks. The only overlay is the PS4's system UI (save list, text entry, trophy notices) and the
shader-cache notes (`THEATRHYTHM_SHADER_NOTES=1`).

An unlocked trophy gets a card in the lower right (`TrophyCardBox`): its `TROPnnn.PNG` icon from the
dump's `trophy00.trp` (1.04 and later; the 1.00 dump has no TRP) under a "Trophy unlocked" heading,
and a name. The names in the TRP are encrypted with a console key, so the name is the feat that
earned the trophy, as the game names it in its language (`src/runtime_trophy_feat.c`: a hook on the
shared table lookup keeps the last `AchievementID`, and one on `TrophyAdapterPS4::Unlock` calls
`AchievementID::GetName` when that feat's row carries the trophy), or a line of the player's own
`trophy_names.txt`, which wins. The same hook asks I2 for the game's language code
(`get_CurrentLanguageCode`: "en-US", "ja-JP", "zh-TW"...): the heading is our own words in that
language, and for Japanese, Korean and Chinese the overlay merges the system's font into its DejaVu
Sans the first time a card needs it (Yu Gothic, Malgun Gothic, Microsoft JhengHei or YaHei on
Windows; Noto Sans CJK on Linux). Text the font cannot draw falls back to the English heading and no
name. With neither icon nor name there is no card, never the trophy's id. Cards queue, rise from the
bottom edge, and drop back as they fade.

What the game and its dump hand the runtime is read within its size: libSceAjm's RIFF header of
an AT9 stream (`parse_riff`) stops at the end of the input, however long a chunk claims to be, and
skips the pad byte of an odd-sized chunk (`tests/test_mp3.c`, `ninja -C out/gpu mp3-test`).
`param.sfo` entries count only when their value and their key's NUL are inside the file, with the
offsets added in 64 bits (`sfo_value` in probe.c; `tests/test_probe.py`).
A guest path with a `..` component is refused whether it is written with `/` or with `\`, which
Windows reads as a separator in the host path (`translate` in runtime_file.c; `tests/test_file_paths.c`).
Files that are the only copy are never rewritten in place: `trophies.dat` is written to
`trophies.dat.tmp` and moved over it (`runtime_replace_file`: `MoveFileExA` with
`MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH` on Windows, `rename` on Linux), and a save
backup is copied into `.<dir>.sce_backup.new` before it takes the old backup's place, so a failed copy
or a crash keeps the last complete one (`make_backup`; `tests/test_services.c`, `tests/test_savedata.c`).
A backup that fails anyway is logged with its cause (`Runtime: save data backup of ... failed (...)`)
and still reported done: `sceSaveDataUmountWithBackup` returns 0 and queues its event, as the PS4 backs
up after returning and shadPS4 queues the event either way. The save itself is already written, and
without the event the game waits with its next save mounted and never saves again (#43). The folder
swap's renames are tried again for up to a second, since a virus scanner reading the files just copied
can keep their folder from moving for a moment. A save copied in without its `<dir>.sce_sys` folder
(shadPS4 keeps `sce_sys` inside the save) gets one when mounted to write: without it the icon, the
param and every backup failed, so such a save stopped saving after the first save of each session.
A save's `icon0.png` larger than 4096x4096 in its IHDR is refused before FFmpeg decodes it
(`gpu/shim/theatrhythm_png.cpp`; `tests/test_png_decode.cpp`, `ninja -C out/gpu png-decode-test`).

## Running from the source tree

Set `THEATRHYTHM_GAME_DIR` to your decrypted dump (or pass `--game DIR` each time); `run.py` stops
with a message when it has neither:

```bash
python run.py check
```

```bash
python run.py --timeout 20
```

- `check` lists the imports the runtime cannot resolve yet, grouped by library (full list in
  `out/game/missing-imports.txt`).
- Without a command, `run.py` starts the game. The first STOP or fault it prints is the next thing
  to implement or fix. `--timeout` ends a run after that many seconds.
- `run.py prepare` rebuilds the game image (`out/game/`, or `--out DIR`). Otherwise it is rebuilt
  only when the dump or `scripts/` change.
- Saves go to `user/` (`--user DIR`). Shader caches go to one folder per PC,
  `%LOCALAPPDATA%\Theatrhythm Final Bar Line`, which installed copies of the game share
  (`THEATRHYTHM_GPU_USER_DIR` moves it).
- Every `settings.ini` key has an environment variable that overrides it (named in
  `settings.example.ini`). The file is `THEATRHYTHM_CONFIG` (the launcher: `settings.ini` in the
  save folder; `run.py`: `user/settings.ini`), read from `THEATRHYTHM_CONFIG_DEFAULT` (the one next to
  the exe, or this checkout's) until it exists; Options > Display Settings always writes
  `THEATRHYTHM_CONFIG`.
- `THEATRHYTHM_VERBOSE=1` logs every routine event (threads, semaphores, memory maps, module
  loads and lookups). `run.py` and the debug package's `diagnose/start.bat` turn it on; an installed
  release leaves it off, so its log holds faults, stops, errors and the end-of-run summary.
- Hang dump: once a frame has been shown, a picture held for `THEATRHYTHM_HANG_DUMP` seconds
  (default 20, `0` turns it off) logs every thread's name, CPU time and frames (`Hang:` lines, guest
  offsets and host module offsets, innermost first), once until frames move again. The `--timeout`
  watchdog prints the same thread list before it ends a run. Each thread's stack is copied while
  it is suspended and walked on the copy (a running thread's live stack changes under the walk and
  once made the watchdog fault in ntdll); a read that faults anyway ends that thread's walk.

## Development loop

1. `python run.py --timeout 20` and read the STOP line (name, caller offset, module).
2. Implement that function in the matching `src/runtime_*.c` export table (`{"name",function}`),
   following the PS4 contract. Return "not available" for services a PC does not have.
3. `bash build.sh`, run again.

When an import shows up as a bare NID, add candidate names to `tools/ps4_names.txt` and run
`python tools/name_imports.py out/game --write`. It hashes every candidate (and every name the
runtime already implements) and appends the matches to `src/import_names.inc`.

## Release folder and setup

`theatrhythm-setup.exe` (`setup/`) runs `prepare/run.py prepare` into `game/` beside it, rewrites the
game's instructions for this CPU if needed, writes `settings.ini` from the template when there is
none, and writes `paths.ini` with the game
and save folders and, when one is chosen, `dlc=`: an extra folder of add-ons. The launcher passes it
as `--dlc` (`THEATRHYTHM_DLC_DIR` overrides it), and `src/runtime_content.c` lists the folders in
`<save>/addcont/` and then those in the extra folder (its `<TITLE_ID>/` subfolder when it has one, as
shadPS4's `addcont` does) whose label the save folder lacks. A folder's label is its name, or for a
dumped add-on with `sce_sys/param.sfo` the label in its `CONTENT_ID` (after the last `-`, so the
folder may keep the dump's name); a `param.sfo` whose `CATEGORY` is not `ac` (a game or patch dump)
or that cannot be read leaves the folder out. A name of 17 or more characters without one is used
only from its `DLCPACK` or `PREMIUMEDITION` part. The game folder is never an add-on: when
it is the extra folder (DLC kept inside the dump), its own `Media`, `sce_module` and `sce_sys` are
skipped, since mounting `Media` as an add-on would overlay the game's whole StreamingAssets and fill
the mount table. No release contains a save folder, so
unpacking a newer release over the folder keeps it. The command line does the same as the
window: `theatrhythm-setup.exe --help`. Linux's `theatrhythm-setup` (`setup/main_linux.cpp`) shows the
same window, drawn with Dear ImGui on SDL3's renderer and the overlay's embedded font, with SDL's
folder picker (the desktop portal, else zenity or kdialog) behind Browse...; when no display opens it
asks in the terminal instead. The setup writes `settings.ini`, `paths.ini` and its other files
through a `.tmp` file in the same folder that then replaces the old one, so a crash or a full disk
never leaves a cut-short `settings.ini`.

Once `game/` is complete, the setup writes the stamp `game/release.txt` (`src/prepared_stamp.h`, a
design from rcostanza's Dead Nation recomp): `release=` and `release.txt`'s first line, then
`dump=` and `code=` with the size and last write time (Windows' FILETIME, Linux's
seconds.nanoseconds) of the dump's `eboot.bin` and `Media/Modules/Il2CppUserAssemblies.prx`, the game
code the 1.04 update replaces. Nothing is hashed at a start, only stat'ed. A player may delete
`release.txt` (#30): the release is then `exe` and the game exe's size and last write time, which
also change with each release, so the next start prepares the image once more and plays.

Started with no arguments, `theatrhythm-fbl.exe` reads `paths.ini` (else the per-user copy) and
builds the command line that `run.py` would pass (`src/launch.c`). Before that it checks the image:
- No `paths.ini`, or its `game=` has no `eboot.bin`: it starts the setup as a double-click would
  (Windows: its window, and the launcher exits; Linux: `exec`, so its window, or its questions in
  the terminal when there is no display) and the player sets the game up there.
- `game/boot-linked.bin` or `content.bin` missing, or the stamp not the one this release and dump
  give (a launcher such as Quiver unpacked a new release, the dump was updated or replaced, or the
  image is from a setup older than the stamp, which wrote `release.txt` alone): it prints
  `Launch: preparing the game (theatrhythm-setup --patch)` and waits for `theatrhythm-setup --patch`.
  That runs the same install from the folders `paths.ini` (or its per-user copy) names, keeping
  `dlc=` and the settings, with no window or questions; its lines go to the launcher's standard
  handles (passed on, so they show in `run.py`'s or a shell's output). It exits 0 when done; any
  other code means it has told the player why (on stderr, and in a message box when nobody reads
  that: no handles on Windows, no terminal on Linux), and the launcher exits 1. A gone extra DLC
  folder is such an error: the player chooses another in the setup.

Without a console its output goes to `theatrhythm.log` in the save folder's `log/`. `--console`
opens a console window instead. The preparation runs before the log is opened, so an unattended
start does not log it.

Such a start also watches the game for a crash. The launcher starts the same command line again as
a child and waits for it: on Windows in a job that also takes in a restart's process
(`runtime_restart`) and ends the game if the launcher is killed, on Linux by `fork` (the child gets
`PR_SET_PDEATHSIG`). When the game ends with an exit code other than 0 (closing the window and
F4 end with 0; Ctrl+C on Windows and SIGTERM or SIGINT on Linux are not reported), the launcher adds
`Launcher: the game ended with exit code ...` and what the code means to the log, copies the log to
`log/crash-<date>-<time>.log` (never deleted: players may delete them) and shows a message box
naming that file. This
also catches ends the runtime's fault handler never sees: fast fails (`0xc0000409`), `abort()` on
Linux, heap corruption, a driver ending the process. On Windows the runtime reports `abort()` (and
so a C++ `std::terminate`) like a fault: a `Fault: abort()` line, the aborting thread's frames and
exit code 3. `THEATRHYTHM_CRASH_WATCH=0` turns the watch off; the child runs with it set to 0.

Preparing the game needs Python 3.10 or newer, using only its standard library; releases bundle
python.org's embeddable Python in `prepare/python`. The CPU rewrite also needs `iced-x86`, which the
bundled Python lacks, but it only runs on CPUs that are missing an instruction set the game uses.
The icon of both exes is `packaging/windows/theatrhythm-fbl.ico` (`tools/make_app_icon.py` builds
it from the app artwork). The DLC maker has its own, so the two differ on the taskbar:
`tools/make_tool_icons.py` turns the game icon's blue backdrop violet, shrinks it into the top left
and draws a pack box over its bottom right corner; run it again when the game's icon changes.

## Controls and prompts

Pad and keyboard mapping live in `src/runtime_pad.c`. `pad_map` / `key_map` (or
`THEATRHYTHM_PAD_MAP` / `THEATRHYTHM_KEY_MAP`) take SDL's key names, `Mouse Left/Right/Middle/X1/X2`
and SDL's gamepad button names (`a`, `b`, `x`, `y`, `back`, `leftshoulder`, ...); stick directions
are `lstick_up` ... `rstick_right` (keyboard only). `pad_map=touchpad=back,touchpad=misc1` adds Share
to the touchpad. `theatrhythm-fbl --gamepad` prints the connected pad and its face-button labels.

Scripted input for automated runs: `THEATRHYTHM_PAD_FILE` (held buttons and stick values, re-read
when the file changes), `THEATRHYTHM_PAD_RECORD` (F9 records the pad) and `THEATRHYTHM_PAD_REPLAY`
(see `src/runtime_pad.c`).

The game draws every prompt from one icon atlas: `run.py prepare` builds copies of its bundle with
the sheets from `assets/button_icons` (`scripts/button_icons.py`), the runtime serves the current
one in place of the game's, and on a device change it rewrites the atlas already loaded in memory
(`src/runtime_button_icons.c`). `button_icons` (or `THEATRHYTHM_BUTTON_ICONS`) is `auto` by default:
a pad whose bottom face button SDL labels Cross gets the PS4 icons, B (a Nintendo pad) the Switch
ones, anything else the Xbox ones (`src/runtime_pad.c`). `nintendo` is read as `switch`. The Switch
sheet and pad drawing are the Xbox art with A and B, and X and Y, traded
(`tools/make_switch_xbox_assets.py`, after limen123's fork; run it again after changing the Xbox
art).

Which button confirms: the game reads it once at start from the system's enter button
(`src/runtime_services.c`, parameter 1000), which `menu_confirm_swap=1` sets to Circle for every
device. `switch_confirm_swap` (on by default; Options > Cheats > Switch A/B swap) changes it while the game runs, after limen123's fork:
`src/runtime_confirm_layout.c` hooks `Gummi.Device.InputImplementBase::Update` and, while the device
last used (`runtime_pad_device_last`) is a Nintendo pad, has
`Game.Device.GameInput::SetDecideButtonType` make Circle (A) confirm, else Cross; it writes nothing
to the save. The pad holds Cross and Circle back until the game has the layout the device wants, so
the press that switches devices is never read in the other one; prompts already drawn keep the old
buttons until the next screen. The F4 exit prompt's No and the overlay's save and text dialogs
follow the layout in force (`runtime_confirm_layout_swapped`).

The pad on the Live Info panel and in the tutorial follows the same setting: the Controller atlas's
two base sprites get an Xbox or Switch drawing (`assets/controller_pad/<set>.bc7`, put into the
game's own atlas by `scripts/controller_pad.py`; keyboard players keep the DualShock 4), swapped the
same way. The L1 and L2 highlights' places in those atlases hold ones drawn as the Xbox bumper (a
long slanted wedge the DualShock 4's level pill could not cover) and trigger (a dome with a tail
down the pad's edge); R1 and R2 show them mirrored. The DualShock 4's base sprites have tight meshes
that would cut the Xbox drawing, and the red press highlights sit on its buttons, so
`src/runtime_xbox_pad.c` hooks MSGamePad's per-frame calls: while the atlas shows the Xbox or Switch
pad (one drawing, other letters) it gives the base renderer a FullRect sprite over the same area and
moves the highlight groups onto the pad's buttons, and puts both back for the DualShock 4.

## Display Settings and Cheats pages

Display Settings is an eighth Options button (`src/runtime_display_page.c`) on the game's own
settings page, and Cheats a ninth. Their icons sit in an unused corner of the Options atlas, one of
the game's encrypted bundles: `run.py prepare` decrypts it with the key from the game's own
metadata, adds `assets/config_icon/display.bc7` and `cheats.bc7` and encrypts it again
(`scripts/config_icon.py`), and the runtime serves it in place of the game's file. Both buttons are
copies of Logo Usage's button and open the game's MS Settings page, which then lists the rows of
one of them (`page_mode`): hooks on its list filter its rows, translate their labels and hide the
stage marks of the two pill rows. Leaving the page restores the game's labels, marks and label places at once: the Config
scene stays loaded between visits to Options and is only set up again, and the song screen's
settings window is a second MS Settings page.

Monitor, frames queued, anisotropy, tearing and an unlimited frame rate are `settings.ini` keys
only. In borderless the Resolution pill shows "Desktop" and does not step, since borderless always
takes the desktop's mode; leaving the page with a render resolution other than the one the game
started with shows a notice that it applies at the next start (`theatrhythm_render_4k` is read
once).

The Cheats page shows three of the page's On/Off rows as **Unlock all music** (`unlock_songs`),
**Skip opening movie** (`skip_opening`), the keys below `[cheats]` in `settings.ini`, and **Switch
A/B swap** (`switch_confirm_swap`, a plain key saved with the display keys). The first two are read
once at the start, so the page only sets
the value for the next start (`theatrhythm_cheat_get/set`), saves it when the page is left, and
shows a notice when the song unlock now differs from the one in place. The Switch A/B swap applies
at once: `src/runtime_confirm_layout.c` is installed whatever it says and reads it every frame. Its
row is a spare MS Settings selector that only the Cheats page lists (`ROW_SPARE`: the game's Special
damage, Config0027), with its stage marks hidden as on the pill rows. In `gpu/shim/theatrhythm_settings.cpp` a
`[name]` line starts a section and every key is read wherever it is, but a line outside `[cheats]`
never changes what `[cheats]` sets: `skip_opening` was a plain key up to v1.0.5d (the setup, which
no longer touches it, wrote it), so an older file's line still counts until the section has one. A
save writes the cheats below `[cheats]` (adding the section to a file that has none) and gives an
older line outside it the same value.

The buttons' places in the grid come from the menu's own cursor moves, not from button numbers:
the game stores a move only where the cursor does not go to the next button that way (a column or
the reading order wrapping around), so Legal Info is the button Logo Usage's Left leads to, and
Live Info the one Legal Info's Down wraps to. The Cheats copy is registered with the menu only once
its moves are linked; a menu whose last column is not like that keeps the copy hidden and the log
says so (`Display page: no Cheats button in game ...`).

Display Settings' values apply while the game runs: the window thread switches the display mode and resolution
(`gpu/shim/window.cpp`), and the presenter rebuilds the swapchain for a new VSync choice or window
size (`Presenter::UpdateSwapchain`). Every swapchain rebuild holds `Scheduler::submit_mutex`, since
`vkDeviceWaitIdle` and destroying the swapchain must not overlap a GPU thread's `vkQueueSubmit`.
Without that lock, NVIDIA lost the device when VSync changed around a switch into or out of
exclusive fullscreen. To reproduce that kind of failure, flip the settings from the window thread in
a test build while the game runs. Set `SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS=0`: otherwise an exclusive
fullscreen window that loses focus minimizes and the presenter stops presenting.

Window mode and Resolution are the page's button rows, which step on Cross
(`ConfigListItemButton::OnSubmit`). Button rows have no `OnHorizontalInput`, so the page's own input
handler (`ConfigMusicStageEditPartsMain::OnExecutedScenePartsMain`) drops left and right there; a
hook on it steps them back and on instead, wrapping round as Cross does.

The same file lets left and right on Options > Language & Menu Volume > Language step through all
nine display languages: the game has Korean and Chinese (Traditional, Simplified) text, graphics and
fonts, but this release's region checks (`RegionLanguage`, also inlined in `ConfigInfo`'s setter,
its save reader and the picker) allow only the Western six. The hook switches the language as the
picker does (`LanguageController.SwitchLanguage` with `FontResourceManager.Instance`, then
`Backup.ReserveSave`), byte patches keep the choice through the setter and a reload, and a stub
gives the picker of six a cursor on English when the language is one of the other three.

## Game code by name

The display and language patches, the field walk below, the DLC window's bonus row
(`src/runtime_dlc_bonus.c`) the logo and opening skip (`src/runtime_skip_opening.c`) and the song
lists' unlock (`src/runtime_unlock_songs.c`) work on every game version they know the code of (1.00 and 1.04 so far). The log's first lines name the version (`Game: CUSA32853 version 01.04,
...`: param.sfo's `APP_VER` and the module's SHA-256 from `link.json`; a dump that mixes two
versions' files says so). `src/runtime_game_code.c` finds each place the patches use by its C# name
in the game's own metadata (`Media/Metadata/global-metadata.dat` and the module's code generation
tables, as `tools/il2cpp_symbols.py` does), then checks the code there against a byte pattern with
wildcards for addresses; code without a name of its own (shared generic code, a spot inside a
method) is found by its pattern, which must match the expected number of times. Where a version's
code differs (1.04's `ConfigSliderBehaviour`), the site lists a pattern per version. When a site is
missing, the patch is skipped as a whole and the log names it (`Display page: <method> not found in
game ...`); without the Options button, a notice on screen says the display settings are in
settings.ini. After a game update, `python tools/game_code.py check DUMP...` shows every site in
each dump (and FAIL for one it cannot find); `make` writes a pattern for a method. An overloaded
method is named with its parameter count, `Type::Method(2)`, or where several overloads take as
many, with its parameter names as the metadata has them:
`UnityEngine.Texture2D::.ctor(width,height,textureFormat,mipChain,linear)`.

The patches share their hook code (`src/runtime_hook.c`, declared in `runtime.h`):
`runtime_hooks_install` puts in a set of hooks all or none (each stub saves the argument registers
in a `HookRegs`, calls the C hook, and returns its result or runs the moved bytes and resumes the
function); `code_redirect` writes a site's jump to its stub, `code_resume` the moved bytes and the
jump back, and `code_call_stub` a stub that calls a C function and resumes.

Custom songs from a `CustomCharts` folder (`src/runtime_custom_charts.c`, limen123's loader from
their fork) are the exception: their hooks sit at fixed offsets of the 1.00 and 1.04 modules, so the
loader runs only when `runtime_game_build()` is one of those two, and only when every hook's
prologue is where it expects (otherwise none goes in, and the log says why). Some of its hooks land
on methods that one of our patches already starts with a jump (`ChangePlayData`,
`DifficultyListBehaviour::SetDifficulty`, `MusicStagePlaySetting::setConfigInfo`): there the custom
hook runs first and then follows that jump, and the log line `CustomCharts: on for game ...` counts
them. Its stubs get pages of their own after the others (`CUSTOM_CHARTS_PAGES`). The songs get IDs
169000000-169999999 (a hash of the folder's `id`) or 160090000-160099999 (an `id` of 90000-99999);
`runtime_custom_charts_is_custom_id` is what keeps them out of TFFScores uploads, F7, judgements.dat
and the game's own `musicBackup.inf`. The Beginner and Chaos art is the game's own Expert art, read
back from the GPU when it is first shown and recoloured green or grey (hue histogram of the blue
parts); no game art is stored in the repository.

On field stages the party walks between enemies: `StageCharacter.MyLateUpdate` picks run, walk or
idle from how far the character moved since the last frame, with thresholds made for 60 fps, so
above that (an uncapped `fps_limit`) the party would slide along in its idle pose.
`src/runtime_field_walk.c` sends that comparison through a stub that divides the distance by (60 x
`Time.deltaTime`)^2, so any frame rate reads like 60; at 60 fps the result is unchanged.

The game's scrolling lists (`Gummi.Scene.UI.UIList::Update`) ease toward their target each frame,
`pos += (target - pos) * min(speed * Time.deltaTime, 1)`, and end the scroll once the position is
within 0.001 of it. At a high frame rate each step is small, and close to the target it drops below
half a float step of the position, so above 60 fps a list can stop short of its target with
`Scrolling` still on. Browsing still works, but the Series Quest unlock of the Theatrhythm FF series
waits for the scroll to end (`SeriesQuestTopSeriesListPartsMain.select`,
`UniTask.WaitWhile(list.Scrolling)`), and every input would stay dead. `src/runtime_list_scroll.c`
sends that step through a stub that sets the target when a non-zero step no longer moves the
position; every step that moves it is unchanged. Its stub shares the field walk's page.

The results screen's party is drawn by its own camera (ModelCamera in MusicResultParty) into
`Common_RenderTexture`, a 1920x1080 RenderTexture asset, and shown through four 480x1080 RawImages
that each take a quarter of it (the main menu's and Series Quest's floor reflections render into the
same asset). With `render_resolution=4k` the rest of the frame is 3840x2160, so those characters
were the one part of the screen still at 1080p. Each such camera carries `FixCameraAspect`, whose
`OnEnable` is empty and runs as the scene comes up, before the camera draws:
`src/runtime_camera_textures.c` hooks it, and when the camera's `targetTexture` is 1920x1080 it
releases it and sets 3840x2160, at which Unity creates it again on the next draw. RawImage UV rects
are fractions of the texture, so the layout does not change. At 1080p it is not installed.

After the loading screen, the start-up logos (Final Fantasy 35th anniversary, Square Enix,
indieszero) are a timeline in the StartUpLogo scene. Its markers reach
`StartUpLogoMain.OnTimelineEvent`: types 0 and 1 open and close a logo's skip window, in which
`OnUpdate` jumps the director to that logo's skip time when a button is pressed (and sets a
"skipped" flag); type 3 starts the music under the logos (`SoundManager.PlaySE`); type 5 sets the
director's time to the timeline's end, where type 2 stops the sounds with a 1 s fade if a logo was
skipped and picks the next scene: first-time setup when it is due, else the Opening scene, whose
movie can be skipped with Options only once `UserInfo.LookedOpeningDemo` is set. With
the cheat `skip_opening=1` in `settings.ini` (Options > Cheats), `src/runtime_skip_opening.c` hooks both
scenes:
- `StartUpLogoMain.OnUpdate` goes, while the scene is not marked skipped (its first frame, before
  the director has fired a marker), to a stub that marks it and runs type 5's code in
  `OnTimelineEvent`'s frame: the director jumps to the end and the scene ends as it does after a
  button skip, so a new save still gets first-time setup. `OnTimelineEvent` drops type 3 in a
  skipped scene, so the logo music never starts.
- The first `OpeningMain.OnReady` of each start goes to `OpeningMain.endMovie`, the movie's own end:
  it marks the movie seen and goes to the title screen before the movie starts. Later Opening
  scenes in the same session play as before.

Every song in Music Stages (the cheat `unlock_songs=1` below `[cheats]` in `settings.ini`, set on
Options > Cheats; `src/runtime_unlock_songs.c`). The save has a record per song (`Game.Backup.MusicInfo/MusicRecord`)
whose `Unlocked` flag (+0x10) the Series Quests, the Rhythmia rewards and the DLC packs set. Every
access to it is inlined, so there is no getter to hook. The song lists make an item for every song
of the game and leave the locked ones out in two places each: when the list is built
(`MusicSelectMusicListPartsMain`'s `InitializeSetting` state machine) and each time it is filtered
(`filterItem`), and the same pair in the Museum's `MusicPlayerMusicListPartsMain`. Each test is a
4-byte `cmp byte [record+0x10],0` followed by a branch, replaced in place by `test rsp,rsp; nop`
(not zero: the unlocked path). For a DLC song both paths lead to the same check of its pack, so a
song whose DLC is not installed stays as it was. The records are never changed, so the save keeps
the player's own unlocks, and everything else that reads the flag (the result screen's
recommendations, achievements, the profile card, the playable list of a Multi Battle) still sees
them. One write goes too: `MSSaveMusicSelect::Save` sets `Unlocked` on a song cleared in Music
Stages, which without the patch only happens to songs that already are unlocked. The mode's own
lock (`MainMenuInfo.MusicSelectUnlockState`) is not touched: its states are written back to the save.
Finding such sites: the dictionary of records is reached through three method slots
(`Dictionary<MusicID, MusicRecord>`'s `FindEntry`, `get_Item` and its enumerator), so the functions
with a rip-relative reference to one of those slots and a byte access at `+0x10` are the readers
and writers of the flag; the list items keep the record's pointer (`BackupMusicRecord`), read as
`mov reg,[item+0x48]` (Music Select) or `+0x38` (Music Player) just before.

## Exit prompt and Escape

F4 asks "Exit the game?" in the game's own Yes/No window (`src/runtime_exit_prompt.c`), so it has
the game's look and sounds. The overlay takes the key (Alt+F4 still closes at once); on the game
thread `ProcessLifecyclePS4::Update` (every frame) calls the Language page's
`openResetSettingWindow` with the lifecycle object in place of the page, which only becomes the
target of the window's reaction callback. The Display page's translation hook swaps its text term
(`Scene/Config/Default/001`), and the callback, `onExecuteResetSettingWindow`, is answered for that
target. The window takes only Left/Right (No on the left, focused first; it does not wrap) and
Cross, so while it is open (`runtime_exit_prompt_open`) the pad turns a press of Circle or Options
(Escape, Start, Tab, P) into Left, then Cross (`exit_prompt_no` in `src/runtime_pad.c`). A scene
change can take the window away unanswered (the title screen's attract movie): once no
`WindowMain::Update` has run for 30 frames, the prompt counts as closed, so F4 can ask again. During
a song (`MusicStageMainLoop::updateState` ran this frame) it first calls
`MusicStageMainLoop.callSystemPause(true)`, the pause the PS4's system menu causes: the song and its
music stand still without the game's pause menu, which would take the keys under the window. No ends
that pause, and a hook on the synchronous `MusicStageMainLoop::resume(2)` sets its `countdown`
argument, which the end of a system pause passes as false, so the song goes on after the 3-2-1 of
Resume Song (`ResumeCounter`). Yes pushes the same quit event as closing the window, once no save is
mounted, backed up or written (`runtime_savedata_busy`, at most 10 s). It does not open while
another game window updates (`WindowMain::Update`: a second window of the same scene throws "An item
with the same key has already been added", and an exception through a hook stub ends the game) or
when `WindowManager.IsOpenableSystemWindow()` says no; a notice says why.

The Escape key asks too, on the main menu only, where Circle does nothing: the button row's
`OnExecutedScenePartsMain` never even sees Circle there. The pad marks a sample whose Circle comes
from the Escape key alone (no gamepad, other key, mouse button, pad file or replay gives it,
`sample_keyboard`; and the gamepad holds neither Circle nor Options, `escape_alone`, since Steam
Input's desktop layout types Escape for a pad's B and Start), and on a new press of it asks
`runtime_exit_prompt_escape_ready`: the main menu scene updated this frame or the last two
(`MainMenuMain::OnUpdate`, which stops while Settings, Edit party or a mode's screens are up and
goes on under game windows), no `WindowMain::Update` ran in that time, and its button row has had
the cursor (`MainMenuButtonPartsMain::OnSwitchFocus`) since that `MainMenuMain` first updated, which
is what tells the main menu from the title screen of the same scene. `OnRemoveFocus` can't stand in
for the window check: the row loses the cursor to a window and gets it back without another
`OnSwitchFocus`. When it is ready, the pad drops that Circle and the game thread opens the prompt as
for F4; the press's Circle stays hidden until Escape is let go, so the prompt doesn't take it as No,
and the next press answers No as above. A gamepad's View (Create, Minus: the pad's own touchpad
click, `view_exit_prompt`) asks the same way on a new press, so a pad can exit without the keyboard;
while the prompt is open its press is Options, which answers No. Its click stays hidden until it is
let go, and everywhere else it clicks the touchpad.

In a song the same new press of Escape alone is Options, which pauses it, for as long as Escape is
held: `runtime_exit_prompt_song_ready` is the F4 prompt's own "a song plays" test
(`MusicStageMainLoop::updateState` ran this frame or the last two, no `WindowMain::Update`, no
prompt or system pause of ours), so it needs no hook of its own. The stage goes on updating under
the game's pause menu, which is no `WindowMain`, so Escape there is Options too; neither Options nor
Circle does anything on that menu (only Resume Song goes on). The song's loading screen and START
banner take no Options either. Results are another scene (the stage stops updating), so Escape is
Circle there.

## Timing records and results page

Timing records come from three hooks in `src/runtime_judgement_hooks.c`, adapted from limen123's
fork (theatrhythm-fbl-pc-tffscores-integration): `MusicStagePlaySetting::setConfigInfo` keeps the
setting of the song about to start, `ContextPlaydata::FixedTriggerJudge(5)` (the other two overloads
call it) records each note the game judges, and `MusicResultTitlePartsMain::get_needUpdateBestScore`
ends the run as the results come up. That hook calls the game's own function through a copy of its
moved entry (`emit_original`), then reads the score from the statics of the class the function loads
50 bytes in (`PLAY_CLASS_LOAD`) and compares it with `BeforePlayData.HighScore`. The setting is read
through its getters at the first note (`get_MusicID`, `get_MSDifficulty`, `get_MSPlayStyle`;
`get_MSPlayType`, `get_ReplayMode`, `get_TutorialType` and `get_TimingAdjustmentMode` leave out
unscored plays), and their patterns pin the field offsets. A retry from the pause menu calls no
setter, so a note more than 5 s before the latest one starts a new run. FixedTriggerJudge judges a
hold's start together with its end when the start was never hit (its call to itself, told apart by
the hook's return address): such notes count as untimed. `src/runtime_judgements.c` keeps the run
and writes the best one of each song, difficulty and style to `<user>/judgements.dat` through a
temporary file (`tests/test_judgements.c`), and hands it to the results' third page. Nothing touches
the game's saves.

The results' third page (`src/runtime_results_page.c`) is ported from limen123's fork
(`runtime_custom_charts.c`, its "native Unity UI page 3"), which called the game at fixed addresses
per version; here every function is a site found by name, so it works on 1.00 and 1.04 alike. On the
results, `MusicResultDetailPartsMain::OnExecutedScenePartsMain(this, button, data)` gets each
details button: `UIObject._value` 1 (DisplayDetail, page 2), 2 (HideDetail, Triangle), 4 and 5 (Up
and Down, the game's Rhythmia list; checked by a row inside it) and 0 (Next). Triangle on page 2 is
taken over: the hook hides the four character cards and the Rhythmia bonus list, builds (once per
results screen) or shows the page, plays the details' `inAnimation` again on their `GummiAnimation`,
ends the button's action (`UIObject::EndAction`) and returns without the game's code; Triangle on
page 3 is the game's HideDetail again, and DisplayDetail brings the game's contents back. While page
2 shows, the HideDetail button's `_submitSELabel` is DisplayDetail's (it opens a page), as in the
fork. The page is copies (`Object::Internal_CloneSingleWithParent`) of the details' own objects: a
`LocalizedText` of the first character card for every label (set through the class's own `set_text`,
found with `il2cpp_class_get_method_from_name`: the game's texts keep what they show themselves),
one of its rank images for the panels, and the title's best-play clear mark
(`ClearMarkBehaviour::DisplayClearMark` and `SkipClearMarkInAnim` pick the mark) for each row. The
graph is a 1024x336 RGBA texture (`src/runtime_results_graph.c`, the fork's rasterizer) uploaded
with `Texture2D::LoadRawTextureData`; its buffer is in low memory, as the game reads it. Fields are
read by name, not offset: `il2cpp_class_get_field_from_name` up the class's parents and
`il2cpp_field_get_offset`, from the IL2CPP API that `Il2CppUserAssemblies.prx` exports by name
(`runtime_module_export`, looked up at the first results screen since the module table is registered
after the hooks go in), which also makes the texture, the strings and the animation's argument array
(`il2cpp_object_new`, `il2cpp_string_new`, `il2cpp_array_new` of `inAnimation`'s type, with
`il2cpp_field_static_get_value`); the texture and its sprite get GC handles and
`HideFlags.DontUnloadUnusedAsset`. `MusicResultMain::OnUpdate` is a jump into
`MultiBattleGameSceneMain::OnUpdate`, hooked to show a board that came in while the page is open (a
revision from `runtime_tffscores_board_view`); `MusicResultMain::moveNextScene` drops the objects
with their scene. The board is the public one, `runtime_tffscores_board_song` fetching it unless the
board shown is that song's (the upload's fetch, or a failed one asked again); the run is the one the
timing records closed (`runtime_results_page_run`, from the results hook), so an unscored play has
neither.

## TFFScores

TFFScores uploads (`src/runtime_tffscores.c`, after limen123's fork) hang off the same results hook.
With a token in `<user>/tffscores_token.txt` (read once at boot by `runtime_tffscores_configure`;
one word of printable ASCII, a BOM and surrounding whitespace ignored), `result()` also reads the
run's `MusicResultPlayData::get_TotalPlayerAttackDamage` and `get_DamageSaveFlag` against
`BeforePlayData::get_MaxDamage` (found by name like the other sites) and hands the run to
`runtime_tffscores_result`. A new best score or damage queues an upload; every scored run queues a
leaderboard fetch. One detached thread does both, so the game thread only takes a mutex:
- the results picture: 7.25 s after the results come, or 1.3 s after a new Cross or Circle press on
  them (`runtime_tffscores_buttons` from `pad_read_state`), as the fork timed it. The presenter
  captures the next game frame without the overlay (`theatrhythm_gpu_request_proof`, the F12 path
  kept in memory as PNG instead of a file, no notice) and the thread takes it
  (`theatrhythm_gpu_take_proof`);
- the save: `runtime_tffscores_save_written` (from `save_umount` and `save_umount_backup`) notes each
  save folder closed with a `musicBackup.inf` in it. The thread waits up to 15 s more for one closed
  since the results and for `runtime_savedata_busy` to clear, then sends that folder's file (the log
  says when none came);
- `POST /api/game/submit-score`, multipart: `title_id`, `song_id` (the game's id less 160000000),
  `difficulty_index` and `slot`, `style_key` (`standard`, `simple`, `pair`), `proof_type` (`score`,
  `damage`, `both`), the file `music_backup` and the PNG `screenshot`, with
  `Authorization: Bearer <token>`. The server reads the scores from the file, as its manual upload
  does;
- `GET /api/game/leaderboard?music_id=&difficulty=&slot=&style=`: a JSON array of flat objects read
  by the fork's parser (`rank`, `username`, `score`, `badge`, `damage` and its alternative names),
  handed to the overlay (`theatrhythm_gpu_leaderboard`, drawn by `BoardBox` on F7). The endpoint is
  public: this request carries the token only when there is one.

F7 on song select shows the selected song's board, with or without a token.
`runtime_judgement_hooks.c` follows the selection on the game thread through hooks of their own (a
second site table, so either the timing records or this can be missing without the other):
`MusicSelectJacketPartsMain::ChangePlayData` (this, `SelectingMSData`, table data,
displayDifficulty) runs whenever the jacket panel shows a song (moved to, a style change, back from
the setup window) and gives the song (`SelectingMSData::get_MusicID`, `ID::get_Value`), its style
(`get_PlayStyle`) and the difficulty shown, which is Ultimate where the selected Supreme does not
exist; the title comes from the game's own `LocalizeHelper.GetMusicName` (static; the cache the song
list fills), called once per song. `DifficultyListBehaviour::SetDifficulty` (this, difficulty, ...)
catches difficulty changes when `this` is the panel's `_difficultyList` (+0xe0, checked by a row
inside the panel's `SetDifficulty`); that class serves other screens too.
`MusicSelectJacketPartsMain::End` ends it. Multi Battle's song select (a `MusicSelectMainBase` too)
has the same panel. Series Quest plays are scored as Music Stages' are (`MSSave.Save` calls
`PlayStyleRecord.UpdateNewRecord` for them, and `get_needUpdateBestScore` has no mode check), so the
quest map feeds the selection too, through a third site table:
`SeriesQuestSelectStageInfoPartsMain::UpdateStageInfo` (this, squareData, resourceData) runs when
the cursor reaches a stage; `SquareData::get_MusicData` (null on stages without a song) and
`MusicTable.Data::get_MusicID` give the song, and the static helpers
`SeriesQuestSelectMain.<onOpenSetupWindow>g__getMSDifficulty|68_0(squareData)` and
`g__getMSPlayStyle|68_1()` the difficulty and style the setup window starts at (the last ones used;
Ultimate for a Supreme the song does not have). The setup window's events go to
`<>c__DisplayClass68_0::<onOpenSetupWindow>g__onExecutedSetupWindow|2` (this, event): type (+0x14) 7
picks the difficulty (+0x18), 8 the style (+0x1c). `SeriesQuestSelectStageInfoPartsMain::End` ends
it. The hooks hand the selection to `runtime_tffscores_song_select` (a copy under the module's
mutex); F7 calls `runtime_tffscores_board_selected` from the overlay's thread, which hands the
overlay its loading state, starts the thread if no token started it, and queues the fetch (a newer
press replaces one not fetched yet). A selection that moves (another song, difficulty or style, or
none) closes the open board (`theatrhythm_gpu_leaderboard_close`). With no song selected (any other
screen) it returns 0 and F7 does nothing: the overlay lets the key go, with no board and no notice.
The fork's in-game browser login (F9) is not ported: the setup logs in instead. Nothing is retried:
a failure logs the status and reply and shows one notice per session. What the player reads depends
on the HTTP status (`upload_trouble` for that notice, `board_trouble` for F7, which gets it with the
status in `TheatrhythmBoard.problem` and `.status`): no answer (-1), 401/403 (sign in again; for a
board without a token, sign in), 404 (no board for the song), 413 (upload too large), 429 (too many
requests), 5xx (the site's trouble), 3xx (a redirect, never followed), another 4xx (refused), and a
2xx board reply that is not a JSON array.

The token never reaches the log: the log says only whether one is set, server replies are logged
through `log_text`, which replaces the token if a reply echoes it, and the transport builds the
header itself (`tests/test_tffscores.c` runs whole uploads against a stand-in `runtime_http` and
checks the captured log). `THEATRHYTHM_TFFSCORES_URL` points the game at another server for tests:
`https://`, or `http://` on 127.0.0.1 or localhost only.

`src/runtime_http.c` is the transport: WinHTTP on Windows (a system DLL), and on Linux the system's
libcurl, loaded with `dlopen` (`libcurl.so.4`, then Debian's `libcurl-gnutls.so.4`) and called by its
stable ABI, so building needs no curl headers and the tarball ships no TLS library; without libcurl a
request fails with that reason. Redirects are never followed, so the token is sent only to the
address asked for.

The token is the game's, from TFFScores' login: `/api/game/*` answers 401 "Invalid or expired game
auth token" to the personal API token of the site's Settings, Integrations. The setup's **Sign
in...** (`setup/login.cpp`, `setup::browser_login`) gets it the way limen123's fork did, from the
setup instead of the game: it listens on 127.0.0.1:48231 (`kLoginPort`, the port the site is known
to take) only while it waits (3 minutes at most, or until Cancel), opens
`https://tffscores.com/auth/game-authorize?port=48231&state=<16 random bytes in hex>` in the default
browser, and takes only `GET /callback?token=..&username=..&user_id=..&state=..` whose state is its
own (`parse_login_callback`); anything else gets a 400 page and the wait goes on. After the login
the port still answers for 3 s (`kAfterLogin`, for the browser's follow-up requests), and each
connection closes only after the browser has read the answer (`finish`). The page opens in a 520x720
window without tabs or address bar (`setup::open_app_window`: Chromium's `--app=` and
`--window-size=`) when the default browser is Chromium-based (`app_window_browser`: Edge, Chrome,
Chromium, Brave, Vivaldi; on Windows the exe of the https ProgId's open command in HKCU's
`UserChoiceLatest` or `UserChoice`, on Linux `xdg-settings get default-web-browser` and its command
in `PATH`), in the browser's own profile so a login there holds; else in a tab (`ShellExecuteW`,
`SDL_OpenURL`). The 200 page closes its window after 1.5 s (`window.close()`, which a tab may
refuse). While it waits, the button reads Sign in again and opens the same page once more (the
site's own sign-in lands on its home page, not back on the game's), and Sign out reads Cancel. The
window never shows the token, only "Connected as" the name that came with it (kept on the token
file's second line, which the game does not read; nothing while logged out, where Sign in... is the
prompt and Sign out is greyed); Sign out drops it, and Install writes what the row shows
(`setup::Options::tffscores_token`). The Linux terminal, with no browser to open, takes a pasted
token without echo. There is no command-line flag or environment variable for it, so it never lands
in shell history. `setup::write_token` writes `tffscores_token.txt` through `write_text`'s temporary
file (created owner-only on Linux) or removes it when there is no login; `setup::clean_token` trims
a paste and refuses anything that cannot be a token (`tests/test_setup_token.cpp`, which also logs
in through a loopback "browser" that sends a stray request and a forged state first). The install
log says only that the token was written or removed.

## Cloud save sync

Cloud save sync (`src/cloud_sync.c`, `src/cloud_save.c`) is host code of the launcher, not the game:
`launch.c` runs it in the watching process (the crash watch's parent; on Linux a terminal start
forks one too when sync is on), `cloud_sync_before` before it starts the game and `cloud_sync_after`
once the game (and any restart of it) has ended. The game itself never syncs, never waits for it and
never listens. It is on when `tffscores_cloud_sync=1` (the save folder's settings.ini, or the
release folder's while the save folder has none; `THEATRHYTHM_TFFSCORES_CLOUD_SYNC` overrides) and
`tffscores_token.txt` holds a token; the setup's checkbox writes the key and is greyed without a
sign-in. Windows starts with a console (`--console`, or redirected output like `run.py`'s) have no
watching process and don't sync; `run.py` never goes through the launcher.

tffscores.com keeps the musicBackup.inf of each `submit-score` as the cloud copy's (a download
before any cloud upload holds only `music_backup_b64`). So a cloud copy without all three save files
is not a save (`cloud_set_complete`): it is never restored (the game starts a new save without
backup.inf) nor taken for a change made elsewhere, though its score count still guards an upload.
And `runtime_tffscores.c` notes the SHA-256 of each musicBackup.inf the site took in
`<save>/cloud-sync/sent.txt` (`cloud_note_sent`, the newest 32, only when `cloud-sync/` exists:
`cloud_sync_setup` makes it); a cloud copy that differs from the last sync only by a noted
musicBackup.inf did not change elsewhere (`cloud_changed`).

It moves the progress files only (`cloud_files`):
`savedata/1/CUSA32853/SaveData/{backup,musicBackup,proficaBackup}.inf` and `judgements.dat`, as the
form fields `file_backup`, `file_music_backup`, `file_profica_backup` and `file_judgements_backup`
of a multipart `POST /api/game/cloud-save/upload` (with `title_id=CUSA32853`), and back as the
`*_b64` members of `GET /api/game/cloud-save/download?title_id=CUSA32853` (404: none), as limen123's
fork does. A file that is missing is not sent; nothing ever deletes on the server.
`cloud_check_file` reads a save file as the game wrote it (u32 length; salt and IV interleaved in
the first 32 bytes; AES-128-CBC, PKCS#7, key PBKDF2-HMAC-SHA1 of the game's password, 1000 rounds;
raw Deflate, stb_image's inflater; MessagePack to the last byte), and counts musicBackup.inf's
scores (PlayStyleRecordDictionary arrays with a high score above 0) and its newest score date
(element 1, a MessagePack timestamp). The format has no checksum: a damaged IV changes only the
first block and may still read; a damaged salt, length or ciphertext does not. judgements.dat must
be version 2 with whole entries (limen123's fork writes version 1, which is left out of a download).
PBKDF2 and AES are in the file and SHA-1 and SHA-256 in `src/runtime_host.c` (`host.h`, with
`runtime_make_dirs` and `runtime_read_file`, which the runtime shares): no library the release
doesn't ship.

`<save>/cloud-sync/state.txt` records the last sync: each file's size and SHA-256 as both sides had
them, the device and time, and `keep_local_over` (the digest of a cloud copy the player chose to
replace with this PC's, so the upload after the game doesn't ask again). `cloud_decide_before` and
`cloud_decide_after` compare this PC's files, the cloud copy and that record, and the newer copy
wins without a question, as Steam Cloud does: equal copies only update the record; a cloud copy
unchanged since the last sync is never downloaded; only the cloud copy changed downloads it
(`CLOUD_DOWNLOAD`); both changed compares `CloudSet.changed`, this PC's newest file time against the
download's `updated_at` (`cloud_iso_time`), and the later one wins (`CLOUD_DOWNLOAD`, or
`CLOUD_KEEP_NEWER`: it goes up after the game). A cloud copy whose musicBackup.inf this PC's own
score upload sent (`sent.txt`) has this PC's upload as its `updated_at`, so this PC's counts as the
newer. The player is asked only when this PC has no save and the cloud has one, when there is no
record on this PC and they differ, when both changed and a time is missing or the two are within
`CLOUD_CLOCK_SLACK` (5 minutes; then: this PC's, tffscores.com's, or later: nothing goes either way
that time), and when the newer copy has fewer scores (`CLOUD_ASK_FEWER` before a download,
`CLOUD_UP_ASK_FEWER` before an upload; another device's score uploads can make a complete cloud copy
with few scores). A restore that fails holds the upload after that game (`deferred`), so the older
save cannot replace the newer one. After the game: unchanged since the last sync sends nothing; each
file is checked first; the cloud copy is fetched again; one that changed elsewhere before this PC's
last change is replaced (`CLOUD_UP_SEND_OVER`; every upload first writes the copy it replaces to
`cloud-sync/backups/<time>-tffscores.com`), one that changed after it is left for the next start to
download (`CLOUD_UP_LATER`). Offline or a failed upload changes nothing, so the next game's end
sends it. Enter, Escape and closing a question all take the answer that replaces nothing. The
questions are SDL message boxes (on Linux from a child process of their own, so the game's fork
shares no display connection with them). On Windows they are task dialogs (common controls 6, for
buttons that fit their labels). Their text keeps to short lines (a test checks 80 characters), since
the box is as wide as its longest line. While it talks to tffscores.com, a notice says so ("Checking
tffscores.com for the latest save...", "Syncing your save with tffscores.com..."), shown only past
400 ms: a plain window on a thread of its own on Windows, `zenity --progress --pulsate` (none
without zenity) on Linux; a question takes it away first.

A restore writes the download to `cloud-sync/incoming`, reads each file back and checks it, copies
the save data (SaveData, SaveData.sce_sys, SaveData.sce_backup, judgements.dat) to
`cloud-sync/backups/<time>` (the newest five of each kind are kept, and never the one just made),
writes `cloud-sync/restore.txt`, then replaces each file by a rename (`MoveFileEx` on Windows), the
game's own SaveData.sce_backup/data copy too, and writes a `param.bin` when the save had none;
`restore.txt` goes last, and a start that finds it finishes the swap from `incoming`. A file the
cloud copy lacks stays as it is. Everything goes to stdout and `<save>/log/cloud-sync.log` (started
over past 256 KB), through `runtime_tffscores_redact` for server replies: never the token.
`tests/test_cloud_sync.c` covers the crypto (FIPS-197, RFC 6070 vectors), the check on made-up
saves, the record, the decisions, and whole syncs against a stand-in server and player.

## Save files

The game's saves (`backup.inf`, `musicBackup.inf`, `proficaBackup.inf` in
`<save>/savedata/1/CUSA32853/SaveData/`; the runner's `SaveData.sce_backup/` holds the copy it makes on
unmount) are written by `Gummi.Backup.BackupCryptography` and read the same way on every platform:

- a little-endian u32 length, then the block: bytes 0-8 are salt[0:8], 8-16 iv[8:16], 16-24 iv[0:8],
  24-32 salt[8:16], and the rest is AES-128-CBC with PKCS7 padding;
- the key is `Rfc2898DeriveBytes(password, salt)`: PBKDF2-HMAC-SHA1, 1000 rounds, 16 bytes, with the
  password literal its callers pass when they have none;
- the plaintext is raw Deflate around MessagePack. Maps have string keys (MessagePack-CSharp's
  generated formatters) except the positional records: `MusicInfo.PlayStyleRecord` (high score, date,
  best rank, max chain, best clear mark, critical bar zones, play, clear and full chain counts, max
  damage), `SummonStoneInfo.SummonStoneData` and `ProficaInfo.MyProficaData`.

## Layout

| Path | What it is |
|---|---|
| `src/` | Loader (`probe.c`), launcher (`launch.c`) and the HLE runtime (`runtime_*.c`) |
| `gpu/` | shadPS4 video core, the shim and overlay around it, CMake build |
| `scripts/` | Image preparation and linking (Python) |
| `setup/` | `theatrhythm-setup.exe`, which sets up a release folder from a player's dump |
| `tools/dlcmaker/` | Custom song packs: the DLC maker (`core/`; its window and command line in `app/`); see its README |
| `packaging/windows/` | Manifest, resources and icon of the game exe; `diagnose/`, the debug package's glitch kit |
| `assets/button_icons/` | Xbox, Switch and keyboard icon sheets (PNG, and the game's texture format from `tools/encode_button_icons.py`) |
| `assets/controller_pad/` | Xbox and Switch pads for the Live Info controller (PNG of the two base sprites, and their atlas blocks from `tools/encode_controller_pad.py`) |
| `assets/config_icon/` | Display Settings and Cheats icons for the Options menu (PNG patches, and their atlas blocks from `tools/encode_config_icon.py`) |
| `tools/` | `package.py` (the release), `customcharts_example.py` (an example song for the `CustomCharts` folder), `name_imports.py` (names NIDs), `got_import.py` (names a GOT slot), `game_code.py` (the patched game code in each dump), Frida and IL2CPP tracing helpers |
| `tests/` | Python tests (`cd tests; python -m unittest`) and C/C++ test targets (`gpu/CMakeLists.txt`) |
| `docs/` | This guide and [building.md](building.md) |
