#ifndef POMODORO_LOGIC_H
#define POMODORO_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEFAULT_WORK_MINUTES 25
#define DEFAULT_SHORT_BREAK_MINUTES 5
#define DEFAULT_LONG_BREAK_MINUTES 15
#define DEFAULT_LONG_BREAK_EVERY 4
#define MIN_MINUTES 1
#define MAX_WORK_MINUTES 180
#define MAX_SHORT_BREAK_MINUTES 60
#define MAX_LONG_BREAK_MINUTES 180
#define MAX_LONG_BREAK_EVERY 12
#define SNOOZE_MS (5 * 60 * 1000)

typedef enum { PHASE_WORK = 0, PHASE_SHORT_BREAK = 1, PHASE_LONG_BREAK = 2 } Phase;
typedef enum { STATE_IDLE = 0, STATE_RUNNING = 1, STATE_PAUSED = 2, STATE_ALERTING = 3 } TimerState;
typedef enum { ALERT_WINDOW = 0, ALERT_NOTIFICATION = 1 } AlertMode;

typedef struct {
    int work_minutes; int short_break_minutes; int long_break_minutes; int long_break_every;
    AlertMode alert_mode; bool sound;
    bool auto_start;       /* 到点自动开始下一段（默认开）；关则停在 ALERTING 等点击 */
} Settings;

typedef struct {
    Settings settings;
    Phase phase;           /* 当前阶段；手动模式 IDLE/ALERTING 时为等待开始的下一段 */
    TimerState state;
    int64_t remaining_ms;  /* PAUSED/IDLE 时有效 */
    int64_t deadline_ms;   /* RUNNING 时有效 */
    bool snoozed;          /* ALERTING 且处于推迟提醒中 */
    int64_t snooze_deadline_ms;
    int cycle_progress;    /* 0..settings.long_break_every */
    int today_count;
    char today_date[11];   /* "YYYY-MM-DD" */
} Pomodoro;

void logic_default_settings(Settings *s);
void logic_clamp_settings(Settings *s);
int64_t logic_phase_duration_ms(const Settings *s, Phase phase);
void logic_format_mmss(int64_t ms, char out[8]);
void logic_init(Pomodoro *p, const Settings *s, const char *today);
void logic_start(Pomodoro *p, int64_t now_ms);
void logic_pause(Pomodoro *p, int64_t now_ms);
void logic_reset(Pomodoro *p);
bool logic_tick(Pomodoro *p, int64_t now_ms);
int64_t logic_remaining_ms(const Pomodoro *p, int64_t now_ms);
void logic_snooze(Pomodoro *p, int64_t now_ms);
bool logic_can_skip_break(const Pomodoro *p);
void logic_skip_break(Pomodoro *p);
void logic_dismiss_alert(Pomodoro *p);
bool logic_check_date(Pomodoro *p, const char *today);
void logic_set_settings(Pomodoro *p, const Settings *s);
void logic_restore_state(Pomodoro *p, const char *saved_date, int today_count, int cycle_progress, const char *today);
void logic_parse_settings(Settings *s, const char *ini_text);
int  logic_serialize_settings(const Settings *s, char *buf, size_t cap);
void logic_parse_saved_state(const char *ini_text, char today_date[11], int *today_count, int *cycle_progress);
int  logic_serialize_state(const Pomodoro *p, char *buf, size_t cap);

#endif
