/**
 * quake_vid.c - where Quake 2's renderer draws: a picture of Q2_W x Q2_H bytes, handed to quake_port.c when it is done.
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#include "q2/ref_soft/r_local.h"
#include "q2/other/q_arena.h"
#include "quake_int.h"

#include "level_glass.h"
// Cut the level at eye height so stacked floors do not obscure the current room.
static void quake_level_map(uint8_t *p) {
    const model_t *m=r_worldmodel;
    const float *o=r_newrefdef.vieworg;
    int stack[96], n=1;
    stack[0]=m->firstnode;
    while(n) {
        int idx=stack[--n];
        if(idx<0 || idx>=m->numnodes) continue;
        const mnode_t *node=m->nodes+idx;
        const short *box=node->minmaxs;
        if(box[0]>o[0]+512 || box[3]<o[0]-512 || box[1]>o[1]+256 ||
           box[4]<o[1]-256 || box[2]>o[2] || box[5]<o[2]) continue;
        for(int j=0;j<2 && n<96;j++) if(node->children[j]>=0) stack[n++]=node->children[j];
        for(int j=0;j<node->numsurfaces;j++) {
            const msurface_t *s=m->surfaces+node->firstsurface+j;
            if(s->flags & SURF_DRAWSKY) continue;
            int found=0,x=0,y=0;
            for(int k=0;k<s->numedges;k++) {
                int e=m->surfedges[s->firstedge+k];
                const medge_t *edge=m->edges+(e<0?-e:e);
                const float *a=m->vertexes[edge->v[0]].position, *b=m->vertexes[edge->v[1]].position;
                if((a[2]>o[2])==(b[2]>o[2])) continue;
                float t=(o[2]-a[2])/(b[2]-a[2]);
                int u=64+(int)((a[0]+t*(b[0]-a[0])-o[0])/8);
                int v=32-(int)((a[1]+t*(b[1]-a[1])-o[1])/8);
                if(found) { lg_line(p,x,y,u,v); break; }
                found=1;x=u;y=v;
            }
        }
    }
    lg_player(p,r_newrefdef.viewangles[1]*0.017453293f);
}
void quake_level_glass(void) {
    if(H && H->level_map && r_worldmodel) H->level_map(H->ctx,quake_level_map);
}

static byte *s_other;                   /* the picture before, while it goes to the glass */

rserr_t SWimp_SetMode(int *w, int *h, int mode, qboolean full) {
    (void)mode, (void)full;
    if (!vid.buffer) s_other = NULL, vid.buffer = Q_Arena_Alloc(Q2_W * Q2_H);
    if (!vid.buffer) return rserr_invalid_mode;
    if (!s_other) s_other = Q_Arena_Alloc(Q2_W * Q2_H);
    memset(vid.buffer, 0, Q2_W * Q2_H);
    if (s_other) memset(s_other, 0, Q2_W * Q2_H);
    *w = vid.width = vid.rowbytes = Q2_W;
    *h = vid.height = Q2_H;
    ri.Vid_NewWindow(Q2_W, Q2_H);
    return rserr_ok;
}
int SWimp_Init(void *a, void *b) { (void)a, (void)b; return true; }
void SWimp_Shutdown(void) { }
void SWimp_SetPalette(const unsigned char *p) { quake_palette(p); }
void SWimp_BeginFrame(float camera) { (void)camera; }
void SWimp_EndFrame(void) {
    if (!quake_frame_out(vid.buffer)) return;
    if (!s_other) { QG_Settle(); return; }
    byte *const was = vid.buffer;
    vid.buffer = s_other;
    s_other = was;
    if (!quake_fresh()) memcpy(vid.buffer, was, Q2_W * Q2_H);      /* not all of it is drawn each time */
}
void SWimp_AppActivate(qboolean active) { (void)active; }

/* The work of both cores. The other one is the Recon's first: it may come late, or not at all, then all of it is done here. */
typedef struct { void (*fn)(void *arg, int item, int part); void *arg; int items, next; } work_t;

static void work(work_t *w, int part) {
    for (int i; (i = __atomic_fetch_add(&w->next, 1, __ATOMIC_RELAXED)) < w->items;) w->fn(w->arg, i, part);
}
static void work_there(void *w) { work(w, 1); }

static struct { void (*fn)(void *arg); void *arg; } aside;

void QG_Settle(void) {
    void (*const fn)(void *arg) = aside.fn;
    aside.fn = NULL;
    if (fn && !H->helped(H->ctx)) fn(aside.arg);
}

bool QG_Aside(void (*fn)(void *arg), void *arg) {
    QG_Settle();
    if (!H->help || !H->help(H->ctx, fn, arg)) { fn(arg); return false; }
    aside.fn = fn;
    aside.arg = arg;
    return true;
}

void QG_Parallel(void (*fn)(void *arg, int item, int part), void *arg, int items) {
    work_t w = { fn, arg, items, 0 };
    QG_Settle();
    const bool two = items > 1 && H->help && H->help(H->ctx, work_there, &w);
    work(&w, 0);
    if (two) H->helped(H->ctx);
}

void quake_media_gone(void) {
    registration_sequence++;
    R_FreeUnusedImages();
    Mod_FreeAll();
}

#endif
