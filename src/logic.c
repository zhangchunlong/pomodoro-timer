#include "logic.h"

#include <stdio.h>
#include <string.h>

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

void logic_init(Pomodoro *p, const Settings *s, const char *today) {
    p->settings = *s;
    logic_clamp_settings(&p->settings);
    p->phase = PHASE_WORK;
    p->state = STATE_IDLE;
    p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
    p->deadline_ms = 0;
    p->snoozed = false;
    p->snooze_deadline_ms = 0;
    p->cycle_progress = 0;
    p->today_count = 0;
    snprintf(p->today_date, sizeof p->today_date, "%.10s", today);
}

void logic_start(Pomodoro *p, int64_t now_ms) {
    switch (p->state) {
    case STATE_IDLE:
        p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
        p->deadline_ms = now_ms + p->remaining_ms;
        p->state = STATE_RUNNING;
        break;
    case STATE_PAUSED:
        p->deadline_ms = now_ms + p->remaining_ms;
        p->state = STATE_RUNNING;
        break;
    case STATE_ALERTING:
        p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
        p->deadline_ms = now_ms + p->remaining_ms;
        p->state = STATE_RUNNING;
        p->snoozed = false;
        p->snooze_deadline_ms = 0;
        break;
    case STATE_RUNNING:
        break;
    }
}

void logic_pause(Pomodoro *p, int64_t now_ms) {
    if (p->state != STATE_RUNNING) return;
    p->remaining_ms = logic_remaining_ms(p, now_ms);
    p->state = STATE_PAUSED;
}

void logic_reset(Pomodoro *p) {
    p->state = STATE_IDLE;
    p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
    p->deadline_ms = 0;
    p->snoozed = false;
    p->snooze_deadline_ms = 0;
}

bool logic_tick(Pomodoro *p, int64_t now_ms) {
    if (p->state == STATE_RUNNING && now_ms >= p->deadline_ms) {
        switch (p->phase) {
        case PHASE_WORK:
            p->today_count++;
            p->cycle_progress++;
            p->phase = (p->cycle_progress >= p->settings.long_break_every)
                           ? PHASE_LONG_BREAK
                           : PHASE_SHORT_BREAK;
            break;
        case PHASE_SHORT_BREAK:
            p->phase = PHASE_WORK;
            break;
        case PHASE_LONG_BREAK:
            p->cycle_progress = 0;
            p->phase = PHASE_WORK;
            break;
        }
        p->state = STATE_ALERTING;
        p->snoozed = false;
        p->snooze_deadline_ms = 0;
        p->remaining_ms = 0;
        p->deadline_ms = 0;
        return true;
    }
    if (p->state == STATE_ALERTING && p->snoozed && now_ms >= p->snooze_deadline_ms) {
        p->snoozed = false;
        return true;
    }
    return false;
}

int64_t logic_remaining_ms(const Pomodoro *p, int64_t now_ms) {
    switch (p->state) {
    case STATE_RUNNING: {
        int64_t left = p->deadline_ms - now_ms;
        return left > 0 ? left : 0;
    }
    case STATE_IDLE:
    case STATE_PAUSED:
        return p->remaining_ms;
    case STATE_ALERTING:
        return 0;
    }
    return 0;
}

void logic_snooze(Pomodoro *p, int64_t now_ms) {
    if (p->state != STATE_ALERTING) return;
    p->snoozed = true;
    p->snooze_deadline_ms = now_ms + SNOOZE_MS;
}

bool logic_can_skip_break(const Pomodoro *p) {
    return p->state == STATE_ALERTING && p->phase != PHASE_WORK;
}

void logic_skip_break(Pomodoro *p) {
    if (!logic_can_skip_break(p)) return;
    if (p->phase == PHASE_LONG_BREAK) p->cycle_progress = 0;
    p->phase = PHASE_WORK;
    p->state = STATE_IDLE;
    p->snoozed = false;
    p->snooze_deadline_ms = 0;
    p->remaining_ms = logic_phase_duration_ms(&p->settings, PHASE_WORK);
}

void logic_dismiss_alert(Pomodoro *p) {
    if (p->state != STATE_ALERTING) return;
    p->state = STATE_IDLE;
    p->snoozed = false;
    p->snooze_deadline_ms = 0;
    p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
}

bool logic_check_date(Pomodoro *p, const char *today) {
    char date[11];
    snprintf(date, sizeof date, "%.10s", today);
    if (strcmp(date, p->today_date) == 0) return false;
    snprintf(p->today_date, sizeof p->today_date, "%.10s", today);
    p->today_count = 0;
    p->cycle_progress = 0;
    return true;
}

void logic_set_settings(Pomodoro *p, const Settings *s) {
    p->settings = *s;
    logic_clamp_settings(&p->settings);
    if (p->cycle_progress > p->settings.long_break_every)
        p->cycle_progress = p->settings.long_break_every;
    if (p->state == STATE_IDLE)
        p->remaining_ms = logic_phase_duration_ms(&p->settings, p->phase);
}

void logic_restore_state(Pomodoro *p, const char *saved_date, int today_count,
                         int cycle_progress, const char *today) {
    snprintf(p->today_date, sizeof p->today_date, "%.10s", saved_date);
    p->today_count = today_count > 0 ? today_count : 0;
    p->cycle_progress = clamp_int(cycle_progress, 0, p->settings.long_break_every);
    logic_check_date(p, today);
}
