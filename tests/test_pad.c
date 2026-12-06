/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Pad mapping: the default keyboard layout, key_map/pad_map parsing and the mouse sources. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/runtime_pad.c"

int theatrhythm_gpu_overlay_captures_input(void) { return 0; }
int theatrhythm_gpu_vibration_percent(void) { return 100; }
const char *theatrhythm_pad_map(int keyboard) { (void)keyboard; return ""; }
int theatrhythm_numpad_diagonals(void) { return 1; }
void runtime_button_icons_input(int set) { (void)set; }
static int layout_swapped, layout_settled=1;
int runtime_confirm_layout_swapped(void) { return layout_swapped; }
int runtime_confirm_layout_settled(void) { return layout_settled; }
void runtime_tffscores_buttons(int down) { (void)down; }
static int prompt_open;
int runtime_exit_prompt_open(void) { return prompt_open; }
static int escape_ready, escape_asks;
int runtime_exit_prompt_escape_ready(void) { return escape_ready; }
void runtime_exit_prompt_escape(void) { ++escape_asks; }
static int song_ready;
int runtime_exit_prompt_song_ready(void) { return song_ready; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

static bool keys[SDL_SCANCODE_COUNT];

/* The keyboard's contribution to a neutral pad with the keys in `held` down. */
static PadData press(const SDL_Scancode *held, size_t count, uint32_t mouse) {
    memset(keys,0,sizeof(keys));
    for (size_t i=0;i<count;++i) keys[held[i]]=true;
    PadData d;
    memset(&d,0,sizeof(d));
    d.left_x=d.left_y=d.right_x=d.right_y=128;
    bool escape;
    sample_keyboard(&d,keys,mouse,&escape);
    return d;
}
static PadData press1(SDL_Scancode key) { return press(&key,1,0); }

static size_t sources_of(const ButtonMap *map, uint32_t ps) {
    size_t n=0;
    for (size_t i=0;i<map->count;++i) n+=map->entries[i].ps==ps;
    return n;
}

static void test_default_keyboard(void) {
    assert(press1(SDL_SCANCODE_SPACE).buttons==BTN_CROSS);
    assert(press1(SDL_SCANCODE_RETURN).buttons==BTN_CROSS);
    assert(press1(SDL_SCANCODE_ESCAPE).buttons==BTN_CIRCLE);
    assert(press1(SDL_SCANCODE_F).buttons==BTN_SQUARE);
    assert(press1(SDL_SCANCODE_H).buttons==BTN_TRIANGLE);
    assert(press1(SDL_SCANCODE_Q).buttons==BTN_L1 && press1(SDL_SCANCODE_O).buttons==BTN_R1);
    assert(press1(SDL_SCANCODE_UP).buttons==BTN_UP && press1(SDL_SCANCODE_RIGHT).buttons==BTN_RIGHT);
    assert(press1(SDL_SCANCODE_TAB).buttons==BTN_OPTIONS);
    assert(press1(SDL_SCANCODE_T).buttons==CLICK); /* play_click turns it into a touch */
    PadData d=press1(SDL_SCANCODE_E);
    assert(d.buttons==BTN_L2 && d.l2==255);
    /* Sticks: no button bits, full tilt, both sticks at once (dual slides). */
    const SDL_Scancode slide[]={SDL_SCANCODE_W,SDL_SCANCODE_D,SDL_SCANCODE_J};
    d=press(slide,3,0);
    assert(d.buttons==0);
    assert(d.left_y==0 && d.left_x==255 && d.right_x==0 && d.right_y==128);
    /* The numpad is the right stick: 8 4 6 2, and its corners the diagonals. */
    d=press1(SDL_SCANCODE_KP_8);
    assert(d.buttons==0 && d.right_x==128 && d.right_y==0);
    d=press1(SDL_SCANCODE_KP_3);
    assert(d.buttons==0 && d.right_x==255 && d.right_y==255);
    d=press1(SDL_SCANCODE_KP_7);
    assert(d.right_x==0 && d.right_y==0 && d.left_x==128 && d.left_y==128);
    /* numpad_diagonals=0: the corners do nothing, 8 4 6 2 stay. */
    const ButtonMap saved=key_map;
    drop_numpad_corners(&key_map);
    d=press1(SDL_SCANCODE_KP_7);
    assert(d.buttons==0 && d.right_x==128 && d.right_y==128);
    assert(press1(SDL_SCANCODE_KP_4).right_x==0);
    key_map=saved;
    /* Two taps at once (dual triggers) from either hand. */
    const SDL_Scancode taps[]={SDL_SCANCODE_F,SDL_SCANCODE_H};
    assert(press(taps,2,0).buttons==(BTN_SQUARE|BTN_TRIANGLE));
    assert(press(NULL,0,SDL_BUTTON_LMASK).buttons==0); /* no mouse source by default */
}

static void test_key_map(void) {
    const ButtonMap saved=key_map;
    /* The first mention replaces the defaults, the next ones add; mouse buttons are sources. */
    assert(apply_button_map(&key_map,"cross=J, cross=Mouse Left ,square=Left Shift",true)==3);
    assert(sources_of(&key_map,BTN_CROSS)==2 && sources_of(&key_map,BTN_SQUARE)==1);
    assert(press1(SDL_SCANCODE_SPACE).buttons==0);
    assert(press1(SDL_SCANCODE_J).buttons==BTN_CROSS && press1(SDL_SCANCODE_J).right_x==0);
    assert(press(NULL,0,SDL_BUTTON_LMASK).buttons==BTN_CROSS);
    assert(press(NULL,0,SDL_BUTTON_RMASK).buttons==0);
    assert(press1(SDL_SCANCODE_LSHIFT).buttons==BTN_SQUARE && press1(SDL_SCANCODE_F).buttons==0);
    /* None empties a button; bad entries leave the defaults alone; stick directions map. */
    assert(apply_button_map(&key_map,"options=None,bogus=Q,circle=NotAKey,touchpad,rstick_up=Up",true)==2);
    assert(sources_of(&key_map,BTN_OPTIONS)==0 && sources_of(&key_map,BTN_CIRCLE)==3);
    assert(press1(SDL_SCANCODE_UP).right_y==0);
    PadData d=press1(SDL_SCANCODE_KP_7); /* rstick_up taken off the numpad: 7 keeps its left half */
    assert(d.right_y==128 && d.right_x==0);
    assert(apply_button_map(&key_map,"l1=Comma,r1=Equals",true)==2);
    assert(press1(SDL_SCANCODE_COMMA).buttons==BTN_L1 && press1(SDL_SCANCODE_EQUALS).buttons==BTN_R1);
    key_map=saved;
}

static void test_pad_map(void) {
    const ButtonMap saved=pad_map;
    assert(apply_button_map(&pad_map,"cross=b,circle=a,lstick_up=dpup",false)==2);
    assert(sources_of(&pad_map,BTN_CROSS)==1 && sources_of(&pad_map,BTN_CIRCLE)==1);
    for (size_t i=0;i<pad_map.count;++i) {
        if (pad_map.entries[i].ps==BTN_CROSS) assert(pad_map.entries[i].source==SDL_GAMEPAD_BUTTON_EAST);
        if (pad_map.entries[i].ps==BTN_CIRCLE) assert(pad_map.entries[i].source==SDL_GAMEPAD_BUTTON_SOUTH);
    }
    assert(sources_of(&pad_map,CLICK)==1); /* Back/View: misc1 is a DualSense's mute button */
    pad_map=saved;
}

/* While the exit prompt is open, Options (or Circle) plays Left, then Cross (No); the key stays
 * hidden until released, also after the window closed. Outside the prompt it passes as it is. */
static void test_exit_prompt_no(void) {
    PadData d;
    host_sample=(PadData){.connected=1,.connected_count=1,.buttons=BTN_OPTIONS|BTN_UP};
    sample(&d);
    assert(d.buttons==(BTN_OPTIONS|BTN_UP));
    prompt_open=1;
    sample(&d);
    assert(d.buttons==BTN_LEFT);
    SDL_Delay(120); sample(&d);
    assert(d.buttons==0);
    SDL_Delay(80); sample(&d);
    assert(d.buttons==BTN_CROSS);
    prompt_open=0; /* the window took the Cross */
    sample(&d);
    assert(d.buttons==BTN_UP); /* Options still held: hidden; Up goes on */
    host_sample.buttons=BTN_UP|BTN_CROSS;
    sample(&d);
    assert(d.buttons==BTN_UP); /* a Cross held then too, until all are released */
    host_sample.buttons=BTN_UP;
    sample(&d);
    assert(d.buttons==BTN_UP);
    host_sample.buttons=BTN_CIRCLE; /* Circle outside the prompt is Circle */
    sample(&d);
    assert(d.buttons==BTN_CIRCLE);
    host_sample=(PadData){0};
    sample(&d);
    /* menu_confirm_swap on a gamepad: Cross is the way back and answers No, with Circle as confirm;
     * Circle (confirm) goes to the window as it is. */
    layout_swapped=1;
    host_sample=(PadData){.connected=1,.connected_count=1,.buttons=BTN_CIRCLE};
    prompt_open=1;
    sample(&d);
    assert(d.buttons==BTN_CIRCLE);
    host_sample.buttons=BTN_CROSS|BTN_UP;
    sample(&d);
    assert(d.buttons==BTN_LEFT);
    SDL_Delay(120); sample(&d);
    assert(d.buttons==0);
    SDL_Delay(80); sample(&d);
    assert(d.buttons==BTN_CIRCLE);
    layout_swapped=0; /* the layout changing meanwhile does not change what is hidden */
    prompt_open=0;
    sample(&d);
    assert(d.buttons==BTN_UP);
    host_sample.buttons=BTN_UP;
    sample(&d);
    assert(d.buttons==BTN_UP);
    host_sample=(PadData){0};
    sample(&d);
}

/* The confirm layout follows the device last used (a Nintendo pad confirms with A); while the game's
 * layout is not yet that one, Cross and Circle wait (other buttons go on). */
static void test_confirm_layout(void) {
    assert(runtime_pad_device_last()==-1);
    used(BUTTON_ICONS_SWITCH);
    assert(runtime_pad_device_last()==BUTTON_ICONS_SWITCH);
    used(BUTTON_ICONS_KEYBOARD);
    assert(runtime_pad_device_last()==BUTTON_ICONS_KEYBOARD);
    used(BUTTON_ICONS_XBOX);
    assert(runtime_pad_device_last()==BUTTON_ICONS_XBOX);
    PadData d;
    host_sample=(PadData){.connected=1,.connected_count=1,.buttons=BTN_CIRCLE|BTN_CROSS|BTN_UP};
    layout_settled=0;
    sample(&d);
    assert(d.buttons==BTN_UP);
    layout_settled=1;
    sample(&d);
    assert(d.buttons==(BTN_CIRCLE|BTN_CROSS|BTN_UP)); /* still held: now a press in the right layout */
    host_sample=(PadData){0};
}

/* Escape alone on the main menu asks "Exit the game?" once per press, its Circle hidden until let go;
 * the next press is the prompt's No. A gamepad's Circle, another Circle key, or Escape anywhere
 * else stay Circle. */
static void test_escape_exit(void) {
    bool escape;
    PadData k;
    memset(keys,0,sizeof(keys)); keys[SDL_SCANCODE_ESCAPE]=true;
    memset(&k,0,sizeof(k)); sample_keyboard(&k,keys,0,&escape);
    assert(k.buttons==BTN_CIRCLE && escape);
    keys[SDL_SCANCODE_BACKSPACE]=true; /* another key gives Circle too */
    sample_keyboard(&k,keys,0,&escape);
    assert(!escape);
    keys[SDL_SCANCODE_ESCAPE]=false;
    sample_keyboard(&k,keys,0,&escape);
    assert(!escape);
    /* A pad's B or Start that Steam Input also types as Escape is the pad's own press */
    assert(escape_alone(true,0) && escape_alone(true,BTN_CROSS));
    assert(!escape_alone(true,BTN_CIRCLE) && !escape_alone(true,BTN_OPTIONS) && !escape_alone(false,0));

    PadData d;
    escape_ready=1;
    host_sample=(PadData){.connected=1,.connected_count=1,.buttons=BTN_CIRCLE};
    host_escape=false; /* a gamepad's Circle (or Backspace) on the main menu: Circle */
    sample(&d);
    assert(d.buttons==BTN_CIRCLE && !escape_asks);
    host_sample.buttons=0; sample(&d);
    host_escape=true; host_sample.buttons=BTN_CIRCLE; /* Escape: asks, Circle hidden */
    sample(&d);
    assert(d.buttons==0 && escape_asks==1);
    escape_ready=0; prompt_open=1; /* the prompt opened while Escape is still held */
    sample(&d);
    assert(d.buttons==0 && escape_asks==1);
    host_escape=false; host_sample.buttons=0; /* let go */
    sample(&d);
    assert(d.buttons==0);
    host_escape=true; host_sample.buttons=BTN_CIRCLE; /* the next press answers No */
    sample(&d);
    assert(d.buttons==BTN_LEFT && escape_asks==1);
    SDL_Delay(400); prompt_open=0; escape_ready=1; /* No closed it; Escape still held */
    sample(&d);
    assert(d.buttons==0 && escape_asks==1);
    host_escape=false; host_sample.buttons=0;
    sample(&d);
    escape_ready=0; host_escape=true; host_sample.buttons=BTN_CIRCLE; /* elsewhere: Circle */
    sample(&d);
    assert(d.buttons==BTN_CIRCLE && escape_asks==1);
    host_escape=false; host_sample=(PadData){0};
    sample(&d);
}

/* A gamepad's View on the main menu asks too, its touchpad click hidden until let go; its next
 * press while the prompt is open answers No. Elsewhere it clicks the touchpad. */
static void test_view_exit(void) {
    PadData d;
    const int asks=escape_asks;
    host_sample=(PadData){.connected=1,.connected_count=1};
    escape_ready=0; host_view=true; host_sample.buttons=CLICK; /* elsewhere: a click */
    sample(&d);
    assert(d.touch_count==1 && escape_asks==asks);
    host_view=false; host_sample.buttons=0;
    sample(&d); SDL_Delay(300); sample(&d);
    assert(d.touch_count==0 && !(d.buttons & BTN_TOUCHPAD));
    escape_ready=1; host_view=true; host_sample.buttons=CLICK; /* main menu: asks, no click */
    sample(&d);
    assert(escape_asks==asks+1 && d.touch_count==0 && d.buttons==0);
    escape_ready=0; prompt_open=1; /* held on while the prompt opens: nothing */
    SDL_Delay(100); sample(&d);
    assert(d.touch_count==0 && d.buttons==0);
    host_view=false; host_sample.buttons=0;
    sample(&d);
    host_view=true; host_sample.buttons=CLICK; /* the next press answers No */
    sample(&d);
    assert(d.buttons==BTN_LEFT && d.touch_count==0 && escape_asks==asks+1);
    SDL_Delay(400); prompt_open=0; host_view=false; host_sample=(PadData){0};
    sample(&d);
    assert(d.buttons==0 && d.touch_count==0);
}

/* Escape in a song: a new press of Escape alone is Options (pause) while it is held; a gamepad's
 * Circle or another Circle key stays Circle (a trigger), and so does Escape once no song plays. */
static void test_escape_pause(void) {
    PadData d;
    const int asks=escape_asks;
    song_ready=1;
    host_sample=(PadData){.connected=1,.connected_count=1,.buttons=BTN_CIRCLE};
    host_escape=false; /* a gamepad's Circle in a song: a trigger */
    sample(&d);
    assert(d.buttons==BTN_CIRCLE);
    host_sample.buttons=0; sample(&d);
    host_escape=true; host_sample.buttons=BTN_CIRCLE; /* Escape: Options */
    sample(&d);
    assert(d.buttons==BTN_OPTIONS && escape_asks==asks);
    song_ready=0; /* the pause menu is up, Escape still held: still Options until let go */
    sample(&d);
    assert(d.buttons==BTN_OPTIONS);
    host_escape=false; host_sample.buttons=0;
    sample(&d);
    assert(d.buttons==0);
    host_escape=true; host_sample.buttons=BTN_CIRCLE; /* on the pause menu: Circle */
    sample(&d);
    assert(d.buttons==BTN_CIRCLE);
    host_escape=false; host_sample=(PadData){0};
    sample(&d);
}

/* Prompt icons by the label of a pad's bottom face button: Cross a PlayStation pad, B a Nintendo one. */
static void test_pad_icons(void) {
    assert(south_icons(SDL_GAMEPAD_BUTTON_LABEL_CROSS)==BUTTON_ICONS_PS4);
    assert(south_icons(SDL_GAMEPAD_BUTTON_LABEL_A)==BUTTON_ICONS_XBOX);
    assert(south_icons(SDL_GAMEPAD_BUTTON_LABEL_B)==BUTTON_ICONS_SWITCH);
    assert(south_icons(SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN)==BUTTON_ICONS_XBOX);
}

int main(void) {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR); /* a failed assert prints and exits instead of opening a dialog */
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
#endif
    test_default_keyboard();
    test_key_map();
    test_pad_map();
    test_exit_prompt_no();
    test_escape_exit();
    test_escape_pause();
    test_view_exit();
    test_pad_icons();
    test_confirm_layout();
    puts("pad tests passed");
    return 0;
}
