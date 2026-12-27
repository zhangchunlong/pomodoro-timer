#include <stdio.h>
#include <string.h>
#include "logic.h"

static int g_checks, g_failures;
static void check_impl(bool ok, const char *expr, int line) {
    g_checks++;
    if (!ok) { g_failures++; printf("FAIL line %d: %s\n", line, expr); }
}
#define CHECK(e) check_impl((e), #e, __LINE__)
#define MIN_MS(m) ((int64_t)(m) * 60000)

static void test_default_settings(void) {
    Settings s; logic_default_settings(&s);
    CHECK(s.work_minutes == 25 && s.short_break_minutes == 5);
    CHECK(s.long_break_minutes == 15 && s.long_break_every == 4);
    CHECK(s.alert_mode == ALERT_WINDOW && s.sound == true);
}

static void test_clamp_settings(void) {
    Settings s = { 0, -3, 999, 0, ALERT_NOTIFICATION, false };
    logic_clamp_settings(&s);
    CHECK(s.work_minutes == 1 && s.short_break_minutes == 1);
    CHECK(s.long_break_minutes == 180 && s.long_break_every == 1);
    CHECK(s.alert_mode == ALERT_NOTIFICATION && s.sound == false);
    Settings t = { 200, 61, 200, 13, ALERT_WINDOW, true };
    logic_clamp_settings(&t);
    CHECK(t.work_minutes == 180 && t.short_break_minutes == 60);
    CHECK(t.long_break_minutes == 180 && t.long_break_every == 12);
}

static void test_phase_duration(void) {
    Settings s; logic_default_settings(&s);
    CHECK(logic_phase_duration_ms(&s, PHASE_WORK) == MIN_MS(25));
    CHECK(logic_phase_duration_ms(&s, PHASE_SHORT_BREAK) == MIN_MS(5));
    CHECK(logic_phase_duration_ms(&s, PHASE_LONG_BREAK) == MIN_MS(15));
}

static void test_format_mmss(void) {
    char out[8];
    logic_format_mmss(0, out);           CHECK(strcmp(out, "00:00") == 0);
    logic_format_mmss(1000, out);        CHECK(strcmp(out, "00:01") == 0);
    logic_format_mmss(59999, out);       CHECK(strcmp(out, "01:00") == 0);
    logic_format_mmss(60001, out);       CHECK(strcmp(out, "01:01") == 0);
    logic_format_mmss(MIN_MS(25), out);  CHECK(strcmp(out, "25:00") == 0);
    logic_format_mmss(MIN_MS(180), out); CHECK(strcmp(out, "180:00") == 0);
    logic_format_mmss(-5, out);          CHECK(strcmp(out, "00:00") == 0);
}

static Pomodoro make_idle(int every) {
    Settings s; logic_default_settings(&s); s.long_break_every = every;
    Pomodoro p; logic_init(&p, &s, "2026-12-27");
    return p;
}

static void test_init_idle(void) {
    Pomodoro p = make_idle(4);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.remaining_ms == MIN_MS(25));
    CHECK(p.cycle_progress == 0 && p.today_count == 0);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
}

static void test_start_pause_resume(void) {
    Pomodoro p = make_idle(4);
    logic_pause(&p, 0);                       /* IDLE 时暂停无操作 */
    CHECK(p.state == STATE_IDLE);
    logic_start(&p, 10000);
    CHECK(p.state == STATE_RUNNING && p.deadline_ms == 10000 + MIN_MS(25));
    CHECK(logic_remaining_ms(&p, 10000) == MIN_MS(25));
    CHECK(logic_remaining_ms(&p, 10999) == MIN_MS(25) - 999);
    logic_start(&p, 10500);                   /* 运行中再次开始无操作 */
    CHECK(p.deadline_ms == 10000 + MIN_MS(25));
    logic_pause(&p, 70000);
    CHECK(p.state == STATE_PAUSED && p.remaining_ms == MIN_MS(25) - 60000);
    CHECK(logic_remaining_ms(&p, 999999) == MIN_MS(25) - 60000);
    logic_pause(&p, 80000);                   /* 暂停中再次暂停无操作 */
    CHECK(p.remaining_ms == MIN_MS(25) - 60000);
    logic_start(&p, 1000000);
    CHECK(p.state == STATE_RUNNING);
    CHECK(p.deadline_ms == 1000000 + MIN_MS(25) - 60000);
}

static void test_reset(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0); logic_pause(&p, 60000); logic_reset(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.remaining_ms == MIN_MS(25));
}

static void test_work_finish_short_break(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    CHECK(!logic_tick(&p, MIN_MS(25) - 1));
    CHECK(p.state == STATE_RUNNING);
    CHECK(logic_tick(&p, MIN_MS(25)));
    CHECK(p.state == STATE_ALERTING && p.phase == PHASE_SHORT_BREAK);
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
    CHECK(!logic_tick(&p, MIN_MS(25)));       /* 同一时刻不重复结算 */
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_cycle_to_long_break_and_back(void) {
    Pomodoro p = make_idle(4);
    int64_t t = 0;
    for (int i = 1; i <= 3; i++) {
        logic_start(&p, t); t += MIN_MS(25);
        CHECK(logic_tick(&p, t));
        CHECK(p.phase == PHASE_SHORT_BREAK && p.cycle_progress == i);
        logic_start(&p, t); t += MIN_MS(5);
        CHECK(logic_tick(&p, t));
        CHECK(p.phase == PHASE_WORK && p.today_count == i);
    }
    logic_start(&p, t); t += MIN_MS(25);
    CHECK(logic_tick(&p, t));
    CHECK(p.phase == PHASE_LONG_BREAK && p.cycle_progress == 4);
    logic_start(&p, t); t += MIN_MS(15);
    CHECK(logic_tick(&p, t));
    CHECK(p.phase == PHASE_WORK && p.cycle_progress == 0 && p.today_count == 4);
}

static void test_overshoot_single_finish(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    CHECK(logic_tick(&p, MIN_MS(25) * 3));    /* 睡眠唤醒后已远超截止时间 */
    CHECK(p.state == STATE_ALERTING && p.today_count == 1);
    CHECK(!logic_tick(&p, MIN_MS(25) * 4));
    CHECK(p.today_count == 1 && p.phase == PHASE_SHORT_BREAK);
}

int main(void) {
    test_default_settings();
    test_clamp_settings();
    test_phase_duration();
    test_format_mmss();
    test_init_idle();
    test_start_pause_resume();
    test_reset();
    test_work_finish_short_break();
    test_cycle_to_long_break_and_back();
    test_overshoot_single_finish();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
