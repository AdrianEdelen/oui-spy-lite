/* The shell loop's profile (loop_prof.h). */
#include "loop_prof.h"

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

static TaskHandle_t s_task;
static loop_prof_t s_cur, s_last;
static int64_t s_from;        /* the window's start */
static int64_t s_markAt;      /* the step under way began here */
static int s_step = -1;       /* ... its slot in s_cur */
static int64_t s_passAt;      /* the pass under way began here */
static loop_slow_t s_slow[LOOP_SLOW_N];   /* the start's slow steps */
static int s_slows;

void loop_prof_task(void) { s_task = xTaskGetCurrentTaskHandle(); }

static int slot(const char *what)
{
    for (int i = 0; i < s_cur.nstep; i++)
        if (s_cur.step[i].what == what) return i;
    if (s_cur.nstep >= LOOP_PROF_STEPS) return -1;   /* more names than room: not counted */
    loop_prof_step_t &st = s_cur.step[s_cur.nstep];
    st.what = what;
    st.us = st.max = 0;
    return s_cur.nstep++;
}

void loop_prof_mark(const char *what)
{
    if (!s_task || xTaskGetCurrentTaskHandle() != s_task) return;
    int64_t t = esp_timer_get_time();
    if (s_step >= 0 && s_markAt) {
        uint32_t d = (uint32_t)(t - s_markAt);
        loop_prof_step_t &st = s_cur.step[s_step];
        st.us += d;
        if (d > st.max) st.max = d;
        if (d >= LOOP_SLOW_MS * 1000u && s_slows < LOOP_SLOW_N && t < (int64_t)LOOP_SLOW_FOR_MS * 1000)
            s_slow[s_slows++] = { st.what, (uint32_t)(s_markAt / 1000), d / 1000 };
    }
    s_step = what ? slot(what) : -1;
    s_markAt = t;
}

void loop_prof_pass(void)
{
    if (!s_task || xTaskGetCurrentTaskHandle() != s_task) return;
    int64_t t = esp_timer_get_time();
    if (s_passAt) {
        uint32_t d = (uint32_t)(t - s_passAt);
        s_cur.passes++;
        s_cur.passUs += d;
        if (d > s_cur.passMax) s_cur.passMax = d;
    }
    s_passAt = t;
    if (!s_from) s_from = t;
    if (t - s_from < (int64_t)LOOP_PROF_MS * 1000) return;
    loop_prof_mark(nullptr);                     /* the step under way counted up to here */
    s_cur.ms = (uint32_t)((t - s_from) / 1000);
    s_last = s_cur;
    memset(&s_cur, 0, sizeof s_cur);
    s_from = t;
}

int loop_prof_slow(const loop_slow_t **list)
{
    if (list) *list = s_slow;
    return s_slows;
}

const loop_prof_t *loop_prof_last(void) { return s_last.ms ? &s_last : nullptr; }
