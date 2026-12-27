#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "settings.h"

#define APPDATA_LIMIT 1024
#define INI_MAX_BYTES (64 * 1024)

static bool build_paths(wchar_t dir[MAX_PATH], wchar_t file[MAX_PATH]) {
    wchar_t appdata[APPDATA_LIMIT];
    DWORD len = GetEnvironmentVariableW(L"APPDATA", appdata, APPDATA_LIMIT);
    const wchar_t *base = L".";
    if (len > 0 && len < APPDATA_LIMIT) base = appdata;
    int d = swprintf(dir, MAX_PATH, L"%ls\\PomodoroTimer", base);
    if (d < 0 || d >= MAX_PATH) return false;
    int f = swprintf(file, MAX_PATH, L"%ls\\PomodoroTimer\\settings.ini", base);
    if (f < 0 || f >= MAX_PATH) return false;
    return true;
}

bool settings_load(Pomodoro *p, const char *today) {
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    char text[INI_MAX_BYTES + 1];
    size_t total = 0;
    bool ok = false;

    text[0] = '\0';
    if (build_paths(dir, file)) {
        HANDLE h = CreateFileW(file, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            ok = true;
            while (total < INI_MAX_BYTES) {
                DWORD chunk = 0;
                DWORD want = (DWORD)(INI_MAX_BYTES - total);
                if (!ReadFile(h, text + total, want, &chunk, NULL)) {
                    ok = false;
                    break;
                }
                if (chunk == 0) break;
                total += chunk;
            }
            CloseHandle(h);
            text[total] = '\0';
        }
    }

    Settings s;
    logic_default_settings(&s);
    logic_parse_settings(&s, text);
    logic_init(p, &s, today);
    char date[11];
    int count = 0, progress = 0;
    logic_parse_saved_state(text, date, &count, &progress);
    logic_restore_state(p, date, count, progress, today);
    /* logic_restore_state zeroes the day's counters via logic_check_date when
       the saved date differs from today (including a missing/empty date);
       persist that rollover immediately as the spec requires. */
    char today10[11];
    snprintf(today10, sizeof today10, "%.10s", today);
    if (ok && strcmp(date, today10) != 0) settings_save(p);
    return ok;
}

bool settings_save(const Pomodoro *p) {
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    if (!build_paths(dir, file)) return false;

    char buf[1024];
    int n = logic_serialize_settings(&p->settings, buf, sizeof buf);
    if (n < 0 || (size_t)n >= sizeof buf) return false;
    buf[n++] = '\n';
    int m = logic_serialize_state(p, buf + n, sizeof buf - (size_t)n);
    if (m < 0 || (size_t)n + (size_t)m >= sizeof buf) return false;
    DWORD total = (DWORD)((size_t)n + (size_t)m);

    if (!CreateDirectoryW(dir, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS) return false;
    }

    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL write_ok = WriteFile(h, buf, total, &written, NULL);
    CloseHandle(h);
    return write_ok && written == total;
}
