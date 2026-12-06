<p align="center">
  <img src="packaging/windows/theatrhythm-fbl.ico" alt="" width="128">
</p>

<h1 align="center">Theatrhythm Final Bar Line on PC</h1>

<p align="center">
  An unofficial native PC runner for the PS4 version of <b>Theatrhythm Final Bar Line</b>.<br>
  <a href="https://github.com/YAPhoa/theatrhythm-fbl-pc/releases/latest"><b>Download the latest release</b></a> ·
  <a href="https://ko-fi.com/yohialfredo">Support me on Ko-fi</a>
</p>

It runs the game's own code natively on Windows and Linux, with a Vulkan renderer, keyboard and
gamepad controls, and display settings of its own. **No game files are included:** you need a decrypted
dump of your own copy of the game (PS4, version 1.00).

## Features

- **PC display settings:** windowed, borderless or fullscreen, at your desktop's resolution.
- **Keyboard and controller:** Xbox-style mapping for controllers, with the game's button hints
  and its Live Info controller redrawn for keyboard, Xbox and Switch. DualSense works too.
- **Easy setup:** point the installer at your dump, and it can add a desktop shortcut (on Linux,
  an application menu entry).
- **Trophy cards:** earned trophies show their icon (1.04+ dumps) and name in your game language.
- **Cheats (optional):** Options > Cheats can unlock all music in Music Stages, without changing
  your save, skip the opening movie, and turn the Switch A/B swap off.
- **Custom songs:** [dlcmaker](tools/dlcmaker/README.md) turns your own music, charts and art into
  add-on packs that show up in Music Stages next to the game's DLC, on battle, event or field stages.
  It's a separate download on the releases page: `theatrhythm-dlcmaker.exe` (Windows) or
  `theatrhythm-dlcmaker.AppImage` (Linux). Songs can also go in a
  [CustomCharts folder](#custom-songs-from-a-folder) as they are, with Beginner and Chaos charts.
- **Timing records:** after each scored song, the results' third page (Triangle twice) shows when
  you hit every note, early or late, with your average and spread.
- **TFFScores (optional):** sign in to [tffscores.com](https://tffscores.com) from the setup, and each
  new best goes to your profile there as you play. F7 shows a song's leaderboard, no sign-in
  needed. Optionally, your save syncs with tffscores.com before and after each game, so another PC
  can carry on from it.

## Supported languages

The game asks which language to use on first boot and offers six. English is the one played most
with this runner so far.

- ✅ English
- ✅ Japanese
- ✅ French
- ✅ German
- ✅ Italian
- ✅ Spanish
- ✅ Korean, Chinese (Traditional) and Chinese (Simplified), available via the in-game options

The game's data has Korean and Chinese text, graphics and fonts too, but the release this runner
targets (CUSA32853, built for the West) leaves them out of its language picker. The runner adds
them in the game: in **Options > Language & Menu Volume**, press left or right on **Language** to
step through all nine. The choice is saved with your game. Pressing the row still opens the game's
own picker of six. These three have been checked less than the others: the menus and the tutorial
display fully.

## Download

From the [latest release](https://github.com/YAPhoa/theatrhythm-fbl-pc/releases/latest):

- **Windows:** `theatrhythm-fbl-pc-<version>-windows-x64.zip`
- **Linux:** `theatrhythm-fbl-pc-<version>-linux-x64.tar.gz`
- Optional: the DLC maker, a single file to put in the game's folder (`theatrhythm-dlcmaker.exe`,
  or `theatrhythm-dlcmaker.AppImage` on Linux).

Releases up to v1.0.5b name them `theatrhythm-fbl-pc-<version>.zip` and
`theatrhythm-fbl-pc-<version>-linux.tar.gz`.

## Requirements

- **Windows:** Windows 10 or 11, 64-bit. Python and other tools come with the release: you don't
  need to install anything else.
- **Linux:** x86-64 with glibc 2.39 or newer (SteamOS 3.7, Ubuntu 24.04, Debian 13, Fedora 40 or
  newer, Arch) and Python 3.10 or newer (`python3`, which most distributions have) for the setup.
- A CPU with AVX
- A GPU with Vulkan 1.3 and an up-to-date driver (on Linux, Mesa or the NVIDIA driver)
- A decrypted dump of your own copy of the game: the folder with `eboot.bin`, `sce_module`,
  `sce_sys` and `Media`

### Tested on

| Part | Model |
|---|---|
| CPU | AMD Ryzen 7 9800X3D |
| GPU | NVIDIA GeForce RTX 5080 |
| RAM | 64 GB |
| OS | Windows 11 Pro |

That's far more than the game needs. It was made for a PS4, and the runner adds little on top, so
a much more modest PC should play it fine: any reasonably recent CPU with AVX and a GPU with a
current Vulkan 1.3 driver. Lower-end machines haven't been tested yet, so if yours works (or
doesn't), please say so in an [issue](https://github.com/YAPhoa/theatrhythm-fbl-pc/issues).

The Linux version is new: it has been run on Ubuntu 24.04 in WSL (software rendering, from setup
to the game's first screen) and checked on Ubuntu, Debian, Fedora and Arch, but not yet played on a
Linux PC with its own GPU or on a Steam Deck. If you try it there, please report how it goes.

## Install and play

1. Unzip the release anywhere, for example `C:\Games\Theatrhythm`.
2. Run `theatrhythm-setup.exe`.
3. Choose your **game folder** (the dump) and a **save folder** (by default `save` inside the
   release folder), then press **Install**. Setup prepares the game from your dump in a few
   seconds and offers a desktop shortcut. Your dump is only read, never changed.
   Optionally click **Sign in...** under **TFFScores (Optional)** to send new bests to tffscores.com
   (see [TFFScores](#tffscores-online-scores)); left empty, no scores go online.
4. Press **Play Game**. Later, start `theatrhythm-fbl.exe` or the shortcut (started before setup,
   it opens setup).

Run `theatrhythm-setup.exe` again any time to change the game or save folder. It offers to copy your
saves when the save folder moves.

To go straight to the title screen (no Final Fantasy 35th anniversary, Square Enix and indieszero
logos, no opening movie), turn **Skip opening movie** on in the game's **Options > Cheats**; it
applies from the next start. With the logos and the movie on, any button skips a logo, and
**Options** skips the movie once you have watched it through one time.

**DLC you already keep elsewhere**, for example for shadPS4, doesn't need a second copy: choose that
folder as the **extra DLC folder** in setup (optional, or `--dlc <folder>` on the command line).
shadPS4's own `addcont` folder works as it is, with its `CUSA32853` folder inside, and so does the
game folder itself when you keep the DLC folders inside the dump, or a folder of DLC dumps under
their own names. The game reads DLC from there as well as from `addcont` in your save folder, and
never writes to it. If the same DLC is in both, the save folder's copy is used. Custom songs from
dlcmaker still go into the save folder's `addcont`.

### On Linux

1. Extract the release anywhere you can write, for example `~/Games/Theatrhythm`:
   `tar -xzf theatrhythm-fbl-pc-<version>-linux-x64.tar.gz -C ~/Games`
2. Run `theatrhythm-setup` (from your file manager or `./theatrhythm-setup`). It opens the same
   window as on Windows. With no display (e.g. over SSH) it asks in the terminal instead, and it
   also takes `--game <dump> [--save <folder>]` on the command line.
3. Pick your **game folder** (the dump), keep or change the **save folder**, then press
   **Install**. Setup prepares the game in a few
   seconds and offers an entry in your application menu.
4. Press **Play Game**, or later start the game from the menu entry or with `./theatrhythm-fbl`.

On a Steam Deck, do this in Desktop Mode; then *Add a Non-Steam Game* in Steam lists the menu entry.
Shader caches are kept in `~/.cache/theatrhythm-fbl`.

### Updating

Unzip (on Linux, extract) the new release over the old folder and start the game as usual: there is
nothing else to do. The first start of a new release prepares the game again from your dump, in a
few seconds and without asking, and then plays. The same happens when your dump changes (for
example when you update it to 1.04), and with launchers that install updates for you. Your folders,
saves and settings are kept. If the game folder you chose is gone, the setup opens instead.

Setup also remembers your folders outside the release, in `%APPDATA%\Theatrhythm Final Bar Line\paths.ini`
(Linux: `~/.config/theatrhythm-fbl/paths.ini`). A release unzipped into a new folder starts from
them, so starting the game there sets it up too. To use another save folder without running setup,
set the environment variable `THEATRHYTHM_SAVE_DIR` to it; it wins over the one setup chose.

## Adding DLC

The game's own DLC works from a decrypted dump of DLC you own. Each add-on is one folder in
`addcont` inside your save folder:

```
<save folder>/
  addcont/
    <label>/
      dlcparam.json
      catalog.json
      ...
```

1. Close the game.
2. Make a folder `addcont` in your save folder (the one you chose in setup; by default `save` inside
   the release folder).
3. Copy each DLC into it as a folder of its own, with `dlcparam.json` directly inside. Name the
   folder after the DLC's label, the part of its content ID after the last `-`. Any name of up to
   16 characters works. A dumped DLC with its `sce_sys/param.sfo` can keep its dump folder's name
   (for example its whole content ID): the game reads the label from that file. A game or update
   dump put here by mistake is skipped.
4. Start the game: it finds the DLC at boot.

To remove a DLC, delete its folder. Custom song packs from [dlcmaker](tools/dlcmaker/README.md) go in
the same place (its **Install** puts them there). Setup copies only your saves when the save folder
moves, so move `addcont` yourself.

## Custom songs from a folder

Besides dlcmaker packs, the game plays songs straight from a `CustomCharts` folder in your save
folder, with no packing step. This is [limen123](https://github.com/limen123)'s custom chart loader
from their fork. Each song is a folder of its own:

```
<save folder>/
  CustomCharts/
    CustomCharts.png        (optional: the series picture)
    <song>/
      song.json
      audio.wav             (48 kHz, 16-bit, stereo)
      jacket.png            (optional, PNG or JPEG)
      basic.bin, ...        (charts in the game's TriggerFile format)
```

The songs show up in Music Stages under a **Custom Charts** series. Besides the game's four
difficulties, a song can have a **Beginner** chart (shown in green) and a **Chaos** chart (grey).
Custom stages use a plain background, with no battle waves.

`python tools/customcharts_example.py <save folder>/CustomCharts` (in the source tree) writes an
example song made for this project, a 40-second tone with all four charts, and its first lines
describe `song.json`.

Custom songs stay off tffscores.com: nothing is uploaded for them, F7 shows no leaderboard, and
their best timing runs are not kept. Their scores are kept in
`customRecords.dat` in your save folder, apart from the game's own save. Setup doesn't copy
`CustomCharts` or `customRecords.dat` when the save folder moves, so move them yourself. Charts
with limen123's slide-hold notes play them as plain holds.

## TFFScores (online scores)

[TFFScores](https://tffscores.com) is the community score tracker for Theatrhythm Final Bar Line.
Once you sign in from the setup, the game sends each new best there as you play. It's off until you
do; looking at leaderboards needs no sign-in.

1. Run the setup and click **Sign in...** under **TFFScores (Optional)**. Your browser opens
   tffscores.com: sign in there if it asks, and authorize the game. The browser then says you can
   close it, and the setup says **Connected as** your name. If the site shows its home page after
   you sign in instead, click **Sign in again** (the same button) and authorize the game.

   On Chromium-based browsers the page opens in a small window using your browser profile; others
   open a tab.
2. Click **Install** to save your account.

The login is a token in `tffscores_token.txt` in your save folder, kept apart from `settings.ini` so
you can still attach `settings.ini` to a bug report. Treat the file like a password: anyone with it
can send scores as you. If the site stops taking it (a note in the game says so), sign in again. On
Linux without a display, setup asks you to paste a token.

What gets sent: after a song played for score (not practice, auto play, a replay or the tutorial)
that sets a new best score or a new best damage, the game sends your score file (`musicBackup.inf`,
the same file Settings, **Upload Scores** takes on the site), the song, difficulty and play style,
and a picture of the results screen as proof. A song without a new best sends nothing. The upload
runs in the background: the game never waits for it. A note in the corner says when it went
through; if it fails, one note says why (no connection, a sign-in the site no longer takes, too many
uploads, the site's own trouble) and the score stays on your PC. Upload `musicBackup.inf` by hand on
the site to catch up.

**F7** shows a song's TFFScores leaderboard (its top 15). On song select (Music Stages and Multi
Battle), it's the song, difficulty and play style you have selected, fetched when you press F7; on
the Series Quest map, it's the song of the stage the cursor is on, at the difficulty and play style
its setup window picks. This works without signing in, as the leaderboards are public, and nothing
is sent until you press it. Moving to another song, difficulty or play style, or off the screen,
closes it; press F7 again for the new one, or to close it. Anywhere else F7 does nothing. When a
leaderboard can't be shown, F7 says why: no answer from the site, a song TFFScores has no
leaderboard for, too many requests (try again in a minute), or trouble on the site's side.

On the results screen, **Triangle** (Y on an Xbox pad) shows the game's details as before, and
Triangle again turns to a third page in the same windows: the song's TFFScores leaderboard
(difficulty and play style as played) in the Rhythmia window, five players at a time with their
score, clear mark and damage (Up and Down scroll it), and the timing graph of the run you just played
in the Character Stats window, with its early and late counts, average and spread. Triangle once more
closes the details. The leaderboard needs no sign-in either; it's fetched when you open the page,
unless it already came with your upload. After practice or auto play the page has no timing and no
leaderboard. The best-scoring run of each song, difficulty and play style is kept in
`judgements.dat` in your save folder, apart from the game's save.

To stop, click **Sign out** in the setup and then **Install**, or delete `tffscores_token.txt` (or
empty it). The game's log only says whether you're signed in, never the token itself.
On Linux the upload uses the system's libcurl (`libcurl.so.4`), which nearly every distribution has;
without it the log says so and nothing is sent.

### Cloud save sync

Once you're signed in, tick **Sync save data from tffscores.com** under **TFFScores (Optional)** and
click **Install**. It's off until you do, and it can't be ticked while you're signed out. From then
on, the game's launcher checks tffscores.com for the latest save before the game starts, and sends
your save after the game closes, never while you play. The newer save wins, as with Steam Cloud:

- **Before the game:** "Checking tffscores.com for the latest save..." shows while it looks (only
  if that takes a moment). If the copy on tffscores.com is newer (you played on another PC), it
  replaces this PC's save before the game starts, without a question.
- **After the game:** if your save changed, it goes up as one set: the game's three save files
  (`backup.inf`, `musicBackup.inf`, `proficaBackup.inf`) and your timing records (`judgements.dat`).
  Nothing else: no settings, logs, pictures or your sign-in. Each save file is checked first (it
  must read as a save), and a damaged one is never sent.
- **Which is newer:** the one that changed since the last sync. If both did (you played on two PCs
  without syncing in between), the one that changed last: your save's time on this PC against the
  time tffscores.com got its copy.
- **When it asks:** only when this PC has no save (download tffscores.com's?), when this PC has
  never synced and the two saves differ (which one to keep), when both changed and it can't tell
  which last (no time from tffscores.com, or the two are less than five minutes apart), and when
  the newer save has fewer scores than the other one, before a download or an upload.
- **Backups:** before a download replaces your save, the launcher backs up the save folder's save
  data to `cloud-sync/backups/<date-time>` in your save folder; before an upload replaces the copy
  on tffscores.com, it backs that copy up to `cloud-sync/backups/<date-time>-tffscores.com`
  (the five newest of each kind are kept). To go back, copy a backup's files into your save folder.
  The download is checked first, and the files are put in place one at a time; if the PC stops
  halfway, the next start finishes the job.
- Offline, or if the site doesn't answer, the game starts as usual and your save goes up after a
  later game. Nothing is ever deleted on tffscores.com.

Delete `cloud-sync/state.txt` in your save folder to have the next start compare both copies afresh;
the log is `log/cloud-sync.log`.

The sync runs when you start the game the usual way: from its shortcut, its exe, the setup's
**Play Game** or a launcher, and on Linux from a terminal too. On Windows, a start with `--console`
doesn't sync.

## Settings

Your settings are in `settings.ini` in your save folder, so they move with your saves. It holds
every option with a comment explaining it (see [settings.example.ini](settings.example.ini)). Setup
writes a default `settings.ini` next to the game, and the game copies it into a save folder that has
none when it starts. From then on the game reads and writes only the save folder's file: edit that
one.

To show your own names on trophy cards, list them in `trophy_names.txt` in your save folder, one
`15=Name` per line. Japanese, Korean and Chinese names use your system's font: built into Windows,
Noto Sans CJK on Linux.

In the game, **Options > Display Settings** (an extra button below Streaming Rules) changes the
window mode, resolution, vsync, frame rate limit and render resolution: left and right (arrow keys,
d-pad) step each one, and Cross steps window mode and resolution too. Changes apply at once and
are saved to `settings.ini` in your save folder when you leave the page. Resolution is the window's
size when windowed and the screen mode in fullscreen; borderless always covers the screen at the
desktop resolution, so the page shows "Desktop" there. The monitor, frames queued, anisotropic
filtering and the advanced choices below are set in `settings.ini`.

**Render resolution** is 4K by default (`render_resolution=4k` in `settings.ini`): the game renders at
3840x2160, as on a PS4 Pro, and the picture is filtered down to your screen (the desktop resolution,
as the game opens borderless by default), so it's sharper on any screen. On a weaker GPU set it to
1080p, as on a PS4: render resolution, not Resolution, is what changes the GPU load. It applies
on restart.

### Cheats

In the game, **Options > Cheats** (an extra button below Legal Info, next to Display Settings) has
three switches. They are saved to `settings.ini` in your save folder when you leave the page. The
first two apply the next time you start the game; the Switch A/B swap applies at once.

- **Unlock all music**: the game unlocks songs for Music Stages as you clear them in Series
  Quests. With this on, Music Stages and the Museum's Music Player list every song of the game from
  the start. Your save data is not affected: it keeps only the unlocks you earned, and scores you
  set on the other songs are saved like any score. Turn it off and the lists show your own unlocks
  again. It lists songs, nothing else: Music Stages itself still opens the way the game opens it
  (after your first Series Quest title), DLC songs still need their DLC, and quests, characters and
  collectables are untouched. In `settings.ini` it is `unlock_songs=1` below the `[cheats]` line.
- **Skip opening movie**: the game starts at the title screen, without the start-up logos and the
  opening movie. In `settings.ini` it is `skip_opening=1` below the `[cheats]` line; a
  `skip_opening` line from an older `settings.ini`, above that section, still counts until the
  section has one.
- **Switch A/B swap** (on by default): a Nintendo Switch controller confirms with A and goes back
  with B, as on a Switch. Turn it off and it confirms with B, its bottom button, like other pads. In
  `settings.ini` it is `switch_confirm_swap`.

### Advanced settings

The defaults are the steady ones: VSync on, one frame per refresh, no tearing. These change that
trade-off; set them in `settings.ini`.

| Setting | Values | What it does |
| --- | --- | --- |
| `vsync` | `1` (default), `0` | Off shows the newest finished frame at each refresh: less input delay, still no tearing. Some drivers (NVIDIA) hold it to twice the refresh rate. |
| `tearing` | `0` (default), `1` | With `vsync=0`, shows each frame the moment it is done (Vulkan Immediate). The least input delay and no frame rate ceiling, but the picture can tear. |
| `fps_limit` | `0` (default), `30`, `60`, `100`, `120`, `144`, `180`, `240`, `unlimited` | `0` follows the display: one frame per refresh (120 a second on a 120 Hz monitor). A number caps the frame rate (with `vsync=0`). `unlimited` removes the cap: hundreds of frames a second with `tearing=1`, so the GPU runs flat out. |
| `frames_queued` | `1` (default), `2`, `0` | Frames the CPU may prepare ahead of the GPU: 1 is the lowest latency, more can smooth out a slow GPU (`0` unbounded). |
| `anisotropy` | `0` (default), `2` to `16` | Sharper textures seen at an angle. Applies at the next start. |

**Uncapped** is `vsync=0`, `tearing=1` and `fps_limit=unlimited`. A middle ground is the same with
`fps_limit=240`: most of the latency gain, with the GPU far from flat out. On a monitor at 60 Hz you
still see 60 pictures a second; what you gain is input delay.

## Controls

The game sees one DualShock 4. Any gamepad works, mapped by button position: on an Xbox pad A B X Y
are Cross, Circle, Square, Triangle (on a Switch pad B A Y X); LB/RB are L1/R1, LT/RT are L2/R2,
Menu is Options and View clicks the touchpad. The keyboard and mouse work alongside a gamepad. In
rhythm play any button taps a trigger and either stick slides, so each hand gets a stick and taps:

| Keys | PS4 |
|---|---|
| W A S D / I J K L | left stick / right stick |
| numpad 8 4 6 2, and 7 9 1 3 | right stick, and its diagonals (`numpad_diagonals=0` turns 7 9 1 3 off) |
| arrow keys | d-pad (menus) |
| Space, Enter | Cross |
| Escape, Backspace, `;` | Circle |
| F / H | Square / Triangle |
| Q, Page Up / O, Page Down | L1 / R1 |
| E / U | L2 / R2 |
| X / M | L3 / R3 |
| Tab, P | Options |
| T | touchpad click |

**F4** asks "Exit the game?" in the game's own Yes/No window, with its sounds (No is selected
first; Circle, Esc and Start answer No too). During a song it pauses the song first, and No carries
on from the same moment after a 3-2-1 countdown. Yes closes the game, after any save in progress is
written. It doesn't open over another of the game's windows or during a scene change: a note says
so. Alt+F4 still closes the game at once.

**Esc** asks the same on the main menu and pauses a song (the pause menu has no back button: choose
Resume Song to go on); elsewhere it is Circle. Only the Escape key does this, not the other Circle
keys or a gamepad's B or Start. A pad's **View** (Create on a DualSense, − on a Switch pad) asks the
same on the main menu, and pressing it again answers No; elsewhere it clicks the touchpad.

**F7** shows the selected song's TFFScores leaderboard on song select and the Series Quest map, and
does nothing elsewhere (see [TFFScores](#tffscores-online-scores)).

Keys are physical positions, so they're the same on AZERTY or QWERTZ keyboards. To change them,
edit `key_map` and `pad_map` in `settings.ini`, e.g. `key_map=cross=G,cross=Mouse Left`: the first
mention of a button replaces its defaults, the next ones add more, and `=None` unbinds it.

On-screen button prompts follow the device you last used: PlayStation icons for a DualShock or
DualSense, Switch icons for a Nintendo pad, Xbox icons for other gamepads, and key names for the
keyboard. The controller on the Live Info panel and in the tutorial follows too: an Xbox pad for
other gamepads, the same pad with Switch letters for a Nintendo pad, the DualShock 4 otherwise. Set
`button_icons` in `settings.ini` to `ps4`, `xbox`, `switch` or `keyboard` to keep one set.

A Nintendo pad confirms with A and goes back with B, as on a Switch, while it is the device you last
used; other pads and the keyboard keep the bottom button and Space. When you switch devices, the
prompts already on screen change at the next screen. **Switch A/B swap** off in Options > Cheats
(`switch_confirm_swap=0` in `settings.ini`) makes a Nintendo pad confirm with its bottom button like
other pads; `menu_confirm_swap=1` makes every
device confirm with the right button.

## Issues and suggestions

Found a problem? [Open an issue](https://github.com/YAPhoa/theatrhythm-fbl-pc/issues) and attach
`theatrhythm.log` from the `log` folder in your save folder. Any suggestion, just open an issue too.
If the game closes by itself, it says so in a message and keeps that log as `crash-<date>-<time>.log`
in the same folder, so starting the game again does not lose it: attach that file. Every crash keeps
its own file; they are safe to delete once you no longer need them.
If the picture freezes, leave the game running for half a minute before you close it: after 20
seconds without a new frame it writes what every thread is doing to that log.

## Building from source

See [docs/building.md](docs/building.md) for the toolchain, building, tests and packaging, and
[docs/development.md](docs/development.md) for how the runner works and how to work on it. Every
push is built and tested by GitHub Actions, and tagging a version publishes a release.

## Credits and license

GPL-2.0-or-later, see [LICENSE](LICENSE). The loader, runtime and GPU shim are derived from
SpartanPort by Felipe Prado and contributors (GPL-2.0). The video core and parts of the runtime
follow [shadPS4](https://github.com/shadps4-emu/shadPS4). The timing records, the TFFScores login,
uploads, leaderboard and results page, the cloud save routes, the Switch button icons, Live Info pad
and Nintendo confirm button, and the `CustomCharts` loader come from
[limen123](https://github.com/limen123)'s fork,
[theatrhythm-fbl-pc-tffscores-integration](https://github.com/limen123/theatrhythm-fbl-pc-tffscores-integration).

Theatrhythm Final Bar Line is a trademark of Square Enix. This project is not affiliated with or
endorsed by Square Enix or Sony Interactive Entertainment.
