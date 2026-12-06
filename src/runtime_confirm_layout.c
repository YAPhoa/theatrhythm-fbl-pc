/* settings.ini switch_confirm_swap (on by default; Options > Cheats > Switch A/B swap changes it
 * while the game runs): a Nintendo pad confirms with A, its right button (the game's Circle), and
 * goes back with B, its bottom one (Cross), as on a Switch, while it is the device last used. Other
 * pads and the keyboard keep the bottom button / Space to confirm. Adapted from limen123's
 * theatrhythm-fbl-pc-tffscores-integration fork (runtime_confirm_layout.c).
 *
 * The game reads its layout once, from the system's enter button (runtime_services.c's parameter
 * 1000, which is what menu_confirm_swap=1 changes for every device). To change it while the game
 * runs, Game.Device.GameInput::SetDecideButtonType(type) with 1 sets InputImplementBase's
 * _padAssignType (+0x18) to 1 (Circle confirms), with 0 to 2 (Cross confirms), and rebuilds every
 * pad's key table and submit/cancel aliases. InputImplementBase::Update, which runs every frame,
 * enters through a stub that first calls sync(): when _padAssignType is not the layout the device
 * last used wants (runtime_pad_device_last), it calls SetDecideButtonType. The save is not written.
 *
 * Prompts already on screen keep the layout they were drawn with until the next screen. runtime_pad.c
 * holds Cross and Circle back while the game's layout is not yet the one wanted
 * (runtime_confirm_layout_settled), so the press that switches devices is never read in the other
 * one. Installed with menu_confirm_swap off (which swaps every device already), whatever
 * switch_confirm_swap says, so the setting can change later; the sites are found by name and bytes (runtime_game_code.c): another game version keeps
 * the layout it starts with. */
#include "runtime.h"
#include "gpu/theatrhythm_gpu.h"
#include <stdio.h>
#include <string.h>

enum { UPDATE, SET_DECIDE, SITES };
static const GameSite sites[SITES]={
    {"Gummi.Device.InputImplementBase::Update",0,0,0,{
        "55 48 89 e5 41 57 41 56 41 54 53 | 48 8b 07 48 89 fb 48 8b b0 e0 01 00 00 ff 90 d8 01 00 00"}},
    {"Game.Device.GameInput::SetDecideButtonType",0,0,0,{
        "55 48 89 e5 41 56 53 80 3d ?? ?? ?? ?? 00 89 fb 75 2b 48 8d 3d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8d 3d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8d 3d ?? ?? ?? ?? e8 ?? ?? ?? ?? c6 05 ?? ?? ?? ?? 01"}},
};
enum { PAD_ASSIGN_TYPE=0x18, CIRCLE_CONFIRMS=1, CROSS_CONFIRMS=2 };
static GameCode at[SITES];
static unsigned char *module;
static int installed;
static int applied=-1; /* the layout the game has: 1 Circle confirms, 0 Cross confirms, -1 unknown yet */

static int wanted(void) { return theatrhythm_gpu_switch_confirm_swap() && runtime_pad_device_last()==BUTTON_ICONS_SWITCH; }

/* InputImplementBase::Update(this), at the entry: give the game the layout the device wants. */
static ABI void sync(unsigned char *input) {
    if (!input) return;
    int32_t type; memcpy(&type,input+PAD_ASSIGN_TYPE,4);
    const int want=wanted();
    if (type!=(want ? CIRCLE_CONFIRMS : CROSS_CONFIRMS)) {
        ((void (ABI *)(int32_t, void *))(void *)(module+at[SET_DECIDE].offset))(want,NULL);
        int32_t now; memcpy(&now,input+PAD_ASSIGN_TYPE,4);
        static int reported[2];
        if (!reported[want]) {
            reported[want]=1;
            printf("Confirm layout: %s confirms (pad assign type %d -> %d)\n",want ? "Circle" : "Cross",type,now);
        }
        type=now;
    }
    __atomic_store_n(&applied,type==CIRCLE_CONFIRMS ? 1 : type==CROSS_CONFIRMS ? 0 : -1,__ATOMIC_RELEASE);
}

/* 1 while the game confirms with Circle (Cross is the way back). */
int runtime_confirm_layout_swapped(void) {
    if (!installed) return theatrhythm_gpu_menu_confirm_swap() ? 1 : 0;
    return __atomic_load_n(&applied,__ATOMIC_ACQUIRE)==1;
}
/* 0 while the game's layout is not yet the one the device last used wants. */
int runtime_confirm_layout_settled(void) {
    return !installed || __atomic_load_n(&applied,__ATOMIC_ACQUIRE)==wanted();
}

int runtime_confirm_layout_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    module=image+module_base;
    if (runtime_game_code_find(sites,SITES,at,"Confirm layout") || size<64) {
        puts("Confirm layout: a Nintendo pad confirms with its bottom button, as other pads");
        return -1;
    }
    unsigned char *site=module+at[UPDATE].offset;
    code_call_stub(stubs,sync,site,at[UPDATE].moved);
    code_redirect(site,stubs,at[UPDATE].moved);
    installed=1;
    printf("Confirm layout: a Nintendo pad confirms with %s (switch_confirm_swap=%d; Options > Cheats changes it)\n",
           theatrhythm_gpu_switch_confirm_swap() ? "A" : "its bottom button",theatrhythm_gpu_switch_confirm_swap());
    return 0;
}
