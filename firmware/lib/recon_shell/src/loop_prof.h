#pragma once
/* The shell loop's own profile: its passes, how long they take, and where the time goes, step by step as
 * rb_crash_phase names the steps (each step's time runs from its mark to the next one). Only the loop's own
 * task counts (loop_prof_task): a mark from any other task is not the loop's. Counted over a window of
 * LOOP_PROF_MS, the last whole one kept for `grove thermal`.
 *
 * Why: a screen is as quick as the loop's passes. One step that holds a pass (a mode's delay(), a wait on
 * the link) slows every screen, and only shows as "drawn" too seldom; this names the step. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LOOP_PROF_MS    10000u
#define LOOP_PROF_STEPS 40

typedef struct {
    const char *what;      /* the step's name (rb_crash_phase's string) */
    uint32_t us;           /* its time in the window, all of it */
    uint32_t max;          /* the longest at a go */
} loop_prof_step_t;

typedef struct {
    uint32_t ms;                        /* the window's length; 0 none yet */
    uint32_t passes, passUs, passMax;   /* the passes in it, their time, the longest */
    int nstep;
    loop_prof_step_t step[LOOP_PROF_STEPS];
} loop_prof_t;

/* The loop's start: each step that held it LOOP_SLOW_MS or longer in the first LOOP_SLOW_FOR_MS after
 * power-up, in their order (the `boot` command says them). A screen is as quick as the loop's passes, and
 * what starts up late shows as a menu that does not answer. */
#define LOOP_SLOW_MS     25u
#define LOOP_SLOW_FOR_MS 60000u
#define LOOP_SLOW_N      32
typedef struct {
    const char *what;      /* the step (rb_crash_phase's string) */
    uint32_t at;           /* when it began, ms since power-up */
    uint32_t ms;           /* how long it held the loop */
} loop_slow_t;
int loop_prof_slow(const loop_slow_t **list);   /* how many, and the first of them */

void loop_prof_task(void);                    /* shell_run, before its first pass: its marks are the loop's */
void loop_prof_mark(const char *what);        /* rb_crash_phase: the time since the last mark is that step's */
void loop_prof_pass(void);                    /* shell_run: a pass begins */
const loop_prof_t *loop_prof_last(void);      /* the last whole window; NULL none yet */
/* The n steps that took most of the window, the most first: their indexes into p->step; how many. */
static inline int loop_prof_top(const loop_prof_t *p, int *idx, int n)
{
    int k = 0;
    if (!p || n <= 0) return 0;
    for (int i = 0; i < p->nstep; i++) {
        uint32_t u = p->step[i].us;
        int j;
        if (k < n) j = k++;                                 /* room: from the end of those kept */
        else if (u > p->step[idx[n - 1]].us) j = n - 1;     /* more than the least kept: its place */
        else continue;
        while (j > 0 && p->step[idx[j - 1]].us < u) {
            idx[j] = idx[j - 1];
            j--;
        }
        idx[j] = i;
    }
    return k;
}

#ifdef __cplusplus
}
#endif
