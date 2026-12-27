#include "logic.h"

#include <stdio.h>

static int clamp_int(int value, int lo, int hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

void logic_default_settings(Settings *s) {
    s->work_minutes = DEFAULT_WORK_MINUTES;
    s->short_break_minutes = DEFAULT_SHORT_BREAK_MINUTES;
    s->long_break_minutes = DEFAULT_LONG_BREAK_MINUTES;
    s->long_break_every = DEFAULT_LONG_BREAK_EVERY;
    s->alert_mode = ALERT_WINDOW;
    s->sound = true;
}

void logic_clamp_settings(Settings *s) {
    s->work_minutes = clamp_int(s->work_minutes, MIN_MINUTES, MAX_WORK_MINUTES);
    s->short_break_minutes = clamp_int(s->short_break_minutes, MIN_MINUTES, MAX_SHORT_BREAK_MINUTES);
    s->long_break_minutes = clamp_int(s->long_break_minutes, MIN_MINUTES, MAX_LONG_BREAK_MINUTES);
    s->long_break_every = clamp_int(s->long_break_every, MIN_MINUTES, MAX_LONG_BREAK_EVERY);
}

int64_t logic_phase_duration_ms(const Settings *s, Phase phase) {
    int minutes = 0;
    switch (phase) {
    case PHASE_WORK:
        minutes = s->work_minutes;
        break;
    case PHASE_SHORT_BREAK:
        minutes = s->short_break_minutes;
        break;
    case PHASE_LONG_BREAK:
        minutes = s->long_break_minutes;
        break;
    }
    return (int64_t)minutes * 60000;
}

void logic_format_mmss(int64_t ms, char out[8]) {
    if (ms <= 0) {
        snprintf(out, 8, "00:00");
        return;
    }
    int64_t sec = (ms + 999) / 1000;
    snprintf(out, 8, "%02d:%02d", (int)(sec / 60), (int)(sec % 60));
}
