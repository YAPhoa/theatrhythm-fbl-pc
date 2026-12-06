/* The name on a trophy's card: the feat that earned it, in the game's language. The trophy names in
 * the dump are encrypted with a console key, but every trophy comes from a feat
 * (Table.AchievementTable rows carry a TrophyID), and the game names feats itself. The unlock
 * (AchievementUnlock.UnlockPlatformAchivementImmediately) looks up each newly achieved feat's table
 * row, then calls TrophyAdapterPS4::Unlock(this, trophy, callback): the lookup's hook keeps the
 * feat, and Unlock's names it (AchievementID::GetName) when its row's TrophyID is the trophy, for
 * runtime_trophy_feat_name before sceNpTrophyUnlockTrophy. Every site is found by name and checked
 * by its bytes (runtime_game_code.c); without them the card shows no name. */
#include "runtime.h"
#include <stdio.h>
#include <string.h>

enum { H_UNLOCK, S_LOOKUP_CALL, C_GET_NAME, C_LANGUAGE, SITES };
static const GameSite sites[SITES]={
    /* Unlock(this, trophy, callback): trophy 0 answers the callback at once */
    {"Gummi.Device.PS4.TrophyAdapterPS4::Unlock", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 41 54 53 | 80 3d ?? ?? ?? ?? 00 49 89 d7 89 f3 49 89 fe"}},
    /* mov rsi, [method]; mov rdi, rbx (the AchievementID); call lookup; ...; mov r14d, [rax+0x28] (TrophyID) */
    {"Game.Logic.AchievementUnlock/<UnlockPlatformAchivementImmediately>d__20::MoveNext", 1, 0, 0,
     {"48 8b 35 ?? ?? ?? ?? 48 89 df e8 ?? ?? ?? ?? 48 8b 3d ?? ?? ?? ?? 44 8b 70 28"}},
    {"Game.AchievementID::GetName", 0, 0, 0,
     {"55 48 89 e5 41 56 53 48 83 ec 30 4c 8b 35 ?? ?? ?? ?? 48 89 fb 49 8b 06"}},
    /* static string get_CurrentLanguageCode(): "en", "ja", "es"... */
    {"I2.Loc.LocalizationManager::get_CurrentLanguageCode", 0, 0, 0,
     {"55 48 89 e5 80 3d ?? ?? ?? ?? 00 75 13 48 8d 3d ?? ?? ?? ?? e8 ?? ?? ?? ??"}},
};
/* The lookup's entry (shared generic code: every reference-keyed table lookup comes through it). */
static const unsigned char lookup_entry[]={0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50};
enum { LOOKUP_MOVED=sizeof lookup_entry, LOOKUP_CALL_AT=10, TROPHY_ID_AT=0x28 };

static unsigned char *module;
static GameCode code_at[SITES];
static unsigned char *lookup;       /* the shared lookup's code */
static void *last_key, *last_method; /* its last AchievementID key, and the method it came with */

static const char *class_name(const void *object) { /* Il2CppClass: image, gc_desc, name */
    const char *klass; memcpy(&klass,object,8);
    const char *name; memcpy(&name,klass+0x10,8);
    return name;
}

/* lookup(key, method): an AchievementID key is kept for the Unlock that follows. Only a pointer
 * compare and a class name for other keys: this runs for every table lookup. */
static ABI int lookup_entered(HookRegs *r) {
    const void *key=(const void *)r->rdi;
    if (key && !strcmp(class_name(key),"AchievementID")) { last_key=(void *)r->rdi; last_method=(void *)r->rsi; }
    return 0;
}

/* A System.String (length at +0x10, UTF-16 from +0x14) as UTF-8 into out (cut at a whole character). */
static void string_utf8(const unsigned char *s, char *out, size_t size) {
    size_t n=0;
    int32_t length; memcpy(&length,s+0x10,4);
    for (int32_t i=0;i<length;++i) {
        uint16_t c; memcpy(&c,s+0x14+2*i,2);
        uint32_t cp=c;
        if (c>=0xD800 && c<0xDC00 && i+1<length) {
            uint16_t low; memcpy(&low,s+0x14+2*(i+1),2);
            if (low>=0xDC00 && low<0xE000) { cp=0x10000+((uint32_t)(c-0xD800)<<10)+(low-0xDC00); ++i; }
        }
        char b[4]; size_t k;
        if (cp<0x80) { b[0]=(char)cp; k=1; }
        else if (cp<0x800) { b[0]=(char)(0xC0|cp>>6); b[1]=(char)(0x80|(cp&0x3F)); k=2; }
        else if (cp<0x10000) { b[0]=(char)(0xE0|cp>>12); b[1]=(char)(0x80|(cp>>6&0x3F)); b[2]=(char)(0x80|(cp&0x3F)); k=3; }
        else { b[0]=(char)(0xF0|cp>>18); b[1]=(char)(0x80|(cp>>12&0x3F)); b[2]=(char)(0x80|(cp>>6&0x3F)); b[3]=(char)(0x80|(cp&0x3F)); k=4; }
        if (n+k>=size) break;
        memcpy(out+n,b,k); n+=k;
    }
    out[n]=0;
}

/* TrophyAdapterPS4::Unlock(this, trophy, callback): the feat looked up just before, when its table
 * row gives this trophy, names it, with the game's language code (the card's heading and font).
 * The game's own code runs on as before. */
static ABI int unlock_entered(HookRegs *r) {
    const int32_t trophy=(int32_t)r->rsi;
    void *key=last_key, *method=last_method;
    last_key=last_method=NULL;
    if (trophy<=0 || !key || !method) return 0;
    const unsigned char *row=((const unsigned char *(ABI *)(void *, void *))lookup)(key,method);
    int32_t row_trophy=-1;
    if (row) memcpy(&row_trophy,row+TROPHY_ID_AT,4);
    last_key=last_method=NULL; /* the lookup just made came through its hook too */
    if (row_trophy!=trophy) {
        printf("Trophy names: trophy %d came without its feat (row says %d)\n",trophy,row_trophy);
        return 0;
    }
    const unsigned char *name=((const unsigned char *(ABI *)(void *, void *))(module+code_at[C_GET_NAME].offset))(key,NULL);
    if (!name) return 0;
    char text[160], language[16]="";
    string_utf8(name,text,sizeof text);
    const unsigned char *code=((const unsigned char *(ABI *)(void *))(module+code_at[C_LANGUAGE].offset))(NULL);
    if (code) string_utf8(code,language,sizeof language);
    static char logged[16];
    if (strcmp(logged,language)) { snprintf(logged,sizeof logged,"%s",language); printf("Trophy names: game language \"%s\"\n",language); }
    if (text[0]) runtime_trophy_feat_name(trophy,text,language);
    return 0;
}

int runtime_trophy_feat_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    module=image+module_base;
    if (runtime_game_code_find(sites,SITES,code_at,"Trophy names")) {
        puts("Trophy names: off, trophy cards show no feat name in this game version");
        return -1;
    }
    unsigned char *call=module+code_at[S_LOOKUP_CALL].offset+LOOKUP_CALL_AT;
    int32_t rel; memcpy(&rel,call+1,4);
    lookup=call+5+rel;
    if (memcmp(lookup,lookup_entry,LOOKUP_MOVED)) {
        puts("Trophy names: off (the table lookup's entry differs)");
        return -1;
    }
    const HookAt hooks[]={
        {module+code_at[H_UNLOCK].offset,code_at[H_UNLOCK].moved,unlock_entered,0},
        {lookup,LOOKUP_MOVED,lookup_entered,0}};
    unsigned char *p=stubs;
    if (runtime_hooks_install(hooks,sizeof(hooks)/sizeof(*hooks),&p,stubs+size)) {
        puts("Trophy names: off (no room for the hook stubs, runner bug)");
        return -1;
    }
    puts("Trophy names: trophy cards name the feat that earned them");
    return 0;
}
