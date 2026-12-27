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
    (void)id;
}

static void handle_menu_command(UINT id) {
    switch (id) {
    case IDM_SHOW_PANEL:
        panel_show();
        break;
    case IDM_EXIT:
        tray_remove();
        DestroyWindow(g_panel);
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK panel_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_msgTaskbarCreated && msg == g_msgTaskbarCreated) {
        tray_add();
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        return 0;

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
    (void)g_alert;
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
