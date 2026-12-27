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

int main(void) {
    test_default_settings();
    test_clamp_settings();
    test_phase_duration();
    test_format_mmss();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
