// SPDX-License-Identifier: GPL-2.0-or-later
#include "records.h"

#include <algorithm>
#include <string_view>

namespace dlcmaker::app {

int to_int(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
        ++i;
    bool minus = i < s.size() && s[i] == '-';
    i += minus || (i < s.size() && s[i] == '+');
    long long v = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9' && v < 1000000000000LL; ++i)
        v = v * 10 + (s[i] - '0');
    return static_cast<int>(minus ? -v : v);
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> parts(1);
    for (char c : s) {
        if (c == sep)
            parts.emplace_back();
        else
            parts.back() += c;
    }
    return parts;
}

// --- the project ----------------------------------------------------------------------------------

Record parse_record(const std::string& line) {
    Record r;
    std::vector<std::string> parts = split(line, '\t');
    r.kind = parts[0];
    for (size_t i = 1; i < parts.size(); ++i) {
        size_t eq = parts[i].find('=');
        if (eq == std::string::npos)
            continue;
        std::string v, raw = parts[i].substr(eq + 1);
        for (size_t j = 0; j < raw.size(); ++j) {
            if (raw[j] == '\\' && j + 1 < raw.size()) {
                char e = raw[++j];
                v += e == 't' ? '\t' : e == 'n' ? '\n' : e;
            } else {
                v += raw[j];
            }
        }
        r.f[parts[i].substr(0, eq)] = v;
    }
    return r;
}

Model parse_model(const std::vector<std::string>& lines) {
    Model m;
    for (const std::string& line : lines) {
        Record r = parse_record(line);
        if (r.kind == "workspace") {
            m.workspace = r["path"];
            m.single = r["single"] == "1";
        } else if (r.kind == "dlc") {
            m.dlcs.push_back({r, {}, {}});
        } else if (r.kind == "song" && !m.dlcs.empty()) {
            m.dlcs.back().songs.push_back({r, {}, {}});
        } else if (r.kind == "chart" && !m.dlcs.empty() && !m.dlcs.back().songs.empty()) {
            m.dlcs.back().songs.back().charts.push_back(r);
        } else if (r.kind == "issue") {
            m.issues.push_back(r);
            for (Dlc& d : m.dlcs) {
                if (r["dlc"] != d.r["folder"])
                    continue;
                if (r["song"].empty())
                    d.issues.push_back(r);
                for (Song& s : d.songs)
                    if (r["song"] == s.r["folder"])
                        s.issues.push_back(r);
            }
        }
    }
    return m;
}

namespace {

int count(const std::vector<Record>& issues, std::string_view level) {
    int n = 0;
    for (const Record& r : issues)
        n += r["level"] == level;
    return n;
}

} // namespace

std::string issue_summary(const std::vector<Record>& issues) {
    int e = count(issues, "error"), w = count(issues, "warning");
    std::string s;
    if (e)
        s += std::to_string(e) + (e == 1 ? " error" : " errors");
    if (w)
        s += (s.empty() ? "" : ", ") + std::to_string(w) + (w == 1 ? " warning" : " warnings");
    return s;
}

std::string issue_suffix(const std::vector<Record>& issues) {
    std::string s = issue_summary(issues);
    return s.empty() ? s : "   (" + s + ")";
}

// --- the game's battle stages ---------------------------------------------------------------------

std::vector<Wave> parse_waves(const std::string& text) {
    std::vector<Wave> out;
    if (text.empty())
        return out;
    for (const std::string& part : split(text, '|')) {
        size_t colon = part.find(':');
        if (colon == std::string::npos)
            continue;
        Wave w;
        w.boss = part.substr(0, colon) == "1";
        for (const std::string& m : split(part.substr(colon + 1), ','))
            if (!m.empty())
                w.monsters.push_back(to_int(m));
        if (!w.monsters.empty())
            out.push_back(w);
    }
    return out;
}

std::string waves_text(const std::vector<Wave>& waves) {
    std::string s;
    for (const Wave& w : waves) {
        s += std::string(s.empty() ? "" : "|") + (w.boss ? "1:" : "0:");
        for (size_t i = 0; i < w.monsters.size(); ++i)
            s += (i ? "," : "") + std::to_string(w.monsters[i]);
    }
    return s;
}

const GameStage* Stages::find(int number, bool field) const {
    for (const GameStage& s : field ? fields : list)
        if (s.number == number)
            return &s;
    return nullptr;
}

void parse_stages(Stages& out, const std::vector<std::string>& lines) {
    out.list.clear();
    out.fields.clear();
    out.monsters.clear();
    for (const std::string& line : lines) {
        Record r = parse_record(line);
        if (r.kind == "monster")
            out.monsters[to_int(r["id"])] = {r["name"], r["image"]};
        else if (r.kind == "stage")
            out.list.push_back({to_int(r["number"]), r["title"], r["series"], r["background"], r["enemies"], parse_waves(r["waves"])});
        else if (r.kind == "field")
            out.fields.push_back({to_int(r["number"]), r["title"], r["series"], r["background"], {}, {}});
    }
}

bool is_stage_record(const std::string& line) {
    for (std::string_view kind : {"stage\t", "field\t", "monster\t"})
        if (line.rfind(kind, 0) == 0)
            return true;
    return false;
}

SongStage song_stage(const Record& r, const Stages& stages) {
    SongStage s;
    if (r["stage"] == "field") {
        s.from = r["stage_from"].empty() ? kDefaultField : to_int(r["stage_from"]);
        if (const GameStage* g = stages.find(s.from, true))
            s.background = g->background;
        return s;
    }
    const GameStage* by_pack = nullptr; // an older song.json names a game monster pack ("enemies")
    for (const GameStage& g : stages.list)
        if (!r["enemies"].empty() && g.enemies == r["enemies"] && !by_pack)
            by_pack = &g;
    if (!r["stage_from"].empty())
        s.from = to_int(r["stage_from"]);
    else if (by_pack)
        s.from = by_pack->number;
    const GameStage* g = stages.find(s.from);
    s.background = !r["background"].empty() ? r["background"] : g ? g->background : std::string();
    s.waves = parse_waves(r["enemy_waves"]);
    if (s.waves.empty())
        s.waves = by_pack ? by_pack->waves : g ? g->waves : std::vector<Wave>();
    return s;
}

std::vector<std::string> stage_series(const std::vector<GameStage>& list) {
    std::vector<std::string> out;
    for (const GameStage& s : list)
        if (std::find(out.begin(), out.end(), s.series) == out.end())
            out.push_back(s.series);
    return out;
}

std::vector<std::pair<std::string, std::string>> series_backgrounds(const std::vector<GameStage>& list, const std::string& series) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const GameStage& s : list)
        if (s.series == series && std::none_of(out.begin(), out.end(), [&](auto& b) { return b.first == s.background; }))
            out.emplace_back(s.background, s.title);
    return out;
}

std::string background_name(const std::vector<GameStage>& list, const std::string& shown_series, const std::string& bg) {
    for (auto& [id, title] : series_backgrounds(list, shown_series))
        if (id == bg)
            return title + " (" + shown_series + ")";
    for (const GameStage& s : list)
        if (s.background == bg)
            return s.title + " (" + s.series + ")";
    return "background " + bg;
}

} // namespace dlcmaker::app
