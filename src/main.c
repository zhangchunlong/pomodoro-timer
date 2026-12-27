#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>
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

#define PANEL_W 280
#define PANEL_H_IDLE 216
#define PANEL_H_ALERT 260
#define ALERT_W 320
#define ALERT_H 208
#define SETTINGS_W 360
#define SETTINGS_H 366

#define CLR_ACCENT        RGB(0xD9, 0x4B, 0x3F)
#define CLR_ACCENT_HOVER  RGB(0xC2, 0x3E, 0x33)
#define CLR_ACCENT_DOWN   RGB(0xA8, 0x33, 0x29)
#define CLR_TEXT          RGB(0x1F, 0x23, 0x28)
#define CLR_TEXT_SOFT     RGB(0x6B, 0x72, 0x80)
#define CLR_DOT_EMPTY     RGB(0xC9, 0xCE, 0xD5)
#define CLR_BTN_BG        RGB(0xF1, 0xF3, 0xF5)
#define CLR_BTN_HOVER     RGB(0xE6, 0xE9, 0xED)
#define CLR_BTN_DOWN      RGB(0xD8, 0xDC, 0xE2)
#define CLR_AMBER         RGB(0xB4, 0x53, 0x09)
#define CLR_EDIT_BORDER   RGB(0xD5, 0xD9, 0xDF)
#define CLR_DIVIDER       RGB(0xEC, 0xEE, 0xF1)

#define IDC_SET_LABEL_WORK  1311
#define IDC_SET_LABEL_SHORT 1312
#define IDC_SET_LABEL_LONG  1313
#define IDC_SET_LABEL_EVERY 1314

static HINSTANCE g_hInst;
static Pomodoro g_p;
static HWND g_panel, g_alert, g_settings;
static HICON g_hIcon;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;
static HFONT g_panel_font, g_panel_big, g_panel_title;
static HFONT g_alert_font, g_alert_big, g_alert_title;
static HFONT g_settings_font;
static HWND g_hover_btn;
static HBRUSH g_white_brush;
static int g_settings_focus_edit;

static void today_string(char out[11]) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, 11, "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
}

static int S(HWND hwnd, int px) {
    return MulDiv(px, (int)GetDpiForWindow(hwnd), 96);
}

static bool monitor_work_rect(HWND hwnd, HMONITOR mon, RECT *work) {
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!mon || !GetMonitorInfoW(mon, &mi)) {
        mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(mon, &mi)) return false;
    }
    *work = mi.rcWork;
    return true;
}

static HFONT make_ui_font(UINT dpi) {
    NONCLIENTMETRICSW ncm;
    ncm.cbSize = sizeof ncm;
    LOGFONTW lf;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) {
        lf = ncm.lfMessageFont;
        UINT sys_dpi = GetDpiForSystem();
        if (sys_dpi == 0) sys_dpi = 96;
        lf.lfHeight = MulDiv(lf.lfHeight, (int)dpi, (int)sys_dpi);
    } else {
        ZeroMemory(&lf, sizeof lf);
        lf.lfHeight = -MulDiv(12, (int)dpi, 96);
        lf.lfWeight = FW_NORMAL;
        lstrcpynW(lf.lfFaceName, L"Segoe UI", ARRAYSIZE(lf.lfFaceName));
    }
    return CreateFontIndirectW(&lf);
}

static HFONT make_big_font(UINT dpi) {
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof lf);
    lf.lfHeight = -MulDiv(42, (int)dpi, 96);
    lf.lfWeight = FW_SEMIBOLD;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(lf.lfFaceName, L"Segoe UI", ARRAYSIZE(lf.lfFaceName));
    return CreateFontIndirectW(&lf);
}

static HFONT make_title_font(UINT dpi, int px) {
    NONCLIENTMETRICSW ncm;
    ncm.cbSize = sizeof ncm;
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof lf);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) {
        lf = ncm.lfMessageFont;
    } else {
        lstrcpynW(lf.lfFaceName, L"Segoe UI", ARRAYSIZE(lf.lfFaceName));
    }
    lf.lfHeight = -MulDiv(px, (int)dpi, 96);
    lf.lfWeight = FW_SEMIBOLD;
    lf.lfQuality = CLEARTYPE_QUALITY;
    return CreateFontIndirectW(&lf);
}

static void set_children_font(HWND parent, HFONT ui, HFONT big, int big_id) {
    for (HWND c = GetWindow(parent, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        HFONT f = (big_id != 0 && GetDlgCtrlID(c) == big_id && big) ? big : ui;
        SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    }
}

static void set_child_font(HWND parent, int id, HFONT f) {
    HWND c = GetDlgItem(parent, id);
    if (c && f) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
}

static HBRUSH white_brush(void) {
    if (!g_white_brush) g_white_brush = CreateSolidBrush(RGB(0xFF, 0xFF, 0xFF));
    return g_white_brush;
}

static void fill_round(HDC dc, RECT r, int radius, COLORREF color) {
    if (radius < 1) radius = 1;
    HBRUSH b = CreateSolidBrush(color);
    HBRUSH oldb = (HBRUSH)SelectObject(dc, b);
    HPEN oldp = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldp);
    SelectObject(dc, oldb);
    DeleteObject(b);
}

static void outline_round(HDC dc, RECT r, int radius, COLORREF color) {
    if (radius < 1) radius = 1;
    HPEN p = CreatePen(PS_SOLID, 1, color);
    HPEN oldp = (HPEN)SelectObject(dc, p);
    HBRUSH oldb = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldp);
    SelectObject(dc, oldb);
    DeleteObject(p);
}

static void hover_reset(void) {
    if (g_hover_btn) {
        HWND old = g_hover_btn;
        g_hover_btn = NULL;
        if (IsWindow(old)) InvalidateRect(old, NULL, TRUE);
    }
}

static int button_kind(UINT id) {
    switch (id) {
    case IDC_PANEL_PRIMARY:
    case IDC_ALERT_PRIMARY:
    case IDC_SET_SAVE:
        return 0; /* accent fill */
    case IDC_PANEL_CLOSE:
    case IDC_PANEL_SETTINGS:
        return 2; /* ghost */
    default:
        return 1; /* light fill */
    }
}

static void draw_button(const DRAWITEMSTRUCT *dis) {
    HWND hw = dis->hwndItem;
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    int kind = button_kind(dis->CtlID);
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hover = g_hover_btn == hw;
    bool focused = ((dis->itemState & ODS_FOCUS) != 0) &&
                   ((dis->itemState & ODS_NOFOCUSRECT) == 0);
    int radius = S(hw, kind == 2 ? 6 : 8);
    COLORREF bg, fg;
    if (kind == 0) {
        bg = pressed ? CLR_ACCENT_DOWN : hover ? CLR_ACCENT_HOVER : CLR_ACCENT;
        fg = RGB(0xFF, 0xFF, 0xFF);
    } else if (kind == 1) {
        bg = pressed ? CLR_BTN_DOWN : hover ? CLR_BTN_HOVER : CLR_BTN_BG;
        fg = CLR_TEXT;
    } else {
        bg = pressed ? CLR_BTN_DOWN : hover ? CLR_BTN_HOVER : RGB(0xFF, 0xFF, 0xFF);
        fg = (pressed || hover) ? CLR_TEXT : CLR_TEXT_SOFT;
    }
    FillRect(dc, &rc, white_brush());
    RECT r = rc;
    int inset = S(hw, 1);
    InflateRect(&r, -inset, -inset);
    fill_round(dc, r, radius, bg);
    if (focused) {
        RECT fr = r;
        int fi = S(hw, 3);
        InflateRect(&fr, -fi, -fi);
        outline_round(dc, fr, S(hw, kind == 2 ? 4 : 5),
                      kind == 0 ? RGB(0xFF, 0xFF, 0xFF) : CLR_ACCENT);
    }
    wchar_t text[64];
    text[0] = L'\0';
    GetWindowTextW(hw, text, ARRAYSIZE(text));
    HFONT f = (HFONT)SendMessageW(hw, WM_GETFONT, 0, 0);
    HFONT oldf = f ? (HFONT)SelectObject(dc, f) : NULL;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (oldf) SelectObject(dc, oldf);
}

static void draw_count(const DRAWITEMSTRUCT *dis) {
    HWND hw = dis->hwndItem;
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    FillRect(dc, &rc, white_brush());
    wchar_t text[128];
    text[0] = L'\0';
    GetWindowTextW(hw, text, ARRAYSIZE(text));
    HFONT f = (HFONT)SendMessageW(hw, WM_GETFONT, 0, 0);
    HFONT oldf = f ? (HFONT)SelectObject(dc, f) : NULL;
    SetBkMode(dc, TRANSPARENT);

    const wchar_t *tok[8];
    int tlen[8];
    int nt = 0;
    const wchar_t *p = text;
    while (*p && nt < 8) {
        while (*p == L' ') p++;
        if (!*p) break;
        const wchar_t *s = p;
        while (*p && *p != L' ') p++;
        tok[nt] = s;
        tlen[nt] = (int)(p - s);
        nt++;
    }
    if (nt < 2) {
        SetTextColor(dc, CLR_TEXT_SOFT);
        DrawTextW(dc, text, -1, &rc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (oldf) SelectObject(dc, oldf);
        return;
    }
    SIZE sz[8];
    SIZE sp;
    GetTextExtentPoint32W(dc, L" ", 1, &sp);
    int total = 0;
    for (int i = 0; i < nt; i++) {
        GetTextExtentPoint32W(dc, tok[i], tlen[i], &sz[i]);
        total += sz[i].cx + (i ? sp.cx : 0);
    }
    int x = rc.left + ((rc.right - rc.left) - total) / 2;
    for (int i = 0; i < nt; i++) {
        if (i) x += sp.cx;
        if (i == 1) {
            /* cycle-progress marks: filled dots in accent, empty in light grey */
            for (int k = 0; k < tlen[i]; k++) {
                SIZE cs;
                GetTextExtentPoint32W(dc, tok[i] + k, 1, &cs);
                SetTextColor(dc, tok[i][k] == L'●' ? CLR_ACCENT : CLR_DOT_EMPTY);
                RECT tr = { x, rc.top, x + cs.cx, rc.bottom };
                DrawTextW(dc, tok[i] + k, 1, &tr,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                x += cs.cx;
            }
        } else {
            SetTextColor(dc, CLR_TEXT_SOFT);
            RECT tr = { x, rc.top, x + sz[i].cx, rc.bottom };
            DrawTextW(dc, tok[i], tlen[i], &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            x += sz[i].cx;
        }
    }
    if (oldf) SelectObject(dc, oldf);
}

static void paint_surface(HWND hwnd, HDC dc) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    FillRect(dc, &rc, white_brush());
    RECT bar = { rc.left, rc.top, rc.right, rc.top + S(hwnd, 4) };
    HBRUSH b = CreateSolidBrush(CLR_ACCENT);
    FillRect(dc, &bar, b);
    DeleteObject(b);
}

static COLORREF static_text_color(int id) {
    switch (id) {
    case IDC_PANEL_STATE:
        switch (g_p.state) {
        case STATE_RUNNING: return CLR_ACCENT;
        case STATE_PAUSED: return CLR_AMBER;
        case STATE_ALERTING: return g_p.snoozed ? CLR_AMBER : CLR_ACCENT;
        default: return CLR_TEXT_SOFT;
        }
    case IDC_PANEL_COUNT:
    case IDC_ALERT_SUBTITLE:
        return CLR_TEXT_SOFT;
    case IDC_ALERT_TITLE:
        return CLR_ACCENT;
    case IDC_PANEL_TITLE:
    case IDC_PANEL_TIME:
    case IDC_ALERT_TIME:
    default:
        return CLR_TEXT;
    }
}

static LRESULT handle_ctlcolor(UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC dc = (HDC)wParam;
    HWND ctl = (HWND)lParam;
    int id = ctl ? GetDlgCtrlID(ctl) : 0;
    if (msg == WM_CTLCOLOREDIT) {
        SetBkColor(dc, RGB(0xFF, 0xFF, 0xFF));
        SetTextColor(dc, CLR_TEXT);
        return (LRESULT)white_brush();
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, static_text_color(id));
    return (LRESULT)white_brush();
}

static LRESULT handle_drawitem(LPARAM lParam) {
    DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
    if (!dis) return FALSE;
    if (dis->CtlType == ODT_BUTTON && dis->CtlID >= 1100) {
        draw_button(dis);
        return TRUE;
    }
    if (dis->CtlType == ODT_STATIC && dis->CtlID == IDC_PANEL_COUNT) {
        draw_count(dis);
        return TRUE;
    }
    return FALSE;
}

static LRESULT CALLBACK button_subclass_proc(HWND hwnd, UINT msg, WPARAM wParam,
                                             LPARAM lParam, UINT_PTR idSubclass,
                                             DWORD_PTR refData) {
    (void)idSubclass;
    (void)refData;
    switch (msg) {
    case WM_MOUSEMOVE: {
        if (g_hover_btn != hwnd) {
            hover_reset();
            g_hover_btn = hwnd;
            InvalidateRect(hwnd, NULL, TRUE);
        }
        TRACKMOUSEEVENT tme;
        tme.cbSize = sizeof tme;
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        tme.dwHoverTime = 0;
        TrackMouseEvent(&tme);
        break;
    }
    case WM_MOUSELEAVE:
        if (g_hover_btn == hwnd) {
            g_hover_btn = NULL;
            InvalidateRect(hwnd, NULL, TRUE);
        }
        break;
    case WM_NCDESTROY:
        if (g_hover_btn == hwnd) g_hover_btn = NULL;
        RemoveWindowSubclass(hwnd, button_subclass_proc, 1);
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static void app_persist(void) {
    settings_save(&g_p);
}

static void alert_show(void);
static void notify_alert(void);
static void show_settings(void);
static void alert_anchor(HWND hwnd, HMONITOR mon, UINT flags);
static void settings_anchor(HWND hwnd, HMONITOR mon, UINT flags);
static void panel_anchor(HWND hwnd, HMONITOR mon, UINT flags);
static void panel_layout(void);
static int panel_h_logical(void);

static void app_emit_alert(void) {
    if (g_p.settings.sound) {
        PlaySoundW(L"SystemNotification", NULL,
                   SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
    }
    if (g_p.settings.alert_mode == ALERT_WINDOW) alert_show();
    else notify_alert();
}

static void alert_hide(void) {
    if (g_alert) ShowWindow(g_alert, SW_HIDE);
    hover_reset();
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
    InvalidateRect(GetDlgItem(g_panel, IDC_PANEL_COUNT), NULL, FALSE);

    panel_layout();
    if (g_panel && IsWindowVisible(g_panel)) {
        RECT wr;
        GetWindowRect(g_panel, &wr);
        if (wr.bottom - wr.top != S(g_panel, panel_h_logical()))
            panel_anchor(g_panel, NULL, SWP_NOACTIVATE);
    }

    app_sync_timer();
}

static void app_handle_skip(void) {
    if (!logic_can_skip_break(&g_p)) return;
    bool was_long = (g_p.phase == PHASE_LONG_BREAK);
    logic_skip_break(&g_p);
    /* 自动模式：跳过休息后直接开始工作，不再等待点击 */
    if (g_p.settings.auto_start)
        logic_start(&g_p, (int64_t)GetTickCount64());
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

static int panel_h_logical(void) {
    return (g_p.state == STATE_ALERTING || logic_can_skip_break(&g_p))
               ? PANEL_H_ALERT : PANEL_H_IDLE;
}

static void panel_anchor(HWND hwnd, HMONITOR mon, UINT flags) {
    RECT work;
    if (!monitor_work_rect(hwnd, mon, &work)) return;
    int margin = S(hwnd, 12);
    int w = S(hwnd, PANEL_W);
    int h = S(hwnd, panel_h_logical());
    SetWindowPos(hwnd, HWND_TOPMOST,
                 work.right - w - margin, work.bottom - h - margin,
                 w, h, flags);
}

static void panel_show(void) {
    hover_reset();
    app_refresh();
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    RECT work;
    if (!monitor_work_rect(g_panel, mon, &work)) return;

    int margin = S(g_panel, 12);
    int w = S(g_panel, PANEL_W);
    int h = S(g_panel, panel_h_logical());
    UINT dpi_before = GetDpiForWindow(g_panel);
    SetWindowPos(g_panel, HWND_TOPMOST,
                 work.right - w - margin, work.bottom - h - margin, w, h,
                 SWP_SHOWWINDOW);
    /* The move may land on a monitor with a different DPI; re-anchor with
       the window's current DPI (WM_DPICHANGED also re-anchors). */
    if (GetDpiForWindow(g_panel) != dpi_before)
        panel_anchor(g_panel, mon, SWP_SHOWWINDOW);
    SetForegroundWindow(g_panel);
    SetFocus(g_panel);
}

static void panel_hide(void) {
    if (g_panel) {
        ShowWindow(g_panel, SW_HIDE);
        hover_reset();
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    }
}

static int read_setting_int(HWND dlg, int id, int fallback) {
    wchar_t text[32];
    text[0] = L'\0';
    GetWindowTextW(GetDlgItem(dlg, id), text, ARRAYSIZE(text));
    bool has_digit = false;
    for (const wchar_t *p = text; *p; p++) {
        if (*p >= L'0' && *p <= L'9') {
            has_digit = true;
            break;
        }
    }
    if (!has_digit) return fallback;
    return (int)wcstol(text, NULL, 10);
}

static void handle_command(UINT id) {
    int64_t now = (int64_t)GetTickCount64();
    switch (id) {
    case IDC_PANEL_PRIMARY:
        if (g_p.state == STATE_RUNNING) {
            logic_pause(&g_p, now);
        } else {
            bool was_alerting = (g_p.state == STATE_ALERTING);
            logic_start(&g_p, now);
            if (was_alerting) alert_hide();
        }
        app_refresh();
        break;
    case IDC_PANEL_RESET:
        logic_reset(&g_p);
        alert_hide();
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
    case IDC_PANEL_SETTINGS:
        show_settings();
        break;
    case IDC_SET_SAVE: {
        Settings ns = g_p.settings;
        ns.work_minutes = read_setting_int(g_settings, IDC_SET_WORK, ns.work_minutes);
        ns.short_break_minutes = read_setting_int(g_settings, IDC_SET_SHORT, ns.short_break_minutes);
        ns.long_break_minutes = read_setting_int(g_settings, IDC_SET_LONG, ns.long_break_minutes);
        ns.long_break_every = read_setting_int(g_settings, IDC_SET_EVERY, ns.long_break_every);
        logic_clamp_settings(&ns);
        ns.alert_mode = IsDlgButtonChecked(g_settings, IDC_SET_MODE_NOTIFY) == BST_CHECKED
                            ? ALERT_NOTIFICATION : ALERT_WINDOW;
        ns.sound = IsDlgButtonChecked(g_settings, IDC_SET_SOUND) == BST_CHECKED;
        ns.auto_start = IsDlgButtonChecked(g_settings, IDC_SET_AUTO_START) == BST_CHECKED;
        logic_set_settings(&g_p, &ns);
        /* 手动等待提醒期间打开「自动开始下一段」：立刻开始下一段 */
        if (ns.auto_start && g_p.state == STATE_ALERTING) logic_start(&g_p, now);
        app_persist();
        ShowWindow(g_settings, SW_HIDE);
        hover_reset();
        app_refresh();
        break;
    }
    case IDC_SET_CANCEL:
        ShowWindow(g_settings, SW_HIDE);
        hover_reset();
        break;
    case IDC_ALERT_PRIMARY:
        /* 手动模式：开始下一段；自动模式（下一段已计时）：等同「知道了」 */
        if (g_p.state == STATE_ALERTING) logic_start(&g_p, now);
        alert_hide();
        app_refresh();
        break;
    case IDC_ALERT_SNOOZE:
        logic_snooze(&g_p, now);
        alert_hide();
        app_refresh();
        break;
    case IDC_ALERT_SKIP:
        app_handle_skip();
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
    case IDM_SETTINGS:
        show_settings();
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
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    if (c && lstrcmpW(cls, L"BUTTON") == 0 &&
        (style & BS_TYPEMASK) == BS_OWNERDRAW)
        SetWindowSubclass(c, button_subclass_proc, 1, 0);
    return c;
}

static void panel_layout(void) {
    int w = S(g_panel, PANEL_W);
    int m = S(g_panel, 20);
    int inner = w - 2 * m;
    int gap = S(g_panel, 8);
    int sw = S(g_panel, 52);
    int rw = S(g_panel, 56);

    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_TITLE),
               m, S(g_panel, 14), inner - sw - gap, S(g_panel, 24), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_CLOSE),
               w - m - S(g_panel, 48), S(g_panel, 12), S(g_panel, 48), S(g_panel, 26), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_STATE),
               m, S(g_panel, 44), inner, S(g_panel, 20), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_TIME),
               m, S(g_panel, 66), inner, S(g_panel, 62), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_COUNT),
               m, S(g_panel, 132), inner, S(g_panel, 20), TRUE);

    int set_x = w - m - sw;
    int reset_x = set_x - gap - rw;
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_PRIMARY),
               m, S(g_panel, 164), reset_x - gap - m, S(g_panel, 36), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_RESET),
               reset_x, S(g_panel, 164), rw, S(g_panel, 36), TRUE);
    MoveWindow(GetDlgItem(g_panel, IDC_PANEL_SETTINGS),
               set_x, S(g_panel, 164), sw, S(g_panel, 36), TRUE);

    HWND snz = GetDlgItem(g_panel, IDC_PANEL_SNOOZE);
    HWND skp = GetDlgItem(g_panel, IDC_PANEL_SKIP);
    bool show_snooze = snz && ((GetWindowLongPtrW(snz, GWL_STYLE) & WS_VISIBLE) != 0);
    bool show_skip = skp && ((GetWindowLongPtrW(skp, GWL_STYLE) & WS_VISIBLE) != 0);
    int y2 = S(g_panel, 212);
    int h2 = S(g_panel, 32);
    if (show_snooze && show_skip) {
        int half = (inner - gap) / 2;
        MoveWindow(snz, m, y2, half, h2, TRUE);
        MoveWindow(skp, m + half + gap, y2, inner - half - gap, h2, TRUE);
    } else if (show_snooze) {
        MoveWindow(snz, m, y2, inner, h2, TRUE);
    } else if (show_skip) {
        MoveWindow(skp, m, y2, inner, h2, TRUE);
    }
}

static void panel_create_controls(HWND hwnd) {
    create_child(hwnd, L"STATIC", IDC_PANEL_TITLE, L"番茄钟", SS_LEFT);
    create_child(hwnd, L"BUTTON", IDC_PANEL_CLOSE, L"收起", BS_OWNERDRAW);
    create_child(hwnd, L"STATIC", IDC_PANEL_STATE, L"", SS_CENTER);
    create_child(hwnd, L"STATIC", IDC_PANEL_TIME, L"", SS_CENTER);
    create_child(hwnd, L"STATIC", IDC_PANEL_COUNT, L"", SS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_PANEL_PRIMARY, L"", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_PANEL_RESET, L"重置", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_PANEL_SNOOZE, L"+5 分钟", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_PANEL_SKIP, L"跳过休息", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_PANEL_SETTINGS, L"设置", BS_OWNERDRAW);
}

static void panel_apply_fonts(HWND hwnd) {
    if (g_panel_font) DeleteObject(g_panel_font);
    if (g_panel_big) DeleteObject(g_panel_big);
    if (g_panel_title) DeleteObject(g_panel_title);
    UINT dpi = GetDpiForWindow(hwnd);
    g_panel_font = make_ui_font(dpi);
    g_panel_big = make_big_font(dpi);
    g_panel_title = make_title_font(dpi, 14);
    set_children_font(hwnd, g_panel_font, g_panel_big, IDC_PANEL_TIME);
    set_child_font(hwnd, IDC_PANEL_TITLE, g_panel_title);
}

static void panel_destroy_fonts(void) {
    if (g_panel_font) DeleteObject(g_panel_font);
    if (g_panel_big) DeleteObject(g_panel_big);
    if (g_panel_title) DeleteObject(g_panel_title);
    g_panel_font = NULL;
    g_panel_big = NULL;
    g_panel_title = NULL;
}

static void alert_outer_size(HWND ref, int *out_w, int *out_h) {
    RECT r;
    r.left = 0;
    r.top = 0;
    r.right = S(ref, ALERT_W);
    r.bottom = S(ref, ALERT_H);
    AdjustWindowRectEx(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                       WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    *out_w = r.right - r.left;
    *out_h = r.bottom - r.top;
}

static void alert_anchor(HWND hwnd, HMONITOR mon, UINT flags) {
    RECT work;
    if (!monitor_work_rect(hwnd, mon, &work)) return;
    int w, h;
    alert_outer_size(hwnd, &w, &h);
    int x = work.left + (work.right - work.left - w) / 2;
    int y = work.top + (work.bottom - work.top - h) / 2;
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, flags);
}

static void alert_layout(void) {
    int cw = S(g_alert, ALERT_W);
    int m = S(g_alert, 20);
    int inner = cw - 2 * m;

    MoveWindow(GetDlgItem(g_alert, IDC_ALERT_TITLE),
               m, S(g_alert, 18), inner, S(g_alert, 30), TRUE);
    MoveWindow(GetDlgItem(g_alert, IDC_ALERT_SUBTITLE),
               m, S(g_alert, 52), inner, S(g_alert, 20), TRUE);
    MoveWindow(GetDlgItem(g_alert, IDC_ALERT_TIME),
               m, S(g_alert, 75), inner, S(g_alert, 62), TRUE);

    int gap = S(g_alert, 8);
    int pw = S(g_alert, 100);
    int nw = S(g_alert, 84);
    int kw = S(g_alert, 92);
    int y = S(g_alert, 150);
    int bh = S(g_alert, 34);
    HWND b_primary = GetDlgItem(g_alert, IDC_ALERT_PRIMARY);
    HWND b_snooze = GetDlgItem(g_alert, IDC_ALERT_SNOOZE);
    HWND b_skip = GetDlgItem(g_alert, IDC_ALERT_SKIP);
    bool show_snooze = b_snooze && ((GetWindowLongPtrW(b_snooze, GWL_STYLE) & WS_VISIBLE) != 0);
    bool show_skip = b_skip && ((GetWindowLongPtrW(b_skip, GWL_STYLE) & WS_VISIBLE) != 0);
    int total = pw + (show_snooze ? gap + nw : 0) + (show_skip ? gap + kw : 0);
    int x = (cw - total) / 2;
    MoveWindow(b_primary, x, y, pw, bh, TRUE);
    x += pw;
    if (show_snooze) {
        x += gap;
        MoveWindow(b_snooze, x, y, nw, bh, TRUE);
        x += nw;
    }
    if (show_skip) {
        x += gap;
        MoveWindow(b_skip, x, y, kw, bh, TRUE);
    }
}

static void alert_create_controls(HWND hwnd) {
    create_child(hwnd, L"STATIC", IDC_ALERT_TITLE, L"", SS_CENTER);
    create_child(hwnd, L"STATIC", IDC_ALERT_SUBTITLE, L"", SS_CENTER);
    create_child(hwnd, L"STATIC", IDC_ALERT_TIME, L"", SS_CENTER);
    create_child(hwnd, L"BUTTON", IDC_ALERT_PRIMARY, L"", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_ALERT_SNOOZE, L"+5 分钟", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_ALERT_SKIP, L"跳过休息", BS_OWNERDRAW);
}

static void alert_show(void) {
    wchar_t title[32];
    wchar_t subtitle[64];
    wchar_t primary[32];
    bool auto_start = g_p.settings.auto_start;
    if (g_p.phase == PHASE_SHORT_BREAK) {
        lstrcpynW(title, L"工作结束", ARRAYSIZE(title));
        swprintf(subtitle, ARRAYSIZE(subtitle),
                 auto_start ? L"已开始休息 %d 分钟" : L"休息 %d 分钟",
                 g_p.settings.short_break_minutes);
        lstrcpynW(primary, auto_start ? L"知道了" : L"开始休息", ARRAYSIZE(primary));
    } else if (g_p.phase == PHASE_LONG_BREAK) {
        lstrcpynW(title, L"工作结束", ARRAYSIZE(title));
        swprintf(subtitle, ARRAYSIZE(subtitle),
                 auto_start ? L"已开始长休息 %d 分钟" : L"长休息 %d 分钟",
                 g_p.settings.long_break_minutes);
        lstrcpynW(primary, auto_start ? L"知道了" : L"开始休息", ARRAYSIZE(primary));
    } else {
        lstrcpynW(title, L"休息结束", ARRAYSIZE(title));
        lstrcpynW(subtitle, auto_start ? L"已开始工作" : L"开始工作", ARRAYSIZE(subtitle));
        lstrcpynW(primary, auto_start ? L"知道了" : L"开始工作", ARRAYSIZE(primary));
    }

    char mmss[8];
    logic_format_mmss(logic_phase_duration_ms(&g_p.settings, g_p.phase), mmss);
    wchar_t time_text[8];
    int tlen = 0;
    while (mmss[tlen] != '\0' && tlen < 7) {
        time_text[tlen] = (wchar_t)(unsigned char)mmss[tlen];
        tlen++;
    }
    time_text[tlen] = L'\0';

    SetDlgItemTextW(g_alert, IDC_ALERT_TITLE, title);
    SetDlgItemTextW(g_alert, IDC_ALERT_SUBTITLE, subtitle);
    SetDlgItemTextW(g_alert, IDC_ALERT_TIME, time_text);
    SetDlgItemTextW(g_alert, IDC_ALERT_PRIMARY, primary);
    ShowWindow(GetDlgItem(g_alert, IDC_ALERT_SNOOZE),
               (!auto_start && g_p.state == STATE_ALERTING) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(g_alert, IDC_ALERT_SKIP),
               logic_can_skip_break(&g_p) ? SW_SHOW : SW_HIDE);
    alert_layout();
    hover_reset();

    int w, h;
    alert_outer_size(g_alert, &w, &h);
    UINT dpi_before = GetDpiForWindow(g_alert);
    int x = 0, y = 0;
    POINT pt = {0, 0};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    RECT work;
    if (monitor_work_rect(g_alert, mon, &work)) {
        x = work.left + (work.right - work.left - w) / 2;
        y = work.top + (work.bottom - work.top - h) / 2;
    }

    ShowWindow(g_alert, SW_SHOWNORMAL);
    SetWindowPos(g_alert, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    /* The move may land on a monitor with a different DPI; re-center with
       the window's current DPI (WM_DPICHANGED also re-centers). */
    if (GetDpiForWindow(g_alert) != dpi_before)
        alert_anchor(g_alert, mon, SWP_NOACTIVATE);

    DWORD fg_thread = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
    DWORD cur_thread = GetCurrentThreadId();
    bool attached = (fg_thread != 0 && fg_thread != cur_thread &&
                     AttachThreadInput(fg_thread, cur_thread, TRUE));
    BringWindowToTop(g_alert);
    SetForegroundWindow(g_alert);
    SetFocus(g_alert);
    if (attached) AttachThreadInput(fg_thread, cur_thread, FALSE);

    if (GetForegroundWindow() != g_alert) {
        FLASHWINFO fi;
        fi.cbSize = sizeof fi;
        fi.hwnd = g_alert;
        fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
        fi.uCount = 0;
        fi.dwTimeout = 0;
        FlashWindowEx(&fi);
    }
}

static void notify_alert(void) {
    NOTIFYICONDATAW nid = g_nid;
    nid.uFlags = NIF_INFO;
    lstrcpynW(nid.szInfoTitle, L"番茄钟", ARRAYSIZE(nid.szInfoTitle));
    if (g_p.phase == PHASE_SHORT_BREAK) {
        swprintf(nid.szInfo, ARRAYSIZE(nid.szInfo),
                 g_p.settings.auto_start ? L"工作结束，已开始休息 %d 分钟"
                                         : L"工作结束，休息 %d 分钟",
                 g_p.settings.short_break_minutes);
    } else if (g_p.phase == PHASE_LONG_BREAK) {
        swprintf(nid.szInfo, ARRAYSIZE(nid.szInfo),
                 g_p.settings.auto_start ? L"工作结束，已开始长休息 %d 分钟"
                                         : L"工作结束，长休息 %d 分钟",
                 g_p.settings.long_break_minutes);
    } else {
        lstrcpynW(nid.szInfo,
                  g_p.settings.auto_start ? L"休息结束，已开始工作" : L"休息结束，开始工作",
                  ARRAYSIZE(nid.szInfo));
    }
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void alert_apply_fonts(HWND hwnd) {
    if (g_alert_font) DeleteObject(g_alert_font);
    if (g_alert_big) DeleteObject(g_alert_big);
    if (g_alert_title) DeleteObject(g_alert_title);
    UINT dpi = GetDpiForWindow(hwnd);
    g_alert_font = make_ui_font(dpi);
    g_alert_big = make_big_font(dpi);
    g_alert_title = make_title_font(dpi, 20);
    set_children_font(hwnd, g_alert_font, g_alert_big, IDC_ALERT_TIME);
    set_child_font(hwnd, IDC_ALERT_TITLE, g_alert_title);
}

static void alert_destroy_fonts(void) {
    if (g_alert_font) DeleteObject(g_alert_font);
    if (g_alert_big) DeleteObject(g_alert_big);
    if (g_alert_title) DeleteObject(g_alert_title);
    g_alert_font = NULL;
    g_alert_big = NULL;
    g_alert_title = NULL;
}

static LRESULT CALLBACK alert_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_alert = hwnd;
        alert_create_controls(hwnd);
        alert_apply_fonts(hwnd);
        alert_layout();
        return 0;

    case WM_DPICHANGED: {
        alert_apply_fonts(hwnd);
        alert_layout();
        alert_anchor(hwnd, NULL, SWP_NOACTIVATE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint_surface(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM:
        return handle_drawitem(lParam);

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return handle_ctlcolor(msg, wParam, lParam);

    case WM_CLOSE:
        logic_dismiss_alert(&g_p);
        alert_hide();
        app_refresh();
        return 0;

    case WM_COMMAND:
        if (HIWORD(wParam) == 0) {
            UINT id = LOWORD(wParam);
            if (id >= 1001 && id <= 1005) handle_menu_command(id);
            else if (id >= 1100) handle_command(id);
        }
        return 0;

    case WM_DESTROY:
        alert_destroy_fonts();
        g_alert = NULL;
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void settings_outer_size(HWND ref, int *out_w, int *out_h) {
    RECT r;
    r.left = 0;
    r.top = 0;
    r.right = S(ref, SETTINGS_W);
    r.bottom = S(ref, SETTINGS_H);
    AdjustWindowRectEx(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                       WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    *out_w = r.right - r.left;
    *out_h = r.bottom - r.top;
}

static void settings_anchor(HWND hwnd, HMONITOR mon, UINT flags) {
    RECT work;
    if (!monitor_work_rect(hwnd, mon, &work)) return;
    int w, h;
    settings_outer_size(hwnd, &w, &h);
    int x = work.left + (work.right - work.left - w) / 2;
    int y = work.top + (work.bottom - work.top - h) / 2;
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, flags);
}

static void settings_layout(void) {
    int m = S(g_settings, 24);
    int cw = S(g_settings, SETTINGS_W);
    int frame_x = S(g_settings, 222);
    int frame_w = S(g_settings, 114);
    int frame_h = S(g_settings, 32);

    static const struct {
        int label_id;
        int edit_id;
    } rows[4] = {
        { IDC_SET_LABEL_WORK, IDC_SET_WORK },
        { IDC_SET_LABEL_SHORT, IDC_SET_SHORT },
        { IDC_SET_LABEL_LONG, IDC_SET_LONG },
        { IDC_SET_LABEL_EVERY, IDC_SET_EVERY },
    };
    for (int i = 0; i < 4; i++) {
        int y = S(g_settings, 24) + i * S(g_settings, 44);
        MoveWindow(GetDlgItem(g_settings, rows[i].label_id),
                   m, y + S(g_settings, 6), S(g_settings, 180), S(g_settings, 20), TRUE);
        MoveWindow(GetDlgItem(g_settings, rows[i].edit_id),
                   frame_x + S(g_settings, 8), y + S(g_settings, 5),
                   frame_w - S(g_settings, 16), frame_h - S(g_settings, 10), TRUE);
    }

    int radio_y = S(g_settings, 212);
    int radio_h = S(g_settings, 24);
    MoveWindow(GetDlgItem(g_settings, IDC_SET_MODE_WINDOW),
               m, radio_y, S(g_settings, 150), radio_h, TRUE);
    MoveWindow(GetDlgItem(g_settings, IDC_SET_MODE_NOTIFY),
               m + S(g_settings, 164), radio_y, S(g_settings, 110), radio_h, TRUE);
    MoveWindow(GetDlgItem(g_settings, IDC_SET_SOUND),
               m, S(g_settings, 244), S(g_settings, 120), radio_h, TRUE);
    MoveWindow(GetDlgItem(g_settings, IDC_SET_AUTO_START),
               m, S(g_settings, 274), S(g_settings, 200), radio_h, TRUE);

    int save_w = S(g_settings, 96);
    int cancel_w = S(g_settings, 88);
    int gap = S(g_settings, 12);
    int btn_y = S(g_settings, 308);
    int btn_h = S(g_settings, 34);
    int save_x = cw - m - save_w;
    int cancel_x = save_x - gap - cancel_w;
    MoveWindow(GetDlgItem(g_settings, IDC_SET_SAVE),
               save_x, btn_y, save_w, btn_h, TRUE);
    MoveWindow(GetDlgItem(g_settings, IDC_SET_CANCEL),
               cancel_x, btn_y, cancel_w, btn_h, TRUE);
}

static void settings_paint(HWND hwnd, HDC dc) {
    paint_surface(hwnd, dc);
    int frame_x = S(hwnd, 222);
    int frame_w = S(hwnd, 114);
    int frame_h = S(hwnd, 32);
    static const int edit_ids[4] = {
        IDC_SET_WORK, IDC_SET_SHORT, IDC_SET_LONG, IDC_SET_EVERY,
    };
    for (int i = 0; i < 4; i++) {
        int y = S(hwnd, 24) + i * S(hwnd, 44);
        RECT fr = { frame_x, y, frame_x + frame_w, y + frame_h };
        bool focused = g_settings_focus_edit == edit_ids[i];
        outline_round(dc, fr, S(hwnd, 6), focused ? CLR_ACCENT : CLR_EDIT_BORDER);
    }
    int dy = S(hwnd, 198);
    int lh = S(hwnd, 1);
    if (lh < 1) lh = 1;
    int m = S(hwnd, 24);
    RECT line = { m, dy, S(hwnd, SETTINGS_W) - m, dy + lh };
    HBRUSH b = CreateSolidBrush(CLR_DIVIDER);
    FillRect(dc, &line, b);
    DeleteObject(b);
}

static void settings_create_controls(HWND hwnd) {
    create_child(hwnd, L"STATIC", IDC_SET_LABEL_WORK, L"工作时长（分钟）", SS_LEFT);
    create_child(hwnd, L"EDIT", IDC_SET_WORK, L"", ES_NUMBER | ES_AUTOHSCROLL);
    create_child(hwnd, L"STATIC", IDC_SET_LABEL_SHORT, L"短休息时长（分钟）", SS_LEFT);
    create_child(hwnd, L"EDIT", IDC_SET_SHORT, L"", ES_NUMBER | ES_AUTOHSCROLL);
    create_child(hwnd, L"STATIC", IDC_SET_LABEL_LONG, L"长休息时长（分钟）", SS_LEFT);
    create_child(hwnd, L"EDIT", IDC_SET_LONG, L"", ES_NUMBER | ES_AUTOHSCROLL);
    create_child(hwnd, L"STATIC", IDC_SET_LABEL_EVERY, L"长休息间隔（每几个番茄）", SS_LEFT);
    create_child(hwnd, L"EDIT", IDC_SET_EVERY, L"", ES_NUMBER | ES_AUTOHSCROLL);
    create_child(hwnd, L"BUTTON", IDC_SET_MODE_WINDOW, L"醒目置顶窗口",
                 BS_AUTORADIOBUTTON | WS_GROUP);
    create_child(hwnd, L"BUTTON", IDC_SET_MODE_NOTIFY, L"系统通知",
                 BS_AUTORADIOBUTTON);
    create_child(hwnd, L"BUTTON", IDC_SET_SOUND, L"提示音", BS_AUTOCHECKBOX);
    create_child(hwnd, L"BUTTON", IDC_SET_AUTO_START, L"自动开始下一段", BS_AUTOCHECKBOX);
    create_child(hwnd, L"BUTTON", IDC_SET_SAVE, L"保存", BS_OWNERDRAW);
    create_child(hwnd, L"BUTTON", IDC_SET_CANCEL, L"取消", BS_OWNERDRAW);
}

static void show_settings(void) {
    if (!g_settings) return;
    if (IsWindowVisible(g_settings)) {
        SetForegroundWindow(g_settings);
        return;
    }

    wchar_t buf[16];
    swprintf(buf, ARRAYSIZE(buf), L"%d", g_p.settings.work_minutes);
    SetDlgItemTextW(g_settings, IDC_SET_WORK, buf);
    swprintf(buf, ARRAYSIZE(buf), L"%d", g_p.settings.short_break_minutes);
    SetDlgItemTextW(g_settings, IDC_SET_SHORT, buf);
    swprintf(buf, ARRAYSIZE(buf), L"%d", g_p.settings.long_break_minutes);
    SetDlgItemTextW(g_settings, IDC_SET_LONG, buf);
    swprintf(buf, ARRAYSIZE(buf), L"%d", g_p.settings.long_break_every);
    SetDlgItemTextW(g_settings, IDC_SET_EVERY, buf);

    CheckRadioButton(g_settings, IDC_SET_MODE_WINDOW, IDC_SET_MODE_NOTIFY,
                     g_p.settings.alert_mode == ALERT_NOTIFICATION
                         ? IDC_SET_MODE_NOTIFY : IDC_SET_MODE_WINDOW);
    SendDlgItemMessageW(g_settings, IDC_SET_SOUND, BM_SETCHECK,
                        g_p.settings.sound ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_settings, IDC_SET_AUTO_START, BM_SETCHECK,
                        g_p.settings.auto_start ? BST_CHECKED : BST_UNCHECKED, 0);

    int w, h;
    settings_outer_size(g_settings, &w, &h);
    UINT dpi_before = GetDpiForWindow(g_settings);
    int x = 0, y = 0;
    POINT pt = {0, 0};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    RECT work;
    if (monitor_work_rect(g_settings, mon, &work)) {
        x = work.left + (work.right - work.left - w) / 2;
        y = work.top + (work.bottom - work.top - h) / 2;
    }

    SetWindowPos(g_settings, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    ShowWindow(g_settings, SW_SHOWNORMAL);
    /* The move may land on a monitor with a different DPI; re-center with
       the window's current DPI (WM_DPICHANGED also re-centers). */
    if (GetDpiForWindow(g_settings) != dpi_before)
        settings_anchor(g_settings, mon, SWP_NOACTIVATE);
    SetForegroundWindow(g_settings);
    SetFocus(GetDlgItem(g_settings, IDC_SET_WORK));
    hover_reset();
    InvalidateRect(g_settings, NULL, FALSE);
}

static void settings_apply_fonts(HWND hwnd) {
    if (g_settings_font) DeleteObject(g_settings_font);
    UINT dpi = GetDpiForWindow(hwnd);
    g_settings_font = make_ui_font(dpi);
    set_children_font(hwnd, g_settings_font, NULL, 0);
}

static void settings_destroy_fonts(void) {
    if (g_settings_font) DeleteObject(g_settings_font);
    g_settings_font = NULL;
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_settings = hwnd;
        settings_create_controls(hwnd);
        settings_apply_fonts(hwnd);
        settings_layout();
        return 0;

    case WM_DPICHANGED: {
        settings_apply_fonts(hwnd);
        settings_layout();
        settings_anchor(hwnd, NULL, SWP_NOACTIVATE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        settings_paint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM:
        return handle_drawitem(lParam);

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        return handle_ctlcolor(msg, wParam, lParam);

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        hover_reset();
        return 0;

    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        UINT code = HIWORD(wParam);
        if (code == EN_SETFOCUS) {
            g_settings_focus_edit = (int)id;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (code == EN_KILLFOCUS) {
            if (g_settings_focus_edit == (int)id) {
                g_settings_focus_edit = 0;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        } else if (code == 0) {
            if (id >= 1001 && id <= 1005) handle_menu_command(id);
            else if (id >= 1100) handle_command(id);
        }
        return 0;
    }

    case WM_DESTROY:
        settings_destroy_fonts();
        g_settings = NULL;
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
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
        panel_apply_fonts(hwnd);
        panel_layout();
        app_refresh();
        return 0;

    case WM_DPICHANGED: {
        panel_apply_fonts(hwnd);
        panel_layout();
        panel_anchor(hwnd, NULL, SWP_NOACTIVATE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint_surface(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM:
        return handle_drawitem(lParam);

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return handle_ctlcolor(msg, wParam, lParam);

    case WM_TIMER:
        if (wParam == TIMER_ID_TICK) {
            int64_t now = (int64_t)GetTickCount64();
            char today[11];
            today_string(today);
            if (logic_check_date(&g_p, today)) app_persist();
            if (logic_tick(&g_p, now)) {
                app_persist();
                /* 自动模式：下一段立即开始计时，提醒照常弹出 */
                if (g_p.settings.auto_start) logic_start(&g_p, now);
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
                AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"设置");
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
        panel_destroy_fonts();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;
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

    WNDCLASSEXW ac;
    ac.cbSize = sizeof ac;
    ac.style = 0;
    ac.lpfnWndProc = alert_proc;
    ac.cbClsExtra = 0;
    ac.cbWndExtra = 0;
    ac.hInstance = g_hInst;
    ac.hIcon = g_hIcon;
    ac.hCursor = LoadCursorW(NULL, IDC_ARROW);
    ac.hbrBackground = (HBRUSH)(INT_PTR)(COLOR_WINDOW + 1);
    ac.lpszMenuName = NULL;
    ac.lpszClassName = ALERT_CLASS;
    ac.hIconSm = NULL;
    RegisterClassExW(&ac);

    int aw, ah;
    alert_outer_size(g_panel, &aw, &ah);
    g_alert = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, ALERT_CLASS, L"番茄钟",
                              WS_POPUP | WS_CAPTION | WS_SYSMENU,
                              0, 0, aw, ah, NULL, NULL, g_hInst, NULL);

    WNDCLASSEXW sc;
    sc.cbSize = sizeof sc;
    sc.style = 0;
    sc.lpfnWndProc = settings_proc;
    sc.cbClsExtra = 0;
    sc.cbWndExtra = 0;
    sc.hInstance = g_hInst;
    sc.hIcon = g_hIcon;
    sc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    sc.hbrBackground = (HBRUSH)(INT_PTR)(COLOR_WINDOW + 1);
    sc.lpszMenuName = NULL;
    sc.lpszClassName = SETTINGS_CLASS;
    sc.hIconSm = NULL;
    RegisterClassExW(&sc);

    int sw, sh;
    settings_outer_size(g_panel, &sw, &sh);
    g_settings = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, SETTINGS_CLASS, L"设置",
                                 WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                 0, 0, sw, sh, NULL, NULL, g_hInst, NULL);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        /* Esc closes the panel even when focus sits on a panel child button. */
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
            g_panel && IsWindowVisible(g_panel) &&
            GetAncestor(msg.hwnd, GA_ROOT) == g_panel) {
            panel_hide();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
