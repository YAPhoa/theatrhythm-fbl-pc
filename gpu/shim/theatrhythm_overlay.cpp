// SPDX-License-Identifier: GPL-2.0-or-later
// The system UI the PS4 draws over a game (save list, text entry, trophy and screenshot notices) and
// the shader-cache notes, drawn with Dear ImGui by the presenter after the game frame.
#include "theatrhythm_overlay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include "theatrhythm_graphics.h"
#include "theatrhythm_settings.h"
#include "imgui.h"
#include "imgui_internal.h" // RegisterUserTexture (save pictures)
#include "imgui_impl_vulkan.h"
#include "../theatrhythm_gpu.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

// DejaVu Sans, embedded (third_party/fonts, Bitstream Vera license).
#ifdef _WIN32
asm(".section .rdata,\"dr\"\n"
    ".balign 16\n"
    ".global theatrhythm_font_ttf\n"
    "theatrhythm_font_ttf:\n"
    ".incbin \"" THEATRHYTHM_FONT_PATH "\"\n"
    ".global theatrhythm_font_ttf_end\n"
    "theatrhythm_font_ttf_end:\n"
    ".text\n");
#else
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
#endif
extern "C" const unsigned char theatrhythm_font_ttf[];
extern "C" const unsigned char theatrhythm_font_ttf_end[];
// Nonzero while a song is selected (src/runtime_tffscores.c): F7 opens its board.
extern "C" int runtime_tffscores_board_selected(void);

namespace TheatrhythmOverlay {

namespace {

std::mutex imgui_mutex; // the ImGui context: window thread (input) and present thread
bool initialized = false;
float base_scale = 1.0f;
constexpr float kFontSize = 18.0f; // the base font; merged trophy-card fonts match it

namespace Ink {
constexpr ImVec4 Rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }
constexpr ImVec4 Bg = Rgb(0x10, 0x12, 0x16), Panel = Rgb(0x18, 0x1b, 0x21), Card = Rgb(0x1f, 0x23, 0x2b);
constexpr ImVec4 Line = Rgb(0x2e, 0x34, 0x3f), Text = Rgb(0xe8, 0xea, 0xee), Muted = Rgb(0x8c, 0x93, 0xa0);
constexpr ImVec4 Accent = Rgb(0x3d, 0x7c, 0xd9), AccentDeep = Rgb(0x1c, 0x33, 0x55);
} // namespace Ink

std::atomic<bool> loading{false};
std::atomic<u32> loading_done{0}, loading_total{0};
std::atomic<u32> background_done{0}, background_total{0};
std::atomic<u32> prefetch_done{0}, prefetch_total{0};
std::atomic<s64> prefetch_until{0}; // "ready" stays this long after the last program
// Shader translations: in progress, and started since the note last appeared.
std::atomic<u32> compile_pending{0}, compile_count{0}, compile_waits{0};
std::atomic<s64> compile_until{0};
// A short message in the lower right corner (a saved screenshot, a runtime note), shown until
// notice_until.
std::mutex notice_mutex;
std::string notice_text;
std::atomic<s64> notice_until{0}; // steady_clock milliseconds
// Unlocked trophies' cards, shown one at a time from the front (guarded by imgui_mutex; the count
// is read by Visible() before the lock). The front card's clock starts on its first frame.
struct TrophyCard {
    std::string title;
    TheatrhythmPng::Image icon; // made a texture on the present thread
    std::string language;       // the game's code ("en", "ja", "zh-TW"...), for the heading and font
    std::string heading;        // chosen when the card starts, in a language the font can draw
    ImTextureData* tex = nullptr;
    s64 start = 0;
};
std::deque<TrophyCard> trophy_cards;
std::atomic<u32> trophy_card_count{0};
constexpr s64 kCardMs = 6000, kCardInMs = 300, kCardOutMs = 500;
constexpr size_t kCardQueueMax = 8;
// The game's text dialog (SetTextEntry), guarded by imgui_mutex.
bool text_entry_active = false;
std::string text_entry_prompt, text_entry_text;
// The game's save list (sceSaveDataDialog): a choice made with the arrows/D-pad.
std::atomic<bool> choice_active{false};
std::string choice_title;
std::string choice_preview_label;
std::vector<std::string> choice_items;
int choice_index = 0;
std::atomic<int> choice_result{-1}; // -1 open, -2 cancelled, else the chosen index
// Save pictures: decoded by BeginChoice, made textures on the present thread (null = none).
// Closed lists' textures wait in choice_retired until the backend has destroyed them.
std::vector<TheatrhythmPng::Image> choice_pictures;
std::vector<ImTextureData*> choice_textures, choice_retired;
std::atomic<bool> choice_retiring{false};
// The start-up picture (SetSplash): decoded at start, made a texture on the present thread (both
// guarded by imgui_mutex), retired through choice_retired once faded out.
enum SplashState : int { SplashNone, SplashShown, SplashFading, SplashDone };
constexpr s64 kSplashFadeMs = 400, kSplashMaxMs = 60000;
TheatrhythmPng::Image splash_picture;
ImTextureData* splash_texture = nullptr;
std::atomic<int> splash_state{SplashNone}, splash_lit_frames{0};
std::atomic<s64> splash_since{0}, splash_fade_from{0};
std::chrono::steady_clock::time_point last_present{};
std::atomic<bool> exit_requested{false}; // F4: the game shows "Exit the game?" (runtime_exit_prompt.c)
// The leaderboard BoardBox shows, guarded by board_mutex.
struct Board {
    std::string title;
    int difficulty = 0, style = 0, state = TFF_BOARD_LOADING, status = 0;
    std::string problem;
    std::vector<TheatrhythmBoardRow> rows;
};
std::mutex board_mutex;
Board board;
std::atomic<bool> board_have{false}, board_open{false};

s64 NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool Swapped() {
    return runtime_confirm_layout_swapped() != 0;
}

// The game's text dialog: what is typed, and how to finish (keyboard or controller).
void TextEntryBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.42f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(viewport->WorkSize.x * 0.32f, 0.0f),
                                        ImVec2(viewport->WorkSize.x * 0.8f, FLT_MAX));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##text_entry", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextColored(Ink::Accent, "%s", text_entry_prompt.c_str());
    ImGui::Separator();
    ImGui::SetWindowFontScale(1.4f);
    ImGui::Text("%s_", text_entry_text.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();
    ImGui::TextDisabled("Keyboard: type, Backspace to erase, Enter = OK, Esc = cancel");
    ImGui::TextDisabled(Swapped() ? "Controller: right button (Circle) = OK, bottom button (Cross) = cancel"
                                  : "Controller: Cross (A) = OK, Circle (B) = cancel");
    ImGui::End();
}

// One save (or one answer) of the game's save list as a card: its picture on the left when the list
// has pictures, then its lines: the first is the name, the rest in grey. `draw` false only
// measures. Returns the card's height.
float SaveCard(ImVec2 at, float width, const std::string& text, ImTextureData* picture, bool pictures, bool selected,
               bool draw) {
    const float px = base_scale;
    const float pad = 12.0f * px, gap = 16.0f * px;
    const ImVec2 picture_size(192.0f * px, 108.0f * px);
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize(), name_size = size * 1.15f;
    const float text_x = pad + (pictures ? picture_size.x + gap : 0.0f);
    const float wrap = std::max(width - text_x - pad, 40.0f * px);
    std::vector<std::string_view> lines;
    for (size_t start = 0; start <= text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        lines.emplace_back(text.data() + start, end - start);
        start = end + 1;
    }
    const auto line_gap = [&](size_t i) { return i == 0 && lines.size() > 1 ? 4.0f * px : 1.0f * px; };
    float text_h = 0.0f;
    for (size_t i = 0; i < lines.size(); ++i) {
        const char* begin = lines[i].data();
        text_h += font->CalcTextSizeA(i == 0 ? name_size : size, FLT_MAX, wrap, begin, begin + lines[i].size()).y +
                  line_gap(i);
    }
    const float height = std::max(pictures ? picture_size.y : 0.0f, text_h) + pad * 2.0f;
    if (!draw) {
        return height;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 max(at.x + width, at.y + height);
    const float rounding = 6.0f * px;
    dl->AddRectFilled(at, max, ImGui::GetColorU32(selected ? Ink::AccentDeep : Ink::Card), rounding);
    dl->AddRect(at, max, ImGui::GetColorU32(selected ? Ink::Accent : Ink::Line), rounding, 0,
                (selected ? 2.0f : 1.0f) * px);
    if (pictures) {
        const ImVec2 p0(at.x + pad, at.y + (height - picture_size.y) * 0.5f);
        const ImVec2 p1(p0.x + picture_size.x, p0.y + picture_size.y);
        if (picture) {
            dl->AddImage(picture->GetTexRef(), p0, p1);
        } else { // the new save: no picture yet
            dl->AddRectFilled(p0, p1, ImGui::GetColorU32(Ink::Panel), 4.0f * px);
        }
        dl->AddRect(p0, p1, ImGui::GetColorU32(Ink::Line), 4.0f * px, 0, 1.0f * px);
    }
    float y = at.y + (height - text_h) * 0.5f;
    for (size_t i = 0; i < lines.size(); ++i) {
        const float s = i == 0 ? name_size : size;
        const char* begin = lines[i].data();
        const char* end = begin + lines[i].size();
        dl->AddText(font, s, ImVec2(at.x + text_x, y), ImGui::GetColorU32(i == 0 ? Ink::Text : Ink::Muted), begin,
                    end, wrap);
        y += font->CalcTextSizeA(s, FLT_MAX, wrap, begin, end).y + line_gap(i);
    }
    return height;
}

// The game's save list (sceSaveDataDialog): the action as the heading, then a card per save.
// Asked to overwrite, the new save is shown first (its picture and the details of the one it
// replaces), then the answers.
void ChoiceBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = base_scale;
    const float width = std::min(760.0f * px, viewport->WorkSize.x * 0.92f);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.97f);
    ImGui::Begin("##choice", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    const bool confirm = !choice_preview_label.empty();
    const size_t details = confirm ? choice_title.find("\n\n") : std::string::npos;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::SetWindowFontScale(1.5f);
    ImGui::TextColored(Ink::Text, "%s", choice_title.substr(0, details).c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    const float inner = ImGui::GetContentRegionAvail().x;
    const float card_gap = 8.0f * px;
    if (confirm) {
        std::string text = choice_preview_label;
        if (details != std::string::npos) text += "\n" + choice_title.substr(details + 2);
        ImTextureData* preview = choice_textures.size() > choice_items.size() ? choice_textures.back() : nullptr;
        const float h = SaveCard(ImGui::GetCursorScreenPos(), inner, text, preview, true, false, true);
        ImGui::Dummy(ImVec2(inner, h + card_gap));
    }
    const int count = int(choice_items.size());
    const size_t listed = std::min(choice_textures.size(), choice_items.size());
    const bool pictures = !confirm && std::any_of(choice_textures.begin(), choice_textures.begin() + listed,
                                                  [](ImTextureData* tex) { return tex != nullptr; });
    const auto picture_of = [&](int i) { return pictures && i < int(listed) ? choice_textures[i] : nullptr; };
    float total = 0.0f;
    for (int i = 0; i < count; ++i) {
        total += SaveCard(ImVec2(), inner, choice_items[i], picture_of(i), pictures, false, false) +
                 (i + 1 < count ? card_gap : 0.0f);
    }
    // A long list scrolls in its own area, between the heading and the keys.
    const float most = viewport->WorkSize.y * 0.86f - ImGui::GetCursorPosY() - ImGui::GetFrameHeightWithSpacing() * 2.0f;
    ImGui::BeginChild("##saves", ImVec2(inner, std::min(total, std::max(most, 120.0f * px))), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    for (int i = 0; i < count; ++i) {
        const bool selected = i == choice_index;
        const float h = SaveCard(ImGui::GetCursorScreenPos(), inner, choice_items[i], picture_of(i), pictures,
                                 selected, true);
        ImGui::Dummy(ImVec2(inner, h));
        if (selected) {
            ImGui::SetScrollHereY(0.5f);
        }
        if (i + 1 < count) {
            ImGui::Dummy(ImVec2(inner, card_gap));
        }
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::Spacing();
    ImGui::TextDisabled(Swapped() ? "Up/Down or D-pad: choose   Enter or right button (Circle): OK   Esc or bottom button (Cross): cancel"
                                  : "Up/Down or D-pad: choose   Enter or Cross (A): OK   Esc or Circle (B): cancel");
    ImGui::End();
}

// F7: a TFFScores leaderboard (its top rows): the selected song's on song select (Music Stages,
// Multi Battle) or the Series Quest map, fetched when F7 opens it and closed when the selection
// moves or the screen is left. It takes no input: the game goes on under it.
void BoardBox() {
    std::scoped_lock lock{board_mutex};
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    constexpr int kShown = 15;
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + viewport->Size.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(viewport->Size.x - 48.0f * px, 820.0f * px), 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##leaderboard", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize);
    static constexpr const char* kDifficulties[] = {"Basic", "Expert", "Ultimate", "Supreme"};
    static constexpr const char* kStyles[] = {"Standard", "Simple", "Pair"};
    const char* difficulty =
        board.difficulty >= 0 && board.difficulty < int(std::size(kDifficulties)) ? kDifficulties[board.difficulty] : "?";
    const char* style = board.style >= 0 && board.style < int(std::size(kStyles)) ? kStyles[board.style] : "?";
    ImGui::SetWindowFontScale(1.25f);
    ImGui::TextUnformatted(board.title.empty() ? "Leaderboard" : board.title.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SameLine();
    ImGui::TextColored(Ink::Muted, "  %s, %s   tffscores.com", difficulty, style);
    ImGui::Separator();
    if (board.state == TFF_BOARD_LOADING && board.rows.empty()) {
        ImGui::TextColored(Ink::Muted, "Fetching the leaderboard...");
    } else if (board.state == TFF_BOARD_ERROR) {
        ImGui::TextColored(Ink::Muted, "%s", board.problem.empty() ? "The leaderboard is unavailable." : board.problem.c_str());
        if (board.status > 0) {
            ImGui::TextColored(Ink::Muted, "(HTTP %d)", board.status);
        }
    } else if (board.rows.empty()) {
        ImGui::TextColored(Ink::Muted, "No scores on TFFScores yet for this song, difficulty and style.");
    } else if (ImGui::BeginTable("##rows", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 56.0f * px);
        ImGui::TableSetupColumn("Player", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Score", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Clear", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Damage", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();
        const int shown = std::min<int>(int(board.rows.size()), kShown);
        for (int i = 0; i < shown; ++i) {
            const TheatrhythmBoardRow& r = board.rows[size_t(i)];
            const ImVec4 rank = r.rank == 1   ? Ink::Rgb(0xff, 0xd9, 0x26)
                                : r.rank == 2 ? Ink::Rgb(0xdb, 0xe0, 0xea)
                                : r.rank == 3 ? Ink::Rgb(0xd9, 0x8c, 0x40)
                                              : Ink::Muted;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(rank, "#%d", r.rank);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.name);
            ImGui::TableNextColumn();
            ImGui::Text("%u", r.score);
            ImGui::TableNextColumn();
            ImGui::TextColored(Ink::Muted, "%s", r.badge[0] ? r.badge : "Clear");
            ImGui::TableNextColumn();
            ImGui::Text("%u", r.damage);
        }
        ImGui::EndTable();
        if (board.rows.size() > size_t(kShown)) {
            ImGui::TextColored(Ink::Muted, "%zu more on tffscores.com", board.rows.size() - size_t(kShown));
        }
    }
    ImGui::TextColored(Ink::Muted, "F7: close");
    ImGui::End();
}

void LoadingScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.4f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("##loading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    const u32 done = loading_done, total = loading_total;
    ImGui::SetWindowFontScale(1.6f);
    ImGui::TextUnformatted(total ? "Loading shader cache..." : "Preparing graphics...");
    ImGui::SetWindowFontScale(1.0f);
    if (total) {
        char count[64];
        std::snprintf(count, sizeof(count), "%u / %u (%u%%)", done, total, u32(u64(done) * 100 / total));
        ImGui::ProgressBar(float(done) / float(total), ImVec2(-1.0f, 0.0f), count);
    }
    ImGui::End();
}

void BackgroundLoading() {
    const u32 done = background_done, total = std::max(background_total.load(), 1u);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + pad, viewport->WorkPos.y + viewport->WorkSize.y - pad),
                            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.35f);
    ImGui::Begin("##background_loading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextDisabled("Loading shader cache %u%%", u32(u64(done) * 100 / total));
    ImGui::End();
}

bool NoticeActive() {
    return notice_until.load(std::memory_order_relaxed) > NowMs();
}

// Lower-right notes stack upward from `bottom`: the notice, then the shader notes.
template <typename Body>
void CornerNote(const char* id, float& bottom, float alpha, Body&& body) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - pad, bottom), ImGuiCond_Always,
                            ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(alpha);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    body();
    bottom -= ImGui::GetWindowHeight() + pad / 2;
    ImGui::End();
}

void Notice(float& bottom) {
    std::string text;
    {
        std::scoped_lock lock{notice_mutex};
        text = notice_text;
    }
    CornerNote("##notice", bottom, 0.6f, [&] { ImGui::TextUnformatted(text.c_str()); });
}

// THEATRHYTHM_SHADER_NOTES=1: shader cache and compile notes in the corner.
const bool shader_notes = [] {
    const char* env = std::getenv("THEATRHYTHM_SHADER_NOTES");
    return env && *env != '0';
}();

bool PrefetchActive() {
    const u32 total = prefetch_total;
    return shader_notes && total && (prefetch_done < total || prefetch_until > NowMs());
}

void ShaderPrefetch(float& bottom) {
    const u32 done = prefetch_done, total = std::max(prefetch_total.load(), 1u);
    CornerNote("##shader_prefetch", bottom, 0.35f, [&] {
        if (done >= total) {
            ImGui::TextDisabled("Shader cache ready (%u)", total);
            return;
        }
        ImGui::TextDisabled("Reading shader cache %u%% (%u/%u)", u32(u64(done) * 100 / total), done, total);
        ImGui::ProgressBar(float(done) / float(total), ImVec2(ImGui::GetContentRegionAvail().x, 4.0f * base_scale),
                           "");
    });
}

bool CompileNoteActive() {
    return shader_notes && (compile_pending || compile_until > NowMs());
}

void ShaderCompiles(float& bottom) {
    const u32 pending = compile_pending, count = compile_count, waits = compile_waits;
    CornerNote("##shader_compiles", bottom, 0.35f, [&] {
        if (pending) {
            ImGui::TextDisabled("Compiling shaders (%u left)", pending);
        } else {
            ImGui::TextDisabled("Compiled %u new shader%s", count, count == 1 ? "" : "s");
        }
        if (waits) {
            ImGui::TextDisabled("Waited for %u build%s", waits, waits == 1 ? "" : "s");
        }
    });
}

void ConfigureContext() {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // window positions are not kept
    io.BackendPlatformName = "theatrhythm";
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 10.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 5.0f;
    style.WindowPadding = ImVec2(20.0f, 16.0f);
    style.ItemSpacing = ImVec2(10.0f, 7.0f);
    style.WindowBorderSize = 1.0f;
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = Ink::Text;
    c[ImGuiCol_TextDisabled] = Ink::Muted;
    c[ImGuiCol_WindowBg] = ImVec4(Ink::Bg.x, Ink::Bg.y, Ink::Bg.z, 0.97f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Border] = Ink::Line;
    c[ImGuiCol_Separator] = Ink::Line;
    c[ImGuiCol_FrameBg] = Ink::Card;
    c[ImGuiCol_PlotHistogram] = Ink::Accent;
    ImFontConfig font_config;
    font_config.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(theatrhythm_font_ttf),
                                   int(theatrhythm_font_ttf_end - theatrhythm_font_ttf), kFontSize, &font_config);
}

// imgui_mutex held. The backend frees a texture some frames after its last use.
void RetireChoiceTextures() {
    for (ImTextureData* tex : choice_textures) {
        if (tex) {
            tex->WantDestroyNextFrame = true;
            choice_retired.push_back(tex);
        }
    }
    choice_textures.clear();
    choice_pictures.clear();
    choice_retiring = !choice_retired.empty();
}

// imgui_mutex held, before NewFrame: new pictures become textures, destroyed ones are freed.
void UpdateChoiceTextures() {
    if (!choice_pictures.empty()) {
        choice_textures.assign(choice_pictures.size(), nullptr);
        for (size_t i = 0; i < choice_pictures.size(); ++i) {
            const TheatrhythmPng::Image& picture = choice_pictures[i];
            if (picture.rgba.empty()) {
                continue;
            }
            ImTextureData* tex = IM_NEW(ImTextureData)();
            tex->Create(ImTextureFormat_RGBA32, picture.width, picture.height);
            std::memcpy(tex->GetPixels(), picture.rgba.data(), picture.rgba.size());
            ImGui::RegisterUserTexture(tex);
            choice_textures[i] = tex;
        }
        choice_pictures.clear();
    }
    std::erase_if(choice_retired, [](ImTextureData* tex) {
        if (tex->Status != ImTextureStatus_Destroyed) {
            return false;
        }
        ImGui::UnregisterUserTexture(tex);
        IM_DELETE(tex);
        return true;
    });
    choice_retiring = !choice_retired.empty();
}

void StartSplashFade(const char* why) {
    int shown = SplashShown;
    splash_fade_from = NowMs();
    if (splash_state.compare_exchange_strong(shown, SplashFading)) {
        std::printf("Splash: %s after %.1f s\n", why, double(splash_fade_from - splash_since) / 1000.0);
    }
}

// imgui_mutex held, before NewFrame and UpdateChoiceTextures: the picture becomes a texture, and
// one faded out is retired.
void UpdateSplashTexture() {
    if (!splash_picture.rgba.empty()) {
        splash_texture = IM_NEW(ImTextureData)();
        splash_texture->Create(ImTextureFormat_RGBA32, splash_picture.width, splash_picture.height);
        std::memcpy(splash_texture->GetPixels(), splash_picture.rgba.data(), splash_picture.rgba.size());
        ImGui::RegisterUserTexture(splash_texture);
        splash_picture = {};
    }
    const int state = splash_state;
    if (state == SplashShown && NowMs() - splash_since > kSplashMaxMs) {
        StartSplashFade("no game picture yet, hidden");
    }
    if (state == SplashFading && NowMs() - splash_fade_from >= kSplashFadeMs) {
        splash_state = SplashDone;
        if (splash_texture) {
            splash_texture->WantDestroyNextFrame = true;
            choice_retired.push_back(splash_texture);
            choice_retiring = true;
            splash_texture = nullptr;
        }
    }
}

// The scripts that need a font of their own: the game's language code ("ja", "ko", "zh-TW"...).
enum TrophyScript { Ja, Ko, Tc, Sc, Latin };
TrophyScript ScriptOf(const std::string& language) {
    if (language.rfind("ja", 0) == 0) return Ja;
    if (language.rfind("ko", 0) == 0) return Ko;
    if (language.rfind("zh", 0) == 0) {
        const bool traditional = language.find("TW") != std::string::npos ||
                                 language.find("Hant") != std::string::npos || language.find("HK") != std::string::npos;
        return traditional ? Tc : Sc;
    }
    return Latin;
}

// The trophy card's heading in the game's language (our own words; the game has none for trophies).
const char* TrophyHeading(const std::string& language) {
    static const char* const cjk[Latin] = {"トロフィー獲得", "트로피 획득", "獲得獎盃", "获得奖杯"};
    static const struct { const char* code; const char* text; } latin[] = {
        {"fr", "TROPHÉE DÉBLOQUÉ"}, {"de", "TROPHÄE FREIGESCHALTET"}, {"it", "TROFEO SBLOCCATO"},
        {"es", "TROFEO DESBLOQUEADO"}};
    const TrophyScript script = ScriptOf(language);
    if (script != Latin) {
        return cjk[script];
    }
    for (const auto& h : latin) {
        if (language.rfind(h.code, 0) == 0) {
            return h.text;
        }
    }
    return "TROPHY UNLOCKED";
}

// Japanese, Korean and Chinese text needs a font DejaVu Sans lacks: the system's own, merged into
// the overlay's font the first time a card in that language starts (imgui_mutex held, before
// NewFrame). Without one the card falls back to the English heading and no name.
void LoadTrophyFont(const std::string& language) {
    const TrophyScript script = ScriptOf(language);
    constexpr int None = Latin;
    static bool tried[None] = {};
    if (script == None || tried[script]) {
        return;
    }
    tried[script] = true;
    struct Candidate {
        std::string path;
        int index;
    };
    std::vector<Candidate> candidates;
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir && *windir ? windir : "C:\\Windows") + "\\Fonts\\";
    static const char* const files[None][2] = {{"YuGothM.ttc", "msgothic.ttc"}, {"malgun.ttf", "gulim.ttc"},
                                               {"msjh.ttc", "mingliu.ttc"},    {"msyh.ttc", "simsun.ttc"}};
    for (const char* file : files[script]) {
        candidates.push_back({fonts + file, 0});
    }
#else
    // Noto Sans CJK's collection holds JP, KR, SC, TC in this order.
    static const int noto_index[None] = {0, 1, 3, 2};
    for (const char* dir : {"/usr/share/fonts/opentype/noto/", "/usr/share/fonts/noto-cjk/",
                            "/usr/share/fonts/google-noto-cjk/", "/usr/share/fonts/truetype/noto/"}) {
        candidates.push_back({std::string(dir) + "NotoSansCJK-Regular.ttc", noto_index[script]});
    }
#endif
    for (const Candidate& candidate : candidates) {
        if (FILE* f = std::fopen(candidate.path.c_str(), "rb")) {
            std::fclose(f);
            ImFontConfig config;
            config.MergeMode = true;
            config.FontNo = ImU32(candidate.index);
            if (ImGui::GetIO().Fonts->AddFontFromFileTTF(candidate.path.c_str(), kFontSize, &config)) {
                std::printf("Overlay: trophy cards in \"%s\" use %s\n", language.c_str(), candidate.path.c_str());
                return;
            }
        }
    }
    std::printf("Overlay: no font for \"%s\" trophy names found; their cards show the icon alone\n",
                language.c_str());
}

// Whether the overlay's font draws every character of `text`.
bool FontDraws(const char* text) {
    ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
    for (const char* p = text; *p;) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, p, nullptr);
        if (n <= 0) {
            return false;
        }
        if (c > ' ' && !font->IsGlyphInFont(ImWchar(c))) {
            return false;
        }
        p += n;
    }
    return true;
}

// imgui_mutex held, before NewFrame and UpdateChoiceTextures: a card shown its time is retired
// (its texture through choice_retired), and the next one starts its clock and gets its texture.
void UpdateTrophyCards() {
    const s64 now = NowMs();
    if (!trophy_cards.empty() && trophy_cards.front().start && now - trophy_cards.front().start >= kCardMs) {
        if (ImTextureData* tex = trophy_cards.front().tex) {
            tex->WantDestroyNextFrame = true;
            choice_retired.push_back(tex);
            choice_retiring = true;
        }
        trophy_cards.pop_front();
        trophy_card_count = u32(trophy_cards.size());
    }
    if (trophy_cards.empty() || trophy_cards.front().start) {
        return;
    }
    TrophyCard& card = trophy_cards.front();
    card.start = now;
    LoadTrophyFont(card.language);
    card.heading = TrophyHeading(card.language);
    if (!FontDraws(card.heading.c_str())) {
        card.heading = TrophyHeading("en");
    }
    if (!card.title.empty() && !FontDraws(card.title.c_str())) {
        std::printf("Overlay: the trophy card's name has characters the font lacks; shown without it\n");
        card.title.clear();
    }
    if (!card.icon.rgba.empty()) {
        card.tex = IM_NEW(ImTextureData)();
        card.tex->Create(ImTextureFormat_RGBA32, card.icon.width, card.icon.height);
        std::memcpy(card.tex->GetPixels(), card.icon.rgba.data(), card.icon.rgba.size());
        ImGui::RegisterUserTexture(card.tex);
        card.icon = {};
    }
}

// The front trophy card at the bottom of the lower-right stack: rises from below the bottom edge, and
// drops back while it fades at the end. Dark with a gold edge like the game's own panels; sizes in
// 1080p units.
void TrophyCardBox(float& bottom) {
    if (trophy_cards.empty() || !trophy_cards.front().start) {
        return;
    }
    const TrophyCard& card = trophy_cards.front();
    const float s = base_scale, pad = 12.0f * s;
    const float t = float(NowMs() - card.start);
    // In: rises from below the screen, easing out. Out: drops back and fades, easing in.
    const float in = std::clamp(t / float(kCardInMs), 0.0f, 1.0f);
    const float out = std::clamp((t - float(kCardMs - kCardOutMs)) / float(kCardOutMs), 0.0f, 1.0f);
    const float away = std::max((1.0f - in) * (1.0f - in) * (1.0f - in), out * out);
    const float alpha = std::min(1.0f, in * 2.0f) * (1.0f - out);
    // Without a name the heading is the card's only text, drawn larger; the width fits the text.
    ImFont* font = ImGui::GetFont();
    const bool named = !card.title.empty();
    // A Latin heading reads in capitals at 14 px; Japanese, Korean and Chinese ones need 16.
    const float small = ScriptOf(card.language) == Latin || card.heading == TrophyHeading("en") ? 14.0f : 16.0f;
    const float heading = (named ? small : 19.0f) * s, title = 19.0f * s, icon = 64.0f * s;
    const float lead = card.tex ? 12.0f * s + icon + 14.0f * s : 18.0f * s;
    float text_w = font->CalcTextSizeA(heading, FLT_MAX, 0.0f, card.heading.c_str()).x;
    if (named) {
        text_w = std::max(text_w, font->CalcTextSizeA(title, FLT_MAX, 0.0f, card.title.c_str()).x);
    }
    const ImVec2 size(std::clamp(lead + text_w + 22.0f * s, 240.0f * s, 520.0f * s), 88.0f * s);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float right = viewport->WorkPos.x + viewport->WorkSize.x - pad;
    const float low = bottom + away * (viewport->WorkPos.y + viewport->WorkSize.y - bottom + size.y);
    const ImVec2 p0(right - size.x, low - size.y), p1(right, low);
    const auto col = [alpha](int r, int g, int b, float a) { return IM_COL32(r, g, b, int(a * alpha * 255.0f + 0.5f)); };
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(p0, p1, col(24, 18, 10, 0.9f), 10.0f * s);
    draw->AddRect(p0, p1, col(212, 166, 64, 1.0f), 10.0f * s, 0, 1.5f * s);
    if (card.tex) {
        const ImVec2 i0(p0.x + 12.0f * s, p0.y + (size.y - icon) / 2);
        draw->AddImage(card.tex->GetTexRef(), i0, ImVec2(i0.x + icon, i0.y + icon), ImVec2(0, 0), ImVec2(1, 1),
                       col(255, 255, 255, 1.0f));
    }
    const float text_x = p0.x + lead;
    const ImVec4 clip(text_x, p0.y, p1.x - 12.0f * s, p1.y);
    const float heading_y = named ? p0.y + 20.0f * s : p0.y + (size.y - heading) / 2;
    draw->AddText(font, heading, ImVec2(text_x, heading_y), col(226, 184, 84, 1.0f), card.heading.c_str(), nullptr, 0.0f,
                  &clip);
    if (named) {
        draw->AddText(font, title, ImVec2(text_x, p0.y + 42.0f * s), col(245, 240, 228, 1.0f), card.title.c_str(),
                      nullptr, 0.0f, &clip);
    }
    bottom -= size.y + pad / 2;
}

// The start-up picture fitted to the window (black bars like the game's frame), under the rest.
void Splash() {
    const int state = splash_state;
    if (!splash_texture || (state != SplashShown && state != SplashFading)) {
        return;
    }
    float alpha = 1.0f;
    if (state == SplashFading) {
        alpha = std::clamp(1.0f - float(NowMs() - splash_fade_from) / float(kSplashFadeMs), 0.0f, 1.0f);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float w = float(splash_texture->Width), h = float(splash_texture->Height);
    const float scale = std::min(viewport->Size.x / w, viewport->Size.y / h);
    const ImVec2 size(w * scale, h * scale);
    const ImVec2 p0(viewport->Pos.x + (viewport->Size.x - size.x) * 0.5f,
                    viewport->Pos.y + (viewport->Size.y - size.y) * 0.5f);
    ImGui::GetBackgroundDrawList()->AddImage(splash_texture->GetTexRef(), p0, ImVec2(p0.x + size.x, p0.y + size.y),
                                             ImVec2(0, 0), ImVec2(1, 1),
                                             IM_COL32(255, 255, 255, int(alpha * 255.0f + 0.5f)));
}

// The save list takes the keys and buttons that move and confirm; the rest stays with the game
// (held neutral by CapturesInput).
bool HandleChoiceEvent(const SDL_Event& event) {
    int move = 0, finish = 0; // finish: 1 accept, 2 cancel
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = event.key.key;
        move = key == SDLK_UP || key == SDLK_W ? -1 : key == SDLK_DOWN || key == SDLK_S ? 1 : 0;
        finish = key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE ? 1
                 : key == SDLK_ESCAPE || key == SDLK_BACKSPACE                   ? 2
                                                                                 : 0;
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const u8 button = event.gbutton.button;
        move = button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : 0;
        const u8 confirm_btn = Swapped() ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH;
        const u8 cancel_btn = Swapped() ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST;
        finish = button == confirm_btn ? 1 : button == cancel_btn ? 2 : 0;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    const int count = int(choice_items.size());
    if (move && count) {
        choice_index = (choice_index + move + count) % count;
    }
    if (finish) {
        choice_result = finish == 1 && count ? choice_index : -2;
        choice_active = false;
        RetireChoiceTextures();
    }
    return true;
}

void DrawWindows() {
    Splash();
    if (loading) {
        LoadingScreen();
    }
    float corner = ImGui::GetMainViewport()->WorkPos.y + ImGui::GetMainViewport()->WorkSize.y - 12.0f * base_scale;
    TrophyCardBox(corner);
    if (NoticeActive()) {
        Notice(corner);
    }
    if (PrefetchActive() && !loading) {
        ShaderPrefetch(corner);
    }
    if (CompileNoteActive() && !loading) {
        ShaderCompiles(corner);
    }
    if (background_total && !loading) {
        BackgroundLoading();
    }
    if (text_entry_active) {
        TextEntryBox();
    }
    if (choice_active) {
        ChoiceBox();
    }
    if (board_open && board_have && !choice_active) {
        BoardBox();
    }
}

} // namespace

void Init(const Vulkan::Instance& instance, vk::Format format, u32 image_count) {
    std::scoped_lock lock{imgui_mutex};
    if (initialized) {
        return;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ConfigureContext();

    const vk::Instance vk_instance = instance.GetInstance();
    ImGui_ImplVulkan_LoadFunctions(
        instance.ApiVersion(),
        [](const char* name, void* user) {
            return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(*static_cast<const vk::Instance*>(user),
                                                                       name);
        },
        const_cast<vk::Instance*>(&vk_instance));

    const VkFormat color_format = static_cast<VkFormat>(format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = instance.ApiVersion();
    info.Instance = vk_instance;
    info.PhysicalDevice = instance.GetPhysicalDevice();
    info.Device = instance.GetDevice();
    info.QueueFamily = instance.GetGraphicsQueueFamilyIndex();
    info.Queue = instance.GetGraphicsQueue();
    // The font atlas plus the save list pictures (up to 33, and a closed list's until freed) and a
    // trophy card's icon.
    info.DescriptorPoolSize = 80;
    info.MinImageCount = std::max(image_count, 2u);
    info.ImageCount = std::max(image_count, 2u);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    if (!ImGui_ImplVulkan_Init(&info)) {
        std::printf("Overlay: ImGui Vulkan backend init failed\n");
        ImGui::DestroyContext();
        return;
    }
    initialized = true;
}

bool HandleEvent(const SDL_Event& event) {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return false;
    }
    if (choice_active) {
        return HandleChoiceEvent(event);
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F4 && !event.key.repeat && !text_entry_active &&
        !(event.key.mod & SDL_KMOD_ALT)) { // Alt+F4 still closes the window at once
        exit_requested = true;
        return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F7 && !event.key.repeat && !text_entry_active) {
        // Toggles BoardBox; nothing without a selected song.
        if (board_open) {
            board_open = false;
        } else if (runtime_tffscores_board_selected()) {
            board_open = true;
        } else {
            return false;
        }
        return true;
    }
    return false;
}

bool TakeExitRequest() {
    return exit_requested.exchange(false);
}

void ShowNotice(const std::string& text, int milliseconds) {
    {
        std::scoped_lock lock{notice_mutex};
        notice_text = text;
    }
    notice_until.store(NowMs() + milliseconds, std::memory_order_relaxed);
}

void ShowTrophy(const std::string& title, const std::string& language, TheatrhythmPng::Image icon) {
    std::scoped_lock lock{imgui_mutex};
    if (trophy_cards.size() >= kCardQueueMax) {
        return;
    }
    trophy_cards.push_back(TrophyCard{title, std::move(icon), language});
    trophy_card_count = u32(trophy_cards.size());
}

void SetBackgroundLoading(u32 done, u32 total) {
    background_done = done;
    background_total = total;
}

void SetShaderPrefetch(u32 done, u32 total) {
    if (total && done >= total) {
        prefetch_until = NowMs() + 2000;
    }
    prefetch_done = done;
    prefetch_total = total;
}

void NoteShaderCompiles(u32 pending, u32 started, u32 waits) {
    const s64 now = NowMs();
    if (!compile_pending && compile_until <= now) {
        compile_count = 0; // a new burst
        compile_waits = 0;
    }
    compile_count += started;
    compile_waits += waits;
    compile_pending = pending;
    compile_until = now + 2000;
}

void SetLoading(bool active, u32 done, u32 total) {
    loading_done = done;
    loading_total = total;
    loading = active;
}

void SetSplash(TheatrhythmPng::Image picture) {
    std::scoped_lock lock{imgui_mutex};
    if (picture.rgba.empty() || splash_state != SplashNone) {
        return;
    }
    splash_picture = std::move(picture);
    splash_since = NowMs();
    splash_state = SplashShown;
}

bool SplashWaiting() {
    return splash_state == SplashShown;
}

// Two picture frames in a row: a single stray one (a buffer not yet cleared) keeps the splash.
void NoteSplashFrame(bool picture) {
    if (!picture) {
        splash_lit_frames = 0;
    } else if (++splash_lit_frames >= 2) {
        StartSplashFade("game picture");
    }
}

bool Visible() {
    const int splash = splash_state;
    return initialized && (splash == SplashShown || splash == SplashFading || loading ||background_total || PrefetchActive() || CompileNoteActive() ||
                           text_entry_active || choice_active || choice_retiring || NoticeActive() ||
                           (board_open && board_have) || trophy_card_count);
}

bool CapturesInput() {
    return text_entry_active || choice_active;
}

void BeginChoice(const std::string& title, const std::vector<std::string>& items,
                 std::vector<TheatrhythmPng::Image> pictures, int focus, const std::string& preview_label,
                 TheatrhythmPng::Image preview) {
    std::scoped_lock lock{imgui_mutex};
    RetireChoiceTextures();
    choice_pictures = std::move(pictures);
    choice_pictures.resize(items.size());
    choice_preview_label = preview_label;
    if (!preview_label.empty()) choice_pictures.push_back(std::move(preview));
    choice_title = title;
    choice_items = items;
    choice_index = focus >= 0 && focus < int(items.size()) ? focus : 0;
    choice_result = -1;
    choice_active = true;
}

int PollChoice() {
    return choice_result;
}

void SetTextEntry(bool active, const std::string& prompt, const std::string& text) {
    std::scoped_lock lock{imgui_mutex};
    text_entry_active = active;
    text_entry_prompt = prompt;
    text_entry_text = text;
}

void Render(vk::CommandBuffer cmdbuf, vk::ImageView view, vk::Extent2D extent) {
    const auto now = std::chrono::steady_clock::now();
    const float ms = std::chrono::duration<float, std::milli>(now - last_present).count();
    last_present = now;
    if (!Visible()) {
        return;
    }
    std::scoped_lock lock{imgui_mutex};
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
    io.DeltaTime = ms > 0.0f && ms < 1000.0f ? ms / 1000.0f : 1.0f / 60.0f;
    // UI scale follows the display height (1080p = 1).
    const float scale = std::max(float(extent.height) / 1080.0f, 0.75f);
    if (std::abs(scale - base_scale) > 0.01f) {
        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(scale / base_scale);
        style.FontScaleMain = scale;
        base_scale = scale;
    }

    UpdateSplashTexture();
    UpdateTrophyCards();
    UpdateChoiceTextures();
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    DrawWindows();
    ImGui::Render();

    const vk::RenderingAttachmentInfo attachment{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    {
        // Font atlas uploads submit to the graphics queue themselves.
        std::scoped_lock submit_lock{Vulkan::Scheduler::submit_mutex};
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmdbuf);
    }
    cmdbuf.endRendering();
}

} // namespace TheatrhythmOverlay

// A message from the runtime to the player.
extern "C" void theatrhythm_gpu_notice(const char* text, int milliseconds) {
    if (text && text[0]) {
        TheatrhythmOverlay::ShowNotice(text, milliseconds);
    }
}

// A TFFScores leaderboard from the runtime (src/runtime_tffscores.c), loading or fetched: kept for F7.
extern "C" void theatrhythm_gpu_leaderboard(const TheatrhythmBoard* board) {
    if (!board) {
        return;
    }
    {
        std::scoped_lock lock{TheatrhythmOverlay::board_mutex};
        auto& b = TheatrhythmOverlay::board;
        b.title = board->title ? board->title : "";
        b.difficulty = board->difficulty;
        b.style = board->style;
        b.state = board->state;
        b.status = board->status;
        b.problem = board->problem ? board->problem : "";
        b.rows.assign(board->rows, board->rows + (board->rows ? board->count : 0));
        for (auto& r : b.rows) {
            r.name[sizeof(r.name) - 1] = 0;
            r.badge[sizeof(r.badge) - 1] = 0;
        }
    }
    TheatrhythmOverlay::board_have = true;
}

// Called by the runtime (src/runtime_tffscores.c) when the selection moves: the board closes but
// stays kept.
extern "C" void theatrhythm_gpu_leaderboard_close(void) {
    TheatrhythmOverlay::board_open = false;
}

// Called by the runtime (src/runtime_services.c) when the game unlocks a trophy: a card with its
// icon (TROPnnn.PNG from the game's TRP) and name, when it has either.
extern "C" void theatrhythm_gpu_toast_trophy(int id, const char* title, const char* language,
                                            const unsigned char* png, uint64_t png_size) {
    TheatrhythmPng::Image icon;
    if (png && png_size && !TheatrhythmPng::DecodeRgba(png, size_t(png_size), icon)) {
        std::printf("Overlay: trophy %d icon could not be decoded\n", id);
        icon = {};
    }
    const std::string name = title ? title : "";
    if (!name.empty() || !icon.rgba.empty()) {
        TheatrhythmOverlay::ShowTrophy(name, language ? language : "", std::move(icon));
    }
}
