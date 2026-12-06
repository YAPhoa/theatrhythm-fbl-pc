/* Scrolling lists at any frame rate. Gummi.Scene.UI.UIList::Update eases the scroll position toward
 * its target each frame, pos += (target - pos) * min(speed * Time.deltaTime, 1), and stops scrolling
 * (Scrolling false) once |pos - target| < 0.001. At high frame rates a step can fall below half a
 * float step of pos, so pos stalls short of the target and code waiting on Scrolling (Series Quest's
 * select) waits for ever. The easing jumps to a stub that sets pos to the target when a non-zero step
 * no longer moves it. The site is found by name and bytes (runtime_game_code.c): a game version
 * without that code keeps its own. */
#include "runtime.h"
#include <stdio.h>
#include <string.h>

/* UIList::Update: vsubss xmm1,xmm1,xmm2 (target - pos); vmulss xmm0,xmm1,xmm0 (* the clamped
 * speed * dt); vaddss xmm0,xmm2,xmm0 (+ pos); call set_ScrollPosition; then vmovss xmm1,[rbx+0x98]
 * (pos) and xmm0,[rbx+0x9c] (target) for the end check: rbx is the list. */
enum { EASE_SITE, SITES };
static const GameSite sites[SITES]={
    {"Gummi.Scene.UI.UIList::Update", 1, 0, 0,
     {"c5 f2 5c ca c5 f2 59 c0 c5 ea 58 c0 e8 ?? ?? ?? ?? c5 fa 10 45 f4 48 89 df e8 ?? ?? ?? ?? "
      "c5 fa 10 8b 98 00 00 00 c5 fa 10 83 9c 00 00 00"}},
};
#define EASE_SITE_LENGTH 12

int runtime_list_scroll_install(unsigned char *image, uint64_t module_base, unsigned char *stubs, size_t size) {
    unsigned char *module=image+module_base;
    GameCode at[SITES];
    if (runtime_game_code_find(sites,SITES,at,"List scroll") || size<64) {
        printf("List scroll: a list scroll can stop short of its item above 60 fps\n");
        return -1;
    }
    unsigned char *site=module+at[EASE_SITE].offset, *p=stubs;
    p=code_emit(p,(const unsigned char[]){0xc5,0xf2,0x5c,0xca},4);                 /* vsubss xmm1,xmm1,xmm2: target - pos */
    p=code_emit(p,(const unsigned char[]){0xc5,0xf2,0x59,0xc0},4);                 /* vmulss xmm0,xmm1,xmm0: the step */
    p=code_emit(p,(const unsigned char[]){0xc5,0xea,0x58,0xd8},4);                 /* vaddss xmm3,xmm2,xmm0: pos + step */
    p=code_emit(p,(const unsigned char[]){0xc5,0xf8,0x2e,0xda, 0x75,0x14, 0x7a,0x12},8); /* vucomiss xmm3,xmm2; jne/jp done: it moved */
    p=code_emit(p,(const unsigned char[]){0xc5,0xf0,0x57,0xc9, 0xc5,0xf8,0x2e,0xc1, 0x74,0x08},10); /* vxorps xmm1; vucomiss xmm0,xmm1; je done: no step */
    p=code_emit(p,(const unsigned char[]){0xc5,0xfa,0x10,0x9b,0x9c,0x00,0x00,0x00},8); /* vmovss xmm3,[rbx+0x9c]: the target */
    p=code_emit(p,(const unsigned char[]){0xc5,0xf8,0x28,0xc3},4);                 /* done: vmovaps xmm0,xmm3 */
    p=code_jump(p,site+EASE_SITE_LENGTH);                                     /* the call to set_ScrollPosition */
    if ((size_t)(p-stubs)>size) return -1;
    code_redirect(site,stubs,EASE_SITE_LENGTH);
    printf("List scroll: a list scroll ends on its item at any frame rate\n");
    return 0;
}
