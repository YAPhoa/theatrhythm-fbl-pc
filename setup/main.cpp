// SPDX-License-Identifier: GPL-2.0-or-later
// theatrhythm-setup.exe: sets up the release folder it sits in (tools/package.py) from the player's
// Theatrhythm Final Bar Line dump, so the game starts from theatrhythm-fbl.exe or a desktop shortcut.
//
// With no arguments it opens a window: the game folder (the dump), the save folder, an optional extra
// DLC folder, an optional TFFScores sign-in and cloud sync (settings.ini tffscores_cloud_sync), Install and Exit; after an
// install it offers a desktop shortcut. theatrhythm-fbl.exe opens it when paths.ini is missing or
// names a game folder that is gone; run it again to change a folder.
// With --patch (theatrhythm-fbl.exe, when game\ isn't prepared for this release and this dump) it
// prepares game\ again from paths.ini's folders, without a window or questions: 0 when done.
// With other arguments it installs from the command line:
//
//     theatrhythm-setup.exe --game <dump or eboot.bin> [--save <folder>] [--copy-saves]
//                           [--dlc <folder>|--no-dlc] [--cloud-sync|--no-cloud-sync]
//                           [--shortcut <folder>|desktop]

#include "setup.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kTitle[] = L"Theatrhythm Final Bar Line setup";

// --- command line -------------------------------------------------------------------------------

// Writes to the standard handles a parent gave us, or else to the console of the shell we were started from.
class Console {
public:
    Console() {
        out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        err_ = GetStdHandle(STD_ERROR_HANDLE);
        if ((!out_ || !err_) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, 0, nullptr);
            if (!out_)
                out_ = con;
            if (!err_)
                err_ = con;
        }
    }
    void out(const std::wstring& s) const { write(out_, s + L"\n"); }
    // Something reads what is written: a parent's handles or a console.
    bool attached() const { return out_ && out_ != INVALID_HANDLE_VALUE; }
    void err(const std::wstring& s) const { write(err_, s + L"\n"); }

private:
    static void write(HANDLE h, const std::wstring& s) {
        if (!h || h == INVALID_HANDLE_VALUE)
            return;
        DWORD mode, n;
        if (GetConsoleMode(h, &mode)) {
            WriteConsoleW(h, s.data(), static_cast<DWORD>(s.size()), &n, nullptr);
            return;
        }
        int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        std::string u(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), u.data(), len, nullptr, nullptr);
        WriteFile(h, u.data(), static_cast<DWORD>(u.size()), &n, nullptr);
    }
    HANDLE out_ = nullptr;
    HANDLE err_ = nullptr;
};

int run_cli(const std::vector<std::wstring>& args) {
    Console con;
    std::wstring error;
    std::optional<setup::CliArgs> cli = setup::parse_cli(args, error);
    if (!cli) {
        con.err(error);
        return 2;
    }
    try {
        auto log = [&](const std::wstring& line) { con.out(line); };
        fs::path exe = setup::install(setup::cli_options(setup::exe_folder(), *cli), log);
        if (!cli->shortcut.empty()) {
            fs::path folder = cli->shortcut == L"desktop" ? setup::desktop_folder() : fs::path(cli->shortcut);
            fs::path lnk = folder / setup::kShortcutName;
            setup::create_shortcut(exe, lnk);
            con.out(L"shortcut " + lnk.wstring());
        }
        con.out(L"\nDone. Run " + exe.wstring());
        return 0;
    } catch (const setup::Error& e) {
        con.err(e.message);
        return 1;
    }
}

// --- --patch ------------------------------------------------------------------------------------

// theatrhythm-fbl.exe found game\ not prepared for this release or this dump: prepares it again from
// paths.ini's folders, without a window. Its lines go where the game's do; when nobody reads them (a
// start from Explorer), an error also shows in a message box. 0 when done.
int run_patch() {
    Console con;
    try {
        setup::patch(setup::exe_folder(), [&](const std::wstring& line) { con.out(line); });
        return 0;
    } catch (const setup::Error& e) {
        con.err(e.message);
        if (!con.attached())
            MessageBoxW(nullptr, e.message.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
}

// --- window -------------------------------------------------------------------------------------

enum : int {
    kGameEdit = 101,
    kGameBrowse,
    kSaveEdit,
    kSaveBrowse,
    kDlcEdit,
    kDlcBrowse,
    kLog,
    kPlay,
    kLogin,
    kLogout,
    kCloudSync,
};
enum : UINT {
    kMsgLog = WM_APP + 1, // lParam: std::wstring* line
    kMsgDone,             // wParam: 1 ok; lParam: std::wstring* exe path or error
    kMsgOpenUrl,          // lParam: std::wstring* the TFFScores login page, for the browser
    kMsgLogin,            // wParam: 1 logged in (lParam: setup::Login*), 0 not (lParam: std::wstring* error or empty)
};

struct Ui {
    HWND wnd = nullptr;
    HWND game = nullptr, save = nullptr, dlc = nullptr, log = nullptr, play = nullptr;
    HWND login_status = nullptr, login = nullptr, logout = nullptr, login_hint = nullptr, cloud_sync = nullptr;
    std::string token;                               // the TFFScores token Install writes; never shown
    std::string saved_token;                         // the one the save folder has (since the last Install)
    std::string username;                            // who signed in (the token file's second line)
    std::wstring status_rich, hint_rich;             // the TFFScores status and hint; \x01 toggles bold
    std::shared_ptr<std::atomic<bool>> login_cancel; // set while a browser login waits
    std::wstring login_url;                          // its page, for Sign in again
    std::vector<HWND> inputs; // disabled while installing (Play Game too, and until the folder is set up)
    HFONT font = nullptr, bold = nullptr;
    UINT dpi = 96;
    bool busy = false;
    fs::path root;
};
Ui ui;

int px(int v) {
    return MulDiv(v, static_cast<int>(ui.dpi), 96);
}

std::wstring text_of(HWND h) {
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(h)), L'\0');
    GetWindowTextW(h, s.data(), static_cast<int>(s.size()) + 1);
    size_t a = s.find_first_not_of(L" \t\""), b = s.find_last_not_of(L" \t\"");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

void append_log(const std::wstring& line) {
    int end = GetWindowTextLengthW(ui.log);
    SendMessageW(ui.log, EM_SETSEL, end, end);
    SendMessageW(ui.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>((line + L"\r\n").c_str()));
    // The scroll bar only once there is something to scroll to (the log keeps its last line in view).
    ShowScrollBar(ui.log, SB_VERT, SendMessageW(ui.log, EM_GETFIRSTVISIBLELINE, 0, 0) > 0);
}

// The TFFScores box for the sign-in state. Status and hint are owner-drawn (draw_rich) for their bold
// words; their plain text is the controls' own (screen readers).
void show_login() {
    const setup::LoginView v = setup::login_view(ui.login_cancel != nullptr, ui.token, ui.saved_token, ui.username);
    ui.status_rich = v.status;
    ui.hint_rich = v.hint;
    SetWindowTextW(ui.login_status, setup::plain(v.status).c_str());
    SetWindowTextW(ui.login_hint, setup::plain(v.hint).c_str());
    InvalidateRect(ui.login_status, nullptr, TRUE);
    InvalidateRect(ui.login_hint, nullptr, TRUE);
    SetWindowTextW(ui.login, v.sign_in.c_str());
    ShowWindow(ui.login, v.sign_in_shown ? SW_SHOW : SW_HIDE);
    SetWindowTextW(ui.logout, v.sign_out.c_str());
    EnableWindow(ui.logout, !ui.busy && v.sign_out_enabled);
    if (ui.token.empty())
        SendMessageW(ui.cloud_sync, BM_SETCHECK, BST_UNCHECKED, 0);
    EnableWindow(ui.cloud_sync, !ui.busy && v.sync_enabled);
}

// An owner-drawn label: `rich` (\x01 toggles bold) in `color`.
void draw_rich(const DRAWITEMSTRUCT& d, const std::wstring& rich, COLORREF color) {
    HDC dc = d.hDC;
    RECT r = d.rcItem;
    FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    int x = r.left;
    HGDIOBJ old_font = SelectObject(dc, ui.font);
    bool bold = false;
    for (size_t i = 0; i <= rich.size();) {
        size_t j = rich.find(L'\x01', i);
        if (j == std::wstring::npos)
            j = rich.size();
        const std::wstring part = rich.substr(i, j - i);
        SelectObject(dc, bold ? ui.bold : ui.font);
        RECT at = {x, r.top, r.right, r.bottom};
        DrawTextW(dc, part.c_str(), static_cast<int>(part.size()), &at,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SIZE size{};
        GetTextExtentPoint32W(dc, part.c_str(), static_cast<int>(part.size()), &size);
        x += size.cx;
        bold = !bold;
        i = j + 1;
    }
    SelectObject(dc, old_font);
}

void set_busy(bool busy) {
    ui.busy = busy;
    for (HWND h : ui.inputs)
        EnableWindow(h, !busy);
    EnableWindow(ui.play, !busy && setup::ready(ui.root));
    show_login();
}

// Starts the game as a double-click would (its own folder, no console), then closes the setup.
void play() {
    fs::path exe = ui.root / L"theatrhythm-fbl.exe";
    auto started = reinterpret_cast<INT_PTR>(
        ShellExecuteW(ui.wnd, L"open", exe.c_str(), nullptr, ui.root.c_str(), SW_SHOWNORMAL));
    if (started <= 32) {
        MessageBoxW(ui.wnd, (L"Cannot start " + exe.wstring()).c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    DestroyWindow(ui.wnd);
}

// The shell's folder picker, starting in the folder the field names when it exists.
void browse(HWND edit, const wchar_t* title) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
        return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetTitle(title);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    std::wstring current = text_of(edit);
    if (!current.empty()) {
        std::error_code ec;
        fs::path start = setup::game_folder(current);
        IShellItem* item = nullptr;
        if (fs::is_directory(start, ec) &&
            SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            dlg->SetFolder(item);
            item->Release();
        }
    }
    IShellItem* result = nullptr;
    if (SUCCEEDED(dlg->Show(ui.wnd)) && SUCCEEDED(dlg->GetResult(&result))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            SetWindowTextW(edit, path);
            CoTaskMemFree(path);
        }
        result->Release();
    }
    dlg->Release();
}

// The login page in a small window of the browser (open_app_window), else in a tab; when it cannot open,
// the login stops and the page is shown to copy.
void open_login(const std::wstring& url) {
    if (setup::open_app_window(setup::narrow(url)))
        return;
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(ui.wnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
        if (ui.login_cancel)
            ui.login_cancel->store(true);
        MessageBoxW(ui.wnd, (L"Cannot open the browser. Open this page yourself:\n\n" + url).c_str(), kTitle,
                    MB_OK | MB_ICONWARNING);
    }
}

// Sign in...: the browser opens tffscores.com's sign-in for the game, and its answer is the token Install
// keeps. Pressed again while it waits (Sign in again), it opens the same page once more: after the site's
// own sign-in it shows its home page instead.
void start_login() {
    if (ui.login_cancel) {
        if (!ui.login_url.empty())
            open_login(ui.login_url);
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    ui.login_cancel = cancel;
    show_login();
    append_log(setup::kLoginStarted);
    std::thread([cancel, wnd = ui.wnd] {
        try {
            auto open = [wnd](const std::string& url) {
                PostMessageW(wnd, kMsgOpenUrl, 0, reinterpret_cast<LPARAM>(new std::wstring(setup::widen(url))));
            };
            std::optional<setup::Login> login = setup::browser_login(open, *cancel);
            if (login)
                PostMessageW(wnd, kMsgLogin, 1, reinterpret_cast<LPARAM>(new setup::Login(std::move(*login))));
            else
                PostMessageW(wnd, kMsgLogin, 0, reinterpret_cast<LPARAM>(new std::wstring()));
        } catch (const setup::Error& e) {
            PostMessageW(wnd, kMsgLogin, 0, reinterpret_cast<LPARAM>(new std::wstring(e.message)));
        }
    }).detach();
}

void finish_login(bool ok, LPARAM lp) {
    ui.login_cancel.reset();
    ui.login_url.clear();
    std::optional<setup::Login> login;
    std::wstring error;
    if (ok) {
        std::unique_ptr<setup::Login> got(reinterpret_cast<setup::Login*>(lp));
        login = std::move(*got);
        ui.token = login->token;
        ui.username = login->username;
    } else {
        std::unique_ptr<std::wstring> got(reinterpret_cast<std::wstring*>(lp));
        error = std::move(*got);
    }
    show_login();
    append_log(setup::login_result(login, error));
    if (login)
        SetForegroundWindow(ui.wnd);
    else if (!error.empty())
        MessageBoxW(ui.wnd, error.c_str(), kTitle, MB_OK | MB_ICONWARNING);
}

// Sign out: Install then removes the token, and the game stays offline. While a sign-in waits: Cancel.
void logout() {
    if (ui.login_cancel) {
        ui.login_cancel->store(true);
        return;
    }
    ui.token.clear();
    ui.username.clear();
    show_login();
    append_log(setup::kSignedOut);
}

void start_install() {
    if (ui.busy)
        return;
    setup::Options opt;
    try {
        opt = setup::window_options(ui.root, text_of(ui.game), text_of(ui.save), text_of(ui.dlc),
                                    SendMessageW(ui.cloud_sync, BM_GETCHECK, 0, 0) == BST_CHECKED, ui.token, ui.username);
    } catch (const setup::Error& e) {
        MessageBoxW(ui.wnd, e.message.c_str(), kTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    try {
        if (auto old = setup::saves_to_move(opt.root, opt.save)) {
            int answer = MessageBoxW(ui.wnd, setup::copy_saves_question(*old, opt.save).c_str(), kTitle,
                                     MB_YESNOCANCEL | MB_ICONQUESTION);
            if (answer == IDCANCEL)
                return;
            if (answer == IDYES)
                opt.copy_saves_from = old;
        }
    } catch (const setup::Error& e) {
        MessageBoxW(ui.wnd, e.message.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    SetWindowTextW(ui.log, L"");
    set_busy(true);
    std::thread([opt, wnd = ui.wnd] {
        auto log = [wnd](const std::wstring& line) {
            PostMessageW(wnd, kMsgLog, 0, reinterpret_cast<LPARAM>(new std::wstring(line)));
        };
        try {
            fs::path exe = setup::install(opt, log);
            PostMessageW(wnd, kMsgDone, 1, reinterpret_cast<LPARAM>(new std::wstring(exe.wstring())));
        } catch (const setup::Error& e) {
            PostMessageW(wnd, kMsgDone, 0, reinterpret_cast<LPARAM>(new std::wstring(e.message)));
        }
    }).detach();
}

void finish_install(bool ok, const std::wstring& value) {
    set_busy(false);
    if (!ok) {
        append_log(L"Install failed.");
        MessageBoxW(ui.wnd, value.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    append_log(L"Done. Click Play Game to start.");
    ui.saved_token = setup::read_token(fs::path(text_of(ui.save)));
    show_login();
    if (MessageBoxW(ui.wnd, L"Done!\n\nAdd a shortcut to the game on your desktop?", kTitle,
                    MB_YESNO | MB_ICONQUESTION) == IDYES) {
        try {
            fs::path lnk = setup::desktop_folder() / setup::kShortcutName;
            setup::create_shortcut(value, lnk);
            append_log(L"Shortcut " + lnk.wstring());
        } catch (const setup::Error& e) {
            MessageBoxW(ui.wnd, e.message.c_str(), kTitle, MB_OK | MB_ICONERROR);
        }
    }
    SetFocus(ui.play); // Enter now starts the game
}

HWND add(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w), px(h), ui.wnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), FALSE);
    return c;
}

// Layout in 96-dpi units; the client area is kWidth x kHeight.
constexpr int kWidth = 600, kHeight = 486, kMargin = 12, kButton = 90, kWideButton = 120;

void create_controls() {
    const int edit_w = kWidth - 2 * kMargin - kButton - 6, right = kWidth - kMargin - kButton;
    add(WC_STATICW, L"Game folder (your game dump):", 0, kMargin, 12, edit_w, 18, 0);
    ui.game = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kMargin, 32, edit_w, 24, kGameEdit, WS_EX_CLIENTEDGE);
    HWND game_browse = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, right, 31, kButton, 26, kGameBrowse);
    add(WC_STATICW, L"Save folder:", 0, kMargin, 68, edit_w, 18, 0);
    ui.save = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kMargin, 88, edit_w, 24, kSaveEdit, WS_EX_CLIENTEDGE);
    HWND save_browse = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, right, 87, kButton, 26, kSaveBrowse);
    add(WC_STATICW, L"Extra DLC folder (optional, e.g. shadPS4's addcont):", 0, kMargin, 124, edit_w, 18, 0);
    ui.dlc = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kMargin, 144, edit_w, 24, kDlcEdit, WS_EX_CLIENTEDGE);
    HWND dlc_browse = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, right, 143, kButton, 26, kDlcBrowse);
    // The TFFScores box: a description, the status row, cloud sync and a hint, inset 12 from the box.
    HWND group = add(WC_BUTTONW, L"TFFScores (Optional)", BS_GROUPBOX, kMargin, 180, kWidth - 2 * kMargin, 130, 0);
    SendMessageW(group, WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), FALSE);
    const int inner = 2 * kMargin, inner_right = kWidth - 2 * kMargin;
    add(WC_STATICW, L"Automatically upload new personal bests to tffscores.com.", 0, inner, 200, inner_right - inner, 18, 0);
    const int logout_x = inner_right - kButton, login_x = logout_x - 6 - kWideButton;
    ui.login_status = add(WC_STATICW, L"", SS_OWNERDRAW, inner, 227, login_x - 6 - inner, 20, 0);
    ui.login = add(WC_BUTTONW, L"Sign in...", WS_TABSTOP, login_x, 224, kWideButton, 26, kLogin);
    ui.logout = add(WC_BUTTONW, L"Sign out", WS_TABSTOP, logout_x, 224, kButton, 26, kLogout);
    ui.cloud_sync = add(WC_BUTTONW, L"Sync save data from tffscores.com",
                        WS_TABSTOP | BS_AUTOCHECKBOX, inner, 256, inner_right - inner, 22, kCloudSync);
    ui.login_hint = add(WC_STATICW, L"", SS_OWNERDRAW, inner, 282, inner_right - inner, 18, 0);
    HWND log_label = add(WC_STATICW, L"Installer Log", 0, kMargin, 320, kWidth - 2 * kMargin, 18, 0);
    SendMessageW(log_label, WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), FALSE);
    // The log: output on white (WM_CTLCOLORSTATIC).
    ui.log = add(WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, kMargin, 340,
                 kWidth - 2 * kMargin, 94, kLog, WS_EX_CLIENTEDGE);
    ui.play = add(WC_BUTTONW, L"Play Game", WS_TABSTOP, right - 2 * (kButton + 6), 446, kButton, 28, kPlay);
    HWND install = add(WC_BUTTONW, L"Install", WS_TABSTOP | BS_DEFPUSHBUTTON, right - kButton - 6, 446, kButton, 28, IDOK);
    HWND exit = add(WC_BUTTONW, L"Exit", WS_TABSTOP, right, 446, kButton, 28, IDCANCEL);
    ShowScrollBar(ui.log, SB_VERT, FALSE);
    ui.inputs = {ui.game, game_browse, ui.save, save_browse, ui.dlc, dlc_browse, ui.login, install, exit};
    set_busy(false);

    const setup::Choices c = setup::current_choices(ui.root);
    SetWindowTextW(ui.game, c.game.c_str());
    SetWindowTextW(ui.save, c.save.c_str());
    SetWindowTextW(ui.dlc, c.dlc.c_str());
    SendMessageW(ui.cloud_sync, BM_SETCHECK, c.cloud_sync ? BST_CHECKED : BST_UNCHECKED, 0);
    ui.token = ui.saved_token = c.token;
    ui.username = c.username;
    show_login();
    append_log(c.first_line);
}

LRESULT CALLBACK wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            start_install();
            return 0;
        case kPlay:
            play();
            return 0;
        case IDCANCEL:
            if (!ui.busy)
                DestroyWindow(wnd);
            return 0;
        case kLogin:
            start_login();
            return 0;
        case kLogout:
            logout();
            return 0;
        case kGameBrowse:
            browse(ui.game, L"Select the game folder (the one with eboot.bin)");
            return 0;
        case kSaveBrowse:
            browse(ui.save, L"Select the save folder");
            return 0;
        case kDlcBrowse:
            browse(ui.dlc, L"Select a folder of DLC (e.g. shadPS4's addcont)");
            return 0;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lp) == ui.log) { // the read-only log on white, as on Linux
            SetBkColor(reinterpret_cast<HDC>(wp), GetSysColor(COLOR_WINDOW));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        break;
    case WM_DRAWITEM: {
        const auto& d = *reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (d.hwndItem == ui.login_status) {
            draw_rich(d, ui.status_rich, GetSysColor(COLOR_WINDOWTEXT));
            return TRUE;
        }
        if (d.hwndItem == ui.login_hint) {
            draw_rich(d, ui.hint_rich, GetSysColor(COLOR_GRAYTEXT));
            return TRUE;
        }
        break;
    }
    case kMsgLog: {
        std::unique_ptr<std::wstring> line(reinterpret_cast<std::wstring*>(lp));
        append_log(*line);
        return 0;
    }
    case kMsgDone: {
        std::unique_ptr<std::wstring> value(reinterpret_cast<std::wstring*>(lp));
        finish_install(wp == 1, *value);
        return 0;
    }
    case kMsgOpenUrl: {
        std::unique_ptr<std::wstring> url(reinterpret_cast<std::wstring*>(lp));
        ui.login_url = *url;
        open_login(ui.login_url);
        return 0;
    }
    case kMsgLogin:
        finish_login(wp == 1, lp);
        return 0;
    case WM_CLOSE:
        if (!ui.busy)
            DestroyWindow(wnd);
        return 0;
    case WM_DESTROY:
        if (ui.login_cancel)
            ui.login_cancel->store(true);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

int run_window(HINSTANCE inst) {
    ui.root = setup::exe_folder();
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    ui.dpi = GetDpiForSystem();
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, ui.dpi);
    ui.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_SEMIBOLD;
    ui.bold = CreateFontIndirectW(&bold);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"theatrhythm_setup";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, px(kWidth), px(kHeight)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, ui.dpi);
    ui.wnd = CreateWindowExW(0, wc.lpszClassName, kTitle, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                             r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    create_controls();
    ShowWindow(ui.wnd, SW_SHOW);
    SetFocus(ui.game);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(ui.wnd, &msg)) // Tab between controls, Enter = Install, Esc = Exit
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DeleteObject(ui.font);
    DeleteObject(ui.bold);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);
    if (args.size() == 1 && args[0] == L"--patch")
        return run_patch();
    if (!args.empty())
        return run_cli(args);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int rc = run_window(inst);
    CoUninitialize();
    return rc;
}
