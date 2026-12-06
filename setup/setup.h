// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// The install itself, in the release folder the setup exe sits in (tools/package.py): prepares the game
// image from the player's dump with prepare/run.py, and writes paths.ini (the dump, the save folder and
// an optional extra DLC folder, read by src/launch.c). The dump is only ever read. Windows (main.cpp) and Linux (main_linux.cpp)
// share it.

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace setup {

// Why an install stopped; the text is meant for the user.
struct Error {
    std::wstring message;
};

struct Options {
    std::filesystem::path root; // the release folder: the game exe, prepare/, and what the setup adds
    std::filesystem::path game; // the dump folder or its eboot.bin
    std::filesystem::path save; // saves and the launch log (run.py's --user)
    std::optional<std::filesystem::path> copy_saves_from; // the old save folder, whose saves go to `save`
    // settings.ini tffscores_cloud_sync to write (cloud save sync, src/cloud_sync.c; it needs the token
    // too); unset keeps what is there
    std::optional<bool> cloud_sync;
    std::filesystem::path dlc; // optional: one more folder of DLC (e.g. shadPS4's addcont); empty for none
    // The TFFScores token for kTokenFile: empty removes it, unset keeps it. Never logged.
    std::optional<std::string> tffscores_token;
    std::string tffscores_user; // who logged in, kept with the token for the setup to show
};

// Token file in the save folder, apart from settings.ini (which players attach to bug reports). The
// token is its first line (all src/runtime_tffscores.c reads), who logged in the second.
constexpr wchar_t kTokenFile[] = L"tffscores_token.txt";

// The folders a release folder's paths.ini names.
struct Paths {
    std::filesystem::path game, save;
    std::filesystem::path dlc; // empty when paths.ini names none
};

// Save data in a save folder (what the runtime keeps there apart from the log).
constexpr const wchar_t* kSaveFolders[] = {L"savedata", L"download0"};

using Log = std::function<void(const std::wstring&)>;

#ifdef _WIN32
constexpr wchar_t kGameExe[] = L"theatrhythm-fbl.exe";
constexpr wchar_t kSetupExe[] = L"theatrhythm-setup.exe";
constexpr wchar_t kShortcutName[] = L"Theatrhythm Final Bar Line.lnk";
#else
constexpr wchar_t kGameExe[] = L"theatrhythm-fbl";
constexpr wchar_t kSetupExe[] = L"theatrhythm-setup";
// A desktop entry (freedesktop.org), in the application menu or on the Desktop.
constexpr wchar_t kShortcutName[] = L"theatrhythm-fbl.desktop";
#endif

// A path as text for the user and paths.ini, and text back as a path. Linux paths are UTF-8 bytes,
// which these convert without depending on the locale.
std::wstring text(const std::filesystem::path& p);
std::filesystem::path path_of(const std::wstring& s);
// UTF-8 to and from the wide text this setup uses.
std::wstring widen(std::string_view s);
std::string narrow(std::wstring_view s);

// The folder this exe is in.
std::filesystem::path exe_folder();
// The dump folder for a path to it or to its eboot.bin (absolute, normalized).
std::filesystem::path game_folder(const std::filesystem::path& path);
// What `root`/paths.ini names, if it names both folders.
std::optional<Paths> read_paths(const std::filesystem::path& root);
// The per-user copy of paths.ini that install() also writes: %APPDATA%\Theatrhythm Final Bar
// Line\paths.ini, or $XDG_CONFIG_HOME/theatrhythm-fbl/paths.ini (~/.config when unset); src/launch.c
// reads it when the release folder has none. Empty when %APPDATA% is unset.
std::filesystem::path user_paths_ini();
// read_paths(root), else the per-user copy: the folders to start from in a release just unpacked.
std::optional<Paths> remembered_paths(const std::filesystem::path& root);
// save/ in the release folder: a release is never zipped with one, so unpacking a newer release over
// the folder keeps the saves.
std::filesystem::path default_save();
// True when `root` is set up for its release: paths.ini names both folders and game/ was prepared
// for this release and this dump (src/prepared_stamp.h; what src/launch.c checks before it starts
// the game).
bool ready(const std::filesystem::path& root);
// True when `save` holds game saves (a savedata folder with something in it).
bool has_saves(const std::filesystem::path& save);
// settings.ini tffscores_cloud_sync as the launcher reads it (src/cloud_sync.c): from the save
// folder's file when there is one, else the release folder's; false when unset.
bool cloud_sync(const std::filesystem::path& root, const std::filesystem::path& save);
bool same_path(const std::filesystem::path& a, const std::filesystem::path& b);
// The token on `save`/kTokenFile's first line, trimmed ("" when there is none).
std::string read_token(const std::filesystem::path& save);
// Who logged in, from the line after it ("" when there is none).
std::string read_login_name(const std::filesystem::path& save);
// A typed or pasted token, trimmed of spaces, line ends and quotes. Throws Error when it cannot be
// one (a space or a byte outside printable ASCII inside it, or longer than 256 bytes).
std::string clean_token(std::string_view typed);
// Writes `token` and `name` (who logged in; control characters dropped, at most 64 bytes) to
// `save`/kTokenFile the way write_text does (only the owner may read it on Linux), or removes the
// file when `token` is empty. Throws Error.
void write_token(const std::filesystem::path& save, const std::string& token, const std::string& name = {});

// TFFScores' browser login (login.cpp). kLoginPort: the port the site accepts.
struct Login {
    std::string token, username;
};
constexpr int kLoginPort = 48231, kLoginSeconds = 180;
// The login a callback request carries ("GET /callback?token=..&username=..&state=.. HTTP/1.1"): only
// with `state` and a usable token; nullopt otherwise.
std::optional<Login> parse_login_callback(std::string_view request, std::string_view state);
// Listens on 127.0.0.1:`port`, has `open` show the site's login page (with a fresh random state) in the
// browser, and waits for its callback: nullopt when `cancel` is set or `seconds` pass first. Other
// requests are turned away. Throws Error when the port is taken (or what `open` throws).
std::optional<Login> browser_login(const std::function<void(const std::string& url)>& open,
                                   const std::atomic<bool>& cancel, int port = kLoginPort, int seconds = kLoginSeconds,
                                   const std::string& server = "https://tffscores.com");
// The Chromium browser a default browser's name is (its exe, "msedge.exe", or its .desktop file,
// "google-chrome.desktop"): "edge", "chrome", "chromium", "brave" or "vivaldi", "" for any other.
std::string app_window_browser(std::string_view name);
// Opens `url` in a small window of the default browser without tabs or address bar (Chromium's --app),
// in the browser's own profile so a login there holds. False when the default browser has no such
// window or does not start: the caller then opens the page the usual way.
bool open_app_window(const std::string& url);

// --- What the Windows and Linux setups (main.cpp, main_linux.cpp) show and ask alike ---------------

// The command line: --game, --save, --dlc/--no-dlc, --copy-saves, --cloud-sync/--no-cloud-sync and
// --shortcut (its value is the platform's to read).
struct CliArgs {
    std::wstring game, save, dlc, shortcut;
    bool copy_saves = false, no_dlc = false;
    std::optional<bool> cloud_sync;
};
// The arguments, or nullopt with `error` set to what to print (the usage, and why).
std::optional<CliArgs> parse_cli(const std::vector<std::wstring>& args, std::wstring& error);
// The install the command line asks for in the release folder `root`: the folders paths.ini (or its
// per-user copy) names stand for those not given. Throws Error.
Options cli_options(const std::filesystem::path& root, const CliArgs& args);
std::wstring usage();

// The old save folder to copy from when the save folder changes and only the old one has saves.
std::optional<std::filesystem::path> saves_to_move(const std::filesystem::path& root, const std::filesystem::path& save);
std::wstring copy_saves_question(const std::filesystem::path& from, const std::filesystem::path& to);

// What the window starts from: the last install's folders (paths.ini here, else the per-user copy),
// else no game folder and save/ here; settings.ini's choices and the save folder's sign-in as they are,
// since Install writes what the window shows; and the log's first line.
struct Choices {
    std::filesystem::path game, save, dlc;
    bool cloud_sync = false;
    std::string token, username;
    std::wstring first_line;
};
Choices current_choices(const std::filesystem::path& root);
// The install the window's boxes ask for (game, save and dlc as typed, trimmed). Throws Error with the
// message to show when the game or save box is empty or the token cannot be one.
Options window_options(const std::filesystem::path& root, const std::wstring& game, const std::wstring& save,
                       const std::wstring& dlc, bool cloud_sync, const std::string& token, const std::string& username);

// The TFFScores box for the sign-in state: `waiting` while a browser sign-in waits, `token` the one
// Install writes, `saved` the save folder's. Status and hint mark bold words with \x01.
struct LoginView {
    std::wstring status, hint, sign_in, sign_out;
    bool sign_in_shown, sign_out_enabled, sync_enabled; // sync: unticked and greyed without a sign-in
};
LoginView login_view(bool waiting, const std::string& token, const std::string& saved, const std::string& username);
std::wstring plain(std::wstring rich); // without the bold marks
// The log's lines for the sign-in: as it starts, once it ends (`error` empty when it was cancelled or
// timed out), and for Sign out.
extern const wchar_t kLoginStarted[], kSignedOut[];
std::wstring login_result(const std::optional<Login>& login, const std::wstring& error);

// Sets up opt.root, reporting each step through `log`. Throws Error. Returns the game exe's path.
std::filesystem::path install(const Options& opt, const Log& log);
// install() again from the folders paths.ini (or its per-user copy) names, keeping the settings:
// --patch, which src/launch.c runs when game/ is not prepared for this release and dump. Throws
// Error when the folder is not set up or a folder it names is gone.
std::filesystem::path patch(const std::filesystem::path& root, const Log& log);

// Writes a shortcut at `lnk` that starts `target` in its own folder. Throws Error.
void create_shortcut(const std::filesystem::path& target, const std::filesystem::path& lnk);
// The user's Desktop folder. Throws Error.
std::filesystem::path desktop_folder();
#ifndef _WIN32
// Where desktop entries go to show up in the application menu (and Steam's "Add a Non-Steam Game").
std::filesystem::path applications_folder();
#endif

} // namespace setup
