// SPDX-License-Identifier: GPL-2.0-or-later
// theatrhythm-dlcmaker.exe: the DLC maker's window, in the style of theatrhythm-setup.exe. It edits a
// project folder, the workspace (DLC folders with dlc.json, song folders with song.json, audio,
// video, art, charts) and checks, builds and installs packs. What it shows and does is the core's
// (../core/maker.h, shared with main_linux.cpp), and all project logic is the core's command line in
// this same exe: the window runs itself with a command (info, set, add-file, new-dlc, new-song, check,
// build, install, stage-data) and shows what it prints. This file draws it with Win32 controls.
//
// Settings (project folder, game folder, save folder, build folder) are kept in dlcmaker.ini next to
// the exe. Its release (tools/package.py --dlcmaker) is this exe with ffmpeg.exe appended, unpacked on
// the first start. Unpacked inside the game's release folder, the game and save folders default to the
// ones the game's paths.ini names (what theatrhythm-setup.exe chose).

#include "../core/commands.h"
#include "../core/maker.h"
#include "../core/util.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <windowsx.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;

namespace {

using dlcmaker::app::Dlc, dlcmaker::app::Field, dlcmaker::app::Filter, dlcmaker::app::Folder, dlcmaker::app::GameStage,
    dlcmaker::app::Kind, dlcmaker::app::Maker, dlcmaker::app::Record, dlcmaker::app::Song, dlcmaker::app::StageEditor,
    dlcmaker::app::Wave;
using dlcmaker::app::kWaves, dlcmaker::app::kWaveSize, dlcmaker::app::kStageNames, dlcmaker::app::kNewSongStages;

// --- text ----------------------------------------------------------------------------------------

std::wstring widen(std::string_view s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), u.data(), n, nullptr, nullptr);
    return u;
}

const std::wstring& title() {
    static const std::wstring t = widen(dlcmaker::app::kTitle);
    return t;
}

// --- window --------------------------------------------------------------------------------------

enum : int {
    kWorkspaceEdit = 101,
    kWorkspaceBrowse,
    kReload,
    kOpenFolder,
    kTree,
    kNewDlc,
    kNewSong,
    kSave,
    kCharts,
    kProblems,
    kLog,
    kGameEdit,
    kGameBrowse,
    kSaveEdit,
    kSaveBrowse,
    kCheck,
    kBuild,
    kInstall,
    kExit,
    kFieldBase = 1000, // + index: the field's control; + 500: its Choose... button
};
constexpr UINT kMsgPosted = WM_APP + 1; // lParam: std::function<void()>*, run on this thread

// A field's controls, by its index in maker.fields.
struct FieldControls {
    HWND label = nullptr, ctrl = nullptr, button = nullptr;
};

// An image shown under its file field (the DLC's logos), rendered to the box's size.
struct Preview {
    const char* key; // the dlc record's field
    HWND wnd = nullptr;
    std::string shown; // file_stamp and box size of the bitmap shown
    HBITMAP bmp = nullptr;
};

struct StageWindow;

struct Ui {
    HWND wnd = nullptr;
    Preview previews[2] = {{"logo", nullptr, "", nullptr}, {"logo_wide", nullptr, "", nullptr}};
    HWND workspace = nullptr, tree = nullptr, heading = nullptr, charts = nullptr, problems = nullptr, log = nullptr;
    HWND game = nullptr, save = nullptr, save_button = nullptr;
    std::vector<HWND> labels;              // static texts laid out with their controls
    std::vector<HWND> inputs;              // disabled while a job runs
    std::vector<FieldControls> fields;     // as maker.fields
    std::map<int, HWND> by_id;
    HFONT font = nullptr, bold = nullptr;
    UINT dpi = 96;
    fs::path tool;                         // the unpacked payload (ffmpeg.exe), if any
    bool populating = false;               // controls filled from the maker: not edits
    std::map<int, HBITMAP> monster_pictures; // rendered when first shown
    StageWindow* stage = nullptr;          // the stage editor, while open
};
Ui ui;

int px(int v) {
    return MulDiv(v, static_cast<int>(ui.dpi), 96);
}

std::wstring text_of(HWND h) {
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(h)), L'\0');
    GetWindowTextW(h, s.data(), static_cast<int>(s.size()) + 1);
    return s;
}

void set_text(HWND h, const std::string& text) {
    SetWindowTextW(h, widen(text).c_str());
}

void append_log(const std::string& line) {
    int end = GetWindowTextLengthW(ui.log);
    SendMessageW(ui.log, EM_SETSEL, end, end);
    SendMessageW(ui.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(widen(line + "\r\n").c_str()));
}

// The shell's file or folder picker. Returns the chosen path, or empty.
std::wstring pick_path(HWND owner, bool folder, const std::wstring& title, const std::wstring& start, const Filter* filter) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
        return L"";
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetTitle(title.c_str());
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    std::wstring name, pattern;
    if (filter) {
        name = widen(filter->name);
        for (const std::string& ext : dlcmaker::app::split(filter->extensions, ';'))
            pattern += (pattern.empty() ? L"*." : L";*.") + widen(ext);
        COMDLG_FILTERSPEC specs[] = {{name.c_str(), pattern.c_str()}, {L"All files", L"*.*"}};
        dlg->SetFileTypes(2, specs);
    }
    std::error_code ec;
    IShellItem* item = nullptr;
    if (!start.empty() && fs::is_directory(start, ec) &&
        SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        dlg->SetFolder(item);
        item->Release();
    }
    std::wstring out;
    IShellItem* result = nullptr;
    if (SUCCEEDED(dlg->Show(owner)) && SUCCEEDED(dlg->GetResult(&result))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            out = path;
            CoTaskMemFree(path);
        }
        result->Release();
    }
    dlg->Release();
    return out;
}

// A small modal prompt: a name, and a stage for a new song.
struct Prompt {
    HWND wnd = nullptr, edit = nullptr, stage = nullptr;
    bool done = false, ok = false;
    std::wstring name;
    int stage_index = 0;
};
Prompt* g_prompt = nullptr;

LRESULT CALLBACK prompt_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND && g_prompt && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        g_prompt->ok = LOWORD(wp) == IDOK;
        g_prompt->name = text_of(g_prompt->edit);
        if (g_prompt->stage)
            g_prompt->stage_index = static_cast<int>(SendMessageW(g_prompt->stage, CB_GETCURSEL, 0, 0));
        g_prompt->done = true;
        return 0;
    }
    if (msg == WM_CLOSE && g_prompt) {
        g_prompt->done = true;
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

std::optional<std::pair<std::string, int>> prompt(const std::wstring& caption, const std::wstring& label, bool with_stage) {
    Prompt p;
    g_prompt = &p;
    const int w = 420, h = with_stage ? 170 : 130;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r = {0, 0, px(w), px(h)};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_DLGMODALFRAME, ui.dpi);
    RECT owner;
    GetWindowRect(ui.wnd, &owner);
    int x = owner.left + ((owner.right - owner.left) - (r.right - r.left)) / 2;
    int y = owner.top + ((owner.bottom - owner.top) - (r.bottom - r.top)) / 3;
    p.wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"theatrhythm_dlcmaker_prompt", caption.c_str(), style, x, y, r.right - r.left,
                            r.bottom - r.top, ui.wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int cx, int cy, int cw, int ch, int id, DWORD ex = 0) {
        HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | st, px(cx), px(cy), px(cw), px(ch), p.wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), FALSE);
        return c;
    };
    add(WC_STATICW, label.c_str(), 0, 12, 12, w - 24, 18, 0);
    p.edit = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, 12, 34, w - 24, 24, 100, WS_EX_CLIENTEDGE);
    int by = 76;
    if (with_stage) {
        add(WC_STATICW, L"Stage:", 0, 12, 74, 60, 18, 0);
        p.stage = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 72, 70, w - 84, 200, 101);
        for (int k = 0; k < kNewSongStages; ++k)
            SendMessageW(p.stage, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(kStageNames[k]).c_str()));
        SendMessageW(p.stage, CB_SETCURSEL, 0, 0);
        by = 116;
    }
    add(WC_BUTTONW, L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, w - 12 - 180 - 6, by, 90, 28, IDOK);
    add(WC_BUTTONW, L"Cancel", WS_TABSTOP, w - 12 - 90, by, 90, 28, IDCANCEL);
    EnableWindow(ui.wnd, FALSE);
    ShowWindow(p.wnd, SW_SHOW);
    SetFocus(p.edit);
    MSG msg;
    while (!p.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(p.wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(ui.wnd, TRUE);
    DestroyWindow(p.wnd);
    SetForegroundWindow(ui.wnd);
    g_prompt = nullptr;
    std::string name = dlcmaker::app::strip(narrow(p.name));
    if (!p.ok || name.empty())
        return std::nullopt;
    return std::make_pair(name, p.stage_index);
}

// --- images --------------------------------------------------------------------------------------

// `path` fitted into a w x h 24-bit bitmap on a checkerboard (logos are mostly transparent) or on white,
// with WIC (png, jpg; webp where Windows has its codec). Null when it cannot be read.
HBITMAP render_image(const std::wstring& path, int w, int h, bool checker) {
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    HBITMAP bmp = nullptr;
    UINT iw = 0, ih = 0;
    if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&iw, &ih)) && iw && ih) {
        double scale = std::min(static_cast<double>(w) / iw, static_cast<double>(h) / ih);
        UINT tw = std::max(1u, static_cast<UINT>(iw * scale)), th = std::max(1u, static_cast<UINT>(ih * scale));
        std::vector<BYTE> src(static_cast<size_t>(tw) * th * 4);
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame, tw, th, WICBitmapInterpolationModeFant)) &&
            SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->CopyPixels(nullptr, tw * 4, static_cast<UINT>(src.size()), src.data()))) {
            BITMAPINFO bi = {};
            bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
            void* bits = nullptr;
            bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (bmp) {
                const int stride = (w * 3 + 3) & ~3, ox = (w - static_cast<int>(tw)) / 2, oy = (h - static_cast<int>(th)) / 2;
                auto* out = static_cast<BYTE*>(bits);
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        BYTE bg = !checker ? 0xFF : ((x / 8 + y / 8) % 2) ? 0xC8 : 0x9C;
                        BYTE* d = out + y * stride + x * 3;
                        int sx = x - ox, sy = y - oy;
                        if (sx < 0 || sy < 0 || sx >= static_cast<int>(tw) || sy >= static_cast<int>(th)) {
                            d[0] = d[1] = d[2] = bg;
                            continue;
                        }
                        const BYTE* p = &src[(static_cast<size_t>(sy) * tw + sx) * 4]; // premultiplied BGRA
                        for (int c = 0; c < 3; ++c)
                            d[c] = static_cast<BYTE>(p[c] + bg * (255 - p[3]) / 255);
                    }
                }
            }
        }
    }
    for (IUnknown* u : std::initializer_list<IUnknown*>{conv, scaler, frame, dec, wic})
        if (u)
            u->Release();
    return bmp;
}

void free_monster_pictures() {
    for (auto& [id, bmp] : ui.monster_pictures)
        if (bmp)
            DeleteObject(bmp);
    ui.monster_pictures.clear();
}

// --- the maker's window --------------------------------------------------------------------------

void fill_controls();
void layout();
void update_state();
void edit_stage(StageEditor e);

struct Win32Window final : dlcmaker::app::Window {
    void post(std::function<void()> fn) override {
        auto* p = new std::function<void()>(std::move(fn));
        if (!PostMessageW(ui.wnd, kMsgPosted, 0, reinterpret_cast<LPARAM>(p)))
            delete p; // the window is gone
    }
    void log(const std::string& line) override { append_log(line); }
    void clear_log() override { SetWindowTextW(ui.log, L""); }
    void ask(const std::string& text, const std::vector<std::string>& buttons, std::function<void(int)> done) override {
        UINT type = buttons.size() >= 3 ? MB_YESNOCANCEL | MB_ICONQUESTION
                    : buttons.size() == 2 ? MB_YESNO | MB_ICONQUESTION
                                          : MB_OK | MB_ICONWARNING;
        int r = MessageBoxW(ui.wnd, widen(text).c_str(), title().c_str(), type);
        int answer = r == IDYES || r == IDOK ? 0 : r == IDNO ? 1 : static_cast<int>(buttons.size()) - 1;
        if (done)
            done(answer);
    }
    void prompt(const std::string& caption, const std::string& label, bool with_stage,
                std::function<void(const std::string&, int)> entered) override {
        if (auto got = ::prompt(widen(caption), widen(label), with_stage))
            entered(got->first, got->second);
    }
    void pick(bool folder, const std::string& caption, const std::string& start, const Filter* filter,
              std::function<void(const std::string&)> then) override {
        std::wstring path = pick_path(ui.wnd, folder, widen(caption), widen(start), filter);
        if (!path.empty())
            then(narrow(path));
    }
    void model_shown() override;
    void selection_shown() override { fill_controls(); }
    void state_changed() override { update_state(); }
    void folders_changed() override;
    void stages_read() override { free_monster_pictures(); }
    void edit_stage(StageEditor e) override { ::edit_stage(std::move(e)); }
    void quit() override { DestroyWindow(ui.wnd); }
};
Win32Window win;
Maker maker(win);

// --- showing the maker ---------------------------------------------------------------------------

HTREEITEM add_tree(HTREEITEM parent, const std::string& text, LPARAM param) {
    std::wstring w = widen(text);
    TVINSERTSTRUCTW ins = {};
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM;
    ins.item.pszText = w.data();
    ins.item.lParam = param;
    return reinterpret_cast<HTREEITEM>(SendMessageW(ui.tree, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&ins)));
}

LPARAM tree_param(int dlc, int song) {
    return static_cast<LPARAM>(dlc) * 100000 + song + 1;
}

void list_columns(HWND list, std::initializer_list<std::pair<const wchar_t*, int>> cols) {
    int i = 0;
    for (auto& [name, width] : cols) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(name);
        c.cx = px(width);
        SendMessageW(list, LVM_INSERTCOLUMNW, i++, reinterpret_cast<LPARAM>(&c));
    }
}

// A list's header row with visible borders: Windows 11's theme draws hardly any line under it or between
// its columns. The header's custom-draw notices go to the list, hence the subclass.
LRESULT CALLBACK header_borders(HWND list, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NOTIFY) {
        auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(lp);
        HWND header = reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0));
        if (cd->hdr.hwndFrom == header && cd->hdr.code == NM_CUSTOMDRAW) {
            if (cd->dwDrawStage == CDDS_PREPAINT)
                return CDRF_NOTIFYPOSTPAINT;
            if (cd->dwDrawStage == CDDS_POSTPAINT) {
                RECT rc;
                GetClientRect(header, &rc);
                HPEN pen = CreatePen(PS_SOLID, 1, RGB(160, 160, 160)), old = static_cast<HPEN>(SelectObject(cd->hdc, pen));
                MoveToEx(cd->hdc, rc.left, rc.bottom - 1, nullptr);
                LineTo(cd->hdc, rc.right, rc.bottom - 1);
                int n = static_cast<int>(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0));
                for (int i = 0; i < n; ++i) {
                    RECT item;
                    SendMessageW(header, HDM_GETITEMRECT, i, reinterpret_cast<LPARAM>(&item));
                    MoveToEx(cd->hdc, item.right - 1, item.top, nullptr);
                    LineTo(cd->hdc, item.right - 1, item.bottom);
                }
                DeleteObject(SelectObject(cd->hdc, old));
                return CDRF_DODEFAULT;
            }
        }
    }
    return DefSubclassProc(list, msg, wp, lp);
}

void list_rows(HWND list, const std::vector<std::vector<std::string>>& rows) {
    SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);
    for (const auto& cells : rows) {
        std::wstring first = widen(cells[0]);
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = static_cast<int>(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0));
        it.pszText = first.data();
        int row = static_cast<int>(SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&it)));
        for (size_t i = 1; i < cells.size(); ++i) {
            std::wstring cell = widen(cells[i]);
            LVITEMW sub = {};
            sub.iSubItem = static_cast<int>(i);
            sub.pszText = cell.data();
            SendMessageW(list, LVM_SETITEMTEXTW, row, reinterpret_cast<LPARAM>(&sub));
        }
    }
}

// The selection's heading, fields, charts and problems, from the maker.
void fill_controls() {
    ui.populating = true;
    set_text(ui.heading, maker.heading);
    for (size_t i = 0; i < maker.fields.size(); ++i) {
        const Field& f = maker.fields[i];
        const FieldControls& c = ui.fields[i];
        bool visible = maker.visible(f);
        for (HWND h : {c.label, c.ctrl, c.button})
            if (h)
                ShowWindow(h, visible ? SW_SHOW : SW_HIDE);
        if (!visible || f.spec->kind == Kind::Editor)
            continue;
        if (f.spec->kind == Kind::Check)
            SendMessageW(c.ctrl, BM_SETCHECK, f.check ? BST_CHECKED : BST_UNCHECKED, 0);
        else if (f.spec->kind == Kind::Stage)
            SendMessageW(c.ctrl, CB_SETCURSEL, f.stage, 0);
        else {
            set_text(c.ctrl, f.value);
            SendMessageW(c.ctrl, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(widen(f.cue).c_str()));
        }
    }
    ShowWindow(ui.charts, maker.selected_song() ? SW_SHOW : SW_HIDE);
    list_rows(ui.charts, maker.chart_rows);
    list_rows(ui.problems, maker.problem_rows);
    ui.populating = false;
    layout();
}

void Win32Window::model_shown() {
    ui.populating = true; // deleting the selected item notifies a selection change
    SendMessageW(ui.tree, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(TVI_ROOT));
    HTREEITEM select = nullptr;
    for (size_t i = 0; i < maker.model.dlcs.size(); ++i) {
        const Dlc& d = maker.model.dlcs[i];
        HTREEITEM item = add_tree(TVI_ROOT, dlcmaker::app::dlc_text(d), tree_param(static_cast<int>(i), -1));
        if (maker.sel_dlc == static_cast<int>(i) && maker.sel_song < 0)
            select = item;
        for (size_t j = 0; j < d.songs.size(); ++j) {
            HTREEITEM s = add_tree(item, dlcmaker::app::song_text(d.songs[j]), tree_param(static_cast<int>(i), static_cast<int>(j)));
            if (maker.sel_dlc == static_cast<int>(i) && maker.sel_song == static_cast<int>(j))
                select = s;
        }
        SendMessageW(ui.tree, TVM_EXPAND, TVE_EXPAND, reinterpret_cast<LPARAM>(item));
    }
    if (select)
        SendMessageW(ui.tree, TVM_SELECTITEM, TVGN_CARET, reinterpret_cast<LPARAM>(select));
    ui.populating = false;
    fill_controls();
}

void Win32Window::folders_changed() {
    ui.populating = true;
    set_text(ui.workspace, maker.workspace);
    set_text(ui.game, maker.game);
    set_text(ui.save, maker.save);
    ui.populating = false;
}

// What may be pressed: nothing while a job runs, Save with unsaved edits, the audio box's rule.
void update_state() {
    bool busy = maker.busy;
    for (HWND h : ui.inputs)
        EnableWindow(h, !busy);
    for (size_t i = 0; i < maker.fields.size(); ++i) {
        if (maker.fields[i].spec->kind != Kind::ReadOnly)
            EnableWindow(ui.fields[i].ctrl, !busy);
        if (ui.fields[i].button)
            EnableWindow(ui.fields[i].button, !busy);
    }
    EnableWindow(ui.save_button, !busy && maker.dirty);
    // "Use audio from the video": the Audio field greys out; the box needs a video to tick.
    if (maker.selected_song()) {
        for (size_t i = 0; i < maker.fields.size(); ++i) {
            const char* key = maker.fields[i].spec->key;
            if (std::strcmp(key, "audio_from_video") == 0)
                EnableWindow(ui.fields[i].ctrl, !busy && maker.can_tick_audio_box());
            else if (std::strcmp(key, "audio") == 0) {
                EnableWindow(ui.fields[i].ctrl, !maker.audio_from_video());
                EnableWindow(ui.fields[i].button, !busy && !maker.audio_from_video());
            }
        }
    }
    SetCursor(LoadCursorW(nullptr, busy ? IDC_APPSTARTING : IDC_ARROW));
}

// Shows the selection's image for `p` in a w x h box, re-rendering only when the file or size changed.
void update_preview(Preview& p, int w, int h) {
    std::string path = maker.logo_file(p.key);
    std::string key = dlcmaker::app::file_stamp(path);
    if (!key.empty())
        key += "|" + std::to_string(w) + "x" + std::to_string(h);
    if (key == p.shown)
        return;
    p.shown = key;
    HBITMAP bmp = key.empty() || w < 8 || h < 8 ? nullptr : render_image(widen(path), w, h, true);
    SendMessageW(p.wnd, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(bmp));
    if (p.bmp)
        DeleteObject(p.bmp);
    p.bmp = bmp;
}

void place(HWND h, int x, int y, int w, int hgt) {
    MoveWindow(h, x, y, w < 0 ? 0 : w, hgt < 0 ? 0 : hgt, FALSE);
}

// --- stage editor --------------------------------------------------------------------------------
// The core's StageEditor in a window of its own (A), its enemy list drawn in a scrolling panel. Clicking a
// monster, + or Add wave opens the monster picker (B), which widens the window to the right without
// moving A.

constexpr int kEdWidth = 880, kEdHeight = 620, kEdFieldHeight = 330, kSideWidth = 340, kWaveRow = 86, kTile = 92, kImage = 56, kCell = 84;
enum : int { kEdSeries = 200, kEdSong, kEdRandom, kEdBgSeries, kEdBg, kEdRestore, kEdSearch, kEdClose };
enum class HitWhat { Monster, Remove, Add, Boss, Up, Delete, AddWave, Pick };
struct Hit {
    RECT r;
    HitWhat what;
    int wave, slot; // for Pick: slot is the monster
};

struct StageWindow {
    StageEditor e;
    HWND wnd = nullptr, series = nullptr, song = nullptr, random = nullptr, bg_series = nullptr, bg = nullptr,
         preview = nullptr, list = nullptr, restore = nullptr, cancel = nullptr, done = nullptr, divider = nullptr,
         search = nullptr, close = nullptr, grid = nullptr, from_label = nullptr, bg_label = nullptr;
    int home_x = 0;                     // where A was when the picker opened
    std::vector<int> song_numbers;      // the song list's stages
    std::vector<std::string> bg_ids;    // the background list's backgrounds
    int list_top = 0, grid_top = 0;     // scroll positions
    std::vector<Hit> list_hits, grid_hits;
    bool populating = false, finished = false, ok = false;
};

HBITMAP monster_bitmap(int id) {
    auto it = maker.stages.monsters.find(id);
    if (it == maker.stages.monsters.end() || it->second.image.empty())
        return nullptr;
    auto [pic, fresh] = ui.monster_pictures.try_emplace(id, nullptr);
    if (fresh)
        pic->second = render_image(widen(it->second.image), px(kImage), px(kImage), false);
    return pic->second;
}

int list_height() {
    int n = static_cast<int>(ui.stage->e.waves.size());
    return px(6) + n * (px(kWaveRow) + px(6)) + (n < kWaves ? px(28) + px(6) : 0);
}

int grid_height() {
    return px(6) + static_cast<int>((ui.stage->e.shown.size() + 2) / 3) * px(kCell);
}

void set_scroll(HWND h, int& top, int content) {
    RECT rc;
    GetClientRect(h, &rc);
    top = std::clamp(top, 0, std::max(0, content - static_cast<int>(rc.bottom)));
    SCROLLINFO si = {sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL, 0, std::max(0, content - 1),
                     static_cast<UINT>(rc.bottom), top, 0};
    SetScrollInfo(h, SB_VERT, &si, TRUE);
}

void on_vscroll(HWND h, int& top, int content, WPARAM wp) {
    RECT rc;
    GetClientRect(h, &rc);
    switch (LOWORD(wp)) {
    case SB_LINEUP: top -= px(40); break;
    case SB_LINEDOWN: top += px(40); break;
    case SB_PAGEUP: top -= rc.bottom; break;
    case SB_PAGEDOWN: top += rc.bottom; break;
    case SB_TOP: top = 0; break;
    case SB_BOTTOM: top = content; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_TRACKPOS;
        GetScrollInfo(h, SB_VERT, &si);
        top = si.nTrackPos;
        break;
    }
    }
    set_scroll(h, top, content);
    InvalidateRect(h, nullptr, FALSE);
}

void draw_button(HDC dc, HWND h, RECT r, const wchar_t* text, bool enabled, bool pressed = false) {
    if (HTHEME th = OpenThemeData(h, L"BUTTON")) {
        DrawThemeBackground(th, dc, BP_PUSHBUTTON, !enabled ? PBS_DISABLED : pressed ? PBS_PRESSED : PBS_NORMAL, &r, nullptr);
        CloseThemeData(th);
    } else {
        DrawFrameControl(dc, &r, DFC_BUTTON, DFCS_BUTTONPUSH | (enabled ? 0 : DFCS_INACTIVE) | (pressed ? DFCS_PUSHED : 0));
    }
    SetTextColor(dc, GetSysColor(enabled ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_rect(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int width = 1) {
    HBRUSH b = CreateSolidBrush(line);
    FillRect(dc, &r, b);
    DeleteObject(b);
    RECT in = {r.left + width, r.top + width, r.right - width, r.bottom - width};
    b = CreateSolidBrush(fill);
    FillRect(dc, &in, b);
    DeleteObject(b);
}

// A monster picture with its name under it; `selected`: the one the picker replaces.
void draw_monster(HDC dc, int id, int x, int y, int w, bool selected) {
    RECT img = {x + (w - px(kImage)) / 2, y, x + (w - px(kImage)) / 2 + px(kImage), y + px(kImage)};
    RECT frame = {img.left - 1, img.top - 1, img.right + 1, img.bottom + 1};
    if (selected)
        frame = {img.left - 3, img.top - 3, img.right + 3, img.bottom + 3};
    draw_rect(dc, frame, RGB(255, 255, 255), selected ? RGB(47, 111, 208) : RGB(204, 202, 196), selected ? 3 : 1);
    if (HBITMAP bmp = monster_bitmap(id)) {
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(dc, img.left, img.top, px(kImage), px(kImage), mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
    } else {
        SetTextColor(dc, RGB(136, 136, 136));
        DrawTextW(dc, L"?", -1, &img, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    RECT name = {x + 2, y + px(kImage) + px(3), x + w - 2, y + px(kImage) + px(19)};
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    std::wstring n = widen(ui.stage->e.monster_name(id));
    DrawTextW(dc, n.c_str(), -1, &name, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void paint_list(HWND h) {
    StageWindow& s = *ui.stage;
    const StageEditor& e = s.e;
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP buf = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ old_bmp = SelectObject(dc, buf);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
    HGDIOBJ old_font = SelectObject(dc, ui.font);
    SetBkMode(dc, TRANSPARENT);
    s.list_hits.clear();
    const int W = rc.right, gap = px(6), bw = px(70), bh = px(22);
    int y = gap - s.list_top;
    for (int wi = 0; wi < static_cast<int>(e.waves.size()); ++wi) {
        const Wave& w = e.waves[static_cast<size_t>(wi)];
        RECT row = {gap, y, W - gap, y + px(kWaveRow)};
        draw_rect(dc, row, w.boss ? RGB(251, 233, 227) : RGB(255, 255, 255), w.boss ? RGB(163, 65, 45) : RGB(204, 202, 196));
        RECT num = {row.left, y, row.left + px(28), y + px(kWaveRow)};
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        DrawTextW(dc, std::to_wstring(wi + 1).c_str(), -1, &num, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (w.boss) {
            RECT tag = {row.left + px(28), y, row.left + px(68), y + px(kWaveRow)};
            SetTextColor(dc, RGB(163, 65, 45));
            SelectObject(dc, ui.bold);
            DrawTextW(dc, L"Boss", -1, &tag, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, ui.font);
        }
        int tx = row.left + px(70);
        for (int si = 0; si < static_cast<int>(w.monsters.size()); ++si) {
            draw_monster(dc, w.monsters[static_cast<size_t>(si)], tx, y + px(7), px(kTile), e.pick_wave == wi && e.pick_slot == si);
            s.list_hits.push_back({{tx, y, tx + px(kTile), y + px(kWaveRow)}, HitWhat::Monster, wi, si});
            int ix = tx + (px(kTile) + px(kImage)) / 2;
            RECT x = {ix - px(10), y + px(3), ix + px(6), y + px(19)};
            draw_button(dc, h, x, L"×", true);
            s.list_hits.push_back({x, HitWhat::Remove, wi, si});
            tx += px(kTile);
        }
        if (w.monsters.size() < kWaveSize) {
            int ix = tx + (px(kTile) - px(kImage)) / 2;
            RECT plus = {ix, y + px(7), ix + px(kImage), y + px(7) + px(kImage)};
            bool sel = e.pick_wave == wi && e.pick_slot == static_cast<int>(w.monsters.size());
            draw_button(dc, h, plus, L"+", true, sel);
            s.list_hits.push_back({plus, HitWhat::Add, wi, static_cast<int>(w.monsters.size())});
        }
        int bx = row.right - px(6) - bw;
        RECT boss = {bx, y + px(6), bx + bw, y + px(6) + bh}, up = {bx, y + px(32), bx + bw, y + px(32) + bh},
             del = {bx, y + px(58), bx + bw, y + px(58) + bh};
        draw_button(dc, h, boss, w.boss ? L"Not boss" : L"Boss", true);
        draw_button(dc, h, up, L"Up", wi > 0);
        draw_button(dc, h, del, L"Delete", true);
        s.list_hits.push_back({boss, HitWhat::Boss, wi, 0});
        if (wi > 0)
            s.list_hits.push_back({up, HitWhat::Up, wi, 0});
        s.list_hits.push_back({del, HitWhat::Delete, wi, 0});
        y += px(kWaveRow) + gap;
    }
    if (static_cast<int>(e.waves.size()) < kWaves) {
        RECT add = {gap, y, gap + px(100), y + px(28)};
        draw_button(dc, h, add, L"Add wave", true, e.pick_wave == static_cast<int>(e.waves.size()));
        s.list_hits.push_back({add, HitWhat::AddWave, static_cast<int>(e.waves.size()), 0});
    }
    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old_font);
    SelectObject(dc, old_bmp);
    DeleteObject(buf);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

void paint_grid(HWND h) {
    StageWindow& s = *ui.stage;
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP buf = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ old_bmp = SelectObject(dc, buf);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
    HGDIOBJ old_font = SelectObject(dc, ui.font);
    SetBkMode(dc, TRANSPARENT);
    s.grid_hits.clear();
    const std::vector<int>& shown = s.e.shown;
    const int cw = rc.right / 3;
    for (size_t i = 0; i < shown.size(); ++i) {
        int x = static_cast<int>(i % 3) * cw, y = px(6) + static_cast<int>(i / 3) * px(kCell) - s.grid_top;
        if (y + px(kCell) < 0 || y > rc.bottom)
            continue;
        draw_monster(dc, shown[i], x, y + px(4), cw, false);
        s.grid_hits.push_back({{x, y, x + cw, y + px(kCell)}, HitWhat::Pick, 0, shown[i]});
    }
    if (shown.empty()) {
        RECT note = {0, px(20), rc.right, px(40)};
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        DrawTextW(dc, L"No monster by that name.", -1, &note, DT_CENTER | DT_SINGLELINE);
    }
    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old_font);
    SelectObject(dc, old_bmp);
    DeleteObject(buf);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

void combo_fill(HWND c, const std::vector<std::string>& items, int sel) {
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    for (const std::string& s : items)
        SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(s).c_str()));
    SendMessageW(c, CB_SETCURSEL, sel, 0);
}

template <class V, class X>
int index_of(const V& v, const X& x) {
    auto it = std::find(v.begin(), v.end(), x);
    return it == v.end() ? 0 : static_cast<int>(it - v.begin());
}

// The dropdowns, preview, Restore default, the enemy list and the picker, after a change.
void ed_refresh() {
    StageWindow& s = *ui.stage;
    const StageEditor& e = s.e;
    s.populating = true;
    std::vector<std::string> series = e.series();
    SendMessageW(s.series, CB_SETCURSEL, index_of(series, e.own_series()), 0);
    std::vector<std::string> titles;
    s.song_numbers.clear();
    for (auto& [number, t] : e.songs()) {
        s.song_numbers.push_back(number);
        titles.push_back(t);
    }
    combo_fill(s.song, titles, index_of(s.song_numbers, e.from));
    SendMessageW(s.bg_series, CB_SETCURSEL, index_of(series, e.bg_series), 0);
    std::vector<std::string> names;
    s.bg_ids.clear();
    for (auto& [id, t] : e.backgrounds()) {
        s.bg_ids.push_back(id);
        names.push_back(t);
    }
    combo_fill(s.bg, names, index_of(s.bg_ids, e.background));
    set_text(s.preview, e.background_name() + "\n\nNo picture of this background yet.");
    EnableWindow(s.restore, !e.same());
    set_scroll(s.list, s.list_top, list_height());
    set_scroll(s.grid, s.grid_top, grid_height());
    InvalidateRect(s.list, nullptr, FALSE);
    InvalidateRect(s.grid, nullptr, FALSE);
    s.populating = false;
}

void ed_layout() {
    StageWindow& s = *ui.stage;
    bool field = s.e.field;
    RECT rc;
    GetClientRect(s.wnd, &rc);
    const int A = px(kEdWidth), H = rc.bottom, m = px(12), rh = px(24), bh = px(28), gap = px(6), lw = px(86),
              cw = px(250), rb = px(90);
    int y1 = m, y2 = y1 + rh + px(10), x2 = m + lw + cw + gap, w2 = A - m - rb - gap - x2;
    for (HWND h : {s.from_label, s.series, s.song, s.list})
        ShowWindow(h, field ? SW_HIDE : SW_SHOW);
    if (field) // the background row first, Random on it, the preview under it
        y2 = y1;
    place(s.from_label, m, y1 + px(4), lw, px(18));
    place(s.series, m + lw, y1, cw, px(300));
    place(s.song, x2, y1, w2, px(300));
    place(s.random, A - m - rb, (field ? y2 : y1) - px(2), rb, bh);
    place(s.bg_label, m, y2 + px(4), lw, px(18));
    place(s.bg_series, m + lw, y2, cw, px(300));
    place(s.bg, x2, y2, w2, px(300));
    int cy = y2 + rh + px(14), fy = H - m - bh, pw = px(220);
    place(s.preview, m, cy, field ? A - 2 * m : pw, field ? fy - px(10) - cy : px(150));
    place(s.list, m + pw + px(12), cy, A - m - (m + pw + px(12)), fy - px(10) - cy);
    place(s.restore, m, fy, px(120), bh);
    place(s.done, A - m - rb, fy, rb, bh);
    place(s.cancel, A - m - 2 * rb - gap, fy, rb, bh);
    bool side = s.e.picking();
    for (HWND h : {s.divider, s.search, s.close, s.grid})
        ShowWindow(h, side ? SW_SHOW : SW_HIDE);
    if (side) {
        int S = px(kSideWidth), cb = px(80);
        place(s.divider, A, 0, 2, H);
        place(s.search, A + m, m, S - 2 * m - cb - gap, rh);
        place(s.close, A + S - m - cb, m - px(2), cb, bh);
        place(s.grid, A + m, m + rh + px(10), S - 2 * m, H - m - (m + rh + px(10)));
    }
    set_scroll(s.list, s.list_top, list_height());
    set_scroll(s.grid, s.grid_top, grid_height());
    InvalidateRect(s.wnd, nullptr, TRUE);
}

// The window's width: A alone, or A and the picker. A stays where it is.
void ed_resize(bool side) {
    StageWindow& s = *ui.stage;
    RECT wr, cr, work;
    GetWindowRect(s.wnd, &wr);
    GetClientRect(s.wnd, &cr);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT r = {0, 0, px(kEdWidth + (side ? kSideWidth : 0)), cr.bottom};
    AdjustWindowRectExForDpi(&r, static_cast<DWORD>(GetWindowLongPtrW(s.wnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(s.wnd, GWL_EXSTYLE)), ui.dpi);
    int w = r.right - r.left, x = side ? wr.left : s.home_x;
    if (side) {
        s.home_x = wr.left;
        if (x + w > work.right) // no room on the right: the screen's edge wins
            x = std::max<int>(work.left, work.right - w);
    }
    SetWindowPos(s.wnd, nullptr, x, wr.top, w, wr.bottom - wr.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

// After a change to the editor: the picker opened (`was` closed) widens the window, a closed one narrows it.
void ed_changed(bool was) {
    StageWindow& s = *ui.stage;
    bool now = s.e.picking();
    if (was != now) {
        if (now) {
            s.populating = true;
            SetWindowTextW(s.search, L""); // the core cleared its search
            s.populating = false;
            s.grid_top = 0;
        }
        ed_resize(now);
        ed_layout();
    }
    if (now)
        SetFocus(s.search);
    ed_refresh();
}

void ed_list_click(int x, int y) {
    StageWindow& s = *ui.stage;
    StageEditor& e = s.e;
    SetFocus(s.list);
    for (auto it = s.list_hits.rbegin(); it != s.list_hits.rend(); ++it) { // drawn last, on top
        if (!PtInRect(&it->r, {x, y}))
            continue;
        bool was = e.picking();
        switch (it->what) {
        case HitWhat::Monster:
        case HitWhat::Add: e.open_picker(it->wave, it->slot); break;
        case HitWhat::AddWave: e.open_picker(it->wave, 0); break;
        case HitWhat::Remove: e.remove_monster(it->wave, it->slot); break;
        case HitWhat::Boss: e.toggle_boss(it->wave); break;
        case HitWhat::Up: e.move_up(it->wave); break;
        case HitWhat::Delete: e.remove_wave(it->wave); break;
        case HitWhat::Pick: return;
        }
        ed_changed(was);
        return;
    }
}

void ed_grid_click(int x, int y) {
    StageWindow& s = *ui.stage;
    for (const Hit& h : s.grid_hits) {
        if (!PtInRect(&h.r, {x, y}))
            continue;
        s.e.place(h.slot);
        ed_changed(true);
        return;
    }
}

LRESULT CALLBACK scroll_panel_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ui.stage)
        return DefWindowProcW(h, msg, wp, lp);
    StageWindow& s = *ui.stage;
    bool list = h == s.list;
    int& top = list ? s.list_top : s.grid_top;
    switch (msg) {
    case WM_PAINT:
        list ? paint_list(h) : paint_grid(h);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN:
        list ? ed_list_click(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) : ed_grid_click(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_VSCROLL:
        on_vscroll(h, top, list ? list_height() : grid_height(), wp);
        return 0;
    case WM_MOUSEWHEEL:
        top -= GET_WHEEL_DELTA_WPARAM(wp) * px(kCell) / WHEEL_DELTA;
        set_scroll(h, top, list ? list_height() : grid_height());
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_SIZE:
        set_scroll(h, top, list ? list_height() : grid_height());
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK editor_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ui.stage)
        return DefWindowProcW(wnd, msg, wp, lp);
    StageWindow& s = *ui.stage;
    StageEditor& e = s.e;
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (s.populating)
            return 0;
        int sel = static_cast<int>(SendMessageW(reinterpret_cast<HWND>(lp), CB_GETCURSEL, 0, 0));
        bool was = e.picking();
        if (id == kEdSeries && code == CBN_SELCHANGE) {
            e.choose_series(sel);
            s.list_top = 0;
        } else if (id == kEdSong && code == CBN_SELCHANGE && sel >= 0 && sel < static_cast<int>(s.song_numbers.size())) {
            e.start(s.song_numbers[static_cast<size_t>(sel)]);
            s.list_top = 0;
        } else if (id == kEdRandom && code == BN_CLICKED) {
            e.random();
            s.list_top = 0;
        } else if (id == kEdBgSeries && code == CBN_SELCHANGE) {
            e.choose_bg_series(sel);
        } else if (id == kEdBg && code == CBN_SELCHANGE && sel >= 0 && sel < static_cast<int>(s.bg_ids.size())) {
            e.choose_background(s.bg_ids[static_cast<size_t>(sel)]);
        } else if (id == kEdRestore && code == BN_CLICKED) {
            e.restore();
            s.list_top = 0;
        } else if (id == kEdSearch && code == EN_CHANGE) {
            e.search = narrow(text_of(s.search));
            e.filter();
            s.grid_top = 0;
            set_scroll(s.grid, s.grid_top, grid_height());
            InvalidateRect(s.grid, nullptr, FALSE);
            return 0;
        } else if (id == kEdClose && code == BN_CLICKED) {
            e.close_picker();
        } else if (id == IDOK && code == BN_CLICKED) {
            s.ok = s.finished = true;
            return 0;
        } else if (id == IDCANCEL) { // Cancel, Esc (closes the picker first)
            if (e.picking() && reinterpret_cast<HWND>(lp) != s.cancel)
                e.close_picker();
            else {
                s.finished = true;
                return 0;
            }
        } else {
            return 0;
        }
        ed_changed(was);
        return 0;
    }
    case WM_CLOSE:
        s.finished = true;
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

// The selected battle or field song's stage, in a modal window; Done saves it to its song.json.
void edit_stage(StageEditor editor) {
    StageWindow s;
    s.e = std::move(editor);
    ui.stage = &s;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT work, owner;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    GetWindowRect(ui.wnd, &owner);
    RECT r = {0, 0, px(kEdWidth), std::min<int>(px(s.e.field ? kEdFieldHeight : kEdHeight), work.bottom - work.top - px(60))};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_DLGMODALFRAME, ui.dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = std::clamp<int>(owner.left + ((owner.right - owner.left) - w) / 2, work.left, std::max<int>(work.left, work.right - w));
    int y = std::clamp<int>(owner.top + ((owner.bottom - owner.top) - h) / 2, work.top, std::max<int>(work.top, work.bottom - h));
    s.wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"theatrhythm_dlcmaker_stage", widen(s.e.title()).c_str(), style, x, y, w, h, ui.wnd,
                            nullptr, GetModuleHandleW(nullptr), nullptr);
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int id, DWORD ex = 0) {
        HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | st, 0, 0, 10, 10, s.wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), FALSE);
        return c;
    };
    s.populating = true;
    s.from_label = add(WC_STATICW, L"Start from:", SS_LEFT, 0);
    s.series = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kEdSeries);
    s.song = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kEdSong);
    s.random = add(WC_BUTTONW, L"Random", WS_TABSTOP, kEdRandom);
    s.bg_label = add(WC_STATICW, L"Background:", SS_LEFT, 0);
    s.bg_series = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kEdBgSeries);
    s.bg = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kEdBg);
    s.preview = add(WC_STATICW, L"", SS_CENTER, 0, WS_EX_STATICEDGE);
    s.list = add(L"theatrhythm_dlcmaker_panel", L"", WS_VSCROLL | WS_TABSTOP, 0);
    s.restore = add(WC_BUTTONW, L"Restore default", WS_TABSTOP, kEdRestore);
    s.cancel = add(WC_BUTTONW, L"Cancel", WS_TABSTOP, IDCANCEL);
    s.done = add(WC_BUTTONW, L"Done", WS_TABSTOP, IDOK);
    s.divider = add(WC_STATICW, L"", SS_ETCHEDVERT, 0);
    s.search = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kEdSearch, WS_EX_CLIENTEDGE);
    SendMessageW(s.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search monsters"));
    s.close = add(WC_BUTTONW, L"Close", WS_TABSTOP, kEdClose);
    s.grid = add(L"theatrhythm_dlcmaker_panel", L"", WS_VSCROLL | WS_TABSTOP, 0, WS_EX_CLIENTEDGE);
    std::vector<std::string> series = s.e.series();
    combo_fill(s.series, series, 0);
    combo_fill(s.bg_series, series, 0);
    s.populating = false;
    ed_layout();
    ed_refresh();

    EnableWindow(ui.wnd, FALSE);
    ShowWindow(s.wnd, SW_SHOW);
    SetFocus(s.song);
    MSG msg;
    while (!s.finished && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_MOUSEWHEEL) { // the wheel scrolls the panel under the pointer, not the focused list
            HWND under = WindowFromPoint({GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam)});
            if (under == s.list || under == s.grid) {
                SendMessageW(under, WM_MOUSEWHEEL, msg.wParam, msg.lParam);
                continue;
            }
        }
        if (IsDialogMessageW(s.wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(ui.wnd, TRUE);
    DestroyWindow(s.wnd);
    SetForegroundWindow(ui.wnd);
    ui.stage = nullptr;
    maker.stage_closed(s.e, s.ok);
}

// --- layout --------------------------------------------------------------------------------------

HWND add(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, ui.wnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), FALSE);
    if (id)
        ui.by_id[id] = c;
    return c;
}

HWND label(const wchar_t* text) {
    HWND h = add(WC_STATICW, text, SS_LEFT, 0);
    ui.labels.push_back(h);
    return h;
}

// Layout constants in 96-dpi units.
constexpr int kMargin = 12, kButton = 96, kRow = 24, kGap = 6, kLabel = 118, kTreeWidth = 260, kBottom = 150;
HWND g_ws_label, g_game_label, g_save_label, g_problems_label, g_log_label;

void layout() {
    RECT rc;
    GetClientRect(ui.wnd, &rc);
    const int W = rc.right, H = rc.bottom, m = px(kMargin), bw = px(kButton), bh = px(28), rh = px(kRow), gap = px(kGap);
    // Top: the project folder.
    int y = m;
    place(g_ws_label, m, y + px(4), px(110), px(18));
    int bx = W - m - bw;
    place(ui.by_id[kOpenFolder], bx, y - px(1), bw, bh);
    place(ui.by_id[kReload], bx -= bw + gap, y - px(1), bw, bh);
    place(ui.by_id[kWorkspaceBrowse], bx -= bw + gap, y - px(1), bw, bh);
    place(ui.workspace, m + px(112), y, bx - gap - m - px(112), rh);
    // Bottom: buttons, the game and save folders, then the problems and the log.
    int by = H - m - bh;
    place(ui.by_id[kExit], W - m - bw, by, bw, bh);
    place(ui.by_id[kInstall], W - m - 2 * bw - gap, by, bw, bh);
    place(ui.by_id[kBuild], W - m - 3 * bw - 2 * gap, by, bw, bh);
    place(ui.by_id[kCheck], W - m - 4 * bw - 3 * gap, by, bw, bh);
    int sy = by - px(10) - rh, gy = sy - gap - rh;
    for (auto [lbl, edit, btn, row] : {std::tuple{g_game_label, ui.game, ui.by_id[kGameBrowse], gy},
                                       std::tuple{g_save_label, ui.save, ui.by_id[kSaveBrowse], sy}}) {
        place(lbl, m, row + px(4), px(110), px(18));
        place(edit, m + px(112), row, W - 2 * m - px(112) - bw - gap, rh);
        place(btn, W - m - bw, row - px(1), bw, bh);
    }
    // Middle: the tree, and the selection's heading with Save beside it, its fields and a song's charts.
    const int top = y + bh + px(10), tw = px(kTreeWidth), rx = m + tw + m, rw = W - rx - m;
    place(ui.heading, rx, top, rw - bw - gap, px(20));
    place(ui.save_button, rx + rw - bw, top - px(4), bw, bh);
    int fy = top + px(28), col = (rw - px(16)) / 2, lw = px(kLabel), cb = px(80);
    for (bool files : {false, true}) { // values in two columns, then files in two columns
        int i = 0;
        for (size_t k = 0; k < maker.fields.size(); ++k) {
            const Field& f = maker.fields[k];
            const FieldControls& c = ui.fields[k];
            bool file = dlcmaker::app::file_row(f.spec->kind);
            if (!maker.visible(f) || file != files)
                continue;
            int x = rx + (i % 2) * (col + px(16)), row = fy + (i / 2) * (rh + gap);
            place(c.label, x, row + px(4), lw, px(18));
            if (f.spec->kind == Kind::Editor) { // the button alone
                place(c.button, x + lw, row - px(1), px(110), rh + px(2));
            } else if (f.spec->kind == Kind::Check) {
                place(c.ctrl, x + lw, row, col - lw, rh);
            } else if (file) {
                place(c.ctrl, x + lw, row, col - lw - cb - gap, rh);
                place(c.button, x + col - cb, row - px(1), cb, rh + px(2));
            } else {
                place(c.ctrl, x + lw, row, col - lw, f.spec->kind == Kind::Stage ? px(200) : rh);
            }
            ++i;
        }
        fy += ((i + 1) / 2) * (rh + gap) + (files ? 0 : px(8));
    }
    fy += px(4);
    // The problems and the log are kBottom high, less what a song's charts need to show all four rows (down
    // to half of that).
    bool song = maker.selected_song() != nullptr, dlc = maker.selected_record() && maker.sel_song < 0;
    int bottom = px(kBottom);
    if (song) {
        int need = HIWORD(SendMessageW(ui.charts, LVM_APPROXIMATEVIEWRECT, 4, MAKELPARAM(-1, -1))) + px(4);
        int room = gy - px(12) - px(24) - px(kBottom) - fy;
        bottom = std::clamp(px(kBottom) - (need - room), px(kBottom) / 2, px(kBottom));
    }
    int ly = gy - px(12) - bottom, half = (W - 3 * m) * 3 / 5, mid_bottom = ly - px(24);
    place(g_problems_label, m, ly - px(18), half, px(18));
    place(ui.problems, m, ly, half, bottom);
    place(g_log_label, 2 * m + half, ly - px(18), W - 3 * m - half, px(18));
    place(ui.log, 2 * m + half, ly, W - 3 * m - half, bottom);
    place(ui.tree, m, top, tw, mid_bottom - top - bh - gap);
    place(ui.by_id[kNewDlc], m, mid_bottom - bh, (tw - gap) / 2, bh);
    place(ui.by_id[kNewSong], m + (tw + gap) / 2, mid_bottom - bh, tw - (tw + gap) / 2, bh);
    for (int k = 0; k < 2; ++k)
        ShowWindow(ui.previews[k].wnd, dlc ? SW_SHOW : SW_HIDE);
    if (dlc) { // each logo under its field
        int ph = std::clamp(mid_bottom - fy, px(60), px(260));
        for (int k = 0; k < 2; ++k) {
            int x = rx + k * (col + px(16)) + lw, pw = col - lw;
            place(ui.previews[k].wnd, x, fy - px(6), pw, ph);
            update_preview(ui.previews[k], pw, ph);
        }
    }
    place(ui.charts, rx, fy, rw, mid_bottom - fy);
    SendMessageW(ui.charts, LVM_SETCOLUMNWIDTH, 5, LVSCW_AUTOSIZE_USEHEADER); // Check fills the rest: no sideways scroll bar
    // place() moves without repainting: redraw the window and every control, or moved ones stay blank or
    // leave their old image behind.
    RedrawWindow(ui.wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// The release is this exe alone (tools/package.py --dlcmaker): ffmpeg.exe is a zip appended to it, then
// a trailer of the zip's size (8 bytes, little-endian), the release's name (120 bytes, NUL-padded) and
// kPayloadMagic. The first start of a release unpacks it with Windows' own tar.exe into
// %LOCALAPPDATA%\theatrhythm-dlcmaker\<release> and removes other releases' folders there. Returns that
// folder, or nothing for an exe without it (a build, or one in an unpacked folder). The command line
// (`window` false) unpacks it too, telling stderr.
constexpr char kPayloadMagic[8] = {'T', 'F', 'B', 'L', 'D', 'L', 'C', '1'};

fs::path unpack_payload(bool window = true) {
    const fs::path exe = dlcmaker::exe_path();
    std::ifstream in(exe, std::ios::binary | std::ios::ate);
    const std::streamoff end = in ? static_cast<std::streamoff>(in.tellg()) : 0;
    char trailer[136];
    if (end < static_cast<std::streamoff>(sizeof trailer) || !in.seekg(end - sizeof trailer).read(trailer, sizeof trailer) ||
        std::memcmp(trailer + 128, kPayloadMagic, sizeof kPayloadMagic) != 0)
        return {};
    uint64_t size = 0;
    std::memcpy(&size, trailer, sizeof size);
    const std::wstring name = widen(std::string(trailer + 8, strnlen(trailer + 8, 120)));
    if (name.empty() || name.find_first_of(L"\\/:") != std::wstring::npos || size > static_cast<uint64_t>(end) - sizeof trailer)
        return {};
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    const fs::path base = (n && n < MAX_PATH ? fs::path(local) : fs::temp_directory_path()) / L"theatrhythm-dlcmaker";
    const fs::path dir = base / name;
    std::error_code ec;
    if (fs::is_regular_file(dir / L"ffmpeg.exe", ec))
        return dir;

    // First start of this release: show the window while it unpacks (a few seconds).
    auto note = [window](const std::string& line) {
        if (window)
            append_log(line);
        else
            dlcmaker::print_err(line);
    };
    if (window) {
        layout();
        ShowWindow(ui.wnd, SW_SHOW);
    }
    note("Unpacking the DLC maker's ffmpeg into " + dlcmaker::u8(dir) + " (once per release)...");
    if (window)
        UpdateWindow(ui.wnd);
    const fs::path tmp = base / (name + L".unpacking");
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    {
        std::ofstream out(tmp / L"payload.zip", std::ios::binary);
        in.seekg(end - static_cast<std::streamoff>(sizeof trailer + size));
        std::vector<char> buf(1 << 20);
        for (uint64_t left = size; left && out;) {
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
            if (!in.read(buf.data(), static_cast<std::streamsize>(chunk)))
                break;
            out.write(buf.data(), static_cast<std::streamsize>(chunk));
            left -= chunk;
        }
        if (!in || !out) {
            note("Could not unpack the DLC maker's files into " + dlcmaker::u8(tmp) + ".");
            return {};
        }
    }
    wchar_t system[MAX_PATH];
    UINT m = GetSystemDirectoryW(system, MAX_PATH);
    const fs::path tar = fs::path(std::wstring(system, m < MAX_PATH ? m : 0)) / L"tar.exe";
    std::string output;
    int code = dlcmaker::run_lines({dlcmaker::u8(tar), "-xf", "payload.zip"}, tmp, [&](const std::string& l) { output += l + "\n"; });
    fs::remove(tmp / L"payload.zip", ec);
    if (code != 0 || !fs::is_regular_file(tmp / L"ffmpeg.exe", ec)) {
        note("Could not unpack the DLC maker's files with " + dlcmaker::u8(tar) + " (exit code " + std::to_string(code) + "):");
        note(output);
        return {};
    }
    fs::remove_all(dir, ec);
    fs::rename(tmp, dir, ec);
    if (ec) {
        note("Could not move the unpacked files to " + dlcmaker::u8(dir) + ": " + ec.message());
        return {};
    }
    for (const auto& old : fs::directory_iterator(base, ec)) // other releases (skipped while in use)
        if (old.path() != dir) {
            std::error_code ignore;
            fs::remove_all(old.path(), ignore);
        }
    note("Done.");
    return dir;
}

void create_controls() {
    g_ws_label = label(L"Project folder:");
    ui.workspace = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kWorkspaceEdit, WS_EX_CLIENTEDGE);
    HWND ws_browse = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, kWorkspaceBrowse);
    HWND reload_button = add(WC_BUTTONW, L"Reload", WS_TABSTOP, kReload);
    HWND open = add(WC_BUTTONW, L"Open folder", WS_TABSTOP, kOpenFolder);

    ui.tree = add(WC_TREEVIEWW, L"", WS_TABSTOP | WS_BORDER | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS |
                  TVS_SHOWSELALWAYS, kTree);
    HWND nd = add(WC_BUTTONW, L"New DLC...", WS_TABSTOP, kNewDlc);
    HWND ns = add(WC_BUTTONW, L"New song...", WS_TABSTOP, kNewSong);
    ui.heading = add(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, 0);
    SendMessageW(ui.heading, WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), FALSE);

    for (size_t index = 0; index < maker.fields.size(); ++index) {
        const dlcmaker::app::FieldSpec& spec = *maker.fields[index].spec;
        FieldControls c;
        c.label = add(WC_STATICW, widen(spec.label).c_str(), SS_LEFT, 0);
        int id = kFieldBase + static_cast<int>(index);
        if (spec.kind == Kind::Check) {
            c.ctrl = add(WC_BUTTONW, widen(spec.cue).c_str(), WS_TABSTOP | BS_AUTOCHECKBOX, id);
        } else if (spec.kind == Kind::Stage) {
            c.ctrl = add(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, id);
            for (const char* s : kStageNames)
                SendMessageW(c.ctrl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(s).c_str()));
        } else if (spec.kind != Kind::Editor) { // the editor's row has its button only
            DWORD st = WS_TABSTOP | ES_AUTOHSCROLL | (spec.kind == Kind::Text ? 0 : ES_READONLY);
            c.ctrl = add(WC_EDITW, L"", st, id, WS_EX_CLIENTEDGE);
        }
        if (spec.kind == Kind::File || spec.kind == Kind::Editor)
            c.button = add(WC_BUTTONW, spec.kind == Kind::Editor ? L"Stage editor..." : L"Choose...", WS_TABSTOP, id + 500);
        ui.fields.push_back(c);
    }
    ui.save_button = add(WC_BUTTONW, L"Save", WS_TABSTOP, kSave);
    for (Preview& p : ui.previews)
        p.wnd = add(WC_STATICW, L"", SS_BITMAP | SS_CENTERIMAGE | SS_SUNKEN, 0);

    ui.charts = add(WC_LISTVIEWW, L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER, kCharts);
    SendMessageW(ui.charts, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    SetWindowSubclass(ui.charts, header_borders, 0, 0);
    list_columns(ui.charts, {{L"Difficulty", 90}, {L"Level", 50}, {L"Notes", 60}, {L"BPM", 60}, {L"File", 120}, {L"Check", 260}});

    g_problems_label = label(L"Problems:");
    ui.problems = add(WC_LISTVIEWW, L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER, kProblems);
    SendMessageW(ui.problems, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_GRIDLINES);
    SetWindowSubclass(ui.problems, header_borders, 0, 0);
    list_columns(ui.problems, {{L"Type", 64}, {L"Location", 170}, {L"Description", 1000}});
    g_log_label = label(L"Log:");
    ui.log = add(WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, kLog, WS_EX_CLIENTEDGE);
    SendMessageW(ui.log, EM_SETLIMITTEXT, 8 * 1024 * 1024, 0);

    g_game_label = label(L"Game folder:");
    ui.game = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kGameEdit, WS_EX_CLIENTEDGE);
    HWND gb = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, kGameBrowse);
    g_save_label = label(L"Save folder:");
    ui.save = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kSaveEdit, WS_EX_CLIENTEDGE);
    HWND sb = add(WC_BUTTONW, L"Browse...", WS_TABSTOP, kSaveBrowse);
    HWND check = add(WC_BUTTONW, L"Check", WS_TABSTOP, kCheck);
    HWND build = add(WC_BUTTONW, L"Export packs...", WS_TABSTOP, kBuild);
    HWND install = add(WC_BUTTONW, L"Install", WS_TABSTOP, kInstall);
    HWND exit = add(WC_BUTTONW, L"Exit", WS_TABSTOP, kExit);
    SendMessageW(ui.workspace, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"a folder of DLC folders, or one DLC folder"));
    SendMessageW(ui.game, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"your game dump (needed to build)"));
    SendMessageW(ui.save, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"the game's save folder (Install puts packs in its addcont folder)"));
    ui.inputs = {ui.workspace, ws_browse, reload_button, open, ui.tree, nd, ns, ui.game, gb, ui.save, sb, check, build, install, exit};

    maker.load_settings();
    win.folders_changed();

    // A release ships ffmpeg.exe: unpacked from this exe, or next to it in an unpacked folder (the
    // commands look there and on PATH themselves).
    ui.tool = unpack_payload();
    std::error_code ec;
    if (!ui.tool.empty() && fs::is_regular_file(ui.tool / L"ffmpeg.exe", ec) && !GetEnvironmentVariableW(L"THEATRHYTHM_FFMPEG", nullptr, 0))
        SetEnvironmentVariableW(L"THEATRHYTHM_FFMPEG", (ui.tool / L"ffmpeg.exe").c_str());
    maker.begin();
}

void on_command(int id, int code) {
    if (ui.populating)
        return;
    if (id >= kFieldBase && id < kFieldBase + 500) {
        Field& f = maker.fields[static_cast<size_t>(id - kFieldBase)];
        HWND ctrl = ui.fields[static_cast<size_t>(id - kFieldBase)].ctrl;
        if (f.spec->kind == Kind::Check && code == BN_CLICKED)
            f.check = SendMessageW(ctrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
        else if (f.spec->kind == Kind::Stage && code == CBN_SELCHANGE)
            f.stage = static_cast<int>(SendMessageW(ctrl, CB_GETCURSEL, 0, 0));
        else if (code == EN_CHANGE)
            f.value = narrow(text_of(ctrl));
        else
            return;
        maker.edited();
        return;
    }
    if (id >= kFieldBase + 500 && id < kFieldBase + 1000 && code == BN_CLICKED) {
        const Field& f = maker.fields[static_cast<size_t>(id - kFieldBase - 500)];
        if (f.spec->kind == Kind::Editor)
            maker.open_stage_editor();
        else
            maker.choose_file(f);
        return;
    }
    switch (id) {
    case IDOK: // Enter: in the project folder reloads, elsewhere saves
        if (GetFocus() == ui.workspace)
            maker.folder_entered(Folder::Workspace);
        else
            maker.save_edits();
        break;
    case kWorkspaceEdit:
    case kGameEdit:
    case kSaveEdit:
        if (code == EN_CHANGE) {
            HWND edit = id == kWorkspaceEdit ? ui.workspace : id == kGameEdit ? ui.game : ui.save;
            (id == kWorkspaceEdit ? maker.workspace : id == kGameEdit ? maker.game : maker.save) = narrow(text_of(edit));
        }
        break;
    case kWorkspaceBrowse:
        maker.browse(Folder::Workspace);
        break;
    case kReload:
        maker.reload_asked();
        break;
    case kOpenFolder:
        if (std::string folder = maker.folder_to_open(); !folder.empty())
            ShellExecuteW(ui.wnd, L"open", widen(folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case kNewDlc:
        maker.new_dlc();
        break;
    case kNewSong:
        maker.new_song();
        break;
    case kSave:
        maker.save_edits();
        break;
    case kGameBrowse:
        maker.browse(Folder::Game);
        break;
    case kSaveBrowse:
        maker.browse(Folder::Save);
        break;
    case kCheck:
        maker.run_command("check");
        break;
    case kBuild:
        maker.run_command("build");
        break;
    case kInstall:
        maker.run_command("install");
        break;
    case kExit:
        PostMessageW(ui.wnd, WM_CLOSE, 0, 0);
        break;
    }
}

LRESULT CALLBACK wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
        on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->hwndFrom == ui.tree && hdr->code == TVN_SELCHANGINGW && !ui.populating) {
            bool go = false; // Windows' questions answer at once
            maker.settle("before switching", [&go] { go = true; });
            if (!go)
                return TRUE;
        }
        if (hdr->hwndFrom == ui.tree && hdr->code == TVN_SELCHANGEDW && !ui.populating) {
            auto* tv = reinterpret_cast<NMTREEVIEWW*>(lp);
            if (!tv->itemNew.hItem)
                break;
            LPARAM p = tv->itemNew.lParam;
            maker.select(static_cast<int>(p / 100000), static_cast<int>(p % 100000) - 1);
        }
        break;
    }
    case WM_SIZE:
        if (ui.heading)
            layout();
        return 0;
    case WM_CTLCOLORSTATIC: {
        HWND h = reinterpret_cast<HWND>(lp);
        bool box = h == ui.log;
        for (size_t i = 0; i < maker.fields.size(); ++i) {
            Kind k = maker.fields[i].spec->kind;
            box |= h == ui.fields[i].ctrl && (k == Kind::File || k == Kind::Text) &&
                   IsWindowEnabled(h); // read-only values and disabled ones look grey
        }
        if (box) { // read-only edits read as text boxes, not labels
            SetBkColor(reinterpret_cast<HDC>(wp), GetSysColor(COLOR_WINDOW));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        break;
    }
    case kMsgPosted: {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(lp));
        (*fn)();
        return 0;
    }
    case WM_SETCURSOR:
        if (maker.busy && LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_APPSTARTING));
            return TRUE;
        }
        break;
    case WM_CLOSE:
        maker.request_close();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

int run_window(HINSTANCE inst) {
    maker.root = maker.home = dlcmaker::exe_path().parent_path();
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&icc);
    ui.dpi = GetDpiForSystem();
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, ui.dpi);
    ui.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_BOLD;
    ui.bold = CreateFontIndirectW(&bold);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"theatrhythm_dlcmaker";
    RegisterClassExW(&wc);
    WNDCLASSEXW pc = wc;
    pc.lpfnWndProc = prompt_proc;
    pc.lpszClassName = L"theatrhythm_dlcmaker_prompt";
    RegisterClassExW(&pc);
    WNDCLASSEXW sc = wc;
    sc.lpfnWndProc = editor_proc;
    sc.lpszClassName = L"theatrhythm_dlcmaker_stage";
    RegisterClassExW(&sc);
    WNDCLASSEXW lc = wc;
    lc.lpfnWndProc = scroll_panel_proc;
    lc.hIcon = nullptr;
    lc.hbrBackground = nullptr;
    lc.lpszClassName = L"theatrhythm_dlcmaker_panel";
    RegisterClassExW(&lc);

    // 1060 x 760 at 96 dpi, within the work area: a fixed size, or maximized (no resizing border).
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME;
    RECT r = {0, 0, px(1060), px(760)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, ui.dpi);
    int w = std::min<int>(r.right - r.left, work.right - work.left), h = std::min<int>(r.bottom - r.top, work.bottom - work.top);
    ui.wnd = CreateWindowExW(0, wc.lpszClassName, title().c_str(), style | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                             nullptr, nullptr, inst, nullptr);
    create_controls();
    layout();
    ShowWindow(ui.wnd, SW_SHOW);
    SetFocus(ui.tree);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(ui.wnd, &msg)) // Tab between controls, Enter = save (or reload the folder)
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    free_monster_pictures();
    DeleteObject(ui.font);
    DeleteObject(ui.bold);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // With a command it is the command line (the window runs itself so), not the window.
    std::vector<std::string> args = dlcmaker::utf8_args(0, nullptr);
    if (!args.empty() && dlcmaker::is_command(args[0])) {
        dlcmaker::setup_console();
        if (!GetEnvironmentVariableW(L"THEATRHYTHM_FFMPEG", nullptr, 0)) // the window passes its own
            if (fs::path dir = unpack_payload(false); !dir.empty())
                SetEnvironmentVariableW(L"THEATRHYTHM_FFMPEG", (dir / L"ffmpeg.exe").c_str());
        return dlcmaker::cli_main(args);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int rc = run_window(inst);
    CoUninitialize();
    return rc;
}
