/* The results' third page without the game (runtime_results_graph.c): the timing graph's picture
 * (its panel, rounded corners, a dot per hit in its judgement's colour, early above and late below
 * the 0 ms line, a bar per Miss, nothing for an untimed note), the clear mark a site badge stands
 * for, and player names cut to fit. */
#undef NDEBUG /* the checks are asserts; release builds define NDEBUG */
#include "../src/runtime_results_graph.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned char *rgba;
/* The pixel at (x, y) from the top left (the picture's rows go bottom-up). */
static const unsigned char *at(int x, int y) { return rgba+((size_t)(RESULTS_GRAPH_H-1-y)*RESULTS_GRAPH_W+(size_t)x)*4; }
static int is(int x, int y, int r, int g, int b) { const unsigned char *p=at(x,y); return p[0]==r && p[1]==g && p[2]==b && p[3]==255; }

/* Where the graph puts a note (the plot's arithmetic, as runtime_results_graph does it). */
static void place(int32_t target, int32_t last, int32_t offset, int *x, int *y) {
    const int x0=RESULTS_GRAPH_PLOT_X0, x1=RESULTS_GRAPH_W-20, y0=RESULTS_GRAPH_PLOT_Y0, y1=RESULTS_GRAPH_H-12;
    const float cy=(float)y0+(float)(y1-y0)*0.5f, reach=(float)(y1-y0)*0.5f-10.0f;
    *x=(int)((float)(x0+6)+(float)target/(float)last*((float)(x1-x0)-12.0f));
    *y=(int)(cy+(float)offset/120.0f*reach);
}

int main(void) {
    rgba=malloc((size_t)RESULTS_GRAPH_W*RESULTS_GRAPH_H*4);
    assert(rgba);

    /* no notes: the panel, transparent outside the rounded corners, opaque inside */
    runtime_results_graph(rgba,NULL,0);
    assert(at(0,0)[3]==0 && at(RESULTS_GRAPH_W-1,RESULTS_GRAPH_H-1)[3]==0);
    assert(is(RESULTS_GRAPH_W/2,10,16,20,31));          /* the header */
    assert(is(RESULTS_GRAPH_W/2,RESULTS_GRAPH_PLOT_Y0+20,11,14,22)); /* the plot */

    const JudgementNote notes[]={
        {1000,-60,JUDGE_CRITICAL,0,JUDGE_RAINBOW,},
        {2000,0,JUDGE_CRITICAL,0,0},
        {3000,60,JUDGE_GREAT,0,0},
        {4000,-30,JUDGE_GOOD,0,0},
        {5000,90,JUDGE_BAD,0,0},
        {6000,0,JUDGE_MISS,0,0},
        {7000,-100,JUDGE_GREAT,0,JUDGE_UNTIMED}, /* judged with another note: no dot */
        {8000,0,JUDGE_CRITICAL,0,0},
    };
    runtime_results_graph(rgba,notes,sizeof(notes)/sizeof(*notes));
    static const unsigned char colours[][3]={{255,255,255},{255,215,0},{255,140,0},{50,205,50},{147,112,219}};
    for (int i=0;i<5;++i) {
        int x, y;
        place(notes[i].target_ms,8000,notes[i].offset_ms,&x,&y);
        assert(is(x,y,colours[i][0],colours[i][1],colours[i][2]));
    }
    int x, y, early_y, late_y;
    place(1000,8000,-60,&x,&early_y);
    place(3000,8000,60,&x,&late_y);
    assert(early_y<late_y); /* early above, late below */
    place(6000,8000,0,&x,&y);
    assert(is(x,y-30,202,34,48) || is(x+1,y-30,202,34,48)); /* the Miss bar: red at 215/255 over the plot */
    place(7000,8000,-100,&x,&y);
    assert(is(x,y,11,14,22)); /* the untimed note: plot background */

    /* the site's badges */
    assert(runtime_results_badge(NULL)==-1 && runtime_results_badge("")==-1 && runtime_results_badge("-")==-1);
    assert(runtime_results_badge("All Rainbow")==RESULTS_MARK_ALL_CRITICAL);
    assert(runtime_results_badge("ALL CRITICAL")==RESULTS_MARK_ALL_CRITICAL);
    assert(runtime_results_badge("Perfect Chain")==RESULTS_MARK_PERFECT_CHAIN);
    assert(runtime_results_badge("Full Chain")==RESULTS_MARK_PERFECT_CHAIN);
    assert(runtime_results_badge("Failed")==RESULTS_MARK_FAILED);
    assert(runtime_results_badge("Clear")==RESULTS_MARK_CLEAR);
    assert(runtime_results_badge("0")==RESULTS_MARK_ALL_CRITICAL && runtime_results_badge("1")==RESULTS_MARK_PERFECT_CHAIN);
    assert(runtime_results_badge("3")==RESULTS_MARK_FAILED && runtime_results_badge("2")==RESULTS_MARK_CLEAR);

    /* names: 16 characters at most, UTF-8 kept whole */
    char name[80];
    runtime_results_name("Cloud",name,sizeof(name));
    assert(!strcmp(name,"Cloud"));
    runtime_results_name("",name,sizeof(name));
    assert(!strcmp(name,"Player"));
    runtime_results_name("ABCDEFGHIJKLMNOP",name,sizeof(name));
    assert(!strcmp(name,"ABCDEFGHIJKLMNOP"));
    runtime_results_name("ABCDEFGHIJKLMNOPQ",name,sizeof(name));
    assert(!strcmp(name,"ABCDEFGHIJKLMN.."));
    runtime_results_name("\xe3\x82\xaf\xe3\x83\xa9\xe3\x82\xa6\xe3\x83\x89" "ABCDEFGHIJKLM",name,sizeof(name)); /* 4 kana + 13 */
    assert(!strcmp(name,"\xe3\x82\xaf\xe3\x83\xa9\xe3\x82\xa6\xe3\x83\x89" "ABCDEFGHIJ.."));
    runtime_results_name("ABCDEFGHIJKLMNOPQ",name,8);
    assert(strlen(name)==7);

    free(rgba);
    puts("results page: ok");
    return 0;
}
