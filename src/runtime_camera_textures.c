/* Screen-sized camera textures at the render resolution. The results' party (MusicResultParty) is
 * drawn by its ModelCamera into Common_RenderTexture, a RenderTexture asset of 1920x1080, and shown
 * in four RawImages of 480x1080 that each take a quarter of it; the main menu's and Series Quest's
 * floor reflections render into the same asset. With render_resolution=4k the rest of the frame is
 * 3840x2160, so those characters came out at half the resolution of everything around them.
 *
 * Every such camera carries Gummi.Graphics.FixCameraAspect, whose OnEnable is empty (a ret) and
 * runs when the scene comes up, before the camera first draws. Its hook takes the camera
 * (FixCameraAspect._camera, by name through the IL2CPP API) and, when Camera.targetTexture is
 * 1920x1080, releases it and sets 3840x2160: Unity creates it again at that size when the camera
 * next draws into it. The asset is shared, so the reflections follow too, and RawImage uvRects are
 * fractions of the texture, so the layout is unchanged. Installed with render_resolution=4k only;
 * sites are found by name and bytes (runtime_game_code.c), and a version without them keeps
 * 1920x1080. */
#include "runtime.h"
#include <stdio.h>

enum { H_ENABLE, C_TARGET_TEXTURE, C_WIDTH, C_HEIGHT, C_SET_WIDTH, C_SET_HEIGHT, C_RELEASE, C_ALIVE, SITES };
static const GameSite sites[SITES]={
    /* OnEnable(this): ret, then the 15-byte nop that pads it to 16 */
    {"Gummi.Graphics.FixCameraAspect::OnEnable", 0, 0, 0, {"c3 66 66 66 66 | 66 66 2e 0f 1f 84 00 00 00 00 00"}},
    {"UnityEngine.Camera::get_targetTexture", 0, 0, 0, {""}},
    {"UnityEngine.RenderTexture::get_width", 0, 0, 0, {""}},
    {"UnityEngine.RenderTexture::get_height", 0, 0, 0, {""}},
    {"UnityEngine.RenderTexture::set_width", 0, 0, 0, {""}},
    {"UnityEngine.RenderTexture::set_height", 0, 0, 0, {""}},
    {"UnityEngine.RenderTexture::Release", 0, 0, 0, {""}},
    {"UnityEngine.Object::op_Implicit", 0, 0, 0, {""}},
};
enum { GAME_W=1920, GAME_H=1080, SCALE=2 };
static unsigned char *module;
static GameCode code_at[SITES];
#define CALL(type, site, ...) ((type)(void *)(module+code_at[site].offset))(__VA_ARGS__, NULL)
typedef void *(ABI *ObjectFn)(void *self, const void *method);
typedef int32_t (ABI *IntFn)(void *self, const void *method);
typedef void (ABI *SetIntFn)(void *self, int32_t value, const void *method);
typedef uint8_t (ABI *BoolFn)(void *self, const void *method);
typedef void (ABI *VoidFn)(void *self, const void *method);

/* FixCameraAspect._camera's offset, from the object's class on the first call (the module's
 * exports are registered after the hooks go in): 0 when the API or field is missing (logged). */
static size_t camera_field(void *self) {
    static size_t offset;
    static int state; /* 0 not looked up, 1 found, -1 not */
    if (state) return state>0 ? offset : 0;
    void *(ABI *field_from_name)(void *klass, const char *name)=runtime_module_export("Il2CppUserAssemblies.prx","il2cpp_class_get_field_from_name");
    size_t (ABI *field_offset)(void *field)=runtime_module_export("Il2CppUserAssemblies.prx","il2cpp_field_get_offset");
    void *field=field_from_name && field_offset ? field_from_name(*(void **)self,"_camera") : NULL;
    offset=field ? field_offset(field) : 0;
    state=offset ? 1 : -1;
    if (state<0) puts("Camera textures: off (FixCameraAspect._camera not found)");
    return offset;
}

/* FixCameraAspect::OnEnable(this): its camera's 1920x1080 target texture becomes 3840x2160. */
static ABI int camera_enabled(HookRegs *r) {
    void *self=(void *)(uintptr_t)r->rdi;
    const size_t at=self ? camera_field(self) : 0;
    void *camera=at ? *(void **)((unsigned char *)self+at) : NULL;
    if (!camera || !CALL(BoolFn,C_ALIVE,camera)) return 0;
    void *texture=CALL(ObjectFn,C_TARGET_TEXTURE,camera);
    if (!texture || !CALL(BoolFn,C_ALIVE,texture) ||
        CALL(IntFn,C_WIDTH,texture)!=GAME_W || CALL(IntFn,C_HEIGHT,texture)!=GAME_H) return 0;
    CALL(VoidFn,C_RELEASE,texture); /* the size of a created texture cannot change */
    CALL(SetIntFn,C_SET_WIDTH,texture,GAME_W*SCALE);
    CALL(SetIntFn,C_SET_HEIGHT,texture,GAME_H*SCALE);
    static int logged;
    if (!logged) { logged=1; printf("Camera textures: a %dx%d camera texture renders at %dx%d\n",GAME_W,GAME_H,GAME_W*SCALE,GAME_H*SCALE); }
    return 0;
}

int runtime_camera_textures_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    module=image+module_base;
    if (runtime_game_code_find(sites,SITES,code_at,"Camera textures")) {
        puts("Camera textures: off, the results' characters render at 1920x1080");
        return -1;
    }
    const GameHook hooks[]={{H_ENABLE,camera_enabled,0}};
    unsigned char *p=stubs;
    if (runtime_hooks_install_sites(module,code_at,hooks,1,&p,stubs+size)) {
        puts("Camera textures: off (no room for the hook stub, runner bug)");
        return -1;
    }
    puts("Camera textures: screen-sized camera textures render at 3840x2160");
    return 0;
}
