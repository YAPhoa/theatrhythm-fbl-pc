// SPDX-License-Identifier: GPL-2.0-or-later
#include "maker.h"

#include "util.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <sstream>
#include <thread>

namespace dlcmaker::app {

// --- text -----------------------------------------------------------------------------------------

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string strip(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\""), b = s.find_last_not_of(" \t\r\"");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

bool natural_less(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2])))
                ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2])))
                ++j2;
            std::string x = a.substr(i, i2 - i), y = b.substr(j, j2 - j);
            x.erase(0, std::min(x.find_first_not_of('0'), x.size() - 1));
            y.erase(0, std::min(y.find_first_not_of('0'), y.size() - 1));
            if (x.size() != y.size())
                return x.size() < y.size();
            if (x != y)
                return x < y;
            i = i2, j = j2;
            continue;
        }
        char x = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i]))),
             y = static_cast<char>(std::tolower(static_cast<unsigned char>(b[j])));
        if (x != y)
            return static_cast<unsigned char>(x) < static_cast<unsigned char>(y);
        ++i, ++j;
    }
    return a.size() - i < b.size() - j;
}

std::map<std::string, std::string> read_ini(const fs::path& file) {
    std::map<std::string, std::string> out;
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.rfind("\xEF\xBB\xBF", 0) == 0)
        text.erase(0, 3);
    std::istringstream lines(text);
    for (std::string l; std::getline(lines, l);) {
        size_t eq = l.find('=');
        std::string key = lower(strip(l.substr(0, eq)));
        if (eq == std::string::npos || key.empty() || key[0] == ';' || key[0] == '#')
            continue;
        out[key] = strip(l.substr(eq + 1));
    }
    return out;
}

std::string file_stamp(const std::string& path) {
    std::error_code ec;
    fs::path p = to_path(path);
    if (path.empty() || !fs::is_regular_file(p, ec))
        return "";
    return path + "|" + std::to_string(fs::file_size(p, ec)) + "|" +
           std::to_string(static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count()));
}

// --- fields ---------------------------------------------------------------------------------------

namespace {

const FieldSpec kDlcFields[] = {
    {"name", "Pack name:", Kind::Text, "name", nullptr},
    {"label", "Folder label:", Kind::Text, "label", "{auto_label}"},
    {"series", "Series name:", Kind::Text, "series.name", "the pack name"},
    {"package", "Pack number:", Kind::ReadOnly, nullptr, "given on the first build"},
    {"series_id", "Series number:", Kind::ReadOnly, nullptr, "given on the first build"},
    {"logo", "Logo:", Kind::File, "logo", "none (a base series' logo is shown)"},
    {"logo_wide", "Wide logo:", Kind::File, "logo_wide", "none (the logo is used)"},
};
const FieldSpec kSongFields[] = {
    {"title", "Title:", Kind::Text, "title", "the folder name"},
    {"sort_name", "Sort name:", Kind::Text, "sort_name", "{auto_sort_name}"},
    {"stage", "Stage:", Kind::Stage, "stage", nullptr},
    {"copyright", "Copyright:", Kind::Text, "copyright", nullptr},
    {"start", "Start (s):", Kind::Text, "start", "0"},
    {"end", "End (s):", Kind::Text, "end", "end of the audio"},
    {"fade_out", "Fade-out (s):", Kind::Text, "fade_out", "0"},
    {"chart_offset_ms", "Chart offset (ms):", Kind::Text, "chart_offset_ms", "0"},
    {"preview_start", "Preview from (s):", Kind::Text, "preview_start", "{auto_preview_start}"},
    {"preview_end", "Preview to (s):", Kind::Text, "preview_end", "{auto_preview_end}"},
    {"id", "Song number:", Kind::ReadOnly, nullptr, "given on the first build"},
    {"length", "Length (s):", Kind::ReadOnly, nullptr, "known after Check"},
    {"battle_stage", "Battle stage:", Kind::Editor, nullptr, nullptr},
    {"audio", "Audio:", Kind::File, "audio", "none"},
    {"movie", "Video:", Kind::File, "movie", "none"},
    {"audio_from_video", "", Kind::Check, "audio_from_video", "Use audio from the video"},
    {"jacket", "Jacket:", Kind::File, "jacket", "none (the template song's)"},
    {"thumbnail", "Thumbnail:", Kind::File, "thumbnail", "none (the template song's)"},
    {"charts", "Charts:", Kind::File, "chart", "none"},
};

const Filter kFilters[] = {
    {"audio", "Audio", "mp3;ogg;opus;flac;wav;m4a;aac"},
    {"movie", "Video", "mp4;mkv;webm;mov;avi"},
    {"jacket", "Images", "png;jpg;jpeg;webp"},
    {"thumbnail", "Images", "png;jpg;jpeg;webp"},
    {"logo", "Images", "png;jpg;jpeg;webp"},
    {"logo_wide", "Images", "png;jpg;jpeg;webp"},
    {"chart", "Charts (charts.json, basic/expert/ultimate/supreme.json)", "json"},
};

std::string cue_of(const FieldSpec& spec, const Record& r) {
    if (!spec.cue)
        return "";
    std::string cue = spec.cue;
    if (cue.size() > 2 && cue.front() == '{' && cue.back() == '}')
        cue = r[cue.substr(1, cue.size() - 2)];
    if (cue.empty())
        cue = "auto";
    return cue;
}

// The text a File field shows: the file's name, or for charts which files hold them.
std::string file_text(const FieldSpec& spec, const Record& r, const Song* song) {
    if (std::strcmp(spec.key, "charts") == 0) {
        std::string files;
        if (song)
            for (const Record& c : song->charts)
                if (files.find(c["file"]) == std::string::npos)
                    files += (files.empty() ? "" : ", ") + c["file"];
        return files;
    }
    std::string v = r[spec.key];
    return v.empty() ? "" : name_of(to_path(v));
}

std::string folder_name(const std::string& folder) {
    return name_of(to_path(folder));
}

} // namespace

const char* const kStages[3] = {"battle", "event", "field"};
const char* const kStageNames[3] = {"Battle (enemies, scrolling background)", "Event (the video plays behind the lanes)",
                                    "Field (the party walks; 9 heights, curved holds)"};

std::string dlc_text(const Dlc& d) {
    std::vector<Record> all = d.issues;
    for (const Song& s : d.songs)
        all.insert(all.end(), s.issues.begin(), s.issues.end());
    std::string name = d.r["name"].empty() ? folder_name(d.r["folder"]) : d.r["name"];
    return name + issue_suffix(all);
}

std::string song_text(const Song& s) {
    std::string title = s.r["title"].empty() ? folder_name(s.r["folder"]) : s.r["title"];
    return title + "  · " + s.r["stage"] + issue_suffix(s.issues);
}

// --- the stage editor -----------------------------------------------------------------------------

std::string StageEditor::title() const {
    return "Stage editor — " + (song["title"].empty() ? folder_name(song["folder"]) : song["title"]);
}

const std::vector<GameStage>& StageEditor::list() const {
    return field ? stages->fields : stages->list;
}

const GameStage* StageEditor::find(int number) const {
    return stages->find(number, field);
}

std::string StageEditor::own_series() const {
    const GameStage* g = find(from);
    return g ? g->series : "";
}

std::vector<std::string> StageEditor::series() const {
    return stage_series(list());
}

std::vector<std::pair<int, std::string>> StageEditor::songs() const {
    std::vector<std::pair<int, std::string>> out;
    std::string own = own_series();
    for (const GameStage& s : list())
        if (s.series == own)
            out.emplace_back(s.number, s.title);
    return out;
}

std::vector<std::pair<std::string, std::string>> StageEditor::backgrounds() const {
    return series_backgrounds(list(), bg_series);
}

std::string StageEditor::background_name() const {
    return app::background_name(list(), bg_series, background);
}

std::string StageEditor::monster_name(int id) const {
    auto it = stages->monsters.find(id);
    return it == stages->monsters.end() ? "Monster " + std::to_string(id) : it->second.name;
}

bool StageEditor::same() const {
    if (field)
        return from == kDefaultField;
    const GameStage* g = find(from);
    return g && g->background == background && g->waves == waves;
}

void StageEditor::settle_bg_series() {
    auto has = [&](const std::string& s) {
        auto b = series_backgrounds(list(), s);
        return std::any_of(b.begin(), b.end(), [&](auto& x) { return x.first == background; });
    };
    if (has(bg_series))
        return;
    std::string own = own_series();
    bg_series = own;
    if (!has(own))
        for (const std::string& s : series())
            if (has(s)) {
                bg_series = s;
                break;
            }
}

void StageEditor::field_from() {
    if (!field)
        return;
    for (const GameStage& s : list())
        if (s.series == bg_series && s.background == background) {
            from = s.number;
            return;
        }
}

void StageEditor::start(int number) {
    const GameStage* g = find(number);
    if (!g)
        return;
    from = number;
    background = g->background;
    bg_series = g->series;
    waves = g->waves;
    close_picker();
    settle_bg_series();
}

void StageEditor::random() {
    static std::mt19937 rng{std::random_device{}()};
    if (!list().empty())
        start(list()[std::uniform_int_distribution<size_t>(0, list().size() - 1)(rng)].number);
}

void StageEditor::restore() {
    start(field ? kDefaultField : from);
}

void StageEditor::choose_series(int index) {
    std::vector<std::string> all = series();
    if (index < 0 || index >= static_cast<int>(all.size()))
        return;
    for (const GameStage& s : list())
        if (s.series == all[static_cast<size_t>(index)]) {
            start(s.number);
            return;
        }
}

void StageEditor::choose_bg_series(int index) {
    std::vector<std::string> all = series();
    if (index < 0 || index >= static_cast<int>(all.size()))
        return;
    bg_series = all[static_cast<size_t>(index)];
    auto b = backgrounds();
    if (!b.empty())
        background = b.front().first;
    field_from();
    settle_bg_series();
}

void StageEditor::choose_background(const std::string& id) {
    background = id;
    field_from();
    settle_bg_series();
}

void StageEditor::remove_monster(int wave, int slot) {
    auto& w = waves[static_cast<size_t>(wave)];
    w.monsters.erase(w.monsters.begin() + slot);
    if (w.monsters.empty())
        waves.erase(waves.begin() + wave);
    close_picker(); // the waves moved: what the picker was for may be gone
}

void StageEditor::toggle_boss(int wave) {
    waves[static_cast<size_t>(wave)].boss = !waves[static_cast<size_t>(wave)].boss;
    close_picker();
}

void StageEditor::move_up(int wave) {
    if (wave > 0)
        std::swap(waves[static_cast<size_t>(wave)], waves[static_cast<size_t>(wave) - 1]);
    close_picker();
}

void StageEditor::remove_wave(int wave) {
    waves.erase(waves.begin() + wave);
    close_picker();
}

void StageEditor::open_picker(int wave, int slot) {
    bool open = picking();
    pick_wave = wave;
    pick_slot = slot;
    if (!open) {
        search.clear();
        filter();
    }
}

void StageEditor::close_picker() {
    pick_wave = pick_slot = -1;
}

void StageEditor::filter() {
    std::string q = lower(strip(search));
    shown.clear();
    for (auto& [id, m] : stages->monsters)
        if (lower(m.name).find(q) != std::string::npos)
            shown.push_back(id);
    std::sort(shown.begin(), shown.end(), [this](int a, int b) {
        return natural_less(stages->monsters.at(a).name, stages->monsters.at(b).name);
    });
}

void StageEditor::place(int monster) {
    if (!picking())
        return;
    if (pick_wave >= static_cast<int>(waves.size()))
        waves.push_back({false, {monster}});
    else if (Wave& w = waves[static_cast<size_t>(pick_wave)]; pick_slot >= static_cast<int>(w.monsters.size()))
        w.monsters.push_back(monster);
    else
        w.monsters[static_cast<size_t>(pick_slot)] = monster;
    close_picker();
}

// --- the maker ------------------------------------------------------------------------------------

Maker::Maker(Window& w) : window(w) {
    for (const FieldSpec& s : kDlcFields)
        fields.push_back({&s, true, "", "", false, 0});
    for (const FieldSpec& s : kSongFields)
        fields.push_back({&s, false, "", "", false, 0});
}

void Maker::load_settings() {
    auto ini = read_ini(home / "dlcmaker.ini");
    std::map<std::string, std::string> paths;
    for (fs::path p = home; !p.empty(); p = p.parent_path()) {
        std::error_code ec;
        if (fs::is_regular_file(p / "paths.ini", ec)) {
            paths = read_ini(p / "paths.ini");
            for (auto& [k, v] : paths)
                if (!v.empty() && to_path(v).is_relative())
                    v = u8((p / to_path(v)).lexically_normal());
            break;
        }
        if (p == p.parent_path())
            break;
    }
    auto value = [&](const char* key) { return !ini[key].empty() ? ini[key] : paths[key]; };
    workspace = ini["workspace"];
    game = value("game");
    save = value("save");
    dlc = paths["dlc"];
    show_selection();
}

void Maker::begin() {
    if (workspace.empty())
        window.log("Choose a project folder (Browse...), or make an empty one and press New DLC...");
    else
        reload();
    load_stages();
}

std::string Maker::setting(const std::string& key) const {
    auto ini = read_ini(home / "dlcmaker.ini");
    auto it = ini.find(key);
    return it == ini.end() ? "" : it->second;
}

void Maker::set_setting(const std::string& key, const std::string& value) {
    auto ini = read_ini(home / "dlcmaker.ini");
    ini[key] = value;
    ini["workspace"] = strip(workspace);
    ini["game"] = strip(game);
    ini["save"] = strip(save);
    std::string out = "; theatrhythm-dlcmaker settings\n";
    for (auto& [k, v] : ini)
        out += k + "=" + v + "\n";
    try {
        write_file(home / "dlcmaker.ini", out); // whole or not at all
    } catch (const std::exception&) {
    }
}

void Maker::store_settings() {
    set_setting("workspace", strip(workspace));
}

// --- the selection --------------------------------------------------------------------------------

const Record* Maker::selected_record() const {
    if (sel_dlc < 0 || sel_dlc >= static_cast<int>(model.dlcs.size()))
        return nullptr;
    const Dlc& d = model.dlcs[static_cast<size_t>(sel_dlc)];
    if (sel_song < 0)
        return &d.r;
    return sel_song < static_cast<int>(d.songs.size()) ? &d.songs[static_cast<size_t>(sel_song)].r : nullptr;
}

const Song* Maker::selected_song() const {
    if (sel_dlc < 0 || sel_song < 0 || !selected_record())
        return nullptr;
    return &model.dlcs[static_cast<size_t>(sel_dlc)].songs[static_cast<size_t>(sel_song)];
}

bool Maker::visible(const Field& f) const {
    const Record* r = selected_record();
    if (!r)
        return false;
    bool song = sel_song >= 0;
    if (song == f.dlc)
        return false;
    if (song && std::strcmp(f.spec->key, "thumbnail") == 0)
        return (*r)["stage"] == "event";
    if (song && std::strcmp(f.spec->key, "audio_from_video") == 0)
        return (*r)["clone"].empty();
    if (song && f.spec->kind == Kind::Editor)
        return ((*r)["stage"] == "battle" || (*r)["stage"] == "field") && (*r)["clone"].empty();
    return true;
}

Field* Maker::field(const char* key) {
    for (Field& f : fields)
        if (std::strcmp(f.spec->key, key) == 0)
            return &f;
    return nullptr;
}

bool Maker::audio_from_video() const {
    const Record* r = selected_record();
    if (!r || sel_song < 0 || !(*r)["clone"].empty())
        return false;
    for (const Field& f : fields)
        if (std::strcmp(f.spec->key, "audio_from_video") == 0)
            return f.check;
    return false;
}

bool Maker::can_tick_audio_box() const {
    const Record* r = selected_record();
    return audio_from_video() || (r && !(*r)["movie"].empty());
}

std::string Maker::logo_file(const char* key) const {
    const Record* r = selected_record();
    std::string path = r && sel_song < 0 ? (*r)[key] : "";
    std::error_code ec;
    return !path.empty() && fs::is_regular_file(to_path(path), ec) ? path : "";
}

std::string Maker::folder_to_open() const {
    const Record* r = selected_record();
    return r ? (*r)["folder"] : strip(workspace);
}

void Maker::select(int d, int s) {
    sel_dlc = d;
    sel_song = s;
    if (const Record* r = selected_record())
        sel_folder = (*r)["folder"];
    show_selection();
}

void Maker::fill_selection() {
    const Record* r = selected_record();
    const Song* song = selected_song();
    if (!r)
        heading = model.dlcs.empty() ? "No DLC yet: press New DLC... to start one." : "Select a DLC or a song.";
    else if (song) {
        heading = "Song: " + song_text(*song);
        if (!(*r)["clone"].empty())
            heading += "   (reuses game song " + (*r)["clone"] + ((*r)["stage"] == "event" ? "'s audio, charts and video)" : "'s audio and charts)");
    } else {
        std::string folder = folder_name((*r)["folder"]);
        heading = "DLC: " + dlc_text(model.dlcs[static_cast<size_t>(sel_dlc)]);
        if (folder != (*r)["name"])
            heading += "   (folder " + folder + ")";
    }
    for (Field& f : fields) {
        if (!visible(f))
            continue;
        if (f.spec->kind == Kind::Check) {
            f.check = (*r)[f.spec->key] == "1";
            continue;
        }
        if (f.spec->kind == Kind::Editor)
            continue;
        if (f.spec->kind == Kind::Stage) {
            f.stage = 0;
            for (int k = 0; k < static_cast<int>(std::size(kStages)); ++k)
                if ((*r)["stage"] == kStages[k])
                    f.stage = k;
            continue;
        }
        std::string value = f.spec->kind == Kind::File ? file_text(*f.spec, *r, song) : (*r)[f.spec->key];
        std::string cue = cue_of(*f.spec, *r);
        if (std::string clone = (*r)["clone"]; song && !clone.empty()) { // a game song's parts, from the dump
            if (std::strcmp(f.spec->key, "movie") == 0 && (*r)["stage"] != "event")
                value = "", cue = "none: only event stages play one";
            else if (std::strcmp(f.spec->key, "audio") == 0 || std::strcmp(f.spec->key, "movie") == 0 || std::strcmp(f.spec->key, "charts") == 0)
                value = "", cue = "from game song " + clone;
            else if (std::strcmp(f.spec->key, "length") == 0)
                cue = "game song " + clone + "'s";
        }
        if (value.empty() && f.spec->kind == Kind::File && !(*r)["clone"].empty() && cue.rfind("from ", 0) == 0)
            value = "(" + cue + ")"; // a clone's parts come from the game song; other empty fields stay empty
        f.value = value;
        f.cue = cue;
    }
    // Charts of the song; problems of the selection (all of them with nothing selected).
    chart_rows.clear();
    if (song) {
        for (const char* diff : {"basic", "expert", "ultimate", "supreme"}) {
            const Record* c = nullptr;
            for (const Record& x : song->charts)
                if (x["difficulty"] == diff)
                    c = &x;
            std::vector<Record> own;
            for (const Record& i : song->issues)
                if (i["difficulty"] == diff)
                    own.push_back(i);
            std::string name = diff;
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            if (!c) {
                chart_rows.push_back({name, "-", "-", "-", std::strcmp(diff, "supreme") == 0 ? "optional" : "missing", ""});
                continue;
            }
            std::string probs = issue_summary(own);
            if (probs.empty())
                probs = !song->r["clone"].empty() ? "the game's own chart"
                        : song->r["checked"] != "1" ? "press Check to check it against the audio" : "ok";
            chart_rows.push_back({name, (*c)["level"], (*c)["notes"], (*c)["bpm"], (*c)["file"], probs});
        }
    }
    problem_rows.clear();
    std::vector<Record> shown;
    if (song)
        shown = song->issues;
    else if (r) {
        const Dlc& d = model.dlcs[static_cast<size_t>(sel_dlc)];
        shown = d.issues;
        for (const Song& s : d.songs)
            shown.insert(shown.end(), s.issues.begin(), s.issues.end());
    } else
        shown = model.issues;
    // Errors first, then warnings, each in the order they were found.
    std::stable_sort(shown.begin(), shown.end(), [](const Record& a, const Record& b) {
        return (a["level"] == "error") > (b["level"] == "error");
    });
    for (const Record& i : shown) {
        std::string where = i["where"]; // "DLC/Song [difficulty]": the song part is enough
        if (size_t slash = where.find('/'); slash != std::string::npos && !i["song"].empty())
            where = where.substr(slash + 1);
        problem_rows.push_back({i["level"] == "error" ? "Error" : "Warning", where, i["message"]});
    }
    if (shown.empty())
        problem_rows.push_back({"", "", r ? "No problems found." : ""});
    dirty = false;
}

void Maker::show_selection() {
    fill_selection();
    window.selection_shown();
    window.state_changed();
}

// The new model, with the selection before it (by folder), else its one DLC.
void Maker::show_model() {
    int d = -1, s = -1;
    for (size_t i = 0; i < model.dlcs.size(); ++i) {
        const Dlc& x = model.dlcs[i];
        if (x.r["folder"] == sel_folder)
            d = static_cast<int>(i), s = -1;
        for (size_t j = 0; j < x.songs.size(); ++j)
            if (x.songs[j].r["folder"] == sel_folder)
                d = static_cast<int>(i), s = static_cast<int>(j);
    }
    if (d < 0 && model.dlcs.size() == 1) // one DLC: start on it
        d = 0, s = -1;
    sel_dlc = d;
    sel_song = d < 0 ? -1 : s;
    if (const Record* r = selected_record())
        sel_folder = (*r)["folder"];
    fill_selection();
    window.model_shown();
    window.state_changed();
}

// --- edits and commands ---------------------------------------------------------------------------

void Maker::message(const std::string& text) {
    window.ask(text, {"OK"}, nullptr);
}

void Maker::edited() {
    dirty = true;
    window.state_changed();
}

void Maker::settle(const std::string& before, std::function<void()> then) {
    if (!dirty) {
        then();
        return;
    }
    window.ask("Save your changes " + before + "?", {"Yes", "No", "Cancel"}, [this, then](int answer) {
        if (answer != 0 && answer != 1)
            return;
        if (answer == 0)
            save_edits();
        dirty = false;
        window.state_changed();
        then();
    });
}

// `dlcmaker set` arguments for the selection's edited fields.
void Maker::save_edits() {
    const Record* r = selected_record();
    if (!dirty || !r)
        return;
    std::vector<std::string> args = {"set", (*r)["folder"]};
    for (const Field& f : fields) {
        if (!visible(f) || !f.spec->set || f.spec->kind == Kind::File)
            continue;
        std::string value;
        if (f.spec->kind == Kind::Check)
            value = f.check ? "true" : "false";
        else if (f.spec->kind == Kind::Stage)
            value = kStages[f.stage >= 0 && f.stage < static_cast<int>(std::size(kStages)) ? f.stage : 0];
        else
            value = strip(f.value);
        args.push_back(std::string(f.spec->set) + "=" + value);
    }
    dirty = false;
    window.state_changed();
    queue(JobKind::Edit, args, "save " + folder_name(args[1]));
    reload();
}

void Maker::choose_file(const Field& f) {
    if (!selected_record())
        return;
    const FieldSpec* spec = f.spec;
    settle("first", [this, spec] {
        const Record* r = selected_record();
        if (!r)
            return;
        const Filter* filter = nullptr;
        for (const Filter& x : kFilters)
            if (std::strcmp(x.role, spec->set) == 0)
                filter = &x;
        std::string label = spec->label;
        std::string title = "Choose the " + lower(label.substr(0, label.size() - 1));
        std::string folder = (*r)["folder"];
        window.pick(false, title, setting("last_file_folder"), filter, [this, folder, spec](const std::string& file) {
            set_setting("last_file_folder", u8(to_path(file).parent_path()));
            queue(JobKind::Edit, {"add-file", folder, spec->set, file}, "add " + folder_name(file));
            reload();
        });
    });
}

void Maker::new_dlc() {
    std::string ws = strip(workspace);
    if (ws.empty()) {
        message("Choose a project folder first (Browse...).");
        return;
    }
    if (model.single) {
        message("This project folder is itself one DLC. To add another, choose the folder above it.");
        return;
    }
    settle("first", [this, ws] {
        window.prompt("New DLC", "Name of the DLC (also its folder name and, at first, its series):", false, [this, ws](const std::string& name, int) {
            sel_folder = u8(to_path(ws) / to_path(name));
            queue(JobKind::Edit, {"new-dlc", ws, name}, "new DLC " + name);
            reload();
        });
    });
}

void Maker::new_song() {
    if (sel_dlc < 0 && model.dlcs.size() == 1)
        sel_dlc = 0;
    if (sel_dlc < 0) {
        message("Select the DLC to add the song to.");
        return;
    }
    settle("first", [this] {
        if (sel_dlc < 0 || sel_dlc >= static_cast<int>(model.dlcs.size()))
            return;
        std::string folder = model.dlcs[static_cast<size_t>(sel_dlc)].r["folder"];
        window.prompt("New song", "Title of the song (also its folder name):", true, [this, folder](const std::string& name, int stage) {
            sel_folder = u8(to_path(folder) / to_path(name));
            queue(JobKind::Edit, {"new-song", folder, name, kStages[stage == 1 ? 1 : 0]}, "new song " + name);
            reload();
        });
    });
}

void Maker::run_command(const std::string& command) {
    std::string ws = strip(workspace);
    if (ws.empty()) {
        message("Choose a project folder first (Browse...).");
        return;
    }
    settle("first", [this, command, ws] {
        std::vector<std::string> args = {command, ws};
        if (!dlc.empty())
            args.insert(args.end(), {"--dlc", dlc});
        std::string g = strip(game), s = strip(save);
        if (command != "check") {
            if (g.empty()) {
                message("Choose the game folder (your game dump): packs are built from its files.");
                return;
            }
            args.insert(args.end(), {"--game", g});
        }
        auto go = [this, command, ws](const std::vector<std::string>& a) {
            store_settings();
            window.clear_log();
            queue(JobKind::Run, a, command + " " + ws);
            reload();
        };
        if (command == "build") {
            window.pick(true, "Export the packs into this folder", setting("build_folder"), nullptr, [this, args, go](const std::string& out) {
                set_setting("build_folder", out);
                std::vector<std::string> a = args;
                a.insert(a.end(), {"--out", out});
                go(a);
            });
            return;
        }
        if (command == "install") {
            if (s.empty()) {
                message("Choose the save folder: packs are installed into its addcont folder.");
                return;
            }
            args.insert(args.end(), {"--user", s});
        }
        go(args);
    });
}

void Maker::reload_asked() {
    settle("first", [this] {
        store_settings();
        reload();
    });
}

void Maker::browse(Folder which) {
    if (which == Folder::Workspace) {
        settle("first", [this] {
            window.pick(true, "Select the project folder (DLC folders, or one DLC)", strip(workspace), nullptr, [this](const std::string& folder) {
                workspace = folder;
                sel_folder.clear();
                window.folders_changed();
                store_settings();
                reload();
            });
        });
        return;
    }
    bool is_game = which == Folder::Game;
    std::string& value = is_game ? game : save;
    window.pick(true, is_game ? "Select the game folder (the one with eboot.bin)" : "Select the save folder", strip(value), nullptr,
                [this, which, &value](const std::string& folder) {
                    value = folder;
                    window.folders_changed();
                    folder_entered(which);
                });
}

void Maker::folder_entered(Folder which) {
    if (which == Folder::Workspace) {
        reload_asked();
        return;
    }
    store_settings();
    if (which == Folder::Game)
        load_stages();
}

void Maker::open_stage_editor() {
    const Record* sel = selected_record();
    if (!sel || sel_song < 0 || editing_stage)
        return;
    std::string g = strip(game);
    if ((stages.list.empty() && stages.fields.empty()) || stages.game != g) {
        if (g.empty()) {
            message("Choose the game folder first: the stage editor shows the game's own stages and monsters.");
            return;
        }
        open_editor = true; // opens when they are read
        load_stages();
        return;
    }
    settle("first", [this] {
        const Record* r = selected_record();
        if (!r || sel_song < 0 || editing_stage)
            return;
        StageEditor e;
        e.stages = &stages;
        e.song = *r;
        e.field = e.song["stage"] == "field";
        if (e.list().empty()) {
            message("No stages of this kind were found in the game folder.");
            return;
        }
        SongStage s = song_stage(e.song, stages);
        e.from = e.find(s.from) ? s.from : e.list().front().number;
        e.background = s.background.empty() ? e.find(e.from)->background : s.background;
        e.waves = s.waves;
        e.bg_series = e.find(e.from)->series;
        e.settle_bg_series();
        editing_stage = true;
        window.edit_stage(std::move(e));
    });
}

void Maker::stage_closed(const StageEditor& e, bool done) {
    editing_stage = false;
    if (!done)
        return;
    // song.json keeps the game stage it starts from, and the background and enemies only where they differ.
    const GameStage* g = stages.find(e.from, e.field);
    bool own_bg = !e.field && (!g || e.background != g->background), own_waves = !e.field && (!g || e.waves != g->waves);
    queue(JobKind::Edit,
          {"set", e.song["folder"], "stage_from=" + std::to_string(e.from), "background=" + (own_bg ? e.background : ""),
           "enemy_waves=" + (own_waves ? waves_text(e.waves) : ""), "enemies="},
          "save the stage of " + folder_name(e.song["folder"]));
    reload();
}

void Maker::request_close() {
    if (dirty) {
        window.ask("Save your changes before closing?", {"Yes", "No", "Cancel"}, [this](int answer) {
            if (answer == 0) {
                save_edits();
                close_after = true;
            } else if (answer == 1) {
                dirty = false;
                request_close();
            }
        });
        return;
    }
    if (busy) {
        window.ask("A job is still running. Close anyway? (It keeps running in the background.)", {"Yes", "No"}, [this](int answer) {
            if (answer == 0) {
                store_settings();
                window.quit();
            }
        });
        return;
    }
    store_settings();
    window.quit();
}

// --- jobs -----------------------------------------------------------------------------------------

void Maker::queue(JobKind kind, std::vector<std::string> args, std::string title) {
    jobs.push_back({kind, std::move(args), std::move(title)});
    if (!busy)
        start_next_job();
}

void Maker::reload() {
    std::string ws = strip(workspace);
    if (!ws.empty())
        queue(JobKind::Info, {"info", ws});
}

// The game's battle stages and monsters, for the stage editor (once per game folder).
void Maker::load_stages() {
    std::string g = strip(game);
    if (g.empty() || stages.loading || (stages.game == g && !stages.list.empty()))
        return;
    stages.loading = true;
    stages.game = g;
    queue(JobKind::Stages, {"stage-data", g});
}

void Maker::set_busy(bool b) {
    busy = b;
    window.state_changed();
}

void Maker::start_next_job() {
    if (jobs.empty()) {
        set_busy(false);
        if (close_after)
            window.quit();
        return;
    }
    Job job = jobs.front();
    jobs.pop_front();
    set_busy(true);
    if (!job.title.empty())
        window.log("> " + job.title);
    std::vector<std::string> cmd = {u8(exe_path())};
    cmd.insert(cmd.end(), job.args.begin(), job.args.end());
    JobKind kind = job.kind;
    std::thread([this, cmd, kind, cwd = root] {
        auto lines = std::make_shared<std::vector<std::string>>();
        long code = run_lines(cmd, cwd, [&](const std::string& line) {
            lines->push_back(line);
            if (kind != JobKind::Info && !is_stage_record(line))
                window.post([this, line] { window.log("  " + line); });
        });
        if (code == -1)
            lines->push_back("cannot start " + cmd[0]);
        window.post([this, kind, code, lines] { job_done(kind, code, *lines); });
    }).detach();
}

void Maker::job_done(JobKind kind, long code, const std::vector<std::string>& lines) {
    if (kind == JobKind::Info) {
        if (code != 0) {
            window.log("Could not read the project folder:");
            for (const std::string& l : lines)
                window.log("  " + l);
        } else {
            if (const Record* r = selected_record(); r && sel_folder.empty())
                sel_folder = (*r)["folder"];
            model = parse_model(lines);
            show_model();
        }
    } else if (kind == JobKind::Edit && code != 0) {
        // The edit's output is in the log; drop what was queued after it, but still reload.
        jobs.clear();
        jobs.push_back({JobKind::Info, {"info", strip(workspace)}, ""});
        message(lines.empty() ? "That did not work." : lines.back());
    } else if (kind == JobKind::Run) {
        window.log(code == 0 ? "Done." : "Stopped with problems (see above and the Problems list).");
    } else if (kind == JobKind::Stages) {
        stages.loading = false;
        if (code != 0) {
            stages.game.clear();
            open_editor = false;
            window.log("Could not read the game's stages:");
            for (const std::string& l : lines)
                if (!is_stage_record(l))
                    window.log("  " + l);
        } else {
            parse_stages(stages, lines);
            window.stages_read();
            if (open_editor)
                window.post([this] { open_stage_editor(); });
            open_editor = false;
        }
    }
    start_next_job();
}

} // namespace dlcmaker::app
