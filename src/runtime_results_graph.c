/* The results' third page (runtime_results_page.c), the parts without game code: the timing graph
 * as an RGBA picture for a Unity texture, the clear mark a TFFScores badge stands for, and a
 * player's name cut to fit its column. The graph is limen123's fork's (theatrhythm-fbl-pc
 * runtime_custom_charts.c, rasterize_judgement_graph_rgba): a dark panel with rounded corners, the
 * notes along the song from left to right, early above the 0 ms line and late below it (+-120 ms
 * at the edges, dashed lines at 33 and 66 ms), a red bar for each Miss, and a dot in its judgement's
 * colour for each hit. */
#include "runtime.h"
#include <math.h>
#include <string.h>
#include <strings.h>

/* Rows bottom-up, as Unity reads a texture: (x, y) counts from the top left. */
static void blend(unsigned char *rgba, int x, int y, unsigned char r, unsigned char g, unsigned char b, unsigned a) {
    if ((unsigned)x>=RESULTS_GRAPH_W || (unsigned)y>=RESULTS_GRAPH_H || !a) return;
    unsigned char *p=rgba+((size_t)(RESULTS_GRAPH_H-1-y)*RESULTS_GRAPH_W+(size_t)x)*4;
    const unsigned keep=255u-a;
    p[0]=(unsigned char)((r*a+p[0]*keep)/255u);
    p[1]=(unsigned char)((g*a+p[1]*keep)/255u);
    p[2]=(unsigned char)((b*a+p[2]*keep)/255u);
    p[3]=255;
}
static void fill(unsigned char *rgba, int x0, int y0, int x1, int y1, unsigned char r, unsigned char g, unsigned char b, unsigned a) {
    if (x0<0) x0=0;
    if (y0<0) y0=0;
    if (x1>RESULTS_GRAPH_W) x1=RESULTS_GRAPH_W;
    if (y1>RESULTS_GRAPH_H) y1=RESULTS_GRAPH_H;
    for (int y=y0;y<y1;++y)
        for (int x=x0;x<x1;++x) blend(rgba,x,y,r,g,b,a);
}
/* A dot with a soft edge. */
static void disc(unsigned char *rgba, float cx, float cy, float radius, unsigned char r, unsigned char g, unsigned char b) {
    for (int y=(int)floorf(cy-radius-1.0f);y<=(int)ceilf(cy+radius+1.0f);++y)
        for (int x=(int)floorf(cx-radius-1.0f);x<=(int)ceilf(cx+radius+1.0f);++x) {
            const float dx=(float)x+0.5f-cx, dy=(float)y+0.5f-cy, d=sqrtf(dx*dx+dy*dy);
            if (d<=radius-0.5f) blend(rgba,x,y,r,g,b,255);
            else if (d<radius+0.6f) {
                float t=(radius+0.6f-d)/1.1f;
                if (t>1.0f) t=1.0f;
                blend(rgba,x,y,r,g,b,(unsigned)(t*255.0f));
            }
        }
}
/* The signed distance from (px, py) to a w x h rectangle with corners of radius r. */
static float rounded_distance(float px, float py, float w, float h, float r) {
    const float qx=fabsf(px-w*0.5f)-(w*0.5f-r), qy=fabsf(py-h*0.5f)-(h*0.5f-r);
    const float ox=qx>0.0f ? qx : 0.0f, oy=qy>0.0f ? qy : 0.0f;
    float inside=qx>qy ? qx : qy;
    if (inside>0.0f) inside=0.0f;
    return sqrtf(ox*ox+oy*oy)+inside-r;
}
/* Clear outside the rounded corners, and a thin border along the edge. */
static void round_corners(unsigned char *rgba, float radius) {
    for (int y=0;y<RESULTS_GRAPH_H;++y)
        for (int x=0;x<RESULTS_GRAPH_W;++x) {
            if (x>=3 && x<RESULTS_GRAPH_W-3 && y>=3 && y<RESULTS_GRAPH_H-3 &&
                ((x>=18 && x<RESULTS_GRAPH_W-18) || (y>=18 && y<RESULTS_GRAPH_H-18))) continue;
            const float d=rounded_distance((float)x+0.5f,(float)y+0.5f,(float)RESULTS_GRAPH_W,(float)RESULTS_GRAPH_H,radius);
            unsigned char *p=rgba+((size_t)(RESULTS_GRAPH_H-1-y)*RESULTS_GRAPH_W+(size_t)x)*4;
            if (d>=0.5f) { memset(p,0,4); continue; }
            if (d>=-1.5f) {
                float t=1.0f-fabsf(d+0.65f)/0.95f;
                if (t>0.0f) {
                    if (t>1.0f) t=1.0f;
                    const unsigned a=(unsigned)(t*220.0f), keep=255u-a;
                    p[0]=(unsigned char)((45u*a+p[0]*keep)/255u);
                    p[1]=(unsigned char)((58u*a+p[1]*keep)/255u);
                    p[2]=(unsigned char)((82u*a+p[2]*keep)/255u);
                }
            }
            float cover=0.5f-d;
            if (cover>1.0f) cover=1.0f;
            p[3]=(unsigned char)(cover*255.0f);
        }
}
/* A judgement's colour: Rainbow white, Critical gold, Great orange, Good green, Bad purple. */
static void judge_colour(const JudgementNote *n, unsigned char *r, unsigned char *g, unsigned char *b) {
    static const unsigned char colours[][3]={{0xff,0xd7,0x00},{0xff,0x8c,0x00},{0x32,0xcd,0x32},{0x93,0x70,0xdb}};
    const unsigned char *c=n->judge==JUDGE_CRITICAL && (n->flags&JUDGE_RAINBOW) ? (const unsigned char *)"\xff\xff\xff"
                           : colours[n->judge>=JUDGE_CRITICAL && n->judge<=JUDGE_BAD ? n->judge-JUDGE_CRITICAL : 0];
    *r=c[0]; *g=c[1]; *b=c[2];
}

void runtime_results_graph(unsigned char *rgba, const JudgementNote *notes, size_t count) {
    memset(rgba,0,(size_t)RESULTS_GRAPH_W*RESULTS_GRAPH_H*4);
    fill(rgba,0,0,RESULTS_GRAPH_W,RESULTS_GRAPH_H,16,20,31,255);
    fill(rgba,14,37,RESULTS_GRAPH_W-14,38,45,58,82,190); /* under the labels */
    const int x0=RESULTS_GRAPH_PLOT_X0, x1=RESULTS_GRAPH_W-20, y0=RESULTS_GRAPH_PLOT_Y0, y1=RESULTS_GRAPH_H-12;
    const float width=(float)(x1-x0), cy=(float)y0+(float)(y1-y0)*0.5f, reach=(float)(y1-y0)*0.5f-10.0f;
    fill(rgba,x0,y0,x1,y1,11,14,22,255);
    fill(rgba,x0,y0,x1,y0+1,34,44,62,200);
    fill(rgba,x0,y1-1,x1,y1,34,44,62,200);
    fill(rgba,x0,y0,x0+1,y1,34,44,62,200);
    fill(rgba,x1-1,y0,x1,y1,34,44,62,200);
    const int mid=(int)(cy+0.5f);
    fill(rgba,x0+1,mid,x1-1,mid+2,82,100,128,255); /* 0 ms */
    const int e33=(int)(cy-33.0f/120.0f*reach+0.5f), l33=(int)(cy+33.0f/120.0f*reach+0.5f);
    const int e66=(int)(cy-66.0f/120.0f*reach+0.5f), l66=(int)(cy+66.0f/120.0f*reach+0.5f);
    for (int x=x0+4;x<x1-4;x+=14) {
        const int end=x+7<x1-2 ? x+7 : x1-2;
        fill(rgba,x,e33,end,e33+1,50,64,86,200);
        fill(rgba,x,l33,end,l33+1,50,64,86,200);
        fill(rgba,x,e66,end,e66+1,38,49,68,170);
        fill(rgba,x,l66,end,l66+1,38,49,68,170);
    }
    int32_t last=1;
    for (size_t i=0;i<count;++i) if (notes[i].target_ms>last) last=notes[i].target_ms;
    const float span=(float)last;
    for (size_t i=0;i<count;++i) { /* misses under the hits */
        if (notes[i].judge!=JUDGE_MISS) continue;
        float fx=(float)(x0+6)+(float)notes[i].target_ms/span*(width-12.0f);
        if (fx<(float)(x0+3)) fx=(float)(x0+3);
        if (fx>(float)(x1-4)) fx=(float)(x1-4);
        const int ix=(int)(fx+0.5f);
        fill(rgba,ix,(int)(cy-reach*0.8f),ix+2,(int)(cy+reach*0.8f),238,38,54,215);
    }
    for (size_t i=0;i<count;++i) {
        const JudgementNote *n=&notes[i];
        if (n->judge<JUDGE_CRITICAL || n->judge>JUDGE_BAD || (n->flags&JUDGE_UNTIMED)) continue;
        float fx=(float)(x0+6)+(float)n->target_ms/span*(width-12.0f);
        if (fx<(float)(x0+4)) fx=(float)(x0+4);
        if (fx>(float)(x1-5)) fx=(float)(x1-5);
        float offset=(float)n->offset_ms;
        if (offset>120.0f) offset=120.0f;
        if (offset<-120.0f) offset=-120.0f;
        unsigned char r, g, b;
        judge_colour(n,&r,&g,&b);
        disc(rgba,fx,cy+offset/120.0f*reach,3.1f,r,g,b);
    }
    round_corners(rgba,14.0f);
}

/* The site's badge as a clear mark: All Critical (also for an all-Rainbow run), Perfect
 * Chain, Failed, or Clear for anything else. */
int runtime_results_badge(const char *badge) {
    if (!badge || !*badge || !strcmp(badge,"-")) return -1;
    static const struct { const char *word; int mark; } words[]={
        {"rainbow",RESULTS_MARK_ALL_CRITICAL},{"crit",RESULTS_MARK_ALL_CRITICAL},{"chain",RESULTS_MARK_PERFECT_CHAIN},
        {"perfect",RESULTS_MARK_PERFECT_CHAIN},{"fail",RESULTS_MARK_FAILED}};
    if (!strcmp(badge,"0")) return RESULTS_MARK_ALL_CRITICAL;
    if (!strcmp(badge,"1")) return RESULTS_MARK_PERFECT_CHAIN;
    if (!strcmp(badge,"3")) return RESULTS_MARK_FAILED;
    for (size_t i=0;i<sizeof(words)/sizeof(*words);++i)
        for (const char *p=badge;*p;++p)
            if (!strncasecmp(p,words[i].word,strlen(words[i].word))) return words[i].mark;
    return RESULTS_MARK_CLEAR;
}

/* At most 16 characters of a UTF-8 name, ".." in place of the rest; "Player" for none. */
void runtime_results_name(const char *name, char *out, size_t size) {
    if (!name || !*name) name="Player";
    size_t at=0, characters=0, cut=0;
    for (size_t i=0;name[i];++i) {
        if (((unsigned char)name[i]&0xc0)==0x80) continue;
        if (++characters==15) cut=i; /* the 15th character starts here */
    }
    const size_t keep=characters>16 ? cut : strlen(name);
    for (size_t i=0;i<keep && at+1<size;++i) out[at++]=name[i];
    if (characters>16) for (int i=0;i<2 && at+1<size;++i) out[at++]='.';
    out[at]=0;
}
