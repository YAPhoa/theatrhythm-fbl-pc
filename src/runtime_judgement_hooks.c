/* The game code that feeds the timing records (runtime_judgements.c), after the hooks of limen123's
 * theatrhythm-fbl-pc fork: the play setting of the song about to start, each note judged, and the
 * results screen's New Record question, which ends the run and hands it to TFFScores
 * (runtime_tffscores.c) and the results' third page (runtime_results_page.c). Practice, auto play,
 * replays, tutorials and timing adjustment record nothing. And, with sites of its own so either part
 * works without the other, the song select's selection for F7's leaderboard: the jacket panel
 * (Multi Battle's song select has it too) and its difficulty row, and the Series Quest map's stage
 * panel and setup window (its plays are scored as Music Stages' are). Every site is found by its C#
 * name and checked by its bytes (runtime_game_code.c), so 1.00 and 1.04 both work and another
 * version keeps no records. */
#include "runtime.h"
#include "gpu/theatrhythm_gpu.h"
#include <stdio.h>
#include <string.h>

enum { H_CONFIG, H_JUDGE, H_RESULT, C_JUDGE_LIST, C_JUDGE_TRIGGER, C_MUSIC_ID, C_DIFFICULTY, C_STYLE,
       C_PLAY_TYPE, C_REPLAY, C_TUTORIAL, C_TIMING_ADJUST, C_TITLE, C_ID_VALUE, C_HIGH_SCORE,
       C_DAMAGE, C_DAMAGE_SAVE, C_MAX_DAMAGE, SITES };
static const GameSite sites[SITES]={
    {"Game.Scene.MusicStage.MusicStagePlaySetting::setConfigInfo", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 53 50 80 3d ?? ?? ?? ?? 00 41 89 f6 49 89 ff 75 13"}},
    {"Game.Rhythm.ContextPlaydata::FixedTriggerJudge(5)", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 55 41 54 53 48 83 ec 28 80 3d ?? ?? ?? ?? 00"}},
    /* up to `mov rdi,[rip+X]`, X the play data's class (its statics' first field: the play, whose
     * score is at +0x50 and "not saved" flag at +0xbc) */
    {"Game.Scene.MusicResult.MusicResultTitlePartsMain::get_needUpdateBestScore", 0, 0, 0,
     {"55 48 89 e5 41 56 53 | 80 3d ?? ?? ?? ?? 00 49 89 fe 75 1f 48 8d 3d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8d 3d "
      "?? ?? ?? ?? e8 ?? ?? ?? ?? c6 05 ?? ?? ?? ?? 01 48 8b 3d ?? ?? ?? ?? 83 bf e0 00 00 00 00"}},
    /* FixedTriggerJudge's own reads, in 1.00's registers and in 1.04's: the triggers list (+0x10:
     * count +0x18, items +0x10 from +0x20), and a trigger's judged flag (+0x4c) and time (+0x14) */
    {"Game.Rhythm.ContextPlaydata::FixedTriggerJudge(5)", 1, 0, 0,
     {"49 8b 46 10 39 58 18 0f 86 ?? ?? ?? ?? 45 84 e4 74 ?? 48 8b 40 10 48 63 cb 41 0f b6 dc 4c 8b 7c c8 20",
      "49 8b 45 10 39 58 18 0f 86 ?? ?? ?? ?? 45 84 ff 74 ?? 48 8b 40 10 48 63 cb 4c 8b 74 c8 20"}},
    {"Game.Rhythm.ContextPlaydata::FixedTriggerJudge(5)", 1, 0, 0,
     {"41 89 47 48 45 88 67 4c 4c 89 e8 8b 4d d4 48 8b 55 c8 45 8b 6f 14",
      "41 89 46 48 45 88 7e 4c 44 89 7d d0 45 8b 7e 14"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_MusicID", 0, 0, 0, {"48 8b 47 18 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_MSDifficulty", 0, 0, 0, {"8b 47 50 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_MSPlayStyle", 0, 0, 0, {"8b 47 54 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_MSPlayType", 0, 0, 0, {"8b 87 08 01 00 00 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_ReplayMode", 0, 0, 0, {"8a 87 0c 01 00 00 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_TutorialType", 0, 0, 0, {"8b 87 10 01 00 00 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_TimingAdjustmentMode", 0, 0, 0, {"8a 87 15 01 00 00 c3"}},
    {"Game.Scene.MusicStage.MusicStagePlaySetting::get_MusicTitle", 0, 0, 0, {"48 8b 47 30 c3"}},
    {"Gummi.Foundation.ID::get_Value", 0, 0, 0, {"8b 47 10 c3"}},
    {"Game.PlayData.BeforePlayData::get_HighScore", 0, 0, 0, {"55 48 89 e5 80 3d ?? ?? ?? ?? 00"}},
    /* the run's damage, whether the game saves it, and the best damage before the song (TFFScores) */
    {"Game.Scene.MusicResult.MusicResultPlayData::get_TotalPlayerAttackDamage", 0, 0, 0, {"8b 87 80 00 00 00 c3"}},
    {"Game.Scene.MusicResult.MusicResultPlayData::get_DamageSaveFlag", 0, 0, 0, {"8a 87 84 00 00 00 c3"}},
    {"Game.PlayData.BeforePlayData::get_MaxDamage", 0, 0, 0, {"55 48 89 e5 80 3d ?? ?? ?? ?? 00"}},
};
enum { PLAY_CLASS_LOAD=50 }; /* get_needUpdateBestScore: offset of `mov rdi,[rip+X]` (7 bytes) */
enum { S_CHANGE, S_DIFFICULTY, S_END, S_MUSIC_NAME, S_MUSIC_ID, S_STYLE, S_ID_VALUE, S_LIST_FIELD, SELECT_SITES };
static const GameSite select_sites[SELECT_SITES]={
    {"Game.Scene.MusicSelect.MusicSelectJacketPartsMain::ChangePlayData", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 55 41 54 53 50 80 3d ?? ?? ?? ?? 00 41 89 cc"}},
    {"Game.Prefab.DifficultyListBehaviour::SetDifficulty", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 55 41 54 53 48 83 ec 18 48 8b 5f 20 48 8b 05 ?? ?? ?? ??"}},
    {"Game.Scene.MusicSelect.MusicSelectJacketPartsMain::End", 0, 0, 0,
     {"55 48 89 e5 41 56 53 | 48 83 e4 e0 48 83 ec 40 4c 8b 35 ?? ?? ?? ??"}},
    {"Game.Scene.MusicSelect.LocalizeHelper::GetMusicName", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 53 50 80 3d ?? ?? ?? ?? 00 48 89 fb"}},
    {"Game.Scene.MusicSelect.SelectingMSData::get_MusicID", 0, 0, 0, {"48 8b 47 10 c3"}},
    {"Game.Scene.MusicSelect.SelectingMSData::get_PlayStyle", 0, 0, 0, {"8b 47 30 c3"}},
    {"Gummi.Foundation.ID::get_Value", 0, 0, 0, {"8b 47 10 c3"}},
    /* the panel's SetDifficulty hands its _difficultyList (+0xe0) the difficulty to show */
    {"Game.Scene.MusicSelect.MusicSelectJacketPartsMain::SetDifficulty", 1, 0, 0,
     {"41 8b 76 2c 48 8b bb e0 00 00 00 41 bc 02 00 00 00"}},
};
enum { JACKET_DIFFICULTY_LIST=0xe0 };
enum { Q_STAGE, Q_SETUP, Q_END, Q_DIFFICULTY, Q_STYLE, Q_MUSIC_DATA, Q_MUSIC_ID, QUEST_SITES };
static const GameSite quest_sites[QUEST_SITES]={
    {"Game.Scene.SeriesQuestSelect.SeriesQuestSelectStageInfoPartsMain::UpdateStageInfo", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 55 41 54 53 50 80 3d ?? ?? ?? ?? 00 49 89 d4 49 89 f6 49 89 ff"}},
    {"Game.Scene.SeriesQuestSelect.SeriesQuestSelectMain/<>c__DisplayClass68_0::<onOpenSetupWindow>g__onExecutedSetupWindow|2", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 54 53 80 3d ?? ?? ?? ?? 00 48 89 f3 49 89 fe"}},
    {"Game.Scene.SeriesQuestSelect.SeriesQuestSelectStageInfoPartsMain::End", 0, 0, 0,
     {"55 48 89 e5 53 50 | 80 3d ?? ?? ?? ?? 00 48 89 fb 75 1f"}},
    {"Game.Scene.SeriesQuestSelect.SeriesQuestSelectMain::<onOpenSetupWindow>g__getMSDifficulty|68_0", 0, 0, 0,
     {"55 48 89 e5 53 50 80 3d ?? ?? ?? ?? 00 48 89 fb 75 13"}},
    {"Game.Scene.SeriesQuestSelect.SeriesQuestSelectMain::<onOpenSetupWindow>g__getMSPlayStyle|68_1", 0, 0, 0,
     {"55 48 89 e5 80 3d ?? ?? ?? ?? 00 75 13"}},
    {"SquareData::get_MusicData", 0, 0, 0, {"48 8b 47 30 c3"}},
    {"Table.MusicTable/Data::get_MusicID", 0, 0, 0, {"48 8b 47 10 c3"}},
};
enum { SETUP_EVENT_TYPE=0x14, SETUP_EVENT_DIFFICULTY=0x18, SETUP_EVENT_STYLE=0x1c, SETUP_DIFFICULTY=7, SETUP_STYLE=8 };
static unsigned char *module;
static GameCode code_at[SITES], select_at[SELECT_SITES], quest_at[QUEST_SITES];
#define SELECT_CODE(site) ((void *)(module+select_at[site].offset))
#define SELECT_GETTER(type, site, object) (((type (ABI *)(void *, void *))SELECT_CODE(site))(object,NULL))
#define QUEST_CODE(site) ((void *)(module+quest_at[site].offset))
#define QUEST_GETTER(type, site, object) (((type (ABI *)(void *, void *))QUEST_CODE(site))(object,NULL))
static unsigned char *result_original; /* get_needUpdateBestScore's moved entry, then a jump back */
#define CODE(site) ((void *)(module+code_at[site].offset))
#define GETTER(type, site, object) (((type (ABI *)(void *, void *))CODE(site))(object,NULL))

static void *setting;       /* the latest MusicStagePlaySetting configured (the game keeps it) */
static uint32_t music;      /* the song of the run being recorded (0: none) */
static int difficulty, style;
static char title[128];
static JudgementNote shown[JUDGEMENT_NOTES];

static uint64_t load64(const void *p) { uint64_t v; memcpy(&v,p,8); return v; }
static int32_t load32(const void *p) { int32_t v; memcpy(&v,p,4); return v; }
static const char *class_name(const void *object) { /* Il2CppClass: image, gc_desc, name */
    const char *klass=(const char *)load64(object);
    return klass ? (const char *)load64(klass+0x10) : "";
}
static const char *declaring_name(const void *object) { /* a nested class's: Il2CppClass +0x50 */
    const char *klass=(const char *)load64(object), *outer=klass ? (const char *)load64(klass+0x50) : NULL;
    return outer ? (const char *)load64(outer+0x10) : "";
}
/* A System.String (length +0x10, UTF-16 +0x14) as UTF-8 into `out`. */
static void string_utf8(const unsigned char *s, char *out, size_t size) {
    size_t n=0;
    const int32_t length=s ? load32(s+0x10) : 0;
    for (int32_t i=0;i<length && i<512;++i) {
        uint16_t c; memcpy(&c,s+0x14+2*i,2);
        unsigned char b[3]; size_t k;
        if (c<0x80) { b[0]=(unsigned char)c; k=1; }
        else if (c<0x800) { b[0]=(unsigned char)(0xc0|c>>6); b[1]=(unsigned char)(0x80|(c&0x3f)); k=2; }
        else if (c>=0xd800 && c<0xe000) { b[0]='?'; k=1; } /* surrogates: not in the fonts anyway */
        else { b[0]=(unsigned char)(0xe0|c>>12); b[1]=(unsigned char)(0x80|((c>>6)&0x3f)); b[2]=(unsigned char)(0x80|(c&0x3f)); k=3; }
        if (n+k>=size) break;
        memcpy(out+n,b,k); n+=k;
    }
    out[n]=0;
}

/* The run starts: the setting's song, unless it is not a scored play (practice 1, auto 2, a replay,
 * a tutorial or the timing adjustment). */
static void begin_run(void) {
    music=0;
    if (setting && !strcmp(class_name(setting),"MusicStagePlaySetting")) {
        const int scored=GETTER(int32_t,C_PLAY_TYPE,setting)==0 && !(GETTER(uint8_t,C_REPLAY,setting)&1) &&
                         GETTER(int32_t,C_TUTORIAL,setting)==-1 && !(GETTER(uint8_t,C_TIMING_ADJUST,setting)&1);
        void *id=GETTER(void *,C_MUSIC_ID,setting);
        if (scored && id) {
            music=(uint32_t)GETTER(int32_t,C_ID_VALUE,id);
            difficulty=GETTER(int32_t,C_DIFFICULTY,setting);
            style=GETTER(int32_t,C_STYLE,setting);
            string_utf8(GETTER(const unsigned char *,C_TITLE,setting),title,sizeof(title));
        }
    }
    runtime_judgements_begin(music,difficulty,style);
    if (music) printf("Timing records: recording song %u (difficulty %d, style %d)\n",music,difficulty,style);
}

/* setConfigInfo(this, mode): the next song plays with this setting. */
static ABI int config(HookRegs *r) {
    setting=(void *)r->rdi;
    runtime_judgements_begin(0,0,0); /* the run before is over without results */
    music=0;
    runtime_results_page_run(0,0,0,NULL,NULL,0);
    return 0;
}

/* FixedTriggerJudge(this, index, judge, time, ...): records a note the game has not judged yet, at
 * `time` ms against the trigger's own (the other two overloads call this one). It calls itself for
 * notes linked to the one judged (a hold's end): those are untimed. A run starts at the first note
 * after a setting, or when the notes go back in time (a retry from the pause menu). The game's
 * judges: 1 Rainbow Critical, 2 Critical, 3 Great, 4 Good, 5 Bad, 6 Miss. */
static ABI int judge(HookRegs *r) {
    const unsigned char *context=(const unsigned char *)r->rdi;
    const uint32_t index=(uint32_t)r->rsi, game_judge=(uint32_t)r->rdx&0xff;
    if (!context || game_judge<1 || game_judge>6) return 0;
    const unsigned char *list=(const unsigned char *)load64(context+0x10);
    if (!list || index>=(uint32_t)load32(list+0x18)) return 0;
    const unsigned char *items=(const unsigned char *)load64(list+0x10);
    const unsigned char *trigger=items ? (const unsigned char *)load64(items+0x20+8*(uint64_t)index) : NULL;
    if (!trigger || trigger[0x4c]) return 0;
    const int32_t target=load32(trigger+0x14), lane=load32(trigger+0x1c);
    /* the return address, above the stub's HookRegs: inside this function for a linked note */
    const uint64_t back=load64((const unsigned char *)r+72);
    const unsigned char *function=CODE(H_JUDGE);
    const int linked=back>(uint64_t)(uintptr_t)function && back<(uint64_t)(uintptr_t)function+0x1000;
    if (!linked && (!runtime_judgements_recording() || (int64_t)target<(int64_t)runtime_judgements_last_target()-5000)) begin_run();
    if (!music) return 0;
    const int judges[7]={0,JUDGE_CRITICAL,JUDGE_CRITICAL,JUDGE_GREAT,JUDGE_GOOD,JUDGE_BAD,JUDGE_MISS};
    int32_t offset=(int32_t)r->rcx-target;
    if (offset>300) offset=300;
    if (offset<-300) offset=-300;
    runtime_judgements_record(target,offset,judges[game_judge],lane,(game_judge==1 ? JUDGE_RAINBOW : 0)|(linked ? JUDGE_UNTIMED : 0));
    return 0;
}

/* get_needUpdateBestScore(this): the game's answer, after which the run ends (once), saved as the
 * best when the score beats the one before the song (BeforePlayData.HighScore) and the game saves
 * the play. */
static ABI int result(HookRegs *r) {
    const uint8_t answer=((uint8_t (ABI *)(void *))result_original)((void *)r->rdi);
    r->rax=answer;
    if (!runtime_judgements_recording() || !music) return 1;
    /* the play: [statics of the class get_needUpdateBestScore loads] */
    const unsigned char *load=(const unsigned char *)CODE(H_RESULT)+PLAY_CLASS_LOAD;
    const unsigned char *slot=load+7+load32(load+3);
    const unsigned char *klass=(const unsigned char *)load64(slot);
    const unsigned char *statics=klass ? (const unsigned char *)load64(klass+0xb8) : NULL;
    const unsigned char *play=statics ? (const unsigned char *)load64(statics) : NULL;
    const int32_t score=play ? load32(play+0x50) : 0, before=((int32_t (ABI *)(void))CODE(C_HIGH_SCORE))();
    const int saved=play && !play[0xbc], new_best=saved && (answer&1) && score>0 && score>before;
    const size_t count=runtime_judgements_finish(score>0 ? (uint32_t)score : 0,new_best,shown,JUDGEMENT_NOTES);
    runtime_results_page_run(music,difficulty,style,title,shown,count);
    JudgementSummary s;
    runtime_judgements_summary(shown,count,&s);
    printf("Timing records: song %u ended, %zu notes, mean %+.1f ms, spread %.1f ms%s\n",music,count,s.mean_ms,
           s.deviation_ms,new_best ? ", new best" : "");
    /* TFFScores: the new bests the game saves (score as above; damage when it keeps the run's) */
    int damage_best=0;
    if (play && !strcmp(class_name(play),"MusicResultPlayData")) {
        const int32_t damage=GETTER(int32_t,C_DAMAGE,(void *)play), before_damage=((int32_t (ABI *)(void))CODE(C_MAX_DAMAGE))();
        damage_best=saved && (GETTER(uint8_t,C_DAMAGE_SAVE,(void *)play)&1) && damage>0 && damage>before_damage;
    }
    runtime_tffscores_result(music,difficulty,style,title,new_best,damage_best);
    music=0;
    return 1;
}

/* The song select's selection (game thread only): the jacket panel or quest map stage panel showing
 * it, and the song, the difficulty and style shown and the title of `titled`. */
static void *jacket, *quest_panel;
static uint32_t select_music, titled;
static int select_difficulty, select_style;
static char select_title[128];

static void selection_changed(void) {
    runtime_tffscores_song_select(select_music,select_difficulty,select_style,select_title);
}

/* select_music and its title: the song of `id` (a Gummi.Foundation.ID). */
static void select_song(void *id) {
    select_music=(uint32_t)SELECT_GETTER(int32_t,S_ID_VALUE,id);
    if (select_music!=titled) { /* LocalizeHelper.GetMusicName(musicID): static */
        titled=select_music;
        string_utf8(((const unsigned char *(ABI *)(void *, void *))SELECT_CODE(S_MUSIC_NAME))(id,NULL),select_title,sizeof(select_title));
    }
}

/* ChangePlayData(this, MSData, tableData, displayDifficulty): the panel shows MSData's song (moved
 * to, its style changed, back from the setup window) at the difficulty shown. */
static ABI int select_change(HookRegs *r) {
    void *data=(void *)r->rsi;
    if (!r->rdi || !data || strcmp(class_name(data),"SelectingMSData")) return 0;
    void *id=SELECT_GETTER(void *,S_MUSIC_ID,data);
    if (!id) return 0;
    select_song(id);
    jacket=(void *)r->rdi;
    select_difficulty=(int32_t)r->rcx;
    select_style=SELECT_GETTER(int32_t,S_STYLE,data);
    selection_changed();
    return 0;
}

/* DifficultyListBehaviour::SetDifficulty(this, difficulty, difficulty04Flag, fixDifficulty): the
 * difficulty the row shows, when the row is the panel's. */
static ABI int select_difficulty_shown(HookRegs *r) {
    if (!jacket || !r->rdi || r->rdi!=load64((const unsigned char *)jacket+JACKET_DIFFICULTY_LIST)) return 0;
    select_difficulty=(int32_t)r->rsi;
    selection_changed();
    return 0;
}

/* MusicSelectJacketPartsMain::End(this): the panel goes with its scene. */
static ABI int select_end(HookRegs *r) {
    if ((void *)r->rdi!=jacket) return 0;
    jacket=NULL;
    select_music=titled=0;
    select_title[0]=0;
    selection_changed();
    return 0;
}

/* SeriesQuestSelectStageInfoPartsMain::UpdateStageInfo(this, squareData, resourceData): the stage
 * the cursor is on, its song (SquareData.MusicData) at the difficulty and style the game's setup
 * window would pick (getMSDifficulty and getMSPlayStyle: static). */
static ABI int quest_stage(HookRegs *r) {
    void *square=(void *)r->rsi, *data=NULL, *id=NULL;
    if (!r->rdi) return 0;
    quest_panel=(void *)r->rdi;
    if (square && !strcmp(class_name(square),"SquareData")) data=QUEST_GETTER(void *,Q_MUSIC_DATA,square);
    if (data && !strcmp(class_name(data),"Data") && !strcmp(declaring_name(data),"MusicTable"))
        id=QUEST_GETTER(void *,Q_MUSIC_ID,data);
    if (id && strcmp(class_name(id),"MusicID")) id=NULL;
    if (id) {
        select_song(id);
        select_difficulty=((int32_t (ABI *)(void *, void *))QUEST_CODE(Q_DIFFICULTY))(square,NULL);
        select_style=((int32_t (ABI *)(void *))QUEST_CODE(Q_STYLE))(NULL);
    } else {
        select_music=0;
    }
    selection_changed();
    return 0;
}

/* <>c__DisplayClass68_0::onExecutedSetupWindow(this, event): the stage's setup window picks a
 * difficulty or a style (event NULL: not a setup window event). */
static ABI int quest_setup(HookRegs *r) {
    const unsigned char *event=(const unsigned char *)r->rsi;
    if (!quest_panel || !select_music || !event) return 0;
    const int32_t type=load32(event+SETUP_EVENT_TYPE);
    if (type==SETUP_DIFFICULTY) select_difficulty=load32(event+SETUP_EVENT_DIFFICULTY);
    else if (type==SETUP_STYLE) select_style=load32(event+SETUP_EVENT_STYLE);
    else return 0;
    selection_changed();
    return 0;
}

/* SeriesQuestSelectStageInfoPartsMain::End(this): the map goes with its scene. */
static ABI int quest_end(HookRegs *r) {
    if ((void *)r->rdi!=quest_panel) return 0;
    quest_panel=NULL;
    select_music=0;
    selection_changed();
    return 0;
}

int runtime_judgement_hooks_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    module=image+module_base;
    char path[600];
    snprintf(path,sizeof(path),"%s/judgements.dat",runtime_file_user_dir());
    runtime_judgements_configure(path);
    runtime_tffscores_configure(runtime_file_user_dir());
    unsigned char *p=stubs, *const end=stubs+size;
    int installed=0;
    if (runtime_game_code_find(sites,SITES,code_at,"Timing records") || size<CODE_RESUME_SIZE) {
        puts("Timing records: off in this game version");
    } else {
        static const GameHook hooks[]={{H_CONFIG,config,0},{H_JUDGE,judge,0},{H_RESULT,result,0}};
        unsigned char *original=p;
        p=code_resume(p,CODE(H_RESULT),code_at[H_RESULT].moved); /* the game's result, for host code to call */
        if (runtime_hooks_install_sites(module,code_at,hooks,sizeof(hooks)/sizeof(*hooks),&p,end)) {
            p=original;
            puts("Timing records: off (no room for the hook stubs, runner bug)");
        } else {
            result_original=original;
            installed=1;
            puts("Timing records: on (the results' third page shows the run's timing)");
        }
    }
    static const GameHook select_hooks[]={{S_CHANGE,select_change,0},{S_DIFFICULTY,select_difficulty_shown,0},{S_END,select_end,0}};
    if (runtime_game_code_find(select_sites,SELECT_SITES,select_at,"TFFScores song select") ||
        runtime_hooks_install_sites(module,select_at,select_hooks,sizeof(select_hooks)/sizeof(*select_hooks),&p,end)) {
        puts("TFFScores: F7 on song select off in this game version");
    } else {
        installed=1;
        puts("TFFScores: F7 on song select shows the selected song's leaderboard");
        static const GameHook quest_hooks[]={{Q_STAGE,quest_stage,0},{Q_SETUP,quest_setup,0},{Q_END,quest_end,0}};
        if (runtime_game_code_find(quest_sites,QUEST_SITES,quest_at,"TFFScores Series Quest") ||
            runtime_hooks_install_sites(module,quest_at,quest_hooks,sizeof(quest_hooks)/sizeof(*quest_hooks),&p,end))
            puts("TFFScores: F7 on the Series Quest map off in this game version");
        else
            puts("TFFScores: F7 on the Series Quest map shows the stage's song's leaderboard");
    }
    return installed ? 0 : -1;
}
