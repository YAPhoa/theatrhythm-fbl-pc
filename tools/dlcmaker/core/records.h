// SPDX-License-Identifier: GPL-2.0-or-later
// What the DLC maker's windows read from the commands (commands.cpp), in UTF-8: its records, the project
// folder they describe (`info`) and the game's stages and monsters (`stage-data`). maker.h shows them.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dlcmaker::app {

// The leading decimal number of `s` (0 without one), as atoi reads it.
int to_int(const std::string& s);
std::vector<std::string> split(const std::string& s, char sep);

// --- the project, as `dlcmaker info` prints it ---------------------------------------------------

struct Record {
    std::string kind;
    std::map<std::string, std::string> f;
    std::string operator[](const std::string& k) const {
        auto it = f.find(k);
        return it == f.end() ? std::string() : it->second;
    }
};

// kind \t key=value \t ...; in values \\ \t \n are escaped.
Record parse_record(const std::string& line);

struct Song {
    Record r;
    std::vector<Record> charts, issues;
};
struct Dlc {
    Record r;
    std::vector<Song> songs;
    std::vector<Record> issues; // the DLC's own (not its songs')
};
struct Model {
    std::string workspace;
    bool single = false; // the project folder is itself one DLC
    std::vector<Dlc> dlcs;
    std::vector<Record> issues; // all of them
};

Model parse_model(const std::vector<std::string>& lines);

std::string issue_summary(const std::vector<Record>& issues); // "1 error, 2 warnings", or empty
std::string issue_suffix(const std::vector<Record>& issues);  // "   (1 error)", or empty

// --- the game's battle stages, as `dlcmaker stage-data` prints them -------------------------------

// An enemy list: up to 10 waves of up to 3 monsters (MonsterTable numbers); "boss:m,m|..." as text.
struct Wave {
    bool boss = false;
    std::vector<int> monsters;
    bool operator==(const Wave&) const = default;
};
constexpr int kWaves = 10, kWaveSize = 3, kDefaultStage = 481, kDefaultField = 482; // dlcmaker's template battle and field songs

std::vector<Wave> parse_waves(const std::string& text);
std::string waves_text(const std::vector<Wave>& waves);

struct GameStage {
    int number = 0;
    std::string title, series, background, enemies;
    std::vector<Wave> waves;
};
struct GameMonster {
    std::string name, image; // image: a png the window draws (each window keeps its own picture of it)
};
struct Stages {
    std::string game;               // the game folder they were read from
    bool loading = false;
    std::vector<GameStage> list;    // battle stages, in the game's series order
    std::vector<GameStage> fields;  // field stages (no enemies), likewise
    std::map<int, GameMonster> monsters;
    const GameStage* find(int number, bool field = false) const;
};

// Replaces the stages and monsters with the records in `lines`.
void parse_stages(Stages& out, const std::vector<std::string>& lines);
// A line of `stage-data` that is one of its records, not a message.
bool is_stage_record(const std::string& line);

// A battle song's stage: the game stage it starts from (the template's by default), and its
// background and enemies (that stage's unless the song sets its own). A field song's is the game
// field song whose field it walks (background, camera, sky).
struct SongStage {
    int from = kDefaultStage;
    std::string background;
    std::vector<Wave> waves;
};
SongStage song_stage(const Record& r, const Stages& stages);

// The series of `list`, in its order.
std::vector<std::string> stage_series(const std::vector<GameStage>& list);
// A series' backgrounds: (background, the first song of that series on it).
std::vector<std::pair<std::string, std::string>> series_backgrounds(const std::vector<GameStage>& list, const std::string& series);
// Named as the background list names it: after the first song of the shown series on it.
std::string background_name(const std::vector<GameStage>& list, const std::string& shown_series, const std::string& bg);

} // namespace dlcmaker::app
