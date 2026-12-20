// SPDX-License-Identifier: GPL-2.0-or-later
// theatrhythm-setup (Linux): sets up the release folder it sits in (tools/package.py) from the player's
// Theatrhythm Final Bar Line dump, so the game starts from theatrhythm-fbl or its menu entry.
//
// With no arguments it opens the same window as main.cpp's (Dear ImGui on SDL3), plus Play Game, and
// offers a menu entry after an install; with no display it asks in the terminal. theatrhythm-fbl
// starts it when paths.ini is missing or names a game folder that is gone; run it again to change a
// folder.
// With --patch (theatrhythm-fbl, when game/ isn't prepared for this release and this dump) it prepares
// game/ again from paths.ini's folders, without questions: 0 when done.
// With other arguments it installs from the command line:
//
//     theatrhythm-setup --game <dump or eboot.bin> [--save <folder>] [--copy-saves]
//                       [--dlc <folder>|--no-dlc] [--cloud-sync|--no-cloud-sync]
//                       [--shortcut <folder>|desktop|menu]

#include "setup.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <imgui_stdlib.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// DejaVu Sans (gpu/third_party/fonts, Bitstream Vera license), the game overlay's font: every
// letter a path can hold, with no font of the system's needed.
asm(".section .rodata\n"
    ".balign 16\n"
    ".hidden theatrhythm_setup_font\n"
    ".global theatrhythm_setup_font\n"
    "theatrhythm_setup_font:\n"
    ".incbin \"" THEATRHYTHM_FONT_PATH "\"\n"
    ".hidden theatrhythm_setup_font_end\n"
    ".global theatrhythm_setup_font_end\n"
    "theatrhythm_setup_font_end:\n"
    ".previous\n");
extern "C" const unsigned char theatrhythm_setup_font[], theatrhythm_setup_font_end[];

namespace {

constexpr char kTitle[] = "Theatrhythm Final Bar Line setup";

void out(const std::wstring& s) {
    std::cout << setup::narrow(s) << std::endl;
}

void err(const std::wstring& s) {
    std::cerr << setup::narrow(s) << std::endl;
}

// A folder as typed: without the spaces and quotes around it, ~/ as the home folder.
std::wstring typed_path(std::wstring value) {
    size_t a = value.find_first_not_of(L" \t'\""), b = value.find_last_not_of(L" \t'\"");
    value = a == std::wstring::npos ? L"" : value.substr(a, b - a + 1);
    if (value == L"~" || value.rfind(L"~/", 0) == 0)
        if (const char* home = std::getenv("HOME"))
            value = setup::widen(home) + value.substr(1);
    return value;
}

// --- command line -------------------------------------------------------------------------------

fs::path shortcut_folder(const std::wstring& where) {
    if (where == L"desktop")
        return setup::desktop_folder();
    if (where == L"menu")
        return setup::applications_folder();
    return setup::path_of(where);
}

int run_cli(const std::vector<std::wstring>& args) {
    std::wstring error;
    std::optional<setup::CliArgs> cli = setup::parse_cli(args, error);
    if (!cli) {
        err(error);
        return 2;
    }
    try {
        fs::path exe = setup::install(setup::cli_options(setup::exe_folder(), *cli), out);
        if (!cli->shortcut.empty()) {
            fs::path entry = shortcut_folder(cli->shortcut) / setup::kShortcutName;
            setup::create_shortcut(exe, entry);
            out(L"shortcut " + setup::text(entry));
        }
        out(L"\nDone. Run " + setup::text(exe));
        return 0;
    } catch (const setup::Error& e) {
        err(e.message);
        return 1;
    }
}

// --- --patch ------------------------------------------------------------------------------------

// theatrhythm-fbl found game/ not prepared for this release or this dump: prepares it again from
// paths.ini's folders, without questions. Its lines go where the game's do; without a terminal (a
// start from a file manager), an error also shows in a message box. 0 when done.
int run_patch() {
    try {
        setup::patch(setup::exe_folder(), out);
        return 0;
    } catch (const setup::Error& e) {
        err(e.message);
        if (!isatty(STDOUT_FILENO) && !isatty(STDERR_FILENO))
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, setup::narrow(e.message).c_str(), nullptr);
        return 1;
    }
}

// Replaces this process with the game, started in its folder as its menu entry would; returns only
// when it cannot.
void start_game(const fs::path& root) {
    fs::path exe = root / setup::kGameExe;
    if (!chdir(root.c_str()))
        execl(exe.c_str(), exe.c_str(), static_cast<char*>(nullptr));
    err(L"Cannot start " + setup::text(exe));
}

// --- window -------------------------------------------------------------------------------------

// A question over the window, as the Windows setup's message boxes: Enter picks the first answer,
// Escape the last.
struct Question {
    std::string text;
    std::vector<std::string> answers;
    std::function<void(int)> answered; // the index picked
};

// The folder picker's answer: the box it is for, the folder (empty when cancelled), its error.
struct Pick {
    std::string* box = nullptr;
    SDL_PropertiesID props = 0;
    bool done = false;
    std::string folder, error;
};

struct Ui {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    Uint32 wake = 0; // the event the install thread and the folder picker send
    float scale = 1;
    fs::path root;
    std::string game, save, dlc;
    bool cloud_sync = false; // settings.ini tffscores_cloud_sync: only with a sign-in
    std::string token, saved_token, username;        // as main.cpp's Ui
    std::shared_ptr<std::atomic<bool>> login_cancel; // as main.cpp's Ui
    std::string login_page;                          // its page, for Sign in again (main thread)
    std::vector<std::string> log;
    bool scroll_log = false;
    bool busy = false;  // installing: everything but the log waits
    bool ready = false; // set up for this release: Play Game
    bool quit = false, play = false;
    bool focus_game = true;  // the box a new window starts in
    bool focus_play = false; // after an install, so Enter starts the game (as on Windows)
    std::deque<Question> questions;

    std::optional<Pick> pick; // while the folder picker is open

    // Filled by the install thread.
    std::mutex mutex;
    std::vector<std::string> incoming;
    std::optional<std::pair<bool, std::wstring>> finished; // ok, and the game's path or the error
    std::string login_url;                                 // for the browser (SDL_OpenURL, main thread)
    std::optional<std::pair<std::optional<setup::Login>, std::wstring>> login_done; // the login, or why not
};
Ui ui;

void wake() {
    SDL_Event e = {};
    e.type = ui.wake;
    SDL_PushEvent(&e);
}

void ask(std::string text, std::vector<std::string> answers, std::function<void(int)> answered = nullptr) {
    ui.questions.push_back({std::move(text), std::move(answers), std::move(answered)});
}

void tell(const std::wstring& message) {
    ask(setup::narrow(message), {"OK"});
}

void append_log(std::string line) {
    ui.log.push_back(std::move(line));
    ui.scroll_log = true;
}

// The desktop's folder picker (xdg-desktop-portal, else zenity or kdialog), starting in the folder the
// box names when it exists. The answer comes back to the event loop (take_pick).
void browse(std::string& box, const char* title) {
    if (ui.pick)
        return;
    ui.pick.emplace();
    ui.pick->box = &box;
    SDL_PropertiesID props = ui.pick->props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, ui.window);
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
    std::wstring current = typed_path(setup::widen(box));
    std::error_code ec;
    fs::path start = current.empty() ? fs::path() : setup::game_folder(setup::path_of(current));
    if (!start.empty() && fs::is_directory(start, ec))
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, start.c_str());
    // The callback may run on another thread.
    auto picked = [](void*, const char* const* files, int) {
        {
            std::lock_guard lock(ui.mutex);
            if (!files)
                ui.pick->error = SDL_GetError();
            else if (files[0])
                ui.pick->folder = files[0];
            ui.pick->done = true;
        }
        wake();
    };
    SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFOLDER, picked, nullptr, props);
}

void take_pick() {
    std::optional<Pick> pick;
    {
        std::lock_guard lock(ui.mutex);
        if (!ui.pick || !ui.pick->done)
            return;
        pick.swap(ui.pick);
    }
    SDL_DestroyProperties(pick->props);
    if (!pick->error.empty())
        tell(L"No folder picker is available (" + setup::widen(pick->error) +
             L").\n\nType or paste the folder into the box instead.");
    else if (!pick->folder.empty())
        *pick->box = pick->folder;
}

void install(const setup::Options& opt) {
    ui.log.clear();
    ui.busy = true;
    std::thread([opt] {
        auto log = [](const std::wstring& line) {
            {
                std::lock_guard lock(ui.mutex);
                ui.incoming.push_back(setup::narrow(line));
            }
            wake();
        };
        std::pair<bool, std::wstring> result;
        try {
            result = {true, setup::text(setup::install(opt, log))};
        } catch (const setup::Error& e) {
            result = {false, e.message};
        }
        {
            std::lock_guard lock(ui.mutex);
            ui.finished = result;
        }
        wake();
    }).detach();
}

// As main.cpp's open_login.
void open_login(const std::string& url) {
    if (setup::open_app_window(url))
        return;
    if (!SDL_OpenURL(url.c_str())) {
        if (ui.login_cancel)
            ui.login_cancel->store(true);
        tell(L"Cannot open the browser. Open this page yourself:\n\n" + setup::widen(url));
    }
}

// Sign out (main.cpp's logout); while a sign-in waits, Cancel.
void logout() {
    if (ui.login_cancel) {
        ui.login_cancel->store(true);
        return;
    }
    ui.token.clear();
    ui.username.clear();
    append_log(setup::narrow(setup::kSignedOut));
}

// As main.cpp's start_login.
void start_login() {
    if (ui.login_cancel) {
        if (!ui.login_page.empty())
            open_login(ui.login_page);
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    ui.login_cancel = cancel;
    append_log(setup::narrow(setup::kLoginStarted));
    std::thread([cancel] {
        std::pair<std::optional<setup::Login>, std::wstring> result;
        try {
            auto open = [](const std::string& url) {
                {
                    std::lock_guard lock(ui.mutex);
                    ui.login_url = url;
                }
                wake();
            };
            result.first = setup::browser_login(open, *cancel);
        } catch (const setup::Error& e) {
            result.second = e.message;
        }
        {
            std::lock_guard lock(ui.mutex);
            ui.login_done = std::move(result);
        }
        wake();
    }).detach();
}

void take_login() {
    std::string url;
    std::optional<std::pair<std::optional<setup::Login>, std::wstring>> done;
    {
        std::lock_guard lock(ui.mutex);
        url.swap(ui.login_url);
        done.swap(ui.login_done);
    }
    if (!url.empty()) {
        ui.login_page = url;
        open_login(url);
    }
    if (!done)
        return;
    ui.login_cancel.reset();
    ui.login_page.clear();
    append_log(setup::narrow(setup::login_result(done->first, done->second)));
    if (done->first) {
        ui.token = done->first->token;
        ui.username = done->first->username;
        SDL_RaiseWindow(ui.window);
    } else if (!done->second.empty()) {
        tell(done->second);
    }
}

void start_install() {
    if (ui.busy || ui.pick)
        return;
    setup::Options opt;
    try {
        opt = setup::window_options(ui.root, typed_path(setup::widen(ui.game)), typed_path(setup::widen(ui.save)),
                                    typed_path(setup::widen(ui.dlc)), ui.cloud_sync, ui.token, ui.username);
    } catch (const setup::Error& e) {
        tell(e.message);
        return;
    }
    try {
        if (auto old = setup::saves_to_move(opt.root, opt.save)) {
            ask(setup::narrow(setup::copy_saves_question(*old, opt.save)), {"Yes", "No", "Cancel"},
                [opt, old](int answer) mutable {
                    if (answer == 2)
                        return;
                    if (answer == 0)
                        opt.copy_saves_from = old;
                    install(opt);
                });
            return;
        }
    } catch (const setup::Error& e) {
        tell(e.message);
        return;
    }
    install(opt);
}

void take_install() {
    std::optional<std::pair<bool, std::wstring>> finished;
    {
        std::lock_guard lock(ui.mutex);
        for (std::string& line : ui.incoming)
            append_log(std::move(line));
        ui.incoming.clear();
        finished.swap(ui.finished);
    }
    if (!finished)
        return;
    ui.busy = false;
    ui.ready = setup::ready(ui.root);
    if (!finished->first) {
        append_log("Install failed.");
        tell(finished->second);
        return;
    }
    append_log("Done. Click Play Game to start.");
    ui.saved_token = setup::read_token(setup::path_of(typed_path(setup::widen(ui.save))));
    fs::path exe = setup::path_of(finished->second);
    ask("Done!\n\nAdd the game to your application menu?", {"Yes", "No"}, [exe](int answer) {
        ui.focus_play = ui.ready;
        if (answer != 0)
            return;
        try {
            fs::path entry = setup::applications_folder() / setup::kShortcutName;
            setup::create_shortcut(exe, entry);
            append_log("Menu entry " + setup::narrow(setup::text(entry)));
        } catch (const setup::Error& e) {
            tell(e.message);
        }
    });
}

// A folder box: its label, the path, Browse... at its right.
void folder_row(const char* label, std::string& box, const char* id, const char* title, float button,
                bool first = false) {
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x);
    if (first && ui.focus_game) {
        ImGui::SetKeyboardFocusHere();
        ui.focus_game = false;
    }
    if (ImGui::InputText(id, &box, ImGuiInputTextFlags_EnterReturnsTrue)) // Enter installs, as on Windows
        start_install();
    ImGui::SameLine();
    ImGui::PushID(id);
    if (ImGui::Button("Browse...", ImVec2(button, 0)))
        browse(box, title);
    ImGui::PopID();
    ImGui::Dummy(ImVec2(0, 2 * ui.scale));
}

void show_question() {
    if (ui.questions.empty())
        return;
    if (!ImGui::IsPopupOpen(kTitle))
        ImGui::OpenPopup(kTitle);
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(320 * ui.scale, 0), ImVec2(view->WorkSize.x - 40 * ui.scale, FLT_MAX));
    int picked = -1;
    if (ImGui::BeginPopupModal(kTitle, nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar)) {
        const Question& q = ui.questions.front();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 440 * ui.scale);
        ImGui::TextUnformatted(q.text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 8 * ui.scale));
        const float button = 90 * ui.scale, gap = ImGui::GetStyle().ItemSpacing.x;
        const float row = q.answers.size() * button + (q.answers.size() - 1) * gap;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - row));
        for (size_t i = 0; i < q.answers.size(); ++i) {
            if (i)
                ImGui::SameLine();
            float width = std::max(button, ImGui::CalcTextSize(q.answers[i].c_str()).x + 2 * ImGui::GetStyle().FramePadding.x);
            if (ImGui::Button(q.answers[i].c_str(), ImVec2(width, 0)))
                picked = static_cast<int>(i);
        }
        // Not on the frame it appears: the Enter that started the install would answer it unseen.
        if (ImGui::IsWindowAppearing()) {
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            picked = 0;
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            picked = static_cast<int>(q.answers.size()) - 1;
        }
        if (picked >= 0)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (picked >= 0) {
        Question q = std::move(ui.questions.front());
        ui.questions.pop_front();
        if (q.answered)
            q.answered(picked);
    }
}

void frame() {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->WorkPos);
    ImGui::SetNextWindowSize(view->WorkSize);
    ImGui::Begin("##setup", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    const float button = 90 * ui.scale;
    const ImGuiStyle& style = ImGui::GetStyle();
    // A box being edited as the frame starts: Escape then undoes the typing, it doesn't close the setup.
    const bool editing = ImGui::IsAnyItemActive();
    // Not while installing, nor while the folder picker is open (its answer comes back to `ui`).
    const bool can_quit = !ui.busy && !ui.pick;

    ImGui::BeginDisabled(ui.busy || ui.pick.has_value());
    folder_row("Game folder (your game dump):", ui.game, "##game", "Select the game folder (the one with eboot.bin)",
               button, true);
    folder_row("Save folder:", ui.save, "##save", "Select the save folder", button);
    folder_row("Extra DLC folder (optional, e.g. shadPS4's addcont):", ui.dlc, "##dlc",
               "Select a folder of DLC (e.g. shadPS4's addcont)", button);
    ImGui::Dummy(ImVec2(0, 2 * ui.scale));
    ImGui::TextUnformatted("TFFScores (Optional)");
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * ui.scale, 12 * ui.scale));
    ImGui::BeginChild("##tffscores", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 10 * ui.scale));
    ImGui::TextUnformatted("Automatically upload new personal bests to tffscores.com.");
    const float wide = 120 * ui.scale;
    const setup::LoginView v = setup::login_view(ui.login_cancel != nullptr, ui.token, ui.saved_token, ui.username);
    const std::string status = setup::narrow(setup::plain(v.status));
    ImGui::AlignTextToFramePadding();
    {
        // Clipped before the buttons, as a long name would run under them.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x - wide - button - 2 * style.ItemSpacing.x;
        ImGui::PushClipRect(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight()), true);
        ImGui::TextUnformatted(status.c_str());
        ImGui::PopClipRect();
    }
    ImGui::SameLine(ImGui::GetContentRegionMax().x - wide - button - style.ItemSpacing.x);
    if (!v.sign_in_shown)
        ImGui::Dummy(ImVec2(wide, ImGui::GetFrameHeight())); // Sign out keeps its place
    else if (ImGui::Button((setup::narrow(v.sign_in) + "##login").c_str(), ImVec2(wide, 0)))
        start_login();
    ImGui::SameLine();
    ImGui::BeginDisabled(!v.sign_out_enabled);
    if (ImGui::Button((setup::narrow(v.sign_out) + "##logout").c_str(), ImVec2(button, 0)))
        logout();
    ImGui::EndDisabled();
    if (ui.token.empty())
        ui.cloud_sync = false;
    ImGui::BeginDisabled(!v.sync_enabled);
    ImGui::Checkbox("Sync save data from tffscores.com", &ui.cloud_sync);
    ImGui::EndDisabled();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", setup::narrow(setup::plain(v.hint)).c_str());
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(); // ItemSpacing
    ImGui::EndChild();
    ImGui::PopStyleVar(); // WindowPadding
    ImGui::PopStyleColor();
    ImGui::EndDisabled();

    // The log, as a read-only text box.
    ImGui::Dummy(ImVec2(0, 2 * ui.scale));
    ImGui::TextUnformatted("Installer Log");
    const float buttons_row = ImGui::GetFrameHeight() + style.ItemSpacing.y + 6 * ui.scale;
    ImGui::BeginChild("##log", ImVec2(0, ImGui::GetContentRegionAvail().y - buttons_row), ImGuiChildFlags_Borders);
    for (const std::string& line : ui.log)
        ImGui::TextWrapped("%s", line.c_str());
    if (ui.scroll_log) {
        ImGui::SetScrollHereY(1.0f);
        ui.scroll_log = false;
    }
    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, 2 * ui.scale));
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 3 * button - 2 * style.ItemSpacing.x);
    ImGui::BeginDisabled(ui.busy || ui.pick.has_value() || !ui.ready);
    if (ui.focus_play && ui.questions.empty()) {
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true); // Enter activates only the item the nav cursor shows
        ui.focus_play = false;
    }
    if (ImGui::Button("Play Game", ImVec2(button, 0)))
        ui.play = ui.quit = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(ui.busy || ui.pick.has_value());
    if (ImGui::Button("Install", ImVec2(button, 0)))
        start_install();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_quit);
    if (ImGui::Button("Exit", ImVec2(button, 0)) ||
        (ui.questions.empty() && !editing && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        ui.quit = can_quit;
    ImGui::EndDisabled();

    show_question();
    ImGui::End();
}

// The colors of the Windows setup's controls, or their dark counterparts when the desktop asks for
// dark (SDL reads the portal's color-scheme: GNOME, KDE Plasma and the like).
void set_colors(bool dark) {
    ImGuiStyle& style = ImGui::GetStyle();
    if (dark)
        ImGui::StyleColorsDark(&style);
    else
        ImGui::StyleColorsLight(&style);
    ImVec4* c = style.Colors;
    auto grey = [](float v) { return ImVec4(v, v, v, 1); };
    const ImVec4 accent = dark ? ImVec4(0.30f, 0.62f, 1.0f, 1) : ImVec4(0.0f, 0.47f, 0.84f, 1);
    const ImVec4 face = grey(dark ? 0.15f : 0.94f), field = grey(dark ? 0.10f : 1.0f);
    c[ImGuiCol_Text] = c[ImGuiCol_CheckMark] = grey(dark ? 0.92f : 0.0f);
    c[ImGuiCol_TextDisabled] = grey(dark ? 0.55f : 0.43f);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_PopupBg] = face;
    c[ImGuiCol_ChildBg] = field;
    c[ImGuiCol_Border] = grey(dark ? 0.33f : 0.67f);
    c[ImGuiCol_FrameBg] = c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = field;
    c[ImGuiCol_Button] = grey(dark ? 0.24f : 0.88f);
    c[ImGuiCol_ButtonHovered] = dark ? ImVec4(0.24f, 0.30f, 0.38f, 1) : ImVec4(0.90f, 0.95f, 0.98f, 1);
    c[ImGuiCol_ButtonActive] = dark ? ImVec4(0.20f, 0.32f, 0.46f, 1) : ImVec4(0.80f, 0.89f, 0.97f, 1);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = field;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, dark ? 0.45f : 0.25f);
    c[ImGuiCol_NavCursor] = accent;
    c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.30f);
    c[ImGuiCol_ScrollbarBg] = face;
    c[ImGuiCol_ScrollbarGrab] = grey(dark ? 0.35f : 0.76f);
}

bool dark_theme() { return SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK; }

// Square controls, as the Windows setup's, in the desktop's light or dark.
void set_style() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(12, 12);
    style.FramePadding = ImVec2(6, 4);
    style.ItemSpacing = ImVec2(6, 4);
    style.WindowRounding = style.ChildRounding = style.PopupRounding = 0;
    style.FrameRounding = style.GrabRounding = 2;
    style.WindowBorderSize = 1;
    style.ChildBorderSize = style.PopupBorderSize = style.FrameBorderSize = 1;
    style.ScrollbarRounding = 0;
    style.ScaleAllSizes(ui.scale);
    style.FontScaleDpi = ui.scale;
    set_colors(dark_theme());
}

void fill_from_last_install() {
    const setup::Choices c = setup::current_choices(ui.root);
    auto box = [](const fs::path& p) { return p.empty() ? std::string() : setup::narrow(setup::text(p)); };
    ui.game = box(c.game);
    ui.save = box(c.save);
    ui.dlc = box(c.dlc);
    ui.cloud_sync = c.cloud_sync;
    ui.token = ui.saved_token = c.token;
    ui.username = c.username;
    ui.ready = setup::ready(ui.root);
    append_log(setup::narrow(c.first_line));
}

// Opens the window; false when there is no display to open it on. Only with DISPLAY or
// WAYLAND_DISPLAY set: otherwise libwayland may connect to another session's wayland-0.
bool open_window() {
    const char* x11 = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    if (!(x11 && *x11) && !(wayland && *wayland)) {
        SDL_SetError("neither DISPLAY nor WAYLAND_DISPLAY is set");
        return false;
    }
    if (!SDL_Init(SDL_INIT_VIDEO))
        return false;
    ui.scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (ui.scale <= 0)
        ui.scale = 1;
    ui.window = SDL_CreateWindow(kTitle, static_cast<int>(600 * ui.scale), static_cast<int>(502 * ui.scale),
                                 SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (ui.window)
        ui.renderer = SDL_CreateRenderer(ui.window, nullptr);
    if (!ui.renderer) {
        err(L"Cannot open the setup window (" + setup::widen(SDL_GetError()) + L").");
        if (ui.window)
            SDL_DestroyWindow(ui.window);
        SDL_Quit();
        return false;
    }
    SDL_SetRenderVSync(ui.renderer, 1);
    std::error_code ec;
    if (fs::path icon = ui.root / "theatrhythm-fbl.png"; fs::is_regular_file(icon, ec))
        if (SDL_Surface* surface = SDL_LoadPNG(icon.c_str())) {
            SDL_SetWindowIcon(ui.window, surface);
            SDL_DestroySurface(surface);
        }
    ui.wake = SDL_RegisterEvents(1);
    return true;
}

int run_window() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; // Tab between the boxes and buttons
    ImFontConfig font;
    font.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(theatrhythm_setup_font),
                                   static_cast<int>(theatrhythm_setup_font_end - theatrhythm_setup_font), 15.0f, &font);
    set_style();
    ImGui_ImplSDL3_InitForSDLRenderer(ui.window, ui.renderer);
    ImGui_ImplSDLRenderer3_Init(ui.renderer);
    fill_from_last_install();
    SDL_SetWindowPosition(ui.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(ui.window);

    while (!ui.quit) {
        // Drawn when something happens, and a few times a second for the text cursor.
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 250)) {
            do {
                ImGui_ImplSDL3_ProcessEvent(&e);
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                    ui.quit = !ui.busy && !ui.pick;
                if (e.type == SDL_EVENT_SYSTEM_THEME_CHANGED)
                    set_colors(dark_theme()); // the desktop switched light/dark while open
            } while (SDL_PollEvent(&e));
        }
        take_pick();
        take_install();
        take_login();
        // Two frames, so what a click changes is drawn at once.
        for (int i = 0; i < 2 && !ui.quit; ++i) {
            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            frame();
            ImGui::Render();
            SDL_SetRenderScale(ui.renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            const ImVec4 face = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
            SDL_SetRenderDrawColorFloat(ui.renderer, face.x, face.y, face.z, 1);
            SDL_RenderClear(ui.renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), ui.renderer);
            SDL_RenderPresent(ui.renderer);
        }
    }
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroyWindow(ui.window);
    SDL_Quit();
    if (ui.play) {
        start_game(ui.root);
        return 1;
    }
    return 0;
}

// --- terminal (no display) ----------------------------------------------------------------------

// Questions in the terminal the setup was started from, when there is no display for the window.
class Terminal {
public:
    // A folder (or the dump's eboot.bin), starting from `current`; nullopt when the input ends.
    std::optional<fs::path> folder(const std::wstring& title, const fs::path& current) {
        for (;;) {
            out(title + (current.empty() ? L"" : L"\n  (Enter keeps " + setup::text(current) + L")"));
            std::cout << "> " << std::flush;
            std::string line;
            if (!std::getline(std::cin, line))
                return std::nullopt;
            std::wstring value = typed_path(setup::widen(line));
            if (value.empty() && !current.empty())
                return current;
            if (!value.empty())
                return setup::path_of(value);
        }
    }
    // A line typed without echo (the token); nullopt when the input ends.
    std::optional<std::string> secret(const std::wstring& title) {
        out(title);
        std::cout << "> " << std::flush;
        termios old{};
        const bool tty = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old) == 0;
        if (tty) {
            termios quiet = old;
            quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
            tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
        }
        std::string line;
        const bool got = static_cast<bool>(std::getline(std::cin, line));
        if (tty) {
            tcsetattr(STDIN_FILENO, TCSANOW, &old);
            std::cout << "\n";
        }
        if (!got)
            return std::nullopt;
        return line;
    }
    // The index of the answer picked (the first is the default); -1 when the input ends.
    int choose(const std::wstring& question, const std::vector<std::wstring>& answers) {
        for (;;) {
            out(question);
            for (size_t i = 0; i < answers.size(); ++i)
                out(L"  " + std::to_wstring(i + 1) + L") " + answers[i] + (i ? L"" : L" (Enter)"));
            std::cout << "> " << std::flush;
            std::string line;
            if (!std::getline(std::cin, line))
                return -1;
            if (line.empty())
                return 0;
            char* end = nullptr;
            long n = std::strtol(line.c_str(), &end, 10);
            if (end != line.c_str() && n >= 1 && n <= static_cast<long>(answers.size()))
                return static_cast<int>(n - 1);
        }
    }
};

int run_terminal(Terminal& ask) {
    fs::path root = setup::exe_folder();
    std::optional<setup::Paths> paths;
    try {
        paths = setup::remembered_paths(root);
    } catch (const setup::Error&) {
    }
    if (setup::ready(root)) {
        int answer = ask.choose(L"The game is set up.\n\nGame folder: " + setup::text(paths->game) +
                                    L"\nSave folder: " + setup::text(paths->save) +
                                    (paths->dlc.empty() ? L"" : L"\nExtra DLC folder: " + setup::text(paths->dlc)),
                                {L"Play Game", L"Set up again", L"Exit"});
        if (answer == 0) {
            start_game(root);
            return 1;
        }
        if (answer != 1)
            return 0;
    }

    std::optional<fs::path> game =
        ask.folder(L"Select the game folder (your game dump, the one with eboot.bin)", paths ? paths->game : fs::path());
    if (!game)
        return 1;
    fs::path save = paths ? paths->save : setup::default_save();
    int keep = ask.choose(L"Keep your saves in this folder?\n\n" + setup::text(save),
                          {L"Yes", L"Choose another folder", L"Cancel"});
    if (keep == 1) {
        std::optional<fs::path> picked = ask.folder(L"Select the save folder", save);
        if (!picked)
            return 1;
        save = *picked;
    } else if (keep != 0) {
        return 1;
    }
    // An extra DLC folder, read next to the save folder's addcont (e.g. shadPS4's addcont).
    fs::path dlc = paths ? paths->dlc : fs::path();
    int extra = dlc.empty()
                    ? ask.choose(L"Also read DLC from another folder (e.g. shadPS4's addcont)?\n\n"
                                 L"DLC in the save folder's addcont folder is always read.",
                                 {L"No", L"Choose a folder", L"Cancel"})
                    : ask.choose(L"Also read DLC from this folder?\n\n" + setup::text(dlc),
                                 {L"Yes", L"Choose another folder", L"No", L"Cancel"});
    if (extra < 0 || extra == (dlc.empty() ? 2 : 3))
        return 1;
    if (extra == 1) {
        std::optional<fs::path> picked = ask.folder(L"Select a folder of DLC (e.g. shadPS4's addcont)", dlc);
        if (!picked)
            return 1;
        dlc = *picked;
    } else if (!dlc.empty() && extra == 2) {
        dlc.clear();
    }
    // The TFFScores token (tffscores_token.txt in the save folder), typed without echo. The browser login
    // needs a display (the window's Sign in...), so here it can only be pasted.
    const bool has_token = !setup::read_token(save).empty();
    std::optional<std::string> token;
    int online = has_token ? ask.choose(L"You are signed in to TFFScores: new personal bests go to tffscores.com.",
                                        {L"Keep it", L"Paste a new one", L"Remove it (stay offline)", L"Cancel"})
                           : ask.choose(L"Send your new bests to tffscores.com? That needs the game's TFFScores login, which the "
                                        L"setup window does with a browser (Sign in...). Without a display, paste a token "
                                        L"from tffscores_token.txt of a setup that signed in.",
                                        {L"No, stay offline", L"Paste a token", L"Cancel"});
    if (online < 0 || online == (has_token ? 3 : 2))
        return 1;
    if (online == 1) {
        for (;;) {
            std::optional<std::string> typed =
                ask.secret(L"Paste the TFFScores token (not shown; Enter on an empty line stays offline)");
            if (!typed)
                return 1;
            try {
                token = setup::clean_token(*typed);
                break;
            } catch (const setup::Error& e) {
                out(e.message);
            }
        }
    } else if (has_token && online == 2) {
        token = std::string();
    }
    // Cloud save sync, only with a sign-in; the current choice is the default answer.
    std::optional<bool> cloud_sync;
    if (token ? !token->empty() : has_token) {
        const bool syncing = setup::cloud_sync(root, save);
        std::vector<std::wstring> sync_answers = {L"Yes", L"No"};
        if (!syncing)
            std::swap(sync_answers[0], sync_answers[1]);
        int sync = ask.choose(L"Sync your save data with tffscores.com before and after each game? It asks before "
                              L"replacing either copy.", sync_answers);
        if (sync < 0)
            return 1;
        cloud_sync = (sync == 0) == syncing;
    } else if (has_token) {
        cloud_sync = false;
    }
    setup::Options opt;
    opt.root = root;
    opt.game = *game;
    opt.save = save;
    opt.dlc = dlc;
    opt.tffscores_token = token;
    opt.cloud_sync = cloud_sync;
    try {
        if (auto old = setup::saves_to_move(opt.root, opt.save)) {
            int answer = ask.choose(setup::copy_saves_question(*old, save), {L"Yes", L"No", L"Cancel"});
            if (answer < 0 || answer == 2)
                return 1;
            if (answer == 0)
                opt.copy_saves_from = old;
        }
        fs::path exe = setup::install(opt, out);
        if (ask.choose(L"Done!\n\nAdd the game to your application menu?", {L"Yes", L"No"}) == 0) {
            fs::path entry = setup::applications_folder() / setup::kShortcutName;
            setup::create_shortcut(exe, entry);
            out(L"Menu entry " + setup::text(entry));
        }
    } catch (const setup::Error& e) {
        err(L"\n" + e.message + L"\n");
        return 1;
    }
    if (ask.choose(L"Start the game now?", {L"Play Game", L"Exit"}) == 0) {
        start_game(root);
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i)
        args.push_back(setup::widen(argv[i]));
    if (args.size() == 1 && args[0] == L"--patch")
        return run_patch();
    if (!args.empty())
        return run_cli(args);
    ui.root = setup::exe_folder();
    // SIGTERM and SIGINT end the setup as usual (SDL would turn them into a quit event).
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (open_window())
        return run_window();
    if (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) {
        Terminal ask;
        out(L"Theatrhythm Final Bar Line setup (no display, so it asks here; Ctrl+C or Ctrl+D cancels)\n");
        return run_terminal(ask);
    }
    err(setup::usage() + L"\n\nNo terminal and no display (" + setup::widen(SDL_GetError()) + L").");
    return 2;
}
