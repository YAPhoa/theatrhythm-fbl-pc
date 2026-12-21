/* The results' third page's hooks (runtime_results_page.c) on stand-ins for the game's details: the
 * game's code, Unity's and the IL2CPP API are fakes here that keep each object's state, so the
 * pages can be stepped through as a player does. Issue #33: on the second song's results the
 * details came back with the first song's page 3 still up over page 2. */
#undef NDEBUG /* the checks are asserts; release builds define NDEBUG */
#include "../src/runtime_results_graph.c"
#include "../src/runtime_results_page.c"
#include <assert.h>
#include <stdlib.h>

/* --- the game's objects: a component is its own game object and transform ------------------- */
static const char *const field_names[]={"_value","_submitSELabel","_uiButtons","_statusDetailBehaviours",
    "_rhythpoDetailDisplay","_rhythpoBonusList","_detailRhythpo","_animation","_statusTexts","_statusRanks",
    "_rankImages","_bestPlayResultDisplay","_currentPlayResultDisplay","_clearMarkBehaviour","_clearMarkData",
    "inAnimation"};
enum { FIELDS=sizeof(field_names)/sizeof(*field_names) };
typedef struct Obj {
    void *klass;               /* what klass_of reads */
    void *monitor;
    uint64_t field[FIELDS];    /* from +0x10, in field_names' order */
    int alive, active, scene;
    struct Obj *parent, *child[64];
    int children;
    void *name;                /* a managed string */
    struct Obj *sprite, *texture;
    Rect rect;
} Obj;
static struct { void *pad[2]; const char *name; } klass={{0,0},"Fake"}; /* its name at +0x10 */
static Obj *objects[4096];
static int object_count, live_handles;

static Obj *new_obj(Obj *under, int scene) {
    Obj *o=calloc(1,sizeof(Obj));
    assert(o && object_count<4096);
    o->klass=&klass; o->alive=o->active=1; o->scene=scene; o->parent=under;
    if (under) { assert(under->children<64); under->child[under->children++]=o; }
    return objects[object_count++]=o;
}
static int field_index(const char *name) {
    for (int i=0;i<FIELDS;++i) if (!strcmp(field_names[i],name)) return i;
    assert(!"a field the fakes lack");
    return 0;
}
static void set_field(Obj *o, const char *name, const void *value) { o->field[field_index(name)]=(uint64_t)(uintptr_t)value; }
static void *array_of(int n, Obj *const *items) {
    unsigned char *a=calloc(1,0x20+8*(size_t)n);
    int32_t length=n;
    memcpy(a+0x18,&length,4);
    memcpy(a+0x20,items,8*(size_t)n);
    return a;
}
static void *string_of(const char *utf8) {
    const int32_t n=(int32_t)strlen(utf8);
    unsigned char *s=calloc(1,0x14+2*(size_t)n+2);
    memcpy(s+0x10,&n,4);
    for (int32_t i=0;i<n;++i) { const uint16_t c=(unsigned char)utf8[i]; memcpy(s+0x14+2*i,&c,2); }
    return s;
}
static int named(const Obj *o, const char *name) {
    const unsigned char *s=o->name;
    int32_t n;
    if (!s) return 0;
    memcpy(&n,s+0x10,4);
    if ((size_t)n!=strlen(name)) return 0;
    for (int32_t i=0;i<n;++i) { uint16_t c; memcpy(&c,s+0x14+2*i,2); if (c!=(unsigned char)name[i]) return 0; }
    return 1;
}
/* Objects named `name` in `scene` (0: any): all of them, or those still there and shown. */
static int count_named(const char *name, int scene, int shown) {
    int n=0;
    for (int i=0;i<object_count;++i) {
        const Obj *o=objects[i];
        if (named(o,name) && (!scene || o->scene==scene) && (!shown || (o->alive && o->active))) ++n;
    }
    return n;
}
static int shown(const char *name) { return count_named(name,0,1); }
/* A results screen unloaded: its objects destroyed (the textures, scene 0, are kept). */
static void destroy_scene(int scene) { for (int i=0;i<object_count;++i) if (objects[i]->scene==scene) objects[i]->alive=0; }

/* --- Unity's and the game's code ------------------------------------------------------------- */
static ABI void f_nop(void) {}
static ABI void *f_self(Obj *o, void *m) { (void)m; return o; }
static ABI uint8_t f_alive(Obj *o, void *m) { (void)m; return o && o->alive; }
static ABI void f_set_active(Obj *o, uint8_t on, void *m) { (void)m; assert(o->alive); o->active=on; }
static ABI void *f_get_name(Obj *o, void *m) { (void)m; return o->name; }
static ABI void f_set_name(Obj *o, void *s, void *m) { (void)m; o->name=s; }
static ABI Obj *f_clone(Obj *o, Obj *under, uint8_t world) {
    (void)world;
    assert(o->alive && under->alive);
    Obj *c=new_obj(under,under->scene);
    memcpy(c->field,o->field,sizeof(c->field));
    c->active=o->active; c->sprite=o->sprite;
    return c;
}
static ABI Rect f_rect(Obj *o, void *m) { (void)m; return o->rect; }
static ABI Vec3 f_position(Obj *o, void *m) { (void)o; (void)m; return (Vec3){0,0,0}; }
static ABI Obj *f_parent(Obj *o, void *m) { (void)m; return o->parent; }
static ABI int32_t f_child_count(Obj *o, void *m) { (void)m; return o->children; }
static ABI Obj *f_child(Obj *o, int32_t i, void *m) { (void)m; return i<o->children ? o->child[i] : NULL; }
static ABI Obj *f_create_sprite(Obj *texture) { Obj *s=new_obj(NULL,0); s->texture=texture; return s; }
static ABI Obj *f_sprite_texture(Obj *s, void *m) { (void)m; return s->texture; }
static ABI Obj *f_get_sprite(Obj *o, void *m) { (void)m; return o->sprite; }
static ABI void f_set_sprite(Obj *o, Obj *s, void *m) { (void)m; o->sprite=s; }

/* --- the IL2CPP API ---------------------------------------------------------------------------- */
static ABI void *a_object_new(void *k) { Obj *o=new_obj(NULL,0); o->klass=k; return o; }
static ABI void *a_array_new(void *element, uintptr_t n) { (void)element; return calloc(1,0x20+8*n); }
static ABI void *a_string_new(const char *utf8) { return string_of(utf8); }
static ABI uint32_t a_gchandle_new(void *o, uint8_t pinned) { (void)pinned; assert(o); return (uint32_t)++live_handles; }
static ABI void a_gchandle_free(uint32_t h) { assert(h); --live_handles; }
static ABI void *a_field_from_name(void *k, const char *name) {
    (void)k;
    for (int i=0;i<FIELDS;++i) if (!strcmp(field_names[i],name)) return (void *)(uintptr_t)(i+1);
    return NULL;
}
static ABI size_t a_field_offset(void *f) { return 0x10+8*((size_t)(uintptr_t)f-1); }
static ABI const void *a_field_type(void *f) { (void)f; return &klass; }
static ABI void *a_class_from_type(const void *t) { return (void *)t; }
static ABI void a_static_value(void *f, void *out) { (void)f; (void)out; }
static ABI void *a_class_parent(void *k) { (void)k; return NULL; }
static ABI void *a_method_from_name(void *k, const char *name, int n) { (void)k; (void)name; (void)n; return NULL; }
static ABI const char *a_class_name(void *k) { (void)k; return "Text"; }

/* --- the runner's parts the page calls -------------------------------------------------------- */
void *runtime_module_export(const char *file, const char *name) {
    static void *const fns[]={(void *)a_object_new,(void *)a_array_new,(void *)a_string_new,(void *)a_gchandle_new,
        (void *)a_gchandle_free,(void *)a_field_from_name,(void *)a_field_offset,(void *)a_field_type,
        (void *)a_class_from_type,(void *)a_static_value,(void *)a_class_parent,(void *)a_method_from_name,
        (void *)a_class_name};
    assert(!strcmp(file,"Il2CppUserAssemblies.prx"));
    for (size_t i=0;i<sizeof(api_names)/sizeof(*api_names);++i) if (!strcmp(api_names[i],name)) return fns[i];
    return NULL;
}
void *runtime_low_alloc(size_t size) { return calloc(1,size); }
int runtime_game_code_find(const GameSite *s, size_t count, GameCode *found, const char *who) {
    (void)s; (void)count; (void)found; (void)who; return -1;
}
int runtime_hooks_install_sites(unsigned char *m, const GameCode *at, const GameHook *hooks, size_t count,
                                unsigned char **p, const unsigned char *end) {
    (void)m; (void)at; (void)hooks; (void)count; (void)p; (void)end; return -1;
}
void runtime_tffscores_board_view(TffBoardView *view) { memset(view,0,sizeof(*view)); }
int runtime_tffscores_board_rows(int first, struct TheatrhythmBoardRow *rows, int n) { (void)first; (void)rows; (void)n; return 0; }
void runtime_tffscores_board_song(uint32_t music, int difficulty, int style, const char *title) {
    (void)music; (void)difficulty; (void)style; (void)title;
}
void runtime_judgements_summary(const JudgementNote *notes, size_t count, JudgementSummary *out) {
    (void)notes; memset(out,0,sizeof(*out)); out->notes=out->timed=(uint32_t)count;
}

/* The game's code sites, each at its fake. */
static unsigned char fake_module[16];
static void point(int site, void *fn) { code_at[site].offset=(uint64_t)((uintptr_t)fn-(uintptr_t)fake_module); }
static void fake_code(void) {
    module=fake_module;
    for (int i=0;i<SITES;++i) point(i,(void *)f_nop);
    point(C_GET_TRANSFORM,(void *)f_self); point(C_GET_GAME_OBJECT,(void *)f_self);
    point(C_ALIVE,(void *)f_alive); point(C_SET_ACTIVE,(void *)f_set_active);
    point(C_GET_NAME,(void *)f_get_name); point(C_SET_NAME,(void *)f_set_name); point(C_CLONE,(void *)f_clone);
    point(C_GET_RECT,(void *)f_rect); point(C_GET_LOCAL_POSITION,(void *)f_position); point(C_GET_PARENT,(void *)f_parent);
    point(C_CHILD_COUNT,(void *)f_child_count); point(C_GET_CHILD,(void *)f_child);
    point(C_CREATE_SPRITE,(void *)f_create_sprite); point(C_SPRITE_TEXTURE,(void *)f_sprite_texture);
    point(C_GET_SPRITE,(void *)f_get_sprite); point(C_SET_SPRITE,(void *)f_set_sprite);
}

/* A results screen's details in `scene`: the Character Stats window (four cards, the first with a
 * text and a rank picture to copy) under the animation, the Rhythmia window, and the buttons. */
typedef struct { Obj *detail, *button[6]; } Details;
static Details details(int scene) {
    Details d;
    d.detail=new_obj(NULL,scene);
    Obj *anim=new_obj(NULL,scene), *window=new_obj(anim,scene), *cards[4];
    window->rect=(Rect){-526,-193,1052,386};
    for (int i=0;i<4;++i) cards[i]=new_obj(window,scene);
    Obj *text=new_obj(cards[0],scene), *rank=new_obj(cards[0],scene), *picture=new_obj(rank,scene);
    picture->sprite=new_obj(NULL,scene);
    picture->sprite->texture=new_obj(NULL,scene);
    set_field(cards[0],"_statusTexts",array_of(1,&text));
    set_field(cards[0],"_statusRanks",array_of(1,&rank));
    set_field(rank,"_rankImages",array_of(1,&picture));
    Obj *rhythpo=new_obj(NULL,scene), *rhythpo_window=new_obj(NULL,scene), *bonus=new_obj(rhythpo_window,scene);
    rhythpo_window->rect=(Rect){-336,-170,673,340};
    set_field(rhythpo,"_rhythpoBonusList",bonus);
    set_field(rhythpo,"_detailRhythpo",rhythpo_window);
    Obj *buttons[5];
    for (int i=0;i<5;++i) {
        static const int values[5]={0,1,2,4,5};
        buttons[i]=new_obj(NULL,scene);
        buttons[i]->field[field_index("_value")]=(uint64_t)values[i];
        set_field(buttons[i],"_submitSELabel",new_obj(NULL,scene));
        d.button[values[i]<=2 ? values[i] : values[i]-1]=buttons[i];
    }
    set_field(d.detail,"_uiButtons",array_of(5,buttons));
    set_field(d.detail,"_statusDetailBehaviours",array_of(4,cards));
    set_field(d.detail,"_rhythpoDetailDisplay",rhythpo);
    set_field(d.detail,"_animation",anim);
    return d;
}
/* The player's steps: the details set up, a button (1 Display, 2 Triangle), the results left. */
static void set_up(const Details *d) { HookRegs r={.rdi=(uintptr_t)d->detail}; assert(!detail_init(&r)); }
static int press(const Details *d, int value) {
    HookRegs r={.rdi=(uintptr_t)d->detail,.rsi=(uintptr_t)d->button[value]};
    return detail_action(&r);
}
static void leave_results(void) { HookRegs r={0}; assert(!leave(&r)); }
static void song(uint32_t music) {
    static const JudgementNote notes[2]={{1000,-12,JUDGE_CRITICAL,0,0},{2000,20,JUDGE_GREAT,1,0}};
    runtime_results_page_run(music,3,0,"Song",notes,2);
}
/* What shows: page 3's two windows, both or neither. */
static int page3_shown(void) {
    const int graph=shown("TFFPage3_JudgementGraph"), board=shown("TFFPage3_Leaderboard");
    assert(graph==board);
    return graph;
}
/* The details opened, page 3 turned to and the details slid out, checking what shows at each. */
static void look(const Details *d) {
    assert(!press(d,1));
    assert(page3_shown()==0);  /* page 2: the game's details alone */
    assert(press(d,2)==1);     /* Triangle: page 3, the game's own HideDetail skipped */
    assert(page3_shown()==1);
    assert(!press(d,2));       /* Triangle again: the game slides the details out */
}

int main(void) {
    fake_code();

    /* the details kept from one results screen to the next, as on the second song of #33 */
    Details d=details(1);
    song(160000310);
    set_up(&d);
    look(&d);
    look(&d);
    leave_results();
    song(160000308);
    set_up(&d);
    look(&d);                  /* was: song 1's graph and leaderboard over page 2 */
    look(&d);
    assert(count_named("TFFPage3_JudgementGraph",0,0)==1); /* page 3 kept, not built twice */
    assert(count_named("TFFPage3_Leaderboard",0,0)==1);
    leave_results();
    assert(page3_shown()==0);

    /* new details for the next results, the old ones destroyed: page 3 built again in them, and
     * the old one's handles let go (the graph's and the white picture's textures and sprites stay) */
    destroy_scene(1);
    Details e=details(2);
    song(160000024);
    set_up(&e);
    assert(live_handles==4);
    look(&e);
    assert(count_named("TFFPage3_JudgementGraph",2,0)==1 && count_named("TFFPage3_Leaderboard",2,0)==1);
    look(&e);
    leave_results();

    /* new details while the old ones are still there: the old page 3 hidden, the new one shown */
    Details f=details(3);
    song(160000030);
    set_up(&f);
    assert(page3_shown()==0);
    look(&f);
    assert(count_named("TFFPage3_JudgementGraph",2,1)==0 && count_named("TFFPage3_JudgementGraph",3,1)==1);
    leave_results();

    puts("results page hooks: ok");
    return 0;
}
