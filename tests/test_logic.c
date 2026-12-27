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
    CHECK(s.auto_start == true);
}

static void test_clamp_settings(void) {
    Settings s = { 0, -3, 999, 0, ALERT_NOTIFICATION, false, false };
    logic_clamp_settings(&s);
    CHECK(s.work_minutes == 1 && s.short_break_minutes == 1);
    CHECK(s.long_break_minutes == 180 && s.long_break_every == 1);
    CHECK(s.alert_mode == ALERT_NOTIFICATION && s.sound == false);
    CHECK(s.auto_start == false);
    Settings t = { 200, 61, 200, 13, ALERT_WINDOW, true, true };
    logic_clamp_settings(&t);
    CHECK(t.work_minutes == 180 && t.short_break_minutes == 60);
    CHECK(t.long_break_minutes == 180 && t.long_break_every == 12);
    CHECK(t.auto_start == true);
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

static Pomodoro finished_work(int every) {
    Pomodoro p = make_idle(every);
    logic_start(&p, 0);
    logic_tick(&p, MIN_MS(25));
    return p;                                    /* ALERTING，下一段是休息 */
}

static void test_snooze_and_realert(void) {
    Pomodoro p = finished_work(4);
    logic_snooze(&p, MIN_MS(25));
    CHECK(p.snoozed && p.snooze_deadline_ms == MIN_MS(25) + SNOOZE_MS);
    CHECK(!logic_tick(&p, p.snooze_deadline_ms - 1));
    CHECK(logic_tick(&p, p.snooze_deadline_ms));
    CHECK(!p.snoozed && p.state == STATE_ALERTING && p.phase == PHASE_SHORT_BREAK);
    CHECK(!logic_tick(&p, p.snooze_deadline_ms + 1));
    logic_snooze(&p, p.snooze_deadline_ms + 1);  /* 可再次推迟 */
    CHECK(p.snoozed);
}

static void test_snooze_requires_alerting(void) {
    Pomodoro p = make_idle(4);
    logic_snooze(&p, 0); CHECK(!p.snoozed);
    logic_start(&p, 0); logic_snooze(&p, 1000); CHECK(!p.snoozed);
}

static void test_skip_short_break(void) {
    Pomodoro p = finished_work(4);
    CHECK(logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.cycle_progress == 1 && p.today_count == 1);
    CHECK(p.remaining_ms == MIN_MS(25) && !p.snoozed);
}

static void test_skip_long_break_resets_progress(void) {
    Pomodoro p = make_idle(2);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));   /* -> ALERTING 短休息 */
    CHECK(p.phase == PHASE_SHORT_BREAK);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(5));    /* -> ALERTING 工作 */
    CHECK(p.phase == PHASE_WORK && p.state == STATE_ALERTING);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));   /* 第 2 个番茄 -> 长休息 */
    CHECK(p.phase == PHASE_LONG_BREAK && p.cycle_progress == 2);
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK && p.cycle_progress == 0);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));
    CHECK(p.phase == PHASE_SHORT_BREAK);              /* 不再每段触发长休息 */
}

static void test_skip_break_guard(void) {
    Pomodoro p = make_idle(4);
    CHECK(!logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    logic_start(&p, 0);
    logic_skip_break(&p);
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_WORK);
    logic_tick(&p, MIN_MS(25));
    logic_start(&p, 0); logic_tick(&p, MIN_MS(5));    /* ALERTING，下一段工作 */
    CHECK(!logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_ALERTING && p.phase == PHASE_WORK);
}

static void test_dismiss_alert(void) {
    Pomodoro p = finished_work(4);
    logic_snooze(&p, MIN_MS(25));
    logic_dismiss_alert(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_SHORT_BREAK);
    CHECK(p.remaining_ms == MIN_MS(5) && !p.snoozed);
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_auto_start_runs_next_phase(void) {
    Pomodoro p = make_idle(2);
    CHECK(p.settings.auto_start);
    logic_start(&p, 0);
    CHECK(logic_tick(&p, MIN_MS(25)));
    /* 自动模式：应用层在到点后立即 logic_start，下一段开始计时 */
    logic_start(&p, MIN_MS(25));
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_SHORT_BREAK);
    CHECK(p.deadline_ms == MIN_MS(25) + MIN_MS(5));
    CHECK(logic_remaining_ms(&p, MIN_MS(25)) == MIN_MS(5));
    CHECK(logic_can_skip_break(&p));          /* 休息进行中可跳过 */
    CHECK(logic_tick(&p, MIN_MS(30)));
    logic_start(&p, MIN_MS(30));
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_WORK);
    CHECK(p.deadline_ms == MIN_MS(30) + MIN_MS(25));
    CHECK(!logic_can_skip_break(&p));         /* 工作进行中不可跳过 */
    CHECK(logic_tick(&p, MIN_MS(55)));        /* 第 2 个番茄 -> 长休息 */
    logic_start(&p, MIN_MS(55));
    CHECK(p.phase == PHASE_LONG_BREAK && p.state == STATE_RUNNING);
    CHECK(logic_can_skip_break(&p));
    CHECK(logic_tick(&p, MIN_MS(70)));
    logic_start(&p, MIN_MS(70));
    CHECK(p.phase == PHASE_WORK && p.cycle_progress == 0 && p.state == STATE_RUNNING);
    CHECK(p.deadline_ms == MIN_MS(70) + MIN_MS(25));
}

static void test_auto_start_skip_break_while_running(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    logic_tick(&p, MIN_MS(25));
    logic_start(&p, MIN_MS(25));              /* 自动开始短休息 */
    CHECK(logic_can_skip_break(&p));
    logic_pause(&p, MIN_MS(26));
    CHECK(logic_can_skip_break(&p));          /* 暂停的休息也可跳过 */
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.cycle_progress == 1 && p.today_count == 1);
    CHECK(p.remaining_ms == MIN_MS(25));
    logic_start(&p, MIN_MS(26));              /* 自动模式下跳过休息即开始工作 */
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_WORK);
    CHECK(p.deadline_ms == MIN_MS(26) + MIN_MS(25));
}

static void test_manual_mode_waits_for_click(void) {
    Settings s; logic_default_settings(&s); s.auto_start = false;
    Pomodoro p; logic_init(&p, &s, "2026-12-27");
    logic_start(&p, 0);
    CHECK(logic_tick(&p, MIN_MS(25)));
    CHECK(p.state == STATE_ALERTING && p.phase == PHASE_SHORT_BREAK);
    CHECK(logic_can_skip_break(&p));
    logic_snooze(&p, MIN_MS(25));             /* 手动模式保留 +5 分钟 */
    CHECK(p.snoozed);
    logic_start(&p, MIN_MS(25) + 1);          /* 用户点击开始休息 */
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_SHORT_BREAK);
    CHECK(!p.snoozed);
    CHECK(!logic_can_skip_break(&p));         /* 手动模式休息中不提供跳过 */
    logic_skip_break(&p);
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_SHORT_BREAK);
}

static void test_check_date_resets_and_keeps_running(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    logic_tick(&p, MIN_MS(25));                       /* 计数 1 */
    logic_start(&p, 1000);                            /* 正在短休息 */
    CHECK(!logic_check_date(&p, "2026-12-27"));
    CHECK(p.today_count == 1);
    CHECK(logic_check_date(&p, "2026-12-28"));
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
    CHECK(strcmp(p.today_date, "2026-12-28") == 0);
    CHECK(p.state == STATE_RUNNING);                  /* 当前段不被打断 */
    logic_tick(&p, 1000 + MIN_MS(5));
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_set_settings(void) {
    Settings s; logic_default_settings(&s);
    Pomodoro p = make_idle(4);
    s.work_minutes = 40;
    logic_set_settings(&p, &s);
    CHECK(p.settings.work_minutes == 40 && p.remaining_ms == MIN_MS(40));
    logic_start(&p, 0);
    Settings t = s; t.work_minutes = 10;
    logic_set_settings(&p, &t);                       /* 运行中：剩余不变 */
    CHECK(p.settings.work_minutes == 10 && p.deadline_ms == MIN_MS(40));
    Pomodoro q = make_idle(4);
    q.cycle_progress = 3;
    Settings u; logic_default_settings(&u); u.long_break_every = 2;
    logic_set_settings(&q, &u);                       /* 间隔改小：进度钳制 */
    CHECK(q.cycle_progress == 2);
    Settings v = { 0, 0, 0, 0, ALERT_NOTIFICATION, false, false };
    logic_set_settings(&q, &v);                       /* 越界设置被钳制 */
    CHECK(q.settings.work_minutes == 1 && q.settings.long_break_every == 1);
    CHECK(q.cycle_progress <= 1);
}

static void test_restore_state(void) {
    Pomodoro p = make_idle(4);
    logic_restore_state(&p, "2026-12-27", 5, 3, "2026-12-27");
    CHECK(p.today_count == 5 && p.cycle_progress == 3);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
    logic_restore_state(&p, "2026-12-27", 5, 9, "2026-12-27");
    CHECK(p.cycle_progress == 4 && p.today_count == 5);   /* 钳到间隔 */
    logic_restore_state(&p, "2026-12-27", 5, 3, "2026-12-28");
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
    CHECK(strcmp(p.today_date, "2026-12-28") == 0);
    logic_restore_state(&p, "", -2, -1, "2026-12-28");
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
}

static void test_serialize_settings_exact(void) {
    Settings s; logic_default_settings(&s);
    char buf[256];
    int n = logic_serialize_settings(&s, buf, sizeof buf);
    const char *want =
        "[settings]\nwork_minutes=25\nshort_break_minutes=5\nlong_break_minutes=15\n"
        "long_break_every=4\nalert_mode=window\nsound=1\nauto_start=1\n";
    CHECK(strcmp(buf, want) == 0 && n == (int)strlen(want));
}

static void test_serialize_settings_notification_silent(void) {
    Settings s = { 40, 7, 20, 3, ALERT_NOTIFICATION, false, false };
    char buf[256];
    logic_serialize_settings(&s, buf, sizeof buf);
    CHECK(strstr(buf, "work_minutes=40\n") != NULL);
    CHECK(strstr(buf, "alert_mode=notification\n") != NULL);
    CHECK(strstr(buf, "sound=0\n") != NULL);
    CHECK(strstr(buf, "auto_start=0\n") != NULL);
}

static void test_parse_settings_roundtrip(void) {
    Settings in = { 40, 7, 20, 3, ALERT_NOTIFICATION, false, false }, out;
    char buf[256];
    logic_serialize_settings(&in, buf, sizeof buf);
    logic_parse_settings(&out, buf);
    CHECK(out.work_minutes == 40 && out.short_break_minutes == 7);
    CHECK(out.long_break_minutes == 20 && out.long_break_every == 3);
    CHECK(out.alert_mode == ALERT_NOTIFICATION && out.sound == false);
    CHECK(out.auto_start == false);
}

static void test_parse_settings_dirty(void) {
    Settings s;
    logic_parse_settings(&s, "");
    CHECK(s.work_minutes == 25 && s.alert_mode == ALERT_WINDOW && s.sound == true);
    CHECK(s.auto_start == true);
    logic_parse_settings(&s, "[settings]\nauto_start=0\n");
    CHECK(s.auto_start == false);
    logic_parse_settings(&s, "[settings]\nauto_start=1\n");
    CHECK(s.auto_start == true);
    const char *dirty =
        "garbage line\r\n"
        "[other]\r\nwork_minutes=99\r\n"
        "[settings]\r\n; comment\r\n"
        "work_minutes = 40 \r\n"
        "short_break_minutes=-3\r\n"
        "long_break_minutes=abc\r\n"
        "long_break_every=999\r\n"
        "alert_mode=bogus\r\n"
        "sound=yes\r\n"
        "auto_start=maybe\r\n"
        "unknown_key=1\r\n";
    logic_parse_settings(&s, dirty);
    CHECK(s.work_minutes == 40);
    CHECK(s.short_break_minutes == 1);
    CHECK(s.long_break_minutes == 15);
    CHECK(s.long_break_every == 12);
    CHECK(s.alert_mode == ALERT_WINDOW && s.sound == true);
    CHECK(s.auto_start == true);              /* 非法值保持默认开 */
}

static void test_parse_saved_state(void) {
    const char *text =
        "[settings]\nwork_minutes=50\n\n[state]\n"
        "today_date=2026-12-27\ntoday_count=3\ncycle_progress=2\n";
    char date[11]; int count = -1, prog = -1;
    logic_parse_saved_state(text, date, &count, &prog);
    CHECK(strcmp(date, "2026-12-27") == 0 && count == 3 && prog == 2);
    logic_parse_saved_state("", date, &count, &prog);
    CHECK(date[0] == '\0' && count == 0 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=2026-12-27\ntoday_count=-5\ncycle_progress=x\n",
        date, &count, &prog);
    CHECK(strcmp(date, "2026-12-27") == 0 && count == 0 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=2026-12-27\ntoday_count=1\ncycle_progress=-1\n",
        date, &count, &prog);
    CHECK(count == 1 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=bad\ntoday_count=2\ncycle_progress=1\n",
        date, &count, &prog);
    CHECK(date[0] == '\0');
}

static void test_serialize_state_exact(void) {
    Pomodoro p = make_idle(4);
    p.today_count = 2; p.cycle_progress = 1;
    char buf[256];
    int n = logic_serialize_state(&p, buf, sizeof buf);
    const char *want =
        "[state]\ntoday_date=2026-12-27\ntoday_count=2\ncycle_progress=1\n";
    CHECK(strcmp(buf, want) == 0 && n == (int)strlen(want));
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
    test_snooze_and_realert();
    test_snooze_requires_alerting();
    test_skip_short_break();
    test_skip_long_break_resets_progress();
    test_skip_break_guard();
    test_dismiss_alert();
    test_auto_start_runs_next_phase();
    test_auto_start_skip_break_while_running();
    test_manual_mode_waits_for_click();
    test_check_date_resets_and_keeps_running();
    test_set_settings();
    test_restore_state();
    test_serialize_settings_exact();
    test_serialize_settings_notification_silent();
    test_parse_settings_roundtrip();
    test_parse_settings_dirty();
    test_parse_saved_state();
    test_serialize_state_exact();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
