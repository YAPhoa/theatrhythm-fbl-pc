/* The results' third page, ported from limen123's theatrhythm-fbl-pc fork (runtime_custom_charts.c,
 * "native Unity UI page 3"): on the results, Triangle opens the game's details (page 2) as before,
 * and Triangle there turns to a third page built from the game's own Unity UI: the played song's
 * TFFScores leaderboard in the Rhythmia window (five rows with the game's clear marks, Up and Down
 * scroll it) and a graph of the run's timing in the Character Stats window. Triangle again slides the
 * details out as the game does from page 2. The fork's layout, colours and sounds are kept.
 *
 * Game functions are found by C# name (runtime_game_code.c) and fields by name through the IL2CPP
 * API (il2cpp_class_get_field_from_name, exported by Il2CppUserAssemblies.prx), which also makes new
 * objects (il2cpp_object_new, _array_new, _string_new), so 1.00 and 1.04 work alike; a version
 * missing one keeps the game's two pages. The timing is the run the timing records kept
 * (runtime_judgement_hooks.c), so an unscored play shows none.
 *
 * Hooks (the game's code runs on after each unless said):
 * - MusicResultDetailPartsMain::OnExecutedScenePartsMain(this, button, data): a details button; its
 *   UIObject._value: 1 DisplayDetail (to page 2), 2 HideDetail (Triangle: page 2 to 3 here, the
 *   game's own then ended with UIObject::EndAction; page 3 back to 1 by the game), 4 and 5 Up and
 *   Down (the game's Rhythmia list; on page 3 they scroll the leaderboard instead), 0 Next.
 * - MusicResultDetailPartsMain::InitializeSetting(this, ...): the details are set up (a new results
 *   screen: page 1).
 * - MusicResultTitlePartsMain::InitializeSetting(this, ...): the title part, whose best play's clear
 *   mark the rows copy.
 * - MultiBattleGameSceneMain::OnUpdate(this, ...): each frame of the results (MusicResultMain's
 *   OnUpdate is a jump to it): a board that came in since is shown.
 * - MusicResultMain::moveNextScene(this): the results are left: page 3 is hidden, as the details may
 *   be kept for the next results (they are on the second song of a session).
 *
 * The objects page 3 keeps are held by GC handles until the next results screen, so a check on one
 * the game has destroyed meanwhile reads a dead object rather than freed memory. */
#include "runtime.h"
#include "gpu/theatrhythm_gpu.h"
#include <stdio.h>
#include <string.h>

typedef struct { float x, y; } Vec2;
typedef struct { float x, y, z; } Vec3;
typedef struct { float r, g, b, a; } Colour;
typedef struct { float x, y, w, h; } Rect;

enum {
    H_DETAIL_ACTION, H_DETAIL_INIT, H_TITLE_INIT, H_SCENE_UPDATE, H_LEAVE, I_DETAIL_ACTION,
    C_SET_ENABLED, C_GET_TRANSFORM, C_GET_GAME_OBJECT, C_SET_ACTIVE, C_ALIVE, C_GET_NAME, C_SET_NAME, C_CLONE,
    C_HIDE_FLAGS, C_GET_RECT, C_ANCHOR_MIN, C_ANCHOR_MAX, C_ANCHORED_POSITION, C_SIZE_DELTA, C_PIVOT,
    C_GET_LOCAL_POSITION, C_SET_LOCAL_POSITION, C_GET_PARENT, C_SET_LOCAL_SCALE, C_CHILD_COUNT, C_LAST_SIBLING,
    C_GET_CHILD, C_CREATE_SPRITE, C_SPRITE_TEXTURE, C_PLAY, C_END_ACTION, C_SET_SPRITE, C_SET_IMAGE_TYPE,
    C_GET_SPRITE, C_PRESERVE_ASPECT, C_SET_COLOUR, C_RAYCAST, C_SET_TEXT, C_BEST_FIT, C_ALIGNMENT, C_FONT_SIZE,
    C_HORIZONTAL_OVERFLOW, C_VERTICAL_OVERFLOW, C_WRAP_MODE, C_FILTER_MODE, C_TEXTURE_NEW, C_LOAD_RAW, C_APPLY,
    C_DISPLAY_MARK, C_SKIP_MARK, SITES
};
static const GameSite sites[SITES]={
    {"Game.Scene.MusicResult.MusicResultDetailPartsMain::OnExecutedScenePartsMain", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 41 54 53 48 83 e4 e0 48 83 ec 60 4c 8b 25 ?? ?? ?? ??"}},
    {"Game.Scene.MusicResult.MusicResultDetailPartsMain::InitializeSetting", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 53 48 83 e4 e0 48 83 ec 60 4c 8b 3d ?? ?? ?? ??"}},
    {"Game.Scene.MusicResult.MusicResultTitlePartsMain::InitializeSetting", 0, 0, 0,
     {"55 48 89 e5 41 57 41 56 | 53 48 83 e4 e0 48 83 ec 60 4c 8b 3d ?? ?? ?? ??"}},
    {"Game.Scene.MultiBattleCommon.MultiBattleGameSceneMain::OnUpdate", 0, 0, 0,
     {"55 48 89 e5 41 56 53 | 80 3d ?? ?? ?? ?? 00 48 89 fb 75 2b 48 8d 3d ?? ?? ?? ??"}},
    {"Game.Scene.MusicResult.MusicResultMain::moveNextScene", 0, 0, 0,
     {"55 48 89 e5 41 56 53 | 80 3d ?? ?? ?? ?? 00 49 89 fe 75 2b 48 8d 3d ?? ?? ?? ??"}},
    /* the button's _value (+0x20): 4 and 5 move the Rhythmia list (_rhythpoDetailDisplay, +0xa8) */
    {"Game.Scene.MusicResult.MusicResultDetailPartsMain::OnExecutedScenePartsMain", 1, 0, 0,
     {"8b 73 20 83 fe 04 72 ?? 89 f0 83 e0 fe 83 f8 04 0f 85 ?? ?? ?? ?? 49 8b be a8 00 00 00"}},
    {"UnityEngine.Behaviour::set_enabled", 0, 0, 0, {""}},
    {"UnityEngine.Component::get_transform", 0, 0, 0, {""}},
    {"UnityEngine.Component::get_gameObject", 0, 0, 0, {""}},
    {"UnityEngine.GameObject::SetActive", 0, 0, 0, {""}},
    {"UnityEngine.Object::op_Implicit", 0, 0, 0, {""}},
    {"UnityEngine.Object::get_name", 0, 0, 0, {""}},
    {"UnityEngine.Object::set_name", 0, 0, 0, {""}},
    {"UnityEngine.Object::Internal_CloneSingleWithParent", 0, 0, 0, {""}},
    {"UnityEngine.Object::set_hideFlags", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::get_rect", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::set_anchorMin", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::set_anchorMax", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::set_anchoredPosition", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::set_sizeDelta", 0, 0, 0, {""}},
    {"UnityEngine.RectTransform::set_pivot", 0, 0, 0, {""}},
    {"UnityEngine.Transform::get_localPosition", 0, 0, 0, {""}},
    {"UnityEngine.Transform::set_localPosition", 0, 0, 0, {""}},
    {"UnityEngine.Transform::get_parent", 0, 0, 0, {""}},
    {"UnityEngine.Transform::set_localScale", 0, 0, 0, {""}},
    {"UnityEngine.Transform::get_childCount", 0, 0, 0, {""}},
    {"UnityEngine.Transform::SetAsLastSibling", 0, 0, 0, {""}},
    {"UnityEngine.Transform::GetChild", 0, 0, 0, {""}},
    {"UnityEngine.Sprite::CreateSprite", 0, 0, 0, {""}},
    {"UnityEngine.Sprite::get_texture", 0, 0, 0, {""}},
    {"Gummi.Graphics.GummiAnimation::Play", 0, 0, 0, {""}},
    {"Gummi.Scene.UI.UIObject::EndAction", 0, 0, 0, {""}},
    {"UnityEngine.UI.Image::set_sprite", 0, 0, 0, {""}},
    {"UnityEngine.UI.Image::set_type", 0, 0, 0, {""}},
    {"UnityEngine.UI.Image::get_sprite", 0, 0, 0, {""}},
    {"UnityEngine.UI.Image::set_preserveAspect", 0, 0, 0, {""}},
    {"UnityEngine.UI.Graphic::set_color", 0, 0, 0, {""}},
    {"UnityEngine.UI.Graphic::set_raycastTarget", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_text", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_resizeTextForBestFit", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_alignment", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_fontSize", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_horizontalOverflow", 0, 0, 0, {""}},
    {"UnityEngine.UI.Text::set_verticalOverflow", 0, 0, 0, {""}},
    {"UnityEngine.Texture::set_wrapMode", 0, 0, 0, {""}},
    {"UnityEngine.Texture::set_filterMode", 0, 0, 0, {""}},
    {"UnityEngine.Texture2D::.ctor(width,height,textureFormat,mipChain,linear)", 0, 0, 0, {""}},
    {"UnityEngine.Texture2D::LoadRawTextureData(data,size)", 0, 0, 0, {""}},
    {"UnityEngine.Texture2D::Apply(updateMipmaps,makeNoLongerReadable)", 0, 0, 0, {""}},
    {"Game.Prefab.ClearMarkBehaviour::DisplayClearMark", 0, 0, 0, {""}},
    {"Game.Prefab.ClearMarkBehaviour::SkipClearMarkInAnim", 0, 0, 0, {""}},
};
static unsigned char *module;
static GameCode code_at[SITES];
#define CODE(site) ((void *)(module+code_at[site].offset))
#define CALL(type, site, ...) ((type)CODE(site))(__VA_ARGS__, NULL)

/* The game's IL2CPP API, by export name. */
static struct {
    void *(ABI *object_new)(void *klass);
    void *(ABI *array_new)(void *element_class, uintptr_t length);
    void *(ABI *string_new)(const char *utf8);
    uint32_t (ABI *gchandle_new)(void *object, uint8_t pinned);
    void (ABI *gchandle_free)(uint32_t handle);
    void *(ABI *field_from_name)(void *klass, const char *name);
    size_t (ABI *field_offset)(void *field);
    const void *(ABI *field_type)(void *field);
    void *(ABI *class_from_type)(const void *type);
    void (ABI *static_value)(void *field, void *out);
    void *(ABI *class_parent)(void *klass);
    void *(ABI *method_from_name)(void *klass, const char *name, int parameters);
    const char *(ABI *class_name)(void *klass);
} api;
static const char *const api_names[]={"il2cpp_object_new","il2cpp_array_new","il2cpp_string_new","il2cpp_gchandle_new",
    "il2cpp_gchandle_free","il2cpp_class_get_field_from_name","il2cpp_field_get_offset","il2cpp_field_get_type",
    "il2cpp_class_from_type","il2cpp_field_static_get_value","il2cpp_class_get_parent","il2cpp_class_get_method_from_name",
    "il2cpp_class_get_name"};

/* The API, looked up at the first results screen (the module table is registered after the
 * hooks go in): 1 when all of it is there, else the page stays off (logged once). */
static int ready(void) {
    static int state; /* 0 not looked up, 1 there, -1 not */
    if (state) return state>0;
    void **fns=(void **)&api;
    state=1;
    for (size_t i=0;i<sizeof(api_names)/sizeof(*api_names) && state>0;++i)
        if (!(fns[i]=runtime_module_export("Il2CppUserAssemblies.prx",api_names[i]))) {
            printf("Results page: off (the game exports no %s)\n",api_names[i]);
            state=-1;
        }
    return state>0;
}

static uint64_t load64(const void *p) { uint64_t v; memcpy(&v,p,8); return v; }
static int32_t load32(const void *p) { int32_t v; memcpy(&v,p,4); return v; }
static void *klass_of(const void *object) { return (void *)load64(object); }

/* A field of `klass` or a class it derives from, by name. */
static void *field_named(void *klass, const char *name) {
    for (int depth=0;klass && depth<16;++depth,klass=api.class_parent(klass)) {
        void *f=api.field_from_name(klass,name);
        if (f) return f;
    }
    return NULL;
}
/* The offset of an object's field by name (0: none), remembered per class. */
static size_t offset_of(const void *object, const char *name) {
    typedef struct { void *klass; const char *name; size_t offset; } Known;
    static Known known[48];
    static unsigned count;
    void *klass=klass_of(object);
    for (unsigned i=0;i<count;++i) if (known[i].klass==klass && known[i].name==name) return known[i].offset;
    void *f=field_named(klass,name);
    const size_t offset=f ? api.field_offset(f) : 0;
    if (!offset) printf("Results page: %s has no field %s\n",(const char *)load64((const char *)klass+0x10),name);
    if (count<sizeof(known)/sizeof(*known)) known[count++]=(Known){klass,name,offset};
    return offset;
}
static void *ref_at(const void *object, const char *name) {
    const size_t at=object ? offset_of(object,name) : 0;
    return at ? (void *)load64((const char *)object+at) : NULL;
}
static int32_t int_at(const void *object, const char *name) {
    const size_t at=object ? offset_of(object,name) : 0;
    return at ? load32((const char *)object+at) : -1;
}
/* A managed array's length and items. */
static uint32_t length_of(const void *array) { return array ? (uint32_t)load32((const char *)array+0x18) : 0; }
static void *item(const void *array, uint32_t i) { return i<length_of(array) ? (void *)load64((const char *)array+0x20+8*(size_t)i) : NULL; }

/* --- Unity calls ---------------------------------------------------------------------------- */
static int alive(void *object) { return object && CALL(uint8_t (ABI *)(void *, void *),C_ALIVE,object); }
static void *transform(void *component) { return CALL(void *(ABI *)(void *, void *),C_GET_TRANSFORM,component); }
static void *game_object(void *component) { return CALL(void *(ABI *)(void *, void *),C_GET_GAME_OBJECT,component); }
static void set_active(void *component, int on) {
    void *go=alive(component) ? game_object(component) : NULL;
    if (alive(go)) CALL(void (ABI *)(void *, uint8_t, void *),C_SET_ACTIVE,go,(uint8_t)on);
}
static void set_enabled(void *behaviour, int on) { CALL(void (ABI *)(void *, uint8_t, void *),C_SET_ENABLED,behaviour,(uint8_t)on); }
static void *parent(void *t) { return CALL(void *(ABI *)(void *, void *),C_GET_PARENT,t); }
static void set_vec2(int site, void *rt, Vec2 v) { CALL(void (ABI *)(void *, Vec2, void *),site,rt,v); }
static void set_local_position(void *t, Vec3 v) { CALL(void (ABI *)(void *, Vec3, void *),C_SET_LOCAL_POSITION,t,v); }
static void set_local_scale(void *t, Vec3 v) { CALL(void (ABI *)(void *, Vec3, void *),C_SET_LOCAL_SCALE,t,v); }
static Rect rect_of(void *rt) { return CALL(Rect (ABI *)(void *, void *),C_GET_RECT,rt); }
static void set_colour(void *graphic, Colour c) { CALL(void (ABI *)(void *, Colour, void *),C_SET_COLOUR,graphic,c); }
/* Text.text = utf8, through the text's own override where its class has one (the game's texts keep
 * what they show themselves): a MethodInfo starts with its code. */
static void set_text(void *text, const char *utf8) {
    static void *klass, *method;
    if (!alive(text)) return;
    if (klass_of(text)!=klass) {
        klass=klass_of(text);
        method=NULL;
        for (void *k=klass;k && !method;k=api.class_parent(k)) method=api.method_from_name(k,"set_text",1);
        printf("Results page: texts are %s\n",api.class_name(klass));
    }
    if (method) ((void (ABI *)(void *, void *, void *))load64(method))(text,api.string_new(utf8),method);
    else CALL(void (ABI *)(void *, void *, void *),C_SET_TEXT,text,api.string_new(utf8));
}
static void name_object(void *component, const char *name) {
    void *go=game_object(component);
    if (alive(go)) CALL(void (ABI *)(void *, void *, void *),C_SET_NAME,go,api.string_new(name));
}
/* A copy of `component`'s object under the transform `under`. */
static void *clone(void *component, void *under) {
    return ((void *(ABI *)(void *, void *, uint8_t))CODE(C_CLONE))(component,under,0);
}
static int named_ours(void *t) { /* the objects made here are named TFFPage3_... */
    const unsigned char *s=CALL(const unsigned char *(ABI *)(void *, void *),C_GET_NAME,t);
    static const char prefix[]="TFFPage3_";
    if (!s || load32(s+0x10)<9) return 0;
    for (int i=0;i<9;++i) { uint16_t c; memcpy(&c,s+0x14+2*i,2); if (c!=(uint8_t)prefix[i]) return 0; }
    return 1;
}

/* Placements: by the top left corner (y down) inside the parent, or centred. */
static void place_top_left(void *rt, float x, float y, float w, float h) {
    set_local_position(rt,(Vec3){0,0,0});
    set_local_scale(rt,(Vec3){1,1,1});
    set_vec2(C_ANCHOR_MIN,rt,(Vec2){0,1});
    set_vec2(C_ANCHOR_MAX,rt,(Vec2){0,1});
    set_vec2(C_PIVOT,rt,(Vec2){0,1});
    set_vec2(C_SIZE_DELTA,rt,(Vec2){w,h});
    set_vec2(C_ANCHORED_POSITION,rt,(Vec2){x,-y});
}
static void place_centred(void *rt, float cx, float cy, float w, float h) {
    set_local_scale(rt,(Vec3){1,1,1});
    set_vec2(C_ANCHOR_MIN,rt,(Vec2){0.5f,0.5f});
    set_vec2(C_ANCHOR_MAX,rt,(Vec2){0.5f,0.5f});
    set_vec2(C_PIVOT,rt,(Vec2){0.5f,0.5f});
    set_vec2(C_SIZE_DELTA,rt,(Vec2){w,h});
    set_local_position(rt,(Vec3){cx,cy,0});
    CALL(void (ABI *)(void *, void *),C_LAST_SIBLING,rt);
}

/* A text copied from `like` (one of the details' own) at a place in `under`. align: 3 middle left,
 * 4 centre, 5 middle right. */
static void *label(void *like, void *under, const char *name, float x, float y, float w, float h, int size, int align,
                   int clip, Colour c, const char *text) {
    void *t=clone(like,under);
    if (!alive(t)) return NULL;
    name_object(t,name);
    place_top_left(transform(t),x,y,w,h);
    CALL(void (ABI *)(void *, uint8_t, void *),C_BEST_FIT,t,0);
    CALL(void (ABI *)(void *, int32_t, void *),C_FONT_SIZE,t,size);
    CALL(void (ABI *)(void *, int32_t, void *),C_ALIGNMENT,t,align);
    CALL(void (ABI *)(void *, int32_t, void *),C_HORIZONTAL_OVERFLOW,t,clip ? 0 : 1); /* 0 wrap, 1 overflow */
    CALL(void (ABI *)(void *, int32_t, void *),C_VERTICAL_OVERFLOW,t,1);
    set_colour(t,c);
    CALL(void (ABI *)(void *, uint8_t, void *),C_RAYCAST,t,0);
    set_enabled(t,1);
    set_active(t,1);
    set_text(t,text);
    return t;
}
/* A plain rectangle (an Image copied from `like`, showing `sprite`) in `under`. */
static void *panel(void *like, void *under, void *sprite, float x, float y, float w, float h, Colour c) {
    void *img=clone(like,under);
    if (!alive(img)) return NULL;
    place_top_left(transform(img),x,y,w,h);
    CALL(void (ABI *)(void *, int32_t, void *),C_SET_IMAGE_TYPE,img,0); /* Simple */
    CALL(void (ABI *)(void *, uint8_t, void *),C_PRESERVE_ASPECT,img,0);
    CALL(void (ABI *)(void *, void *, void *),C_SET_SPRITE,img,sprite);
    set_colour(img,c);
    CALL(void (ABI *)(void *, uint8_t, void *),C_RAYCAST,img,0);
    set_enabled(img,1);
    set_active(img,1);
    return img;
}

/* A texture of w x h RGBA rows (kept by the runner: a GC handle, and never unloaded with a scene)
 * and a sprite over all of it, the texture's class taken from `like` (one of the game's). */
static void *texture_new(void *like, int w, int h, const unsigned char *rgba, void **sprite) {
    void *tex=api.object_new(klass_of(like));
    if (!tex) return NULL;
    api.gchandle_new(tex,0);
    CALL(void (ABI *)(void *, int32_t, int32_t, int32_t, uint8_t, uint8_t, void *),C_TEXTURE_NEW,tex,w,h,4 /* RGBA32 */,0,1);
    CALL(void (ABI *)(void *, int32_t, void *),C_FILTER_MODE,tex,1); /* bilinear */
    CALL(void (ABI *)(void *, int32_t, void *),C_WRAP_MODE,tex,1);   /* clamp */
    CALL(void (ABI *)(void *, const void *, int32_t, void *),C_LOAD_RAW,tex,rgba,w*h*4);
    CALL(void (ABI *)(void *, uint8_t, uint8_t, void *),C_APPLY,tex,0,0);
    CALL(void (ABI *)(void *, int32_t, void *),C_HIDE_FLAGS,tex,32); /* DontUnloadUnusedAsset */
    typedef struct { float x, y, z, w; } Vec4;
    *sprite=((void *(ABI *)(void *, Rect, Vec2, float, uint32_t, int32_t, Vec4, uint8_t, void *))CODE(C_CREATE_SPRITE))
        (tex,(Rect){0,0,(float)w,(float)h},(Vec2){0.5f,0.5f},100.0f,0,0,(Vec4){0,0,0,0},0,NULL);
    if (*sprite) {
        api.gchandle_new(*sprite,0);
        CALL(void (ABI *)(void *, int32_t, void *),C_HIDE_FLAGS,*sprite,32);
    }
    return tex;
}

/* --- the page --------------------------------------------------------------------------------- */
enum { ROWS=5 };
static int page=1;            /* the details' page shown: 1 none, 2 the game's, 3 this one */
static void *owner;           /* the MusicResultDetailPartsMain page 3 was built in */
static void *title_parts;     /* the results' MusicResultTitlePartsMain */
static struct { uint32_t music; int difficulty, style; char title[128]; const JudgementNote *notes; size_t count; } run;
static unsigned char *graph_rgba;
static void *graph_tex, *graph_sprite, *white_tex, *white_sprite;
static void *graph_img, *graph_early, *graph_late, *graph_offset, *graph_empty;
static void *board_img, *board_empty, *track_img, *thumb_img;
static struct { void *rank, *name, *score, *damage, *mark; } rows[ROWS];
static float board_h=292.0f;
static int scroll;
static unsigned shown_revision;
static struct { void *button, *label; uint32_t handle; } swapped[8];
static int swapped_count;
static uint32_t held[40];     /* GC handles on owner and the objects above */
static int held_count;

/* Page 3's two windows shown or hidden (a destroyed one is passed over). */
static void show_page3(int on) {
    set_active(graph_img,on);
    set_active(board_img,on);
}
/* GC handles on page 3's objects, built just now. */
static void hold(void *object) {
    if (object && held_count<(int)(sizeof(held)/sizeof(*held))) held[held_count++]=api.gchandle_new(object,0);
}
static void hold_page3(void) {
    void *const kept[]={owner,graph_img,graph_early,graph_late,graph_offset,graph_empty,board_img,board_empty,track_img,thumb_img};
    for (size_t i=0;i<sizeof(kept)/sizeof(*kept);++i) hold(kept[i]);
    for (int i=0;i<ROWS;++i) { hold(rows[i].rank); hold(rows[i].name); hold(rows[i].score); hold(rows[i].damage); hold(rows[i].mark); }
}
/* Page 3 of another details: hidden where it is still there, then let go. */
static void forget(void) {
    show_page3(0);
    for (int i=0;i<held_count;++i) api.gchandle_free(held[i]);
    held_count=0;
    owner=NULL;
    graph_img=graph_early=graph_late=graph_offset=graph_empty=NULL;
    board_img=board_empty=track_img=thumb_img=NULL;
    memset(rows,0,sizeof(rows));
}

/* While page 2 shows, Triangle (HideDetail) plays DisplayDetail's sound: it opens page 3. */
static void restore_sounds(void) {
    for (int i=0;i<swapped_count;++i) {
        const size_t at=offset_of(swapped[i].button,"_submitSELabel");
        if (at) memcpy((char *)swapped[i].button+at,&swapped[i].label,8);
        api.gchandle_free(swapped[i].handle);
    }
    swapped_count=0;
}
static void open_sounds(void *detail) {
    restore_sounds();
    void *buttons=ref_at(detail,"_uiButtons"), *open=NULL;
    for (uint32_t i=0;i<length_of(buttons) && !open;++i)
        if (item(buttons,i) && int_at(item(buttons,i),"_value")==1) open=ref_at(item(buttons,i),"_submitSELabel");
    for (uint32_t i=0;open && i<length_of(buttons) && swapped_count<8;++i) {
        void *b=item(buttons,i);
        const size_t at=b && int_at(b,"_value")==2 ? offset_of(b,"_submitSELabel") : 0;
        if (!at) continue;
        swapped[swapped_count].button=b;
        swapped[swapped_count].label=(void *)load64((char *)b+at);
        swapped[swapped_count].handle=api.gchandle_new(swapped[swapped_count].label,0); /* only held here meanwhile */
        ++swapped_count;
        memcpy((char *)b+at,&open,8);
    }
}

/* The game's page 2 contents: the four character cards and the Rhythmia bonus list. */
static void show_game_details(void *detail, int on) {
    void *cards=ref_at(detail,"_statusDetailBehaviours");
    for (uint32_t i=0;i<length_of(cards) && i<4;++i) set_active(item(cards,i),on);
    set_active(ref_at(ref_at(detail,"_rhythpoDetailDisplay"),"_rhythpoBonusList"),on);
}
/* The clear mark beside the title's best score, which the rows copy. */
static void *mark_template(void) {
    void *best=ref_at(title_parts,"_bestPlayResultDisplay"), *m=ref_at(best,"_clearMarkBehaviour");
    if (alive(m)) return m;
    m=ref_at(ref_at(title_parts,"_currentPlayResultDisplay"),"_clearMarkBehaviour");
    return alive(m) ? m : NULL;
}
static void show_mark(void *mark, const char *badge) {
    if (!alive(mark)) return;
    const int index=runtime_results_badge(badge);
    const uint32_t marks=length_of(ref_at(mark,"_clearMarkData"));
    if (index<0 || !marks || marks>8) { set_active(mark,0); return; }
    const int32_t m=(uint32_t)index<marks ? index : (int32_t)marks-1;
    set_active(mark,1);
    CALL(void (ABI *)(void *, int32_t, void *),C_DISPLAY_MARK,mark,m);
    CALL(void (ABI *)(void *, int32_t, void *),C_SKIP_MARK,mark,m);
}

/* The board's rows from `scroll`, or what stands in for them. */
static void show_board(void) {
    TffBoardView view;
    runtime_tffscores_board_view(&view);
    shown_revision=view.revision;
    const int ours=run.music && view.music==run.music && view.difficulty==run.difficulty && view.style==run.style;
    const int count=ours && view.state==TFF_BOARD_READY ? view.count : 0;
    if (scroll>count-ROWS) scroll=count-ROWS;
    if (scroll<0) scroll=0;
    const char *message=!run.music ? "No TFFScores leaderboard for this play." :
                        !ours || view.state==TFF_BOARD_LOADING ? "Fetching leaderboard scores..." :
                        view.state==TFF_BOARD_ERROR ? view.problem : "No scores on TFFScores yet.";
    set_text(board_empty,count ? "" : message);
    set_active(board_empty,!count);
    TheatrhythmBoardRow got[ROWS];
    const int n=count ? runtime_tffscores_board_rows(scroll,got,ROWS) : 0;
    for (int i=0;i<ROWS;++i) {
        char rank[16]="", name[80]="", score[16]="", damage[16]="";
        static const Colour dim={0.42f,0.46f,0.54f,0.65f};
        Colour rank_colour=dim;
        if (i<n) {
            snprintf(rank,sizeof(rank),"#%d",got[i].rank);
            runtime_results_name(got[i].name,name,sizeof(name));
            snprintf(score,sizeof(score),"%u",got[i].score);
            snprintf(damage,sizeof(damage),"%u",got[i].damage);
            rank_colour=got[i].rank==1 ? (Colour){1.0f,0.85f,0.15f,1} : got[i].rank==2 ? (Colour){0.86f,0.88f,0.92f,1} :
                        got[i].rank==3 ? (Colour){0.85f,0.55f,0.25f,1} : (Colour){0.72f,0.76f,0.84f,1};
        } else if (count) {
            strcpy(rank,"-"); strcpy(name,"-"); strcpy(score,"-"); strcpy(damage,"-");
        }
        if (alive(rows[i].rank)) { set_colour(rows[i].rank,rank_colour); set_text(rows[i].rank,rank); }
        if (alive(rows[i].name)) { set_colour(rows[i].name,i<n ? (Colour){0.96f,0.97f,1,1} : dim); set_text(rows[i].name,name); }
        if (alive(rows[i].score)) { set_colour(rows[i].score,i<n ? (Colour){0.74f,0.91f,1,1} : dim); set_text(rows[i].score,score); }
        if (alive(rows[i].damage)) { set_colour(rows[i].damage,i<n ? (Colour){1,0.58f,0.38f,1} : dim); set_text(rows[i].damage,damage); }
        show_mark(rows[i].mark,i<n ? got[i].badge : NULL);
    }
    set_active(track_img,count>ROWS);
    if (count>ROWS && alive(thumb_img)) {
        float track=board_h-103.0f, thumb;
        if (track<40.0f) track=40.0f;
        thumb=track*(float)ROWS/(float)count;
        if (thumb<22.0f) thumb=22.0f;
        place_top_left(transform(thumb_img),0,(float)scroll/(float)(count-ROWS)*(track-thumb),4,thumb);
    }
}

/* The sum of local positions from `t` up to (not with) `top`. */
static Vec2 offset_in(void *t, void *top) {
    Vec2 sum={0,0};
    for (int depth=0;depth<6 && alive(t) && t!=top;++depth,t=parent(t)) {
        const Vec3 p=CALL(Vec3 (ABI *)(void *, void *),C_GET_LOCAL_POSITION,t);
        sum.x+=p.x; sum.y+=p.y;
    }
    return sum;
}
/* The frame in `root` or two levels below it closest to ideal_w x ideal_h within the bounds (not
 * `skip`, nor ours): its centre and size in root's space. */
static void find_frame(void *root, void *skip, float min_w, float max_w, float min_h, float max_h, float ideal_w,
                       float ideal_h, float *cx, float *cy, float *w, float *h) {
    void *best=NULL;
    const Rect rr=rect_of(root);
    Rect br=rr;
    float best_error=1e9f;
    /* root, its children and theirs */
    void *stack[1+32+32*24];
    int n=0;
    stack[n++]=root;
    const int32_t c1=CALL(int32_t (ABI *)(void *, void *),C_CHILD_COUNT,root);
    for (int32_t i=0;i<c1 && i<32;++i) {
        void *a=CALL(void *(ABI *)(void *, int32_t, void *),C_GET_CHILD,root,i);
        if (!alive(a) || a==skip || named_ours(a)) continue;
        stack[n++]=a;
        const int32_t c2=CALL(int32_t (ABI *)(void *, void *),C_CHILD_COUNT,a);
        for (int32_t j=0;j<c2 && j<24;++j) {
            void *b=CALL(void *(ABI *)(void *, int32_t, void *),C_GET_CHILD,a,j);
            if (alive(b) && b!=skip && !named_ours(b)) stack[n++]=b;
        }
    }
    for (int i=0;i<n;++i) {
        const Rect r=i ? rect_of(stack[i]) : rr;
        if (r.w<min_w || r.w>max_w || r.h<min_h || r.h>max_h) continue;
        const float error=(r.w>ideal_w ? r.w-ideal_w : ideal_w-r.w)+(r.h>ideal_h ? r.h-ideal_h : ideal_h-r.h);
        if (error<best_error) { best_error=error; best=stack[i]; br=r; }
    }
    if (best) {
        const Vec2 off=offset_in(best,root);
        *cx=off.x+br.x+br.w*0.5f; *cy=off.y+br.y+br.h*0.5f; *w=br.w; *h=br.h;
    } else {
        *cx=rr.x+rr.w*0.5f; *cy=rr.y+rr.h*0.5f;
        *w=rr.w>200.0f ? rr.w : ideal_w; *h=rr.h>150.0f ? rr.h : ideal_h;
    }
}

/* The timing graph in the Character Stats window, built once per results screen. */
static void build_graph(void *detail, void *image, void *text) {
    void *anim_t=transform(ref_at(detail,"_animation"));
    void *card=item(ref_at(detail,"_statusDetailBehaviours"),0);
    void *root=alive(card) ? transform(card) : NULL;
    for (int depth=0;depth<6 && alive(root);++depth) { /* up to the window right under the animation */
        void *up=parent(root);
        if (!alive(up) || up==anim_t) break;
        root=up;
    }
    if (!alive(root)) return;
    float cx, cy, fw, fh, w, h;
    find_frame(root,NULL,900,1150,280,420,1030,342,&cx,&cy,&fw,&fh);
    if (fh>356.0f) { /* the frame sprite's shadow and the footer: fit inside its border */
        w=fw-28.0f; h=332.0f; cx-=1.0f; cy=cy+fh*0.5f-12.5f-h*0.5f;
    } else {
        w=fw-12.0f; h=fh-12.0f;
    }
    printf("Results page: timing graph %.0f x %.0f in a %.0f x %.0f frame\n",w,h,fw,fh);
    graph_img=clone(image,root);
    if (!alive(graph_img)) return;
    name_object(graph_img,"TFFPage3_JudgementGraph");
    void *g=transform(graph_img);
    place_centred(g,cx,cy,w,h);
    CALL(void (ABI *)(void *, int32_t, void *),C_SET_IMAGE_TYPE,graph_img,0);
    CALL(void (ABI *)(void *, uint8_t, void *),C_PRESERVE_ASPECT,graph_img,0);
    set_colour(graph_img,(Colour){1,1,1,1});
    CALL(void (ABI *)(void *, uint8_t, void *),C_RAYCAST,graph_img,0);
    CALL(void (ABI *)(void *, void *, void *),C_SET_SPRITE,graph_img,graph_sprite);
    set_enabled(graph_img,1);
    const Colour early={1,0.36f,0.16f,1}, late={0.26f,0.66f,1,1}, axis={0.56f,0.64f,0.75f,0.9f};
    label(text,g,"TFFPage3_GraphTitle",16,6,340,26,18,3,0,(Colour){0.6f,0.82f,0.98f,1},"TIMING DEVIATION GRAPH");
    graph_early=label(text,g,"TFFPage3_GraphEarly",370,6,145,26,17,3,0,early,"EARLY: 0");
    graph_late=label(text,g,"TFFPage3_GraphLate",515,6,145,26,17,3,0,late,"LATE: 0");
    graph_offset=label(text,g,"TFFPage3_GraphOffset",660,6,w-676.0f,26,17,5,0,(Colour){0.92f,0.94f,0.98f,1},"OFFSET: +0.0 ms   DEV: 0.0 ms");
    const float sy=h/(float)RESULTS_GRAPH_H, plot=(float)RESULTS_GRAPH_H-12.0f-RESULTS_GRAPH_PLOT_Y0;
    const float mid=((float)RESULTS_GRAPH_PLOT_Y0+plot*0.5f)*sy, reach=(plot*0.5f-10.0f)*sy;
    label(text,g,"TFFPage3_AxisEarly",12,45*sy,62,20,15,3,0,early,"EARLY");
    label(text,g,"TFFPage3_AxisE66",14,mid-66.0f/120.0f*reach-9,60,18,12,3,0,axis,"-66ms");
    label(text,g,"TFFPage3_AxisE33",14,mid-33.0f/120.0f*reach-9,60,18,12,3,0,axis,"-33ms");
    label(text,g,"TFFPage3_Axis0",16,mid-10,58,20,13,3,0,(Colour){0.76f,0.84f,0.94f,1},"0 ms");
    label(text,g,"TFFPage3_AxisL33",14,mid+33.0f/120.0f*reach-9,60,18,12,3,0,axis,"+33ms");
    label(text,g,"TFFPage3_AxisL66",14,mid+66.0f/120.0f*reach-9,60,18,12,3,0,axis,"+66ms");
    label(text,g,"TFFPage3_AxisLate",12,((float)RESULTS_GRAPH_H-34.0f)*sy,62,20,15,3,0,late,"LATE");
    graph_empty=label(text,g,"TFFPage3_GraphEmpty",80,mid-14,w-100.0f,28,18,4,0,(Colour){0.62f,0.68f,0.78f,0.9f},
                      "No judgement data recorded");
}

/* The leaderboard in the Rhythmia window, built once per results screen. */
static void build_board(void *detail, void *image, void *text) {
    void *rhythpo=ref_at(detail,"_rhythpoDetailDisplay"), *bonus=ref_at(rhythpo,"_rhythpoBonusList");
    void *root=ref_at(rhythpo,"_detailRhythpo");
    if (!alive(root)) return;
    float cx, cy, fw, fh;
    find_frame(root,alive(bonus) ? transform(bonus) : NULL,540,740,240,360,632,304,&cx,&cy,&fw,&fh);
    const float w=fw-16.0f, h=fh-12.0f;
    board_h=h;
    printf("Results page: leaderboard %.0f x %.0f in a %.0f x %.0f frame\n",w,h,fw,fh);
    board_img=clone(image,root);
    if (!alive(board_img)) return;
    name_object(board_img,"TFFPage3_Leaderboard");
    void *b=transform(board_img);
    place_centred(b,cx,cy,w,h);
    set_enabled(board_img,0); /* a container: the window's own picture shows */
    const float x_rank=12, x_name=64, w_name=w*0.31f, x_score=x_name+w_name+6, x_mark=x_score+104, w_mark=76;
    const float x_damage=x_mark+w_mark+8;
    float w_damage=w-x_damage-14;
    if (w_damage<80.0f) w_damage=80.0f;
    const Colour gold={0.93f,0.78f,0.30f,1};
    label(text,b,"TFFPage3_HdrPlayer",x_name,64,w_name,22,15,3,0,gold,"PLAYER");
    label(text,b,"TFFPage3_HdrScore",x_score,64,100,22,15,3,0,gold,"SCORE");
    label(text,b,"TFFPage3_HdrBadge",x_mark,64,w_mark,22,15,4,0,gold,"BADGE");
    label(text,b,"TFFPage3_HdrDamage",x_damage,64,w_damage,22,15,3,0,gold,"DAMAGE");
    if (white_sprite) panel(image,b,white_sprite,10,89,w-20,1.5f,(Colour){0.32f,0.42f,0.56f,0.75f});
    void *mark=mark_template();
    const float y0=93.0f, row_h=(h-y0-6.0f)/ROWS;
    for (int i=0;i<ROWS;++i) {
        const float y=y0+(float)i*row_h;
        if (i%2 && white_sprite) panel(image,b,white_sprite,8,y+1,w-20,row_h-2,(Colour){0.14f,0.19f,0.28f,0.38f});
        rows[i].rank=label(text,b,"TFFPage3_RowRank",x_rank,y,50,row_h,17,3,0,(Colour){0.9f,0.9f,0.95f,1},"");
        rows[i].name=label(text,b,"TFFPage3_RowPlayer",x_name,y,w_name,row_h,17,3,1,(Colour){0.96f,0.97f,1,1},"");
        rows[i].score=label(text,b,"TFFPage3_RowScore",x_score,y,102,row_h,17,3,0,(Colour){0.74f,0.91f,1,1},"");
        rows[i].damage=label(text,b,"TFFPage3_RowDamage",x_damage,y,w_damage,row_h,17,3,0,(Colour){1,0.58f,0.38f,1},"");
        rows[i].mark=mark ? clone(mark,b) : NULL;
        if (alive(rows[i].mark)) { /* the game's clear mark at 0.23 of its size */
            void *t=transform(rows[i].mark);
            set_local_position(t,(Vec3){0,0,0});
            set_local_scale(t,(Vec3){0.23f,0.23f,1});
            set_vec2(C_ANCHOR_MIN,t,(Vec2){0,1});
            set_vec2(C_ANCHOR_MAX,t,(Vec2){0,1});
            set_vec2(C_PIVOT,t,(Vec2){0.5f,0.5f});
            set_vec2(C_ANCHORED_POSITION,t,(Vec2){x_mark+w_mark*0.5f,-(y+row_h*0.5f)});
            set_active(rows[i].mark,0);
        }
    }
    board_empty=label(text,b,"TFFPage3_LbEmpty",20,h*0.54f,w-40,28,17,4,0,(Colour){0.65f,0.72f,0.82f,0.9f},"");
    if (white_sprite) {
        track_img=panel(image,b,white_sprite,w-8,95,4,h-103,(Colour){0.18f,0.23f,0.32f,0.55f});
        if (track_img) thumb_img=panel(image,transform(track_img),white_sprite,0,0,4,36,(Colour){0.6f,0.76f,0.95f,0.9f});
    }
}

/* Page 3 in `detail`: built at its first showing on a results screen, the graph redrawn each time. */
static void show_page3_in(void *detail) {
    void *card=item(ref_at(detail,"_statusDetailBehaviours"),0);
    void *text=item(ref_at(card,"_statusTexts"),0);
    void *images=ref_at(item(ref_at(card,"_statusRanks"),0),"_rankImages"), *image=NULL, *like_tex=NULL;
    for (uint32_t i=0;i<length_of(images) && !like_tex;++i) {
        void *im=item(images,i);
        if (!alive(im)) continue;
        if (!image) image=im;
        void *sprite=CALL(void *(ABI *)(void *, void *),C_GET_SPRITE,im);
        void *tex=alive(sprite) ? CALL(void *(ABI *)(void *, void *),C_SPRITE_TEXTURE,sprite) : NULL;
        if (alive(tex)) like_tex=tex;
    }
    if (!alive(text) || !image || !like_tex) { puts("Results page: the details have no text or picture to copy"); return; }
    if (!graph_rgba) graph_rgba=runtime_low_alloc((size_t)RESULTS_GRAPH_W*RESULTS_GRAPH_H*4); /* the game reads it */
    if (!graph_rgba) return;
    runtime_results_graph(graph_rgba,run.notes,run.count);
    if (!alive(graph_tex) || !alive(graph_sprite)) {
        graph_tex=texture_new(like_tex,RESULTS_GRAPH_W,RESULTS_GRAPH_H,graph_rgba,&graph_sprite);
    } else {
        CALL(void (ABI *)(void *, const void *, int32_t, void *),C_LOAD_RAW,graph_tex,graph_rgba,RESULTS_GRAPH_W*RESULTS_GRAPH_H*4);
        CALL(void (ABI *)(void *, uint8_t, uint8_t, void *),C_APPLY,graph_tex,0,0);
    }
    if (!alive(white_tex) || !alive(white_sprite)) {
        static unsigned char white[4*4*4];
        memset(white,255,sizeof(white));
        unsigned char *low=runtime_low_alloc(sizeof(white));
        if (low) { memcpy(low,white,sizeof(white)); white_tex=texture_new(like_tex,4,4,low,&white_sprite); }
    }
    if (owner!=detail || !alive(graph_img) || !alive(board_img)) {
        forget();
        owner=detail;
        build_graph(detail,image,text);
        build_board(detail,image,text);
        hold_page3();
    }
    if (alive(graph_img)) { /* the texture changed in place: the image takes it again */
        CALL(void (ABI *)(void *, void *, void *),C_SET_SPRITE,graph_img,NULL);
        CALL(void (ABI *)(void *, void *, void *),C_SET_SPRITE,graph_img,graph_sprite);
    }
    JudgementSummary s;
    runtime_judgements_summary(run.notes,run.count,&s);
    char early[32], late[32], offset[64];
    snprintf(early,sizeof(early),"EARLY: %u",s.early);
    snprintf(late,sizeof(late),"LATE: %u",s.late);
    snprintf(offset,sizeof(offset),"OFFSET: %+.1f ms   DEV: %.1f ms",s.mean_ms,s.deviation_ms);
    set_text(graph_early,early);
    set_text(graph_late,late);
    set_text(graph_offset,offset);
    set_active(graph_empty,!s.timed);
    show_page3(1);
    show_board();
}

/* The details' in-animation (its static inAnimation, the game's ContentDetail_In), played again. */
static void slide_in(void *detail) {
    void *anim=ref_at(detail,"_animation");
    void *field=alive(anim) ? field_named(klass_of(detail),"inAnimation") : NULL;
    void *element=field ? api.class_from_type(api.field_type(field)) : NULL;
    unsigned char *infos=element ? api.array_new(element,1) : NULL;
    if (!infos) return;
    api.static_value(field,infos+0x20);
    CALL(void (ABI *)(void *, void *, void *),C_PLAY,anim,infos);
}

static ABI int detail_action(HookRegs *r) {
    void *detail=(void *)r->rdi, *button=(void *)r->rsi;
    if (!detail || !button || !ready()) return 0;
    const int32_t value=int_at(button,"_value");
    if (value==1) { /* DisplayDetail: page 2 */
        page=2;
        open_sounds(detail);
        show_page3(0);
        show_game_details(detail,1);
        return 0;
    }
    if (value==2 && page==2) { /* Triangle on page 2: page 3 */
        page=3;
        restore_sounds();
        scroll=0;
        runtime_tffscores_board_song(run.music,run.difficulty,run.style,run.title);
        printf("Results page: page 3 (song %u)\n",run.music);
        fflush(stdout);
        show_game_details(detail,0);
        show_page3_in(detail);
        slide_in(detail);
        CALL(void (ABI *)(void *, void *),C_END_ACTION,button);
        r->rax=r->rdx_out=0;
        return 1;
    }
    if (value==2 && page==3) { page=1; return 0; } /* the game slides page 3 out */
    if ((value==4 || value==5) && page==3) { /* Up, Down: scroll the leaderboard */
        scroll+=value==4 ? -1 : 1;
        show_board();
        CALL(void (ABI *)(void *, void *),C_END_ACTION,button);
        r->rax=r->rdx_out=0;
        return 1;
    }
    if (value==0) { page=1; restore_sounds(); }
    return 0;
}

static ABI int detail_init(HookRegs *r) {
    if (!ready()) return 0;
    restore_sounds();
    show_page3(0);
    if ((void *)r->rdi!=owner) forget();
    page=1;
    return 0;
}

static ABI int title_init(HookRegs *r) { title_parts=(void *)r->rdi; return 0; }

static ABI int scene_update(HookRegs *r) {
    (void)r;
    if (page!=3 || !owner) return 0; /* page 3 opens only with the API there */
    TffBoardView view;
    runtime_tffscores_board_view(&view);
    if (view.revision!=shown_revision) show_board();
    return 0;
}

static ABI int leave(HookRegs *r) {
    (void)r;
    if (!ready()) return 0;
    restore_sounds();
    show_page3(0);
    title_parts=NULL;
    page=1;
    return 0;
}

void runtime_results_page_run(uint32_t music, int difficulty, int style, const char *title, const JudgementNote *notes, size_t count) {
    run.music=music; run.difficulty=difficulty; run.style=style;
    snprintf(run.title,sizeof(run.title),"%s",title ? title : "");
    run.notes=music ? notes : NULL;
    run.count=music ? count : 0;
}

int runtime_results_page_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    module=image+module_base;
    static const GameHook hooks[]={{H_DETAIL_ACTION,detail_action,0},{H_DETAIL_INIT,detail_init,0},
        {H_TITLE_INIT,title_init,0},{H_SCENE_UPDATE,scene_update,0},{H_LEAVE,leave,0}};
    if (runtime_game_code_find(sites,SITES,code_at,"Results page")) {
        puts("Results page: off in this game version");
        return -1;
    }
    unsigned char *p=stubs;
    if (runtime_hooks_install_sites(module,code_at,hooks,sizeof(hooks)/sizeof(*hooks),&p,stubs+size)) {
        puts("Results page: off (no room for the hook stubs, runner bug)");
        return -1;
    }
    puts("Results page: on (Triangle on the results' details: TFFScores leaderboard and timing graph)");
    return 0;
}
