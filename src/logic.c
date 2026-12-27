#include "logic.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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
    s->auto_start = true;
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
    if (p->phase == PHASE_WORK) return false;
    if (p->state == STATE_ALERTING) return true;
    /* 自动模式没有 ALERTING：休息进行中（或暂停）时可直接跳过 */
    if (p->settings.auto_start)
        return p->state == STATE_RUNNING || p->state == STATE_PAUSED;
    return false;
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

static int append_fmt(char *buf, size_t cap, int used, const char *fmt, ...) {
    char scratch[1];
    char *dst;
    size_t size;
    if (buf != NULL && (size_t)used < cap) {
        dst = buf + used;
        size = cap - (size_t)used;
    } else {
        dst = scratch;
        size = 0;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst, size, fmt, ap);
    va_end(ap);
    return n < 0 ? used : used + n;
}

int logic_serialize_settings(const Settings *s, char *buf, size_t cap) {
    int n = 0;
    n = append_fmt(buf, cap, n, "[settings]\n");
    n = append_fmt(buf, cap, n, "work_minutes=%d\n", s->work_minutes);
    n = append_fmt(buf, cap, n, "short_break_minutes=%d\n", s->short_break_minutes);
    n = append_fmt(buf, cap, n, "long_break_minutes=%d\n", s->long_break_minutes);
    n = append_fmt(buf, cap, n, "long_break_every=%d\n", s->long_break_every);
    n = append_fmt(buf, cap, n, "alert_mode=%s\n",
                   s->alert_mode == ALERT_NOTIFICATION ? "notification" : "window");
    n = append_fmt(buf, cap, n, "sound=%d\n", s->sound ? 1 : 0);
    n = append_fmt(buf, cap, n, "auto_start=%d\n", s->auto_start ? 1 : 0);
    return n;
}

int logic_serialize_state(const Pomodoro *p, char *buf, size_t cap) {
    int n = 0;
    n = append_fmt(buf, cap, n, "[state]\n");
    n = append_fmt(buf, cap, n, "today_date=%.10s\n", p->today_date);
    n = append_fmt(buf, cap, n, "today_count=%d\n", p->today_count);
    n = append_fmt(buf, cap, n, "cycle_progress=%d\n", p->cycle_progress);
    return n;
}

static char *trim_line(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
    *end = '\0';
    return s;
}

/* 取下一行，拷贝到调用方的行缓冲（截断到 cap-1 字符）；无更多行返回 false。 */
static bool next_line(const char **cursor, char *line, size_t cap) {
    const char *p = *cursor;
    if (*p == '\0') return false;
    const char *nl = strchr(p, '\n');
    size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
    if (len > cap - 1) len = cap - 1;
    memcpy(line, p, len);
    line[len] = '\0';
    *cursor = nl != NULL ? nl + 1 : p + strlen(p);
    return true;
}

static bool parse_int_full(const char *text, int *out) {
    if (*text == '\0') return false;
    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE) return false;
    if (value < INT_MIN || value > INT_MAX) return false;
    *out = (int)value;
    return true;
}

void logic_parse_settings(Settings *s, const char *ini_text) {
    logic_default_settings(s);
    const char *cursor = ini_text != NULL ? ini_text : "";
    char line[256];
    bool in_settings = false;
    while (next_line(&cursor, line, sizeof line)) {
        char *cur = trim_line(line);
        if (cur[0] == '\0' || cur[0] == '#' || cur[0] == ';') continue;
        if (cur[0] == '[') {
            in_settings = strcmp(cur, "[settings]") == 0;
            continue;
        }
        if (!in_settings) continue;
        char *eq = strchr(cur, '=');
        if (eq == NULL) continue;
        *eq = '\0';
        char *key = trim_line(cur);
        char *value = trim_line(eq + 1);
        int number;
        if (strcmp(key, "work_minutes") == 0) {
            if (parse_int_full(value, &number)) s->work_minutes = number;
        } else if (strcmp(key, "short_break_minutes") == 0) {
            if (parse_int_full(value, &number)) s->short_break_minutes = number;
        } else if (strcmp(key, "long_break_minutes") == 0) {
            if (parse_int_full(value, &number)) s->long_break_minutes = number;
        } else if (strcmp(key, "long_break_every") == 0) {
            if (parse_int_full(value, &number)) s->long_break_every = number;
        } else if (strcmp(key, "alert_mode") == 0) {
            if (strcmp(value, "window") == 0) s->alert_mode = ALERT_WINDOW;
            else if (strcmp(value, "notification") == 0) s->alert_mode = ALERT_NOTIFICATION;
        } else if (strcmp(key, "sound") == 0) {
            if (strcmp(value, "1") == 0) s->sound = true;
            else if (strcmp(value, "0") == 0) s->sound = false;
        } else if (strcmp(key, "auto_start") == 0) {
            if (strcmp(value, "1") == 0) s->auto_start = true;
            else if (strcmp(value, "0") == 0) s->auto_start = false;
        }
    }
    logic_clamp_settings(s);
}

static bool is_date_shape(const char *text) {
    if (strlen(text) != 10) return false;
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) {
            if (text[i] != '-') return false;
        } else if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    return true;
}

void logic_parse_saved_state(const char *ini_text, char today_date[11],
                             int *today_count, int *cycle_progress) {
    today_date[0] = '\0';
    *today_count = 0;
    *cycle_progress = 0;
    const char *cursor = ini_text != NULL ? ini_text : "";
    char line[256];
    bool in_state = false;
    while (next_line(&cursor, line, sizeof line)) {
        char *cur = trim_line(line);
        if (cur[0] == '\0' || cur[0] == '#' || cur[0] == ';') continue;
        if (cur[0] == '[') {
            in_state = strcmp(cur, "[state]") == 0;
            continue;
        }
        if (!in_state) continue;
        char *eq = strchr(cur, '=');
        if (eq == NULL) continue;
        *eq = '\0';
        char *key = trim_line(cur);
        char *value = trim_line(eq + 1);
        int number;
        if (strcmp(key, "today_date") == 0) {
            if (is_date_shape(value)) {
                memcpy(today_date, value, 11);
            }
        } else if (strcmp(key, "today_count") == 0) {
            if (parse_int_full(value, &number) && number >= 0) *today_count = number;
            else *today_count = 0;
        } else if (strcmp(key, "cycle_progress") == 0) {
            if (parse_int_full(value, &number) && number >= 0) *cycle_progress = number;
            else *cycle_progress = 0;
        }
    }
}
