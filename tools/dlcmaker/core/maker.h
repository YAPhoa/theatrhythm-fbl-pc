// SPDX-License-Identifier: GPL-2.0-or-later
// The DLC maker without its window: what both windows (app/main.cpp on Windows, app/main_linux.cpp on
// Linux) show and do, in UTF-8. The project folder as `info` prints it, the selection's heading, fields,
// charts and problems, the edits and commands they make (each one this program run with a command, one at
// a time), the settings, and the stage editor's choices. A window draws them and answers through Window:
// its questions, pickers and jobs may answer at once (Windows' modal boxes) or later (Linux' boxes over
// the window), and their callbacks always run on the window's own thread.
#pragma once

#include "records.h"

#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dlcmaker::app {

namespace fs = std::filesystem;

constexpr char kTitle[] = "Theatrhythm Final Bar Line DLC maker";

// --- text -----------------------------------------------------------------------------------------

std::string lower(std::string s);         // ASCII
std::string strip(const std::string& s);  // spaces, tabs, CRs and quotes at both ends
// Names compared as people sort them: case aside, digits as numbers ("Ahriman 2" < "Ahriman 10").
bool natural_less(const std::string& a, const std::string& b);
// key=value lines (paths.ini, dlcmaker.ini): UTF-8, # or ; comments, keys lower case.
std::map<std::string, std::string> read_ini(const fs::path& file);
// "path|size|write time" of a file, "" when it is not one: shown pictures are made again when it changes.
std::string file_stamp(const std::string& path);

// --- fields ---------------------------------------------------------------------------------------

enum class Kind { Text, Stage, ReadOnly, File, Check, Editor };
struct FieldSpec {
    const char* key;   // the value in a dlc/song record
    const char* label;
    Kind kind;
    const char* set;   // the key `dlcmaker set` takes (Text, Stage); the role `add-file` takes (File)
    const char* cue;   // shown while empty (a record key in braces is replaced by its value); a Check's text
};
// Laid out as values (Text, Stage, ReadOnly) in two columns, then files (File, Check, Editor) in two columns.
inline bool file_row(Kind k) {
    return k == Kind::File || k == Kind::Check || k == Kind::Editor;
}

extern const char* const kStages[3];     // a song.json's stage
extern const char* const kStageNames[3]; // as the Stage list shows them
constexpr int kNewSongStages = 2;        // a new song of your own: battle or event

// A file picker's choice per add-file role. `extensions`: "mp3;ogg" (SDL's form; Windows makes "*.mp3;*.ogg").
struct Filter {
    const char* role;
    const char* name;
    const char* extensions;
};

// One field of the selection, as shown.
struct Field {
    const FieldSpec* spec;
    bool dlc = false;       // a DLC's field, else a song's
    std::string value, cue; // the text shown, and the grey text while it is empty
    bool check = false;     // Check: ticked
    int stage = 0;          // Stage: its kStages index
};

// --- the stage editor -----------------------------------------------------------------------------
// A battle song's stage: the game stage it starts from (a series, then one of its songs, or Random), its
// background (a series, then a background named after a song of that series on it) and its enemy list.
// Clicking a monster, + or Add wave opens the monster picker beside it (the window widens to the right);
// choosing another start and changing the list close it. A field song has a background only (and the
// field song it takes its camera and sky from).

struct StageEditor {
    const Stages* stages = nullptr;
    Record song;
    int from = kDefaultStage;
    std::string background, bg_series; // bg_series: the series the background list shows
    std::vector<Wave> waves;
    bool field = false;                 // a field song: a background only, no enemies
    int pick_wave = -1, pick_slot = -1; // the picker is open while pick_wave >= 0; pick_wave == waves: a new wave
    std::string search;                 // the picker's search box
    std::vector<int> shown;             // the picker's monsters, after the search

    std::string title() const;                     // "Stage editor — Song"
    const std::vector<GameStage>& list() const;    // battle stages, or field stages for a field song
    const GameStage* find(int number) const;
    std::string own_series() const;                // the series of the stage it starts from
    std::vector<std::string> series() const;       // every series, for both series lists
    std::vector<std::pair<int, std::string>> songs() const; // own_series' songs: (stage, title)
    std::vector<std::pair<std::string, std::string>> backgrounds() const; // bg_series': (background, name)
    std::string background_name() const;
    std::string monster_name(int id) const;
    bool same() const;                             // as the game has it (Restore default does nothing)

    // Choices. A start (start, random, restore, choose_series) and a change to the list close the picker.
    void start(int number);           // the game stage `number` as the game has it
    void random();
    void restore();
    void choose_series(int index);    // the first song of series()[index]
    void choose_bg_series(int index); // its first background
    void choose_background(const std::string& id);
    void remove_monster(int wave, int slot); // and the wave, when it was its last
    void toggle_boss(int wave);
    void move_up(int wave);
    void remove_wave(int wave);
    // The picker: opened for a slot (slot == the wave's size: a new monster; wave == waves.size(): a new
    // wave), filtered by `search`, and the monster picked put in that slot.
    bool picking() const { return pick_wave >= 0; }
    void open_picker(int wave, int slot);
    void close_picker();
    void filter();
    void place(int monster);

    void settle_bg_series(); // the background's series: the one shown if it has the background, else its own, else the first that does
    void field_from();       // a field takes its camera and sky from the first song of the shown series on its background
};

// --- the window's side ----------------------------------------------------------------------------

enum class JobKind { Info, Edit, Run, Stages };
struct Job {
    JobKind kind;
    std::vector<std::string> args; // after this program's name
    std::string title;             // logged when it starts (Edit, Run)
};

enum class Folder { Workspace, Game, Save };

struct Window {
    virtual ~Window() = default;
    virtual void post(std::function<void()> fn) = 0; // fn on the window's thread, soon (from a job's thread)
    virtual void log(const std::string& line) = 0;
    virtual void clear_log() = 0;
    // A question; `done` gets the button's index. The first button is Enter's, the last Esc's.
    virtual void ask(const std::string& text, const std::vector<std::string>& buttons, std::function<void(int)> done) = 0;
    // A name to type, and with_stage a stage of the first kNewSongStages; `entered` only on OK with a name.
    virtual void prompt(const std::string& title, const std::string& label, bool with_stage, std::function<void(const std::string& name, int stage)> entered) = 0;
    // The desktop's file or folder picker, starting in `start`; `then` only when one was chosen.
    virtual void pick(bool folder, const std::string& title, const std::string& start, const Filter* filter,
                      std::function<void(const std::string&)> then) = 0;
    virtual void model_shown() = 0;     // a new model (the tree), and its selection
    virtual void selection_shown() = 0; // the selection's heading, fields, charts and problems
    virtual void state_changed() = 0;   // busy or dirty changed: what may be pressed
    virtual void folders_changed() {}   // workspace, game or save changed (a folder picked)
    virtual void stages_read() {}       // the game's stages and monsters were read again: pictures of monsters are stale
    virtual void edit_stage(StageEditor editor) = 0; // opens the stage editor; Maker::stage_closed when it closes
    virtual void quit() = 0;
};

std::string dlc_text(const Dlc& d);   // the tree's row: name and problem count
std::string song_text(const Song& s);

struct Maker {
    Window& window;
    fs::path root;                     // the program's folder: jobs run there
    fs::path home;                     // dlcmaker.ini's folder, where paths.ini is looked for (Linux: the AppImage's)
    std::string workspace, game, save; // the folder boxes
    std::string dlc;                   // the game's extra DLC folder (paths.ini dlc=): its packs' IDs are skipped
    std::vector<Field> fields;         // every field of a DLC, then of a song
    Model model;
    int sel_dlc = -1, sel_song = -1;
    std::string sel_folder;            // reselected after a reload
    std::string heading;
    std::vector<std::vector<std::string>> chart_rows, problem_rows;
    bool dirty = false, busy = false, close_after = false;
    bool editing_stage = false;        // the stage editor is open
    std::deque<Job> jobs;
    Stages stages;                     // the game's battle stages and monsters, for the stage editor
    bool open_editor = false;          // open it once they are read

    explicit Maker(Window& w);

    // --- settings: dlcmaker.ini in home, else the game release's paths.ini (what its setup chose)
    void load_settings(); // the folders and dlc= (root and home set)
    void begin();         // the first reload and the game's stages, once the window shows
    std::string setting(const std::string& key) const;
    void set_setting(const std::string& key, const std::string& value); // the folders are stored with it
    void store_settings();

    // --- the selection
    const Record* selected_record() const;
    const Song* selected_song() const;
    bool visible(const Field& f) const;
    Field* field(const char* key);
    void select(int dlc, int song);
    bool audio_from_video() const;      // the selected song's audio comes from its video: Audio greys out
    bool can_tick_audio_box() const;    // the box needs a video to tick (or is ticked)
    std::string logo_file(const char* key) const; // the selected DLC's image for `key`, if the file is there; else ""
    std::string folder_to_open() const; // the selection's folder, else the project folder

    // --- edits and commands (each settles unsaved edits first)
    void edited();                      // a field was changed in the window
    // Unsaved edits before something else: `then` once they are saved or dropped, not when the player stays.
    void settle(const std::string& before, std::function<void()> then);
    void save_edits();
    void choose_file(const Field& f);
    void new_dlc();
    void new_song();
    void run_command(const std::string& command); // check, build, install
    void reload_asked();                // Reload, Enter in the project folder
    void browse(Folder which);
    void folder_entered(Folder which);  // typed (Enter) or picked
    void open_stage_editor();
    void stage_closed(const StageEditor& e, bool done); // done: saved to its song.json
    void request_close();

    // --- jobs: this program with a command, one at a time
    void queue(JobKind kind, std::vector<std::string> args, std::string title = "");
    void reload();
    void load_stages();
    void message(const std::string& text);

private:
    void start_next_job();
    void job_done(JobKind kind, long code, const std::vector<std::string>& lines);
    void set_busy(bool b);
    void fill_selection(); // heading, fields, charts and problems of the selection
    void show_model();
    void show_selection();
};

} // namespace dlcmaker::app
