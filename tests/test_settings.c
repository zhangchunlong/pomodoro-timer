#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "logic.h"
#include "settings.h"

static int g_checks, g_failures;
static void check_impl(bool ok, const char *expr, int line) {
    g_checks++;
    if (!ok) { g_failures++; printf("FAIL line %d: %s\n", line, expr); }
}
#define CHECK(e) check_impl((e), #e, __LINE__)

static wchar_t g_root[MAX_PATH];

static void set_appdata(const wchar_t *sub) {
    wchar_t buf[MAX_PATH];
    swprintf(buf, MAX_PATH, L"%ls\\%ls", g_root, sub ? sub : L"");
    SetEnvironmentVariableW(L"APPDATA", buf);
}

static void make_dir(const wchar_t *rel) {
    wchar_t path[MAX_PATH];
    int n = swprintf(path, MAX_PATH, L"%ls\\%ls", g_root, rel);
    if (n > 0 && n < MAX_PATH) CreateDirectoryW(path, NULL);
}

static bool write_file_bytes(const wchar_t *rel, const char *data, DWORD len) {
    wchar_t path[MAX_PATH];
    int n = swprintf(path, MAX_PATH, L"%ls\\%ls", g_root, rel);
    if (n < 0 || n >= MAX_PATH) return false;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data, len, &written, NULL);
    CloseHandle(h);
    return ok && written == len;
}

static bool read_file_text(const wchar_t *rel, char *buf, DWORD cap) {
    wchar_t path[MAX_PATH];
    int n = swprintf(path, MAX_PATH, L"%ls\\%ls", g_root, rel);
    if (n < 0 || n >= MAX_PATH) return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, cap - 1, &got, NULL);
    CloseHandle(h);
    if (!ok) return false;
    buf[got] = '\0';
    return true;
}

static void remove_rel(const wchar_t *rel, bool is_dir) {
    wchar_t path[MAX_PATH];
    int n = swprintf(path, MAX_PATH, L"%ls\\%ls", g_root, rel);
    if (n < 0 || n >= MAX_PATH) return;
    if (is_dir) RemoveDirectoryW(path);
    else DeleteFileW(path);
}

static void remove_tree(void) {
    static const wchar_t *const subtests[] = {
        L"missing", L"roundtrip", L"rollover", L"番茄 测试", L"corrupt", L"fail"
    };
    for (size_t i = 0; i < sizeof subtests / sizeof subtests[0]; i++) {
        wchar_t rel[MAX_PATH];
        swprintf(rel, MAX_PATH, L"%ls\\PomodoroTimer\\settings.ini", subtests[i]);
        remove_rel(rel, false);
        swprintf(rel, MAX_PATH, L"%ls\\PomodoroTimer", subtests[i]);
        remove_rel(rel, true);
    }
    remove_rel(L"fail\\PomodoroTimer", false);
    for (size_t i = 0; i < sizeof subtests / sizeof subtests[0]; i++) {
        remove_rel(subtests[i], true);
    }
    RemoveDirectoryW(g_root);
}

static void test_load_missing_defaults(void) {
    set_appdata(L"missing");
    make_dir(L"missing");
    Pomodoro p;
    CHECK(!settings_load(&p, "2026-12-27"));
    CHECK(p.state == STATE_IDLE && p.settings.work_minutes == 25);
    CHECK(p.settings.auto_start == true);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
}

static void test_roundtrip_and_day_change(void) {
    set_appdata(L"roundtrip");
    make_dir(L"roundtrip");
    Pomodoro p;
    settings_load(&p, "2026-12-27");
    p.settings.work_minutes = 40; p.settings.short_break_minutes = 7;
    p.settings.long_break_minutes = 20; p.settings.long_break_every = 3;
    p.settings.alert_mode = ALERT_NOTIFICATION; p.settings.sound = false;
    p.settings.auto_start = false;
    p.today_count = 3; p.cycle_progress = 2;
    CHECK(settings_save(&p));
    Pomodoro q;
    CHECK(settings_load(&q, "2026-12-27"));
    CHECK(q.settings.work_minutes == 40 && q.settings.short_break_minutes == 7);
    CHECK(q.settings.long_break_minutes == 20 && q.settings.long_break_every == 3);
    CHECK(q.settings.alert_mode == ALERT_NOTIFICATION && q.settings.sound == false);
    CHECK(q.settings.auto_start == false);
    CHECK(q.today_count == 3 && q.cycle_progress == 2);
    Pomodoro r;
    CHECK(settings_load(&r, "2026-12-28"));            /* 跨天恢复 → 状态归零、设置保留 */
    CHECK(r.today_count == 0 && r.cycle_progress == 0);
    CHECK(strcmp(r.today_date, "2026-12-28") == 0 && r.settings.work_minutes == 40);
    CHECK(r.settings.auto_start == false);
}

static void test_startup_rollover_persists(void) {
    set_appdata(L"rollover");
    make_dir(L"rollover");
    make_dir(L"rollover\\PomodoroTimer");
    const char *ini =
        "[settings]\n"
        "work_minutes=30\n"
        "short_break_minutes=6\n"
        "long_break_minutes=25\n"
        "long_break_every=5\n"
        "alert_mode=window\n"
        "sound=1\n"
        "[state]\n"
        "today_date=2026-12-26\n"
        "today_count=2\n"
        "cycle_progress=3\n";
    CHECK(write_file_bytes(L"rollover\\PomodoroTimer\\settings.ini", ini,
                           (DWORD)strlen(ini)));
    Pomodoro p;
    CHECK(settings_load(&p, "2026-12-27"));
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0 && p.settings.work_minutes == 30);
    CHECK(p.settings.auto_start == true);              /* 旧配置缺 auto_start → 默认开 */
    char disk[1024];
    disk[0] = '\0';
    CHECK(read_file_text(L"rollover\\PomodoroTimer\\settings.ini", disk, sizeof disk));
    CHECK(strstr(disk, "today_date=2026-12-27") != NULL);
    CHECK(strstr(disk, "today_date=2026-12-26") == NULL);
    CHECK(strstr(disk, "today_count=0") != NULL);
    CHECK(strstr(disk, "cycle_progress=0") != NULL);
    CHECK(strstr(disk, "work_minutes=30") != NULL);
    CHECK(strstr(disk, "auto_start=1") != NULL);
}

static void test_unicode_and_space_path(void) {
    set_appdata(L"番茄 测试");
    make_dir(L"番茄 测试");
    Pomodoro p; settings_load(&p, "2026-12-27");
    p.settings.work_minutes = 44;
    CHECK(settings_save(&p));
    Pomodoro q;
    CHECK(settings_load(&q, "2026-12-27"));
    CHECK(q.settings.work_minutes == 44);
}

static void test_corrupt_file(void) {
    set_appdata(L"corrupt");
    make_dir(L"corrupt");
    make_dir(L"corrupt\\PomodoroTimer");
    const char *garbage = "garbage\n[settings]\nwork_minutes=abc\n";
    write_file_bytes(L"corrupt\\PomodoroTimer\\settings.ini", garbage,
                     (DWORD)strlen(garbage));
    Pomodoro p;
    settings_load(&p, "2026-12-27");
    CHECK(p.settings.work_minutes == 25 && p.state == STATE_IDLE);
    CHECK(p.settings.auto_start == true);
}

static void test_save_failure(void) {
    set_appdata(L"fail");
    make_dir(L"fail");
    write_file_bytes(L"fail\\PomodoroTimer", "", 0);
    Pomodoro p; settings_load(&p, "2026-12-27");
    CHECK(!settings_save(&p));
}

int main(void) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(g_root, MAX_PATH, L"%lsPomodoroTimerTest-%llu", tmp,
             (unsigned long long)GetTickCount64());
    CreateDirectoryW(g_root, NULL);
    set_appdata(NULL);
    test_load_missing_defaults();
    test_roundtrip_and_day_change();
    test_startup_rollover_persists();
    test_unicode_and_space_path();
    test_corrupt_file();
    test_save_failure();
    remove_tree();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
