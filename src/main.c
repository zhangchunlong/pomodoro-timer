#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include "logic.h"
#include "settings.h"
#include "resource.h"

#define PANEL_CLASS        L"PomodoroPanelWnd"
#define ALERT_CLASS        L"PomodoroAlertWnd"
#define SETTINGS_CLASS     L"PomodoroSettingsWnd"
#define WM_APP_TRAY        (WM_APP + 1)
#define WM_APP_SHOW_PANEL  (WM_APP + 2)
#define TIMER_ID_TICK      1
#define TRAY_UID           1

#define PANEL_W 260
#define PANEL_H 200

static HINSTANCE g_hInst;
static Pomodoro g_p;
static HWND g_panel, g_alert, g_settings;
static HICON g_hIcon;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;

static void today_string(char out[11]) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, 11, "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
}

static int S(HWND hwnd, int px) {
    return MulDiv(px, (int)GetDpiForWindow(hwnd), 96);
}

static void app_persist(void) {
    settings_save(&g_p);
}

static void app_emit_alert(void) {
    /* Task 9 实现提醒窗口、系统通知与提示音。 */
}

static void alert_hide(void) {
    if (g_alert) ShowWindow(g_alert, SW_HIDE);
}

static void app_sync_timer(void) {
    bool need = (g_p.state == STATE_RUNNING) ||
                (g_p.state == STATE_ALERTING && g_p.snoozed);
    if (need) SetTimer(g_panel, TIMER_ID_TICK, 1000, NULL);
    else KillTimer(g_panel, TIMER_ID_TICK);
}

static const wchar_t *state_text(void) {
    switch (g_p.state) {
    case STATE_IDLE:
        return L"准备开始：工作 / 短休息 / 长休息";
    case STATE_RUNNING:
        switch (g_p.phase) {
        case PHASE_WORK: return L"工作中";
        case PHASE_SHORT_BREAK: return L"短休息中";
        case PHASE_LONG_BREAK: return L"长休息中";
        }
        return L"";
    case STATE_PAUSED:
        return L"已暂停";
    case STATE_ALERTING:
        return g_p.snoozed ? L"时间到（提醒已推迟）" : L"时间到";
    }
    return L"";
}

static const wchar_t *primary_text(void) {
    switch (g_p.state) {
    case STATE_RUNNING:
        return L"暂停";
    case STATE_PAUSED:
        return L"继续";
    case STATE_IDLE:
    case STATE_ALERTING:
        return g_p.phase == PHASE_WORK ? L"开始工作" : L"开始休息";
    }
    return L"";
}

static void app_refresh(void) {
    char today[11];
    today_string(today);
    if (logic_check_date(&g_p, today)) app_persist();

    int64_t now = (int64_t)GetTickCount64();

    SetDlgItemTextW(g_panel, IDC_PANEL_STATE, state_text());
    SetDlgItemTextW(g_panel, IDC_PANEL_PRIMARY, primary_text());

    char mmss[8];
    if (g_p.state == STATE_ALERTING) {
        logic_format_mmss(logic_phase_duration_ms(&g_p.settings, g_p.phase), mmss);
    } else {
        logic_format_mmss(logic_remaining_ms(&g_p, now), mmss);
    }
    wchar_t time_text[8];
    int tlen = 0;
    while (mmss[tlen] != '\0' && tlen < 7) {
        time_text[tlen] = (wchar_t)(unsigned char)mmss[tlen];
        tlen++;
    }
    time_text[tlen] = L'\0';
    SetDlgItemTextW(g_panel, IDC_PANEL_TIME, time_text);

    int every = g_p.settings.long_break_every;
    if (every < 0) every = 0;
    if (every > MAX_LONG_BREAK_EVERY) every = MAX_LONG_BREAK_EVERY;
    int filled = g_p.cycle_progress;
    if (filled < 0) filled = 0;
    if (filled > every) filled = every;
    wchar_t marks[MAX_LONG_BREAK_EVERY + 1];
    for (int i = 0; i < every; i++) marks[i] = (i < filled) ? L'●' : L'○';
    marks[every] = L'\0';
    wchar_t count[64];
    swprintf(count, ARRAYSIZE(count), L"今日完成 %ls %d 个番茄", marks, g_p.today_count);
    SetDlgItemTextW(g_panel, IDC_PANEL_COUNT, count);

    ShowWindow(GetDlgItem(g_panel, IDC_PANEL_SNOOZE),
               g_p.state == STATE_ALERTING ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(g_panel, IDC_PANEL_SKIP),
               logic_can_skip_break(&g_p) ? SW_SHOW : SW_HIDE);

    app_sync_timer();
}

static void app_handle_skip(void) {
    bool was_long = (g_p.phase == PHASE_LONG_BREAK);
    logic_skip_break(&g_p);
    if (was_long) app_persist();
    alert_hide();
    app_refresh();
}

static void tray_add(void) {
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_panel;
    g_nid.uID = TRAY_UID;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_hIcon;
    lstrcpynW(g_nid.szTip, L"番茄钟", ARRAYSIZE(g_nid.szTip));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void tray_remove(void) {
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

static void panel_show(void) {
    app_refresh();
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) return;

    RECT work = mi.rcWork;
    int margin = S(g_panel, 12);
    int w = S(g_panel, PANEL_W);
    int h = S(g_panel, PANEL_H);
    SetWindowPos(g_panel, HWND_TOPMOST,
                 work.right - w - margin, work.bottom - h - margin, w, h,
                 SWP_SHOWWINDOW);
    SetForegroundWindow(g_panel);
    SetFocus(g_panel);
}

static void panel_hide(void) {
    if (g_panel) {
        ShowWindow(g_panel, SW_HIDE);
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    }
}

static void handle_command(UINT id) {
    int64_t now = (int64_t)GetTickCount64();
    switch (id) {
    case IDC_PANEL_PRIMARY:
        if (g_p.state == STATE_RUNNING) logic_pause(&g_p, now);
        else logic_start(&g_p, now);
        app_refresh();
        break;
    case IDC_PANEL_RESET:
        logic_reset(&g_p);
        app_refresh();
        break;
    case IDC_PANEL_SNOOZE:
        logic_snooze(&g_p, now);
        alert_hide();
        app_refresh();
        break;
    case IDC_PANEL_SKIP:
        app_handle_skip();
        break;
    case IDC_PANEL_CLOSE:
        panel_hide();
        break;
    default:
        break;
    }
}

static void handle_menu_command(UINT id) {
    switch (id) {
    case IDM_SHOW_PANEL:
        panel_show();
        break;
    case IDM_TOGGLE:
        handle_command(IDC_PANEL_PRIMARY);
        break;
    case IDM_RESET:
        handle_command(IDC_PANEL_RESET);
        break;
    case IDM_EXIT:
        tray_remove();
        DestroyWindow(g_panel);
        break;
    default:
        break;
    }
}

static HWND create_child(HWND parent, const wchar_t *cls, int id,
                         const wchar_t *text, DWORD style) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                           0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
}

static void panel_layout(void) {
    int m = S(g_panel, 12);
    int right = S(g_panel, PANEL_W) - m;

    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_TITLE),
               m, S(g_panel, 8), S(g_panel, 120), S(g_panel, 22), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_CLOSE),
               right - S(g_panel, 56), S(g_panel, 6), S(g_panel, 56), S(g_panel, 24), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_STATE),
               m, S(g_panel, 32), right - m, S(g_panel, 18), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_TIME),
               m, S(g_panel, 52), right - m, S(g_panel, 36), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_COUNT),
               m, S(g_panel, 90), right - m, S(g_panel, 18), TRUE);

    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_PRIMARY),
               m, S(g_panel, 116), S(g_panel, 110), S(g_panel, 28), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_RESET),
               m + S(g_panel, 116), S(g_panel, 116), S(g_panel, 56), S(g_panel, 28), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_SNOOZE),
               m + S(g_panel, 178), S(g_panel, 116), S(g_panel, 58), S(g_panel, 28), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_SKIP),
               m, S(g_panel, 150), S(g_panel, 110), S(g_panel, 28), TRUE);
}

static void panel_create_controls(HWND hwnd) {
    create_child(hwnd, L"STATIC", IDC_PANEL_TITLE, L"番茄钟", SS_LEFT);
    create_child(hwnd, L"BUTTON", IDC_PANEL_CLOSE, L"收起", BS_PUSHBUTTON);
    create_child(hwnd, L"STATIC", IDC_PANEL_STATE, L"", SS_LEFT);
    create_child(hwnd, L"STATIC", IDC_PANEL_TIME, L"", SS_LEFT);
    create_child(hwnd, L"STATIC", IDC_PANEL_COUNT, L"", SS_LEFT);
    create_child(hwnd, L"BUTTON", IDC_PANEL_PRIMARY, L"", BS_DEFPUSHBUTTON);
    create_child(hwnd, L"BUTTON", IDC_PANEL_RESET, L"重置", BS_PUSHBUTTON);
    create_child(hwnd, L"BUTTON", IDC_PANEL_SNOOZE, L"+5 分钟", BS_PUSHBUTTON);
    create_child(hwnd, L"BUTTON", IDC_PANEL_SKIP, L"跳过休息", BS_PUSHBUTTON);
}

static LRESULT CALLBACK panel_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_msgTaskbarCreated && msg == g_msgTaskbarCreated) {
        tray_add();
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        g_panel = hwnd;
        panel_create_controls(hwnd);
        panel_layout();
        app_refresh();
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_ID_TICK) {
            int64_t now = (int64_t)GetTickCount64();
            char today[11];
            today_string(today);
            if (logic_check_date(&g_p, today)) app_persist();
            if (logic_tick(&g_p, now)) {
                app_persist();
                app_emit_alert();
            }
            app_refresh();
            return 0;
        }
        break;

    case WM_APP_TRAY:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
            panel_show();
            break;
        case WM_RBUTTONUP: {
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING, IDM_SHOW_PANEL, L"打开面板");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, IDM_TOGGLE, L"开始·暂停");
                AppendMenuW(menu, MF_STRING, IDM_RESET, L"重置");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                UINT cmd = (UINT)TrackPopupMenu(menu,
                    TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                    pt.x, pt.y, 0, hwnd, NULL);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                DestroyMenu(menu);
                if (cmd) handle_menu_command(cmd);
            }
            break;
        }
        case NIN_BALLOONUSERCLICK:
            panel_show();
            break;
        case NIN_BALLOONTIMEOUT:
            break;
        }
        return 0;

    case WM_APP_SHOW_PANEL:
        panel_show();
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) panel_hide();
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            panel_hide();
            return 0;
        }
        break;

    case WM_CLOSE:
        panel_hide();
        return 0;

    case WM_COMMAND:
        if (HIWORD(wParam) == 0) {
            UINT id = LOWORD(wParam);
            if (id >= 1001 && id <= 1005) handle_menu_command(id);
            else if (id >= 1100) handle_command(id);
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;
    (void)g_settings;
    g_hInst = hInstance;

    char today[11];
    today_string(today);
    settings_load(&g_p, today);

    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\PomodoroTimerSingleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(PANEL_CLASS, NULL);
        if (existing) PostMessageW(existing, WM_APP_SHOW_PANEL, 0, 0);
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    g_hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_APP));

    WNDCLASSEXW wc;
    wc.cbSize = sizeof wc;
    wc.style = 0;
    wc.lpfnWndProc = panel_proc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = g_hInst;
    wc.hIcon = g_hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(INT_PTR)(COLOR_WINDOW + 1);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = PANEL_CLASS;
    wc.hIconSm = NULL;
    RegisterClassExW(&wc);

    g_panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, PANEL_CLASS, L"番茄钟",
                              WS_POPUP, 0, 0, 0, 0, NULL, NULL, g_hInst, NULL);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
