// SPDX-License-Identifier: GPL-2.0-or-later
// theatrhythm-dlcmaker (Linux): the DLC maker's window, drawn with Dear ImGui on SDL3. It is main.cpp's
// window (Windows) with the same fields, buttons and stage editor: what both show and do is the core's
// (../core/maker.h), and all project logic is the core's command line in this same program. The window
// runs itself with a command (info, set, add-file, new-dlc, new-song, check, build, install, stage-data)
// and shows what it prints. This file draws it.
//
// Settings (project folder, game folder, save folder, build folder) are kept in dlcmaker.ini next to
// the program. Its release (tools/package.py --dlcmaker) is an AppImage holding this program, ffmpeg and
// the libraries they need. Unpacked inside the game's release folder, the game and save folders default
// to the ones the game's paths.ini names. Files and folders are picked with the desktop's dialogs (SDL:
// the portal or zenity); without one, the path is typed in.

#include "../core/commands.h"
#include "../core/maker.h"
#include "../core/util.h"

#include <SDL3/SDL.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "misc/cpp/imgui_stdlib.h"

#define STBI_NO_STDIO // stb_image itself is in the core (core/image.cpp)
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// DejaVu Sans, embedded (gpu/third_party/fonts, Bitstream Vera license), as the game's overlay has it.
asm(".section .rodata\n"
    ".balign 16\n"
    ".hidden theatrhythm_font_ttf\n"
    ".global theatrhythm_font_ttf\n"
    "theatrhythm_font_ttf:\n"
    ".incbin \"" THEATRHYTHM_FONT_PATH "\"\n"
    ".hidden theatrhythm_font_ttf_end\n"
    ".global theatrhythm_font_ttf_end\n"
    "theatrhythm_font_ttf_end:\n"
    ".previous\n");
extern "C" const unsigned char theatrhythm_font_ttf[];
extern "C" const unsigned char theatrhythm_font_ttf_end[];

extern char** environ;

namespace fs = std::filesystem;

namespace {

using dlcmaker::app::Dlc, dlcmaker::app::Field, dlcmaker::app::Filter, dlcmaker::app::Folder, dlcmaker::app::GameStage,
    dlcmaker::app::Kind, dlcmaker::app::Maker, dlcmaker::app::Record, dlcmaker::app::StageEditor, dlcmaker::app::Wave;
using dlcmaker::app::kTitle, dlcmaker::app::kWaves, dlcmaker::app::kWaveSize, dlcmaker::app::kStageNames,
    dlcmaker::app::kNewSongStages, dlcmaker::app::kDefaultField, dlcmaker::app::lower, dlcmaker::app::strip;

// Starts `args` and leaves it running (xdg-open).
bool start_detached(const std::vector<std::string>& args) {
    std::vector<char*> argv;
    for (const std::string& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0)
        return false;
    std::thread([pid] {
        int status;
        waitpid(pid, &status, 0);
    }).detach();
    return true;
}

// --- state ---------------------------------------------------------------------------------------

// An image shown under its file field (the DLC's logos).
struct Preview {
    const char* key;   // the dlc record's field
    std::string shown; // file_stamp of the texture shown
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
};

// A question in a box over the window: buttons (the first is Enter's, the last Esc's), or a name to
// type (and a stage for a new song). `done` gets the button's index.
struct Dialog {
    std::string text;
    std::vector<std::string> buttons;
    std::function<void(int)> done;
    bool input = false, with_stage = false;
    std::string value;
    int stage = 0;
    std::function<void(const std::string&, int)> entered; // input: OK with a name
    ImGuiContext* shown_in = nullptr; // the window whose box it is in
};

// A window with its own ImGui context (the main window, the stage editor).
struct Surface {
    SDL_Window* wnd = nullptr;
    SDL_Renderer* ren = nullptr;
    ImGuiContext* ctx = nullptr;
};

// The stage editor's window: the core's StageEditor (A), and its monster picker (B) to the right.
struct StageWindow {
    Surface s;
    StageEditor e;
    int home_x = 0; // where A was when the picker opened
    bool focus_search = false, grid_top = false, list_top = false;
    bool finished = false, ok = false;
    std::map<int, SDL_Texture*> pictures; // monster pictures, on its renderer
};

struct Ui {
    Surface main;
    float scale = 1;
    Preview previews[2] = {{"logo", "", nullptr, 0, 0}, {"logo_wide", "", nullptr, 0, 0}};
    std::string log;
    bool log_scroll = false;
    bool quit = false;
    bool picking = false; // a file dialog is open
    std::deque<Dialog> dialogs;
    SDL_Cursor* busy_cursor = nullptr;
    std::unique_ptr<StageWindow> stage;
};
Ui ui;

Uint32 g_wake = 0; // SDL event: something was posted
std::mutex g_posted_mutex;
std::deque<std::function<void()>> g_posted;

// Runs `fn` on the main thread (from a job's thread or a dialog's callback).
void post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(g_posted_mutex);
        g_posted.push_back(std::move(fn));
    }
    SDL_Event e = {};
    e.type = g_wake;
    SDL_PushEvent(&e);
}

void run_posted() {
    for (;;) {
        std::function<void()> fn;
        {
            std::lock_guard<std::mutex> lock(g_posted_mutex);
            if (g_posted.empty())
                return;
            fn = std::move(g_posted.front());
            g_posted.pop_front();
        }
        fn();
    }
}

float px(float v) {
    return std::floor(v * ui.scale + 0.5f);
}

void append_log(const std::string& line) {
    ui.log += line + "\n";
    if (ui.log.size() > 8 * 1024 * 1024)
        ui.log.erase(0, ui.log.find('\n', ui.log.size() - 6 * 1024 * 1024) + 1);
    ui.log_scroll = true;
}

void ask(std::string text, std::vector<std::string> buttons, std::function<void(int)> done) {
    Dialog d;
    d.text = std::move(text);
    d.buttons = std::move(buttons);
    d.done = std::move(done);
    ui.dialogs.push_back(std::move(d));
}

void prompt(std::string label, bool with_stage, std::string value, std::function<void(const std::string&, int)> entered) {
    Dialog d;
    d.text = std::move(label);
    d.buttons = {"OK", "Cancel"};
    d.input = true;
    d.with_stage = with_stage;
    d.value = std::move(value);
    d.entered = std::move(entered);
    ui.dialogs.push_back(std::move(d));
}

SDL_Window* top_window() {
    return ui.stage ? ui.stage->s.wnd : ui.main.wnd;
}

// The desktop's file or folder picker; `then` gets the chosen path. Without a picker (no portal and
// no zenity), the path is typed in.
void pick(bool folder, const std::string& title, const std::string& start, const Filter* filter,
          std::function<void(const std::string&)> then) {
    struct Pick {
        std::function<void(const std::string&)> then;
        std::string title, start;
        bool folder;
        SDL_DialogFileFilter filters[2];
    };
    auto* p = new Pick{std::move(then), title, start, folder, {}};
    int nfilters = 0;
    if (filter) {
        p->filters[0] = {filter->name, filter->extensions};
        p->filters[1] = {"All files", "*"};
        nfilters = 2;
    }
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, p->title.c_str());
    std::error_code ec;
    if (!start.empty() && fs::is_directory(start, ec)) {
        p->start = (fs::path(start) / "").string(); // a folder to start in, not a file name
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, p->start.c_str());
    }
    if (nfilters) {
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, p->filters);
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, nfilters);
    }
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, top_window());
    ui.picking = true;
    // The callback may run on another thread.
    auto picked = [](void* data, const char* const* files, int) {
        auto* p = static_cast<Pick*>(data);
        std::string path = files && files[0] ? files[0] : "", error = files ? "" : SDL_GetError();
        post([p, path, error] {
            std::unique_ptr<Pick> own(p);
            ui.picking = false;
            if (!error.empty()) {
                prompt("No " + std::string(p->folder ? "folder" : "file") + " picker is available (" + error +
                           "). Type the path instead:\n" + p->title,
                       false, p->start, [then = p->then](const std::string& typed, int) { then(typed); });
            } else if (!path.empty()) {
                p->then(path);
            }
        });
    };
    SDL_ShowFileDialogWithProperties(folder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, picked, p, props);
    SDL_DestroyProperties(props);
}

void free_pictures(StageWindow& w) {
    for (auto& [id, tex] : w.pictures)
        if (tex)
            SDL_DestroyTexture(tex);
    w.pictures.clear();
}

void edit_stage(StageEditor e);

struct SdlWindow final : dlcmaker::app::Window {
    void post(std::function<void()> fn) override { ::post(std::move(fn)); }
    void log(const std::string& line) override { append_log(line); }
    void clear_log() override { ui.log.clear(); }
    void ask(const std::string& text, const std::vector<std::string>& buttons, std::function<void(int)> done) override {
        ::ask(text, buttons, std::move(done));
    }
    void prompt(const std::string&, const std::string& label, bool with_stage, std::function<void(const std::string&, int)> entered) override {
        ::prompt(label, with_stage, "", std::move(entered));
    }
    void pick(bool folder, const std::string& title, const std::string& start, const Filter* filter,
              std::function<void(const std::string&)> then) override {
        ::pick(folder, title, start, filter, std::move(then));
    }
    void model_shown() override {}     // drawn from the maker each frame
    void selection_shown() override {}
    void state_changed() override {}
    void stages_read() override {
        if (ui.stage)
            free_pictures(*ui.stage);
    }
    void edit_stage(StageEditor e) override { ::edit_stage(std::move(e)); }
    void quit() override { ui.quit = true; }
};
SdlWindow win;
Maker maker(win);

// --- images --------------------------------------------------------------------------------------

// `path` as RGBA pixels (png or jpg, the core's stb decoders; freed with stbi_image_free); null when it
// cannot be read.
unsigned char* load_rgba(const fs::path& path, int* w, int* h) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return nullptr;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int n = 0;
    return stbi_load_from_memory(reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()), w, h, &n, 4);
}

// `path` as a texture; null when it cannot be read.
SDL_Texture* load_texture(SDL_Renderer* ren, const std::string& path, int* w = nullptr, int* h = nullptr) {
    int iw = 0, ih = 0;
    unsigned char* pixels = load_rgba(path, &iw, &ih);
    if (!pixels)
        return nullptr;
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, iw, ih);
    if (tex) {
        SDL_UpdateTexture(tex, nullptr, pixels, iw * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    }
    stbi_image_free(pixels);
    if (w)
        *w = iw;
    if (h)
        *h = ih;
    return tex;
}

ImTextureRef tex_ref(SDL_Texture* tex) {
    return ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(tex)));
}

// `tex` (w x h) fitted into the box at `a` (screen coordinates), centred.
void draw_fitted(ImDrawList* dl, SDL_Texture* tex, int w, int h, ImVec2 a, ImVec2 size) {
    if (!tex || w <= 0 || h <= 0)
        return;
    float s = std::min(size.x / static_cast<float>(w), size.y / static_cast<float>(h));
    ImVec2 d(std::floor(w * s), std::floor(h * s));
    ImVec2 o(a.x + std::floor((size.x - d.x) / 2), a.y + std::floor((size.y - d.y) / 2));
    dl->AddImage(tex_ref(tex), o, ImVec2(o.x + d.x, o.y + d.y));
}

// The selection's image for `p`, reloaded only when the file changed.
void update_preview(Preview& p) {
    std::string path = maker.logo_file(p.key);
    std::string key = dlcmaker::app::file_stamp(path);
    if (key == p.shown)
        return;
    p.shown = key;
    if (p.tex)
        SDL_DestroyTexture(p.tex);
    p.tex = key.empty() ? nullptr : load_texture(ui.main.ren, path, &p.w, &p.h);
}

// The text cut to `width` with an ellipsis.
std::string ellipsis(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width)
        return text;
    std::string s = text;
    while (!s.empty()) {
        do
            s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);
        if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0)
            s.pop_back(); // a cut sequence's lead byte
        if (ImGui::CalcTextSize((s + "…").c_str()).x <= width)
            return s + "…";
    }
    return "…";
}

ImU32 rgb(int r, int g, int b) {
    return IM_COL32(r, g, b, 255);
}

// A button at (x, y) in the current window, w x h.
bool button_at(const char* label, float x, float y, float w, float h, bool enabled = true) {
    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::Button(label, ImVec2(w, h));
    ImGui::EndDisabled();
    return pressed;
}

void text_at(const char* text, float x, float y) {
    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::TextUnformatted(text);
}

// A combo box of `items` at the cursor; true when the choice changed (`sel` holds it).
bool combo(const char* id, const std::vector<std::string>& items, int& sel, float width) {
    ImGui::SetNextItemWidth(width);
    bool changed = false;
    const char* shown = sel >= 0 && sel < static_cast<int>(items.size()) ? items[static_cast<size_t>(sel)].c_str() : "";
    if (ImGui::BeginCombo(id, shown, ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            bool is = i == sel;
            if (ImGui::Selectable((items[static_cast<size_t>(i)] + "##" + std::to_string(i)).c_str(), is) && !is) {
                sel = i;
                changed = true;
            }
            if (is)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

// --- windows -------------------------------------------------------------------------------------

void style_context(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(theatrhythm_font_ttf),
                                   static_cast<int>(theatrhythm_font_ttf_end - theatrhythm_font_ttf), 14.0f * scale, &cfg);
    // Japanese and other titles: the desktop's font for them, merged in (glyphs load as they are used).
    static std::string cjk = [] {
        std::string path;
        if (FILE* f = popen("fc-match -f '%{file}' 'sans-serif:lang=ja' 2>/dev/null", "r")) {
            char buf[1024];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            pclose(f);
            path.assign(buf, n);
        }
        std::error_code ec;
        std::string ext = lower(fs::path(path).extension().string());
        return fs::is_regular_file(path, ec) && (ext == ".ttf" || ext == ".otf" || ext == ".ttc") &&
                       lower(path).find("dejavu") == std::string::npos
                   ? path
                   : std::string();
    }();
    if (!cjk.empty()) {
        ImFontConfig merge;
        merge.MergeMode = true;
        io.Fonts->AddFontFromFileTTF(cjk.c_str(), 14.0f * scale, &merge);
    }
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsLight(&style);
    style.WindowPadding = ImVec2(8, 8);
    style.FramePadding = ImVec2(6, 5);
    style.ItemSpacing = ImVec2(6, 4);
    style.FrameBorderSize = 1;
    style.ChildBorderSize = 1;
    style.FrameRounding = 2;
    style.GrabRounding = 2;
    style.PopupRounding = 2;
    style.WindowRounding = 0;
    style.ScrollbarSize = 14;
    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.94f, 0.94f, 0.94f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_Border] = ImVec4(0.67f, 0.67f, 0.67f, 1);
    c[ImGuiCol_Button] = ImVec4(0.88f, 0.88f, 0.88f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.90f, 0.94f, 0.99f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.80f, 0.88f, 0.97f, 1);
    c[ImGuiCol_Header] = ImVec4(0.80f, 0.88f, 0.97f, 1);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.90f, 0.94f, 0.99f, 1);
    c[ImGuiCol_HeaderActive] = ImVec4(0.75f, 0.85f, 0.97f, 1);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.94f, 0.94f, 0.94f, 1);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.25f);
    style.ScaleAllSizes(scale);
}

bool make_surface(Surface& s, const char* title, int w, int h, SDL_WindowFlags flags) {
    s.wnd = SDL_CreateWindow(title, w, h, flags | SDL_WINDOW_HIDDEN);
    if (!s.wnd)
        return false;
    s.ren = SDL_CreateRenderer(s.wnd, nullptr);
    if (!s.ren) {
        SDL_DestroyWindow(s.wnd);
        s.wnd = nullptr;
        return false;
    }
    SDL_SetRenderVSync(s.ren, 1);
    ImGuiContext* previous = ImGui::GetCurrentContext();
    s.ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(s.ctx);
    style_context(ui.scale);
    ImGui_ImplSDL3_InitForSDLRenderer(s.wnd, s.ren);
    ImGui_ImplSDLRenderer3_Init(s.ren);
    if (previous)
        ImGui::SetCurrentContext(previous);
    return true;
}

void destroy_surface(Surface& s) {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(s.ctx);
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(s.ctx);
    ImGui::SetCurrentContext(previous == s.ctx ? nullptr : previous);
    SDL_DestroyRenderer(s.ren);
    SDL_DestroyWindow(s.wnd);
    s = {};
}

void begin_frame(Surface& s) {
    ImGui::SetCurrentContext(s.ctx);
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##window", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
}

void end_frame(Surface& s) {
    ImGui::End();
    ImGui::Render();
    ImGuiIO& io = ImGui::GetIO();
    SDL_SetRenderScale(s.ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(s.ren, 240, 240, 240, 255);
    SDL_RenderClear(s.ren);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), s.ren);
    SDL_RenderPresent(s.ren);
}

// The front dialog over the current window.
void draw_dialogs() {
    if (ui.dialogs.empty())
        return;
    Dialog& d = ui.dialogs.front();
    const char* id = "##dialog";
    if (d.shown_in != ImGui::GetCurrentContext()) {
        ImGui::OpenPopup(id);
        d.shown_in = ImGui::GetCurrentContext();
    }
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 3), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(px(380), 0), ImVec2(std::max(px(380), io.DisplaySize.x - px(40)), io.DisplaySize.y - px(40)));
    int answer = -2;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(12), px(12)));
    if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::PushTextWrapPos(std::max(px(420), std::min(px(640), io.DisplaySize.x - px(80))));
        ImGui::TextUnformatted(d.text.c_str());
        ImGui::PopTextWrapPos();
        bool enter = false;
        if (d.input) {
            ImGui::Spacing();
            if (ImGui::IsWindowAppearing())
                ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(std::max(px(400), ImGui::GetContentRegionAvail().x));
            enter = ImGui::InputText("##value", &d.value, ImGuiInputTextFlags_EnterReturnsTrue);
            if (d.with_stage) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Stage:");
                ImGui::SameLine();
                std::vector<std::string> names(kStageNames, kStageNames + kNewSongStages);
                combo("##stage", names, d.stage, ImGui::GetContentRegionAvail().x);
            }
        }
        ImGui::Spacing();
        ImGui::Spacing();
        float bw = px(90), total = d.buttons.size() * bw + (d.buttons.size() - 1) * px(6);
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - total));
        for (size_t i = 0; i < d.buttons.size(); ++i) {
            if (i)
                ImGui::SameLine(0, px(6));
            if (ImGui::Button(d.buttons[i].c_str(), ImVec2(bw, px(28))))
                answer = static_cast<int>(i);
        }
        if (enter || (!d.input && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
            answer = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            answer = d.buttons.size() > 1 ? static_cast<int>(d.buttons.size()) - 1 : 0;
        if (answer != -2)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (answer == -2)
        return;
    Dialog done = std::move(ui.dialogs.front());
    ui.dialogs.pop_front();
    if (done.input) {
        std::string name = strip(done.value);
        if (answer == 0 && !name.empty() && done.entered)
            done.entered(name, done.stage);
    } else if (done.done) {
        done.done(answer);
    }
}

// --- stage editor --------------------------------------------------------------------------------
// The core's StageEditor in a window of its own (A), its enemy list in a scrolling panel. Clicking a
// monster, + or Add wave opens the monster picker (B), which widens the window to the right without
// moving A.

constexpr int kEdWidth = 880, kEdHeight = 620, kEdFieldHeight = 330, kSideWidth = 340, kWaveRow = 86, kTile = 92, kImage = 56, kCell = 84;

SDL_Texture* monster_texture(int id, int* w, int* h) {
    StageWindow& sw = *ui.stage;
    auto it = maker.stages.monsters.find(id);
    if (it == maker.stages.monsters.end() || it->second.image.empty())
        return nullptr;
    auto [pic, fresh] = sw.pictures.try_emplace(id, nullptr);
    if (fresh)
        pic->second = load_texture(sw.s.ren, it->second.image);
    float fw = 0, fh = 0;
    if (pic->second)
        SDL_GetTextureSize(pic->second, &fw, &fh);
    *w = static_cast<int>(fw);
    *h = static_cast<int>(fh);
    return pic->second;
}

// The window's width: A alone, or A and the picker. A stays where it is.
void ed_resize(bool side) {
    StageWindow& sw = *ui.stage;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(sw.s.wnd, &x, &y);
    SDL_GetWindowSize(sw.s.wnd, &w, &h);
    int nw = static_cast<int>(px(kEdWidth + (side ? kSideWidth : 0)));
    int nx = side ? x : sw.home_x;
    if (side) {
        sw.home_x = x;
        SDL_Rect work;
        if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(sw.s.wnd), &work) && nx + nw > work.x + work.w)
            nx = std::max(work.x, work.x + work.w - nw); // no room on the right: the screen's edge wins
    }
    SDL_SetWindowSize(sw.s.wnd, nw, h);
    if (nx != x)
        SDL_SetWindowPosition(sw.s.wnd, nx, y);
}

// After a change to the editor: the picker opened (`was` closed) widens the window, a closed one narrows it.
void ed_changed(bool was) {
    StageWindow& sw = *ui.stage;
    bool now = sw.e.picking();
    if (was != now) {
        if (now)
            sw.grid_top = true; // a fresh search
        ed_resize(now);
    }
}

// A monster picture with its name under it, at screen position (x, y) in a w wide cell; `selected`:
// the one the picker replaces.
void draw_monster(ImDrawList* dl, int id, float x, float y, float w, bool selected) {
    float is = px(kImage);
    ImVec2 a(x + std::floor((w - is) / 2), y), b(a.x + is, a.y + is);
    float f = selected ? px(3) : 1;
    dl->AddRectFilled(ImVec2(a.x - f, a.y - f), ImVec2(b.x + f, b.y + f), selected ? rgb(47, 111, 208) : rgb(204, 202, 196));
    dl->AddRectFilled(a, b, rgb(255, 255, 255));
    int tw = 0, th = 0;
    if (SDL_Texture* tex = monster_texture(id, &tw, &th)) {
        draw_fitted(dl, tex, tw, th, a, ImVec2(is, is));
    } else {
        ImVec2 q = ImGui::CalcTextSize("?");
        dl->AddText(ImVec2(a.x + (is - q.x) / 2, a.y + (is - q.y) / 2), rgb(136, 136, 136), "?");
    }
    std::string name = ellipsis(ui.stage->e.monster_name(id), w - 4);
    ImVec2 n = ImGui::CalcTextSize(name.c_str());
    dl->AddText(ImVec2(x + std::floor((w - n.x) / 2), b.y + px(3)), rgb(0, 0, 0), name.c_str());
}

// The enemy list: one row per wave, then Add wave.
void ed_list_panel(float width, float height) {
    StageWindow& sw = *ui.stage;
    StageEditor& e = sw.e;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::BeginChild("##waves", ImVec2(width, height), ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGui::PopStyleColor();
    if (sw.list_top) {
        ImGui::SetScrollY(0);
        sw.list_top = false;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    enum class Act { None, Pick, Remove, Boss, Up, Delete } act = Act::None;
    int act_wave = 0, act_slot = 0;
    const float gap = px(6), bw = px(70), bh = px(22), W = ImGui::GetContentRegionAvail().x;
    float y = gap;
    for (int wi = 0; wi < static_cast<int>(e.waves.size()); ++wi) {
        const Wave& w = e.waves[static_cast<size_t>(wi)];
        ImGui::PushID(wi);
        ImGui::SetCursorPos(ImVec2(gap, y));
        ImVec2 o = ImGui::GetCursorScreenPos(); // the row's corner on screen
        float rw = W - 2 * gap, rh = px(kWaveRow);
        dl->AddRectFilled(o, ImVec2(o.x + rw, o.y + rh), w.boss ? rgb(163, 65, 45) : rgb(204, 202, 196));
        dl->AddRectFilled(ImVec2(o.x + 1, o.y + 1), ImVec2(o.x + rw - 1, o.y + rh - 1), w.boss ? rgb(251, 233, 227) : rgb(255, 255, 255));
        std::string number = std::to_string(wi + 1);
        ImVec2 ns = ImGui::CalcTextSize(number.c_str());
        dl->AddText(ImVec2(o.x + (px(28) - ns.x) / 2, o.y + (rh - ns.y) / 2), rgb(109, 109, 109), number.c_str());
        if (w.boss) {
            ImVec2 bp(o.x + px(28), o.y + (rh - ns.y) / 2);
            dl->AddText(bp, rgb(163, 65, 45), "Boss");
            dl->AddText(ImVec2(bp.x + 1, bp.y), rgb(163, 65, 45), "Boss"); // bold
        }
        float tx = gap + px(70);
        for (int si = 0; si < static_cast<int>(w.monsters.size()); ++si) {
            ImGui::PushID(si);
            ImGui::SetCursorPos(ImVec2(tx, y));
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##monster", ImVec2(px(kTile), rh)))
                act = Act::Pick, act_wave = wi, act_slot = si;
            draw_monster(dl, w.monsters[static_cast<size_t>(si)], o.x - gap + tx, o.y + px(7), px(kTile), e.pick_wave == wi && e.pick_slot == si);
            float ix = tx + (px(kTile) + px(kImage)) / 2;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
            if (button_at("×", ix - px(10), y + px(3), px(16), px(16)))
                act = Act::Remove, act_wave = wi, act_slot = si;
            ImGui::PopStyleVar();
            ImGui::PopID();
            tx += px(kTile);
        }
        if (w.monsters.size() < kWaveSize) {
            float ix = tx + (px(kTile) - px(kImage)) / 2;
            bool sel = e.pick_wave == wi && e.pick_slot == static_cast<int>(w.monsters.size());
            if (sel)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (button_at("+", ix, y + px(7), px(kImage), px(kImage)))
                act = Act::Pick, act_wave = wi, act_slot = static_cast<int>(w.monsters.size());
            if (sel)
                ImGui::PopStyleColor();
        }
        float bx = gap + rw - px(6) - bw;
        if (button_at(w.boss ? "Not boss" : "Boss", bx, y + px(6), bw, bh))
            act = Act::Boss, act_wave = wi;
        if (button_at("Up", bx, y + px(32), bw, bh, wi > 0))
            act = Act::Up, act_wave = wi;
        if (button_at("Delete", bx, y + px(58), bw, bh))
            act = Act::Delete, act_wave = wi;
        ImGui::PopID();
        y += rh + gap;
    }
    if (static_cast<int>(e.waves.size()) < kWaves) {
        bool sel = e.pick_wave == static_cast<int>(e.waves.size());
        if (sel)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (button_at("Add wave", gap, y, px(100), px(28)))
            act = Act::Pick, act_wave = static_cast<int>(e.waves.size()), act_slot = 0;
        if (sel)
            ImGui::PopStyleColor();
        y += px(28) + gap;
    }
    ImGui::SetCursorPos(ImVec2(0, y));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
    if (act == Act::None)
        return;
    bool was = e.picking();
    switch (act) {
    case Act::Pick:
        e.open_picker(act_wave, act_slot);
        sw.focus_search = true;
        break;
    case Act::Remove: e.remove_monster(act_wave, act_slot); break;
    case Act::Boss: e.toggle_boss(act_wave); break;
    case Act::Up: e.move_up(act_wave); break;
    case Act::Delete: e.remove_wave(act_wave); break;
    case Act::None: break;
    }
    ed_changed(was);
}

// The monster picker's grid: every monster of the search, three to a row.
void ed_grid_panel(float width, float height) {
    StageWindow& sw = *ui.stage;
    const std::vector<int>& shown = sw.e.shown;
    ImGui::BeginChild("##grid", ImVec2(width, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    if (sw.grid_top) {
        ImGui::SetScrollY(0);
        sw.grid_top = false;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cw = std::floor(ImGui::GetContentRegionAvail().x / 3), top = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
    int picked = -1;
    for (size_t i = 0; i < shown.size(); ++i) {
        float x = static_cast<float>(i % 3) * cw, y = px(6) + static_cast<float>(i / 3) * px(kCell);
        ImGui::SetCursorPos(ImVec2(x, y));
        if (y + px(kCell) < top - px(kCell) || y > top + view + px(kCell)) // off screen: only its room
            continue;
        ImGui::PushID(static_cast<int>(i));
        ImVec2 o = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##m", ImVec2(cw, px(kCell))))
            picked = shown[i];
        if (ImGui::IsItemHovered())
            dl->AddRectFilled(o, ImVec2(o.x + cw, o.y + px(kCell)), rgb(229, 239, 251));
        draw_monster(dl, shown[i], o.x, o.y + px(4), cw, false);
        ImGui::PopID();
    }
    ImGui::SetCursorPos(ImVec2(0, px(6) + static_cast<float>((shown.size() + 2) / 3) * px(kCell)));
    ImGui::Dummy(ImVec2(1, 1));
    if (shown.empty()) {
        const char* note = "No monster by that name.";
        ImGui::SetCursorPos(ImVec2((ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(note).x) / 2, px(20)));
        ImGui::TextDisabled("%s", note);
    }
    ImGui::EndChild();
    if (picked < 0)
        return;
    sw.e.place(picked);
    ed_changed(true);
}

template <class V, class X>
int index_of(const V& v, const X& x) {
    auto it = std::find(v.begin(), v.end(), x);
    return it == v.end() ? 0 : static_cast<int>(it - v.begin());
}

void ed_frame() {
    StageWindow& sw = *ui.stage;
    StageEditor& e = sw.e;
    begin_frame(sw.s);
    bool modal = !ui.dialogs.empty();
    ImGui::BeginDisabled(ui.picking);
    const float A = px(kEdWidth), H = ImGui::GetIO().DisplaySize.y, m = px(12), rh = ImGui::GetFrameHeight(), bh = px(28),
                gap = px(6), lw = std::max(px(86), std::max(ImGui::CalcTextSize("Start from:").x, ImGui::CalcTextSize("Background:").x) + px(8)),
                cw = px(250), rb = px(90);
    float y1 = m, y2 = y1 + rh + px(10), x2 = m + lw + cw + gap, w2 = A - m - rb - gap - x2;
    if (e.field) // the background row first, Random on it, the preview under it
        y2 = y1;
    std::vector<std::string> series = e.series();
    bool was = e.picking();
    if (!e.field) {
        text_at("Start from:", m, y1 + (rh - ImGui::GetTextLineHeight()) / 2);
        ImGui::SetCursorPos(ImVec2(m + lw, y1));
        int si = index_of(series, e.own_series());
        if (combo("##series", series, si, cw)) {
            e.choose_series(si);
            sw.list_top = true;
        }
        std::vector<std::string> titles;
        std::vector<int> numbers;
        for (auto& [number, title] : e.songs()) {
            numbers.push_back(number);
            titles.push_back(title);
        }
        ImGui::SetCursorPos(ImVec2(x2, y1));
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        int ti = index_of(numbers, e.from);
        if (combo("##song", titles, ti, w2)) {
            e.start(numbers[static_cast<size_t>(ti)]);
            sw.list_top = true;
        }
    }
    if (button_at("Random", A - m - rb, (e.field ? y2 : y1) - px(2), rb, bh)) {
        e.random();
        sw.list_top = true;
    }
    text_at("Background:", m, y2 + (rh - ImGui::GetTextLineHeight()) / 2);
    ImGui::SetCursorPos(ImVec2(m + lw, y2));
    int bsi = index_of(series, e.bg_series);
    if (combo("##bgseries", series, bsi, cw))
        e.choose_bg_series(bsi);
    std::vector<std::string> names, ids;
    for (auto& [id, title] : e.backgrounds()) {
        ids.push_back(id);
        names.push_back(title);
    }
    ImGui::SetCursorPos(ImVec2(x2, y2));
    int bi = index_of(ids, e.background);
    if (combo("##bg", names, bi, w2))
        e.choose_background(ids[static_cast<size_t>(bi)]);
    float cy = y2 + rh + px(14), fy = H - m - bh, pw = px(220);
    // The background's box: its name (no pictures of backgrounds yet).
    {
        ImGui::SetCursorPos(ImVec2(m, cy));
        ImVec2 o = ImGui::GetCursorScreenPos(), size(e.field ? A - 2 * m : pw, e.field ? fy - px(10) - cy : px(150));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), rgb(160, 160, 160));
        std::string text = e.background_name();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x - px(8));
        ImGui::SetCursorPos(ImVec2(m + px(4), cy + px(8)));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::Spacing();
        ImGui::SetCursorPosX(m + px(4));
        ImGui::TextDisabled("No picture of this background yet.");
        ImGui::PopTextWrapPos();
    }
    ed_changed(was); // a new start closed the picker
    if (!e.field) {
        ImGui::SetCursorPos(ImVec2(m + pw + px(12), cy));
        ed_list_panel(A - m - (m + pw + px(12)), fy - px(10) - cy);
    }
    was = e.picking();
    if (button_at("Restore default", m, fy, px(120), bh, !e.same())) {
        e.restore();
        sw.list_top = true;
    }
    if (button_at("Cancel", A - m - 2 * rb - gap, fy, rb, bh))
        sw.finished = true;
    if (button_at("Done", A - m - rb, fy, rb, bh))
        sw.ok = sw.finished = true;
    if (e.picking()) {
        float S = px(kSideWidth), cb = px(80);
        ImVec2 o = ImGui::GetWindowPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(o.x + A, o.y), ImVec2(o.x + A, o.y + H), rgb(160, 160, 160), 2);
        ImGui::SetCursorPos(ImVec2(A + m, m));
        ImGui::SetNextItemWidth(S - 2 * m - cb - gap);
        if (sw.focus_search) {
            ImGui::SetKeyboardFocusHere();
            sw.focus_search = false;
        }
        if (ImGui::InputTextWithHint("##search", "Search monsters", &e.search)) {
            e.filter();
            sw.grid_top = true;
        }
        if (button_at("Close", A + S - m - cb, m - px(2), cb, bh))
            e.close_picker();
        ImGui::SetCursorPos(ImVec2(A + m, m + rh + px(10)));
        if (e.picking())
            ed_grid_panel(S - 2 * m, H - m - (m + rh + px(10)));
    }
    // Esc closes the picker first, then the editor; Enter is Done.
    if (!modal && !ui.picking && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (e.picking())
            e.close_picker();
        else
            sw.finished = true;
    }
    if (!modal && !ui.picking && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
        sw.ok = sw.finished = true;
    ed_changed(was);
    ImGui::EndDisabled();
    draw_dialogs();
    end_frame(sw.s);
}

void close_stage_editor() {
    std::unique_ptr<StageWindow> done = std::move(ui.stage);
    free_pictures(*done);
    destroy_surface(done->s);
    SDL_RaiseWindow(ui.main.wnd);
    maker.stage_closed(done->e, done->ok);
}

// The selected battle or field song's stage, in a window of its own; Done saves it to its song.json.
void edit_stage(StageEditor e) {
    auto sw = std::make_unique<StageWindow>();
    sw->e = std::move(e);
    SDL_Rect work = {0, 0, 1920, 1080};
    SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(ui.main.wnd), &work);
    int w = static_cast<int>(px(kEdWidth)), h = std::min(static_cast<int>(px(sw->e.field ? kEdFieldHeight : kEdHeight)), work.h - static_cast<int>(px(60)));
    if (!make_surface(sw->s, sw->e.title().c_str(), w, h, 0)) {
        maker.stage_closed(sw->e, false);
        maker.message(std::string("Cannot open the stage editor's window (") + SDL_GetError() + ").");
        return;
    }
    int ox = 0, oy = 0, ow = 0, oh = 0;
    SDL_GetWindowPosition(ui.main.wnd, &ox, &oy);
    SDL_GetWindowSize(ui.main.wnd, &ow, &oh);
    SDL_SetWindowParent(sw->s.wnd, ui.main.wnd);
    SDL_SetWindowModal(sw->s.wnd, true);
    SDL_SetWindowPosition(sw->s.wnd, std::clamp(ox + (ow - w) / 2, work.x, std::max(work.x, work.x + work.w - w)),
                          std::clamp(oy + (oh - h) / 2, work.y, std::max(work.y, work.y + work.h - h)));
    SDL_ShowWindow(sw->s.wnd);
    SDL_RaiseWindow(sw->s.wnd);
    ui.stage = std::move(sw);
}

// --- the main window -----------------------------------------------------------------------------

// Layout constants in 96-dpi units, as main.cpp's.
constexpr int kMargin = 12, kButton = 96, kGap = 6, kLabel = 118, kTreeWidth = 260, kBottom = 150;

void table(const char* id, std::initializer_list<std::pair<const char*, float>> cols, const std::vector<std::vector<std::string>>& rows,
           ImVec2 size) {
    ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                            ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable(id, static_cast<int>(cols.size()), flags, size))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    int i = 0;
    for (auto& [name, width] : cols)
        ImGui::TableSetupColumn(name, width > 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch,
                                width > 0 ? px(width) : 0, i++);
    ImGui::TableHeadersRow();
    for (const auto& row : rows) {
        ImGui::TableNextRow();
        for (size_t c = 0; c < row.size() && c < cols.size(); ++c) {
            ImGui::TableSetColumnIndex(static_cast<int>(c));
            ImGui::TextUnformatted(row[c].c_str());
            if (c + 1 == cols.size() && ImGui::IsItemHovered() && ImGui::CalcTextSize(row[c].c_str()).x > ImGui::GetColumnWidth())
                ImGui::SetTooltip("%s", row[c].c_str());
        }
    }
    ImGui::EndTable();
}

// A path box with its label and a Browse... button.
void folder_row(const char* label, Folder which, std::string& value, const char* hint, float y, float W, float lx) {
    const float m = px(kMargin), bw = px(kButton), bh = px(28), rh = ImGui::GetFrameHeight();
    text_at(label, m, y + (rh - ImGui::GetTextLineHeight()) / 2);
    ImGui::SetCursorPos(ImVec2(m + lx, y));
    ImGui::SetNextItemWidth(W - 2 * m - lx - bw - px(kGap));
    ImGui::PushID(label);
    if (ImGui::InputTextWithHint("##path", hint, &value, ImGuiInputTextFlags_EnterReturnsTrue))
        maker.folder_entered(which);
    if (ImGui::IsItemDeactivatedAfterEdit())
        maker.store_settings();
    if (button_at("Browse...", W - m - bw, y - (bh - rh) / 2, bw, bh))
        maker.browse(which);
    ImGui::PopID();
}

void open_folder() {
    std::string folder = maker.folder_to_open();
    if (!folder.empty() && !start_detached({"xdg-open", folder}))
        maker.message("Cannot open " + folder + " (xdg-open is missing).");
}

void main_frame() {
    begin_frame(ui.main);
    bool editing = ui.stage != nullptr;
    bool locked = maker.busy || ui.picking || editing;
    bool blocked = ui.picking || editing || !ui.dialogs.empty(); // nothing behind a box or a picker takes input
    ImGui::BeginDisabled(ui.picking || editing);
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y, m = px(kMargin), bh = px(28), rh = ImGui::GetFrameHeight(), gap = px(kGap);
    const float bw = std::max(px(kButton), ImGui::CalcTextSize("Export packs...").x + 2 * ImGui::GetStyle().FramePadding.x);
    const float lx = std::max(px(112), std::max({ImGui::CalcTextSize("Project folder:").x, ImGui::CalcTextSize("Game folder:").x,
                                                 ImGui::CalcTextSize("Save folder:").x}) + px(8));
    const float by_off = (bh - rh) / 2; // buttons sit centred on their row's boxes

    // Top: the project folder.
    float y = m;
    text_at("Project folder:", m, y + (rh - ImGui::GetTextLineHeight()) / 2);
    float bx = W - m - bw;
    ImGui::BeginDisabled(maker.busy);
    if (button_at("Open folder", bx, y - by_off, bw, bh))
        open_folder();
    if (button_at("Reload", bx -= bw + gap, y - by_off, bw, bh))
        maker.reload_asked();
    if (button_at("Browse...", bx -= bw + gap, y - by_off, bw, bh))
        maker.browse(Folder::Workspace);
    ImGui::SetCursorPos(ImVec2(m + lx, y));
    ImGui::SetNextItemWidth(bx - gap - m - lx);
    if (ImGui::InputTextWithHint("##workspace", "a folder of DLC folders, or one DLC folder", &maker.workspace,
                                 ImGuiInputTextFlags_EnterReturnsTrue)) // Enter in the project folder reloads
        maker.folder_entered(Folder::Workspace);
    ImGui::EndDisabled();

    // Bottom: buttons, the game and save folders, then the problems and the log.
    float fb = H - m - bh;
    ImGui::BeginDisabled(maker.busy);
    if (button_at("Check", W - m - 4 * bw - 3 * gap, fb, bw, bh))
        maker.run_command("check");
    if (button_at("Export packs...", W - m - 3 * bw - 2 * gap, fb, bw, bh))
        maker.run_command("build");
    if (button_at("Install", W - m - 2 * bw - gap, fb, bw, bh))
        maker.run_command("install");
    if (button_at("Exit", W - m - bw, fb, bw, bh))
        maker.request_close();
    float sy = fb - px(10) - rh, gy = sy - gap - rh;
    folder_row("Game folder:", Folder::Game, maker.game, "your game dump (needed to build)", gy, W, lx);
    folder_row("Save folder:", Folder::Save, maker.save, "the game's save folder (Install puts packs in its addcont folder)", sy, W, lx);
    ImGui::EndDisabled();
    // The problems and the log are kBottom high, less what a song's charts need to show all four rows (down
    // to half of that) under the selection's fields.
    float top = y + bh + px(10), label_h = ImGui::GetTextLineHeightWithSpacing() + px(6), bottom = px(kBottom);
    if (maker.selected_song()) {
        int rows[2] = {0, 0};
        for (const Field& f : maker.fields)
            if (maker.visible(f))
                ++rows[dlcmaker::app::file_row(f.spec->kind)];
        float fields_end = top + px(28) + static_cast<float>((rows[0] + 1) / 2 + (rows[1] + 1) / 2) * (rh + gap) + px(8) + px(4);
        float need = 5 * (ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y) + px(6);
        float room = gy - px(12) - px(kBottom) - label_h - fields_end;
        bottom = std::clamp(px(kBottom) - (need - room), std::floor(px(kBottom) / 2), px(kBottom));
    }
    float ly = gy - px(12) - bottom, half = std::floor((W - 3 * m) * 3 / 5);
    text_at("Problems:", m, ly - ImGui::GetTextLineHeightWithSpacing());
    ImGui::SetCursorPos(ImVec2(m, ly));
    table("##problems", {{"Type", 64}, {"Location", 170}, {"Description", 0}}, maker.problem_rows, ImVec2(half, bottom));
    text_at("Log:", 2 * m + half, ly - ImGui::GetTextLineHeightWithSpacing());
    ImGui::SetCursorPos(ImVec2(2 * m + half, ly));
    ImGui::BeginChild("##log", ImVec2(W - 3 * m - half, bottom), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(ui.log.c_str(), ui.log.c_str() + ui.log.size());
    if (ui.log_scroll) {
        ImGui::SetScrollHereY(1.0f);
        ui.log_scroll = false;
    }
    if (ImGui::BeginPopupContextWindow("##logmenu")) {
        if (ImGui::MenuItem("Copy the log"))
            SDL_SetClipboardText(ui.log.c_str());
        ImGui::EndPopup();
    }
    ImGui::EndChild();

    // Middle: the tree, and the selection's heading with Save beside it, its fields and a song's charts.
    float mid_bottom = ly - label_h;
    float tw = px(kTreeWidth);
    ImGui::SetCursorPos(ImVec2(m, top));
    ImGui::BeginDisabled(maker.busy);
    ImGui::BeginChild("##tree", ImVec2(tw, mid_bottom - top - bh - gap), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    int click_dlc = -2, click_song = -2;
    for (size_t i = 0; i < maker.model.dlcs.size(); ++i) {
        const Dlc& d = maker.model.dlcs[i];
        ImGuiTreeNodeFlags f = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (maker.sel_dlc == static_cast<int>(i) && maker.sel_song < 0)
            f |= ImGuiTreeNodeFlags_Selected;
        bool open = ImGui::TreeNodeEx((dlcmaker::app::dlc_text(d) + "###dlc" + d.r["folder"]).c_str(), f);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            click_dlc = static_cast<int>(i), click_song = -1;
        if (!open)
            continue;
        for (size_t j = 0; j < d.songs.size(); ++j) {
            ImGuiTreeNodeFlags sf = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (maker.sel_dlc == static_cast<int>(i) && maker.sel_song == static_cast<int>(j))
                sf |= ImGuiTreeNodeFlags_Selected;
            ImGui::TreeNodeEx((dlcmaker::app::song_text(d.songs[j]) + "###song" + d.songs[j].r["folder"]).c_str(), sf);
            if (ImGui::IsItemClicked())
                click_dlc = static_cast<int>(i), click_song = static_cast<int>(j);
        }
        ImGui::TreePop();
    }
    ImGui::EndChild();
    if (click_dlc >= 0 && (click_dlc != maker.sel_dlc || click_song != maker.sel_song))
        maker.settle("before switching", [click_dlc, click_song] {
            if (click_dlc < static_cast<int>(maker.model.dlcs.size()))
                maker.select(click_dlc, click_song);
        });
    if (button_at("New DLC...", m, mid_bottom - bh, std::floor((tw - gap) / 2), bh))
        maker.new_dlc();
    if (button_at("New song...", m + std::floor((tw + gap) / 2), mid_bottom - bh, tw - std::floor((tw + gap) / 2), bh))
        maker.new_song();
    ImGui::EndDisabled();

    float rx = m + tw + m, rw = W - rx - m;
    {
        ImGui::SetCursorPos(ImVec2(rx, top));
        ImVec2 o = ImGui::GetCursorScreenPos();
        std::string heading = ellipsis(maker.heading, rw - bw - gap);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddText(o, ImGui::GetColorU32(ImGuiCol_Text), heading.c_str());
        dl->AddText(ImVec2(o.x + 1, o.y), ImGui::GetColorU32(ImGuiCol_Text), heading.c_str()); // bold
    }
    float lw = px(kLabel);
    for (const Field& f : maker.fields)
        lw = std::max(lw, ImGui::CalcTextSize(f.spec->label).x + px(8));
    float fy = top + px(28), col = std::floor((rw - px(16)) / 2), cb = px(80);
    bool from_video = maker.audio_from_video();
    ImGui::BeginDisabled(maker.busy);
    bool save_pressed = button_at("Save", rx + rw - bw, top - px(4), bw, bh, maker.dirty);
    bool edited = false;
    const Field* chosen = nullptr; // a Choose... button
    bool editor = false;           // the Stage editor... button
    for (bool files : {false, true}) { // values in two columns, then files in two columns
        int i = 0;
        for (size_t k = 0; k < maker.fields.size(); ++k) {
            Field& f = maker.fields[k];
            bool file = dlcmaker::app::file_row(f.spec->kind);
            if (!maker.visible(f) || file != files)
                continue;
            ImGui::PushID(static_cast<int>(k));
            float x = rx + static_cast<float>(i % 2) * (col + px(16)), row = fy + static_cast<float>(i / 2) * (rh + gap);
            text_at(f.spec->label, x, row + (rh - ImGui::GetTextLineHeight()) / 2);
            ImGui::SetCursorPos(ImVec2(x + lw, row));
            if (f.spec->kind == Kind::Editor) { // the button alone
                if (button_at("Stage editor...", x + lw, row - px(1), px(110), rh + px(2)))
                    editor = true;
            } else if (f.spec->kind == Kind::Check) {
                ImGui::BeginDisabled(!maker.can_tick_audio_box()); // the box needs a video to tick
                if (ImGui::Checkbox(f.spec->cue, &f.check))
                    edited = true;
                ImGui::EndDisabled();
            } else if (file) {
                bool audio_off = std::strcmp(f.spec->key, "audio") == 0 && from_video; // greyed out while the video's is used
                ImGui::BeginDisabled(audio_off);
                ImGui::SetNextItemWidth(col - lw - cb - gap);
                ImGui::InputTextWithHint("##v", f.cue.c_str(), &f.value, ImGuiInputTextFlags_ReadOnly);
                if (button_at("Choose...", x + col - cb, row - px(1), cb, rh + px(2)))
                    chosen = &f;
                ImGui::EndDisabled();
            } else if (f.spec->kind == Kind::Stage) {
                std::vector<std::string> names(std::begin(kStageNames), std::end(kStageNames));
                if (combo("##v", names, f.stage, col - lw))
                    edited = true;
            } else {
                ImGui::SetNextItemWidth(col - lw);
                bool read_only = f.spec->kind == Kind::ReadOnly;
                if (read_only)
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
                if (ImGui::InputTextWithHint("##v", f.cue.c_str(), &f.value,
                                             read_only ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_EnterReturnsTrue))
                    save_pressed = true; // Enter in a field saves
                if (!read_only && ImGui::IsItemEdited())
                    edited = true;
                if (read_only)
                    ImGui::PopStyleColor();
            }
            ImGui::PopID();
            ++i;
        }
        fy += static_cast<float>((i + 1) / 2) * (rh + gap) + (files ? 0 : px(8));
    }
    bool dlc = maker.selected_record() && maker.sel_song < 0;
    if (dlc) { // each logo under its field
        float ph = std::clamp(mid_bottom - fy - px(4), px(60), px(260));
        for (int k = 0; k < 2; ++k) {
            Preview& p = ui.previews[k];
            update_preview(p);
            float x = rx + static_cast<float>(k) * (col + px(16)) + lw, pw = col - lw;
            ImGui::SetCursorPos(ImVec2(x, fy - px(2)));
            ImVec2 o = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRect(ImVec2(o.x - 1, o.y - 1), ImVec2(o.x + pw + 1, o.y + ph + 1), rgb(160, 160, 160));
            if (p.tex) { // logos are mostly transparent: on a checkerboard
                float c8 = px(8);
                dl->PushClipRect(o, ImVec2(o.x + pw, o.y + ph), true);
                for (int cy = 0; cy * c8 < ph; ++cy)
                    for (int cx = 0; cx * c8 < pw; ++cx)
                        dl->AddRectFilled(ImVec2(o.x + cx * c8, o.y + cy * c8), ImVec2(o.x + (cx + 1) * c8, o.y + (cy + 1) * c8),
                                          (cx + cy) % 2 ? rgb(200, 200, 200) : rgb(156, 156, 156));
                draw_fitted(dl, p.tex, p.w, p.h, o, ImVec2(pw, ph));
                dl->PopClipRect();
            }
        }
        fy += ph + gap;
    }
    ImGui::EndDisabled();
    fy += px(4);
    if (maker.selected_song()) {
        ImGui::SetCursorPos(ImVec2(rx, fy));
        table("##charts", {{"Difficulty", 90}, {"Level", 50}, {"Notes", 60}, {"BPM", 60}, {"File", 120}, {"Check", 0}}, maker.chart_rows,
              ImVec2(rw, std::max(px(60), mid_bottom - fy)));
    }
    ImGui::EndDisabled();
    // What was pressed, once the frame's widgets are drawn: each may show the selection again.
    if (edited)
        maker.edited();
    if (save_pressed && !locked)
        maker.save_edits();
    if (chosen)
        maker.choose_file(*chosen);
    if (editor)
        maker.open_stage_editor();
    if (!editing)
        draw_dialogs();
    // The busy cursor over the window while a job runs.
    if (maker.busy && !blocked) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        SDL_SetCursor(ui.busy_cursor);
    } else if (io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    }
    end_frame(ui.main);
}

void set_icon(SDL_Window* wnd) {
    for (const fs::path& png : {maker.root / "theatrhythm-dlcmaker.png", maker.root.parent_path() / "theatrhythm-fbl.png"}) {
        int w = 0, h = 0;
        unsigned char* pixels = load_rgba(png, &w, &h);
        if (!pixels)
            continue;
        if (SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4)) {
            SDL_SetWindowIcon(wnd, s);
            SDL_DestroySurface(s);
        }
        stbi_image_free(pixels);
        return;
    }
}

} // namespace

int main(int argc, char** argv) {
    // With a command it is the command line (the window runs itself so), not the window.
    std::vector<std::string> args = dlcmaker::utf8_args(argc, argv);
    if (!args.empty() && dlcmaker::is_command(args[0]))
        return dlcmaker::cli_main(args);
    // The release is an AppImage (tools/package.py --dlcmaker): it runs from a read-only mount, so its
    // settings and the game release's paths.ini are looked for beside the AppImage file itself.
    maker.root = dlcmaker::exe_path().parent_path();
    if (maker.root.empty())
        maker.root = fs::current_path();
    const char* appimage = std::getenv("APPIMAGE");
    maker.home = appimage && *appimage ? fs::path(appimage).parent_path() : maker.root;
    SDL_SetAppMetadata(kTitle, nullptr, "theatrhythm-dlcmaker");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "theatrhythm-dlcmaker: no display (%s)\n", SDL_GetError());
        return 2;
    }
    g_wake = SDL_RegisterEvents(1);
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    ui.scale = scale >= 0.5f && scale <= 4 ? scale : 1;
    // 1060 x 760 at 96 dpi, within the work area.
    SDL_Rect work = {0, 0, 1920, 1080};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &work);
    int w = std::min(static_cast<int>(px(1060)), work.w), h = std::min(static_cast<int>(px(760)), work.h - static_cast<int>(px(40)));
    if (!make_surface(ui.main, kTitle, w, h, SDL_WINDOW_RESIZABLE)) {
        std::fprintf(stderr, "theatrhythm-dlcmaker: cannot open its window (%s)\n", SDL_GetError());
        SDL_Quit();
        return 2;
    }
    SDL_SetWindowMinimumSize(ui.main.wnd, w, h); // the fixed size, or maximized (resizable only so it can be)
    set_icon(ui.main.wnd);
    ui.busy_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_PROGRESS);
    ImGui::SetCurrentContext(ui.main.ctx);
    maker.load_settings();
    // A release ships ffmpeg next to this program (the commands look there and on PATH themselves).
    if (access((maker.root / "ffmpeg").c_str(), X_OK) == 0 && !std::getenv("THEATRHYTHM_FFMPEG"))
        setenv("THEATRHYTHM_FFMPEG", (maker.root / "ffmpeg").c_str(), 1);
    maker.begin();
    SDL_ShowWindow(ui.main.wnd);

    int frames = 3; // ImGui settles hover and popups over a few frames after each event
    while (!ui.quit) {
        SDL_Event e;
        bool got = SDL_WaitEventTimeout(&e, frames > 0 ? 1 : 250);
        while (got) {
            frames = 3;
            if (e.type == g_wake) {
                // run_posted below
            } else if (e.type == SDL_EVENT_QUIT) {
                if (!ui.stage)
                    maker.request_close();
            } else if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                if (ui.stage && e.window.windowID == SDL_GetWindowID(ui.stage->s.wnd))
                    ui.stage->finished = true;
                else if (!ui.stage)
                    maker.request_close();
            } else {
                SDL_WindowID id = 0;
                if (SDL_Window* ew = SDL_GetWindowFromEvent(&e))
                    id = SDL_GetWindowID(ew);
                if (ui.stage && id == SDL_GetWindowID(ui.stage->s.wnd)) {
                    ImGui::SetCurrentContext(ui.stage->s.ctx);
                    ImGui_ImplSDL3_ProcessEvent(&e);
                } else {
                    // The main window takes no input while the stage editor is open (it is modal).
                    bool input = (e.type >= SDL_EVENT_KEY_DOWN && e.type < SDL_EVENT_JOYSTICK_AXIS_MOTION);
                    if (!(ui.stage && input)) {
                        ImGui::SetCurrentContext(ui.main.ctx);
                        ImGui_ImplSDL3_ProcessEvent(&e);
                    }
                }
            }
            got = SDL_PollEvent(&e);
        }
        run_posted();
        main_frame();
        if (ui.stage) {
            ed_frame();
            if (ui.stage->finished && ui.dialogs.empty())
                close_stage_editor();
        }
        --frames;
    }
    if (ui.stage) {
        ui.stage->ok = false;
        close_stage_editor();
    }
    for (Preview& p : ui.previews)
        if (p.tex)
            SDL_DestroyTexture(p.tex);
    destroy_surface(ui.main);
    SDL_DestroyCursor(ui.busy_cursor);
    SDL_Quit();
    return 0;
}
