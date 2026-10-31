#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "keyper.h"
#include "raw_input.h"

/* Figma "Keyper — UI" layout, drawn with GDI in 96-DPI design units and
   scaled by a world transform. Hit regions are rebuilt on every paint. */
#define APP_CLASS L"Keyper.Main.Window.1"
#define ALERT_CLASS L"Keyper.Alert.Window.2"
#define NONE CLR_INVALID
#define MAX_HITS 192
#define SIDEBAR 232
#define MARGIN 44
#define DESIGN_W 1280
#define DESIGN_H 800
#define ALERT_W 360
#define ALERT_H 159

#define C_BG RGB(247, 248, 250)
#define C_WHITE RGB(255, 255, 255)
#define C_BORDER RGB(229, 231, 235)
#define C_TEXT RGB(17, 24, 39)
#define C_SUB RGB(107, 114, 128)
#define C_MUTED RGB(156, 163, 175)
#define C_TEAL RGB(13, 148, 136)
#define C_TEAL_DARK RGB(15, 118, 110)
#define C_TEAL_LIGHT RGB(224, 242, 240)
#define C_NAV RGB(238, 241, 244)
#define C_GRAY_LIGHT RGB(243, 244, 246)
#define C_TOGGLE_OFF RGB(209, 213, 219)
#define C_RED RGB(214, 69, 69)
#define C_RED_LIGHT RGB(253, 236, 236)
#define C_AMBER RGB(217, 119, 6)
#define C_AMBER_LIGHT RGB(254, 243, 224)

enum { A_NONE, A_NAV, A_PAUSE, A_RESUME, A_RECONNECT, A_DEMO, A_ROW, A_FILTER, A_PREV, A_NEXT,
       A_AUTOSTART, A_NOTIFY, A_SENS, A_ADD, A_REMOVE, A_RETENTION, A_DELETE };
enum { STYLE_OUTLINE, STYLE_PRIMARY, STYLE_GRAY, STYLE_ACCENT, STYLE_DANGER };
typedef struct { int x, y, w, h, action; uint64_t param; } Hit;
typedef struct {
    HWND hwnd;
    double scale;
    int page, view_w, view_h, scroll[3], content_h[3];
    Hit hits[MAX_HITS]; int hit_count, hover_action; uint64_t hover_param;
    HFONT f_title, f_card, f_stat, f_count, f_brand, f_body, f_bold, f_small, f_badge, f_dlg_title, f_dlg_body, f_dlg_btn;
    KpApp *app; KpRawInput *raw;
    KpSnapshot snapshot;
    KpLogPage recent, logs;
    KpLogFilter filter;
    uint64_t command_serial, last_alert, demo_sequence, demo_timestamp;
    int no_raw, smoke, ticks, alerts, exit_code, painted;
    char startup_error[KP_TEXT];
    wchar_t status[KP_TEXT]; int status_error;
} Ui;
typedef struct { Ui *ui; KpAlert alert; int hover; } AlertContext;
static Ui ui;

/* ---------- text and time ---------- */
static void utf8(const char *text, wchar_t *output, size_t cap) {
    if (!cap) return;
    if (!text || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, output, (int)cap)) {
        wcsncpy(output, L"표시할 수 없는 UTF-8 문자열", cap - 1); output[cap - 1] = 0;
    }
}
static const wchar_t *kind_name(KpLogKind kind) {
    switch (kind) { case KP_LOG_NORMAL: return L"정상"; case KP_LOG_SUSPICIOUS: return L"의심"; case KP_LOG_SYSTEM: return L"시스템"; case KP_LOG_ERROR: return L"오류"; default: return L"전체"; }
}
static int local_tm(int64_t utc, struct tm *local) { __time64_t seconds = (__time64_t)utc; return utc && !_localtime64_s(local, &seconds); }
static void local_time_text(int64_t utc, wchar_t *text, size_t cap) {
    struct tm local;
    if (!local_tm(utc, &local)) { wcsncpy(text, L"기록 없음", cap - 1); text[cap - 1] = 0; return; }
    wcsftime(text, cap, L"%Y-%m-%d %H:%M:%S", &local);
}
static void format_time(int64_t utc, const wchar_t *format, wchar_t *text, size_t cap) {
    struct tm local;
    if (!local_tm(utc, &local)) { wcsncpy(text, L"—", cap - 1); text[cap - 1] = 0; return; }
    wcsftime(text, cap, format, &local);
}
/* Rows show HH:MM for today and MM.DD HH:MM for older records. */
static void row_time(int64_t utc, wchar_t *text, size_t cap) {
    struct tm local, today; int64_t now = (int64_t)time(NULL);
    if (!local_tm(utc, &local) || !local_tm(now, &today)) { wcsncpy(text, L"—", cap - 1); text[cap - 1] = 0; return; }
    wcsftime(text, cap, local.tm_year == today.tm_year && local.tm_yday == today.tm_yday ? L"%H:%M" : L"%m.%d %H:%M", &local);
}
static void count_text(uint64_t value, wchar_t *text, size_t cap) {
    wchar_t digits[32], grouped[48]; int n, i, j = 0;
    n = swprintf(digits, 32, L"%llu", (unsigned long long)value);
    for (i = 0; i < n; ++i) { if (i && (n - i) % 3 == 0) grouped[j++] = L','; grouped[j++] = digits[i]; }
    grouped[j] = 0; swprintf(text, cap, L"%ls건", grouped);
}
static void set_status(Ui *u, const char *text, int error) { utf8(text, u->status, KP_TEXT); u->status_error = error; }

/* ---------- drawing primitives (design units) ---------- */
static void box(HDC dc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF line) {
    HBRUSH brush = fill == NONE ? (HBRUSH)GetStockObject(NULL_BRUSH) : CreateSolidBrush(fill);
    HPEN pen = line == NONE ? (HPEN)GetStockObject(NULL_PEN) : CreatePen(PS_SOLID, 1, line);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    if (r) RoundRect(dc, x, y, x + w, y + h, r * 2, r * 2); else Rectangle(dc, x, y, x + w, y + h);
    SelectObject(dc, old_brush); SelectObject(dc, old_pen);
    if (fill != NONE) DeleteObject(brush);
    if (line != NONE) DeleteObject(pen);
}
static void circle(HDC dc, int cx, int cy, int r, COLORREF fill, COLORREF line, int width) {
    HBRUSH brush = fill == NONE ? (HBRUSH)GetStockObject(NULL_BRUSH) : CreateSolidBrush(fill);
    HPEN pen = line == NONE ? (HPEN)GetStockObject(NULL_PEN) : CreatePen(PS_SOLID, width, line);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, old_brush); SelectObject(dc, old_pen);
    if (fill != NONE) DeleteObject(brush);
    if (line != NONE) DeleteObject(pen);
}
static void lines(HDC dc, const POINT *points, int count, int dx, int dy, COLORREF color, int width) {
    POINT moved[16]; int i;
    LOGBRUSH brush = { BS_SOLID, color, 0 };
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, (DWORD)width, &brush, 0, NULL);
    HGDIOBJ old = SelectObject(dc, pen);
    for (i = 0; i < count && i < 16; ++i) { moved[i].x = points[i].x + dx; moved[i].y = points[i].y + dy; }
    Polyline(dc, moved, i);
    SelectObject(dc, old); DeleteObject(pen);
}
static void text(HDC dc, HFONT font, COLORREF color, const wchar_t *s, int x, int y, int w, int h, UINT flags) {
    RECT r = { x, y, x + w, y + h };
    SelectObject(dc, font); SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &r, flags | DT_NOPREFIX);
}
#define LINE (DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS)
static int text_width(HDC dc, HFONT font, const wchar_t *s) {
    SIZE size; SelectObject(dc, font);
    return GetTextExtentPoint32W(dc, s, (int)wcslen(s), &size) ? size.cx : 0;
}

/* ---------- icons ---------- */
static void icon_home(HDC dc, int x, int y, COLORREF c) {
    static const POINT p[] = { {2, 9}, {9, 2}, {16, 9}, {14, 7}, {14, 16}, {4, 16}, {4, 7} };
    lines(dc, p, 3, x, y, c, 2); lines(dc, p + 3, 4, x, y, c, 2);
}
static void icon_pulse(HDC dc, int x, int y, COLORREF c) {
    static const POINT p[] = { {1, 9}, {5, 9}, {7, 4}, {11, 14}, {13, 9}, {17, 9} };
    lines(dc, p, 6, x, y, c, 2);
}
static void icon_gear(HDC dc, int x, int y, COLORREF c) {
    int i;
    circle(dc, x + 9, y + 9, 6, NONE, c, 2); circle(dc, x + 9, y + 9, 2, NONE, c, 2);
    for (i = 0; i < 8; ++i) {
        double a = i * 3.14159265358979 / 4;
        POINT p[2] = { { (LONG)lround(9 + 6 * cos(a)), (LONG)lround(9 + 6 * sin(a)) }, { (LONG)lround(9 + 8.5 * cos(a)), (LONG)lround(9 + 8.5 * sin(a)) } };
        lines(dc, p, 2, x, y, c, 2);
    }
}
static void icon_trash(HDC dc, int x, int y, COLORREF c) {
    static const POINT lid[] = { {2, 4}, {14, 4} }, handle[] = { {6, 2}, {10, 2} }, body[] = { {4, 4}, {5, 15}, {11, 15}, {12, 4} };
    lines(dc, lid, 2, x, y, c, 2); lines(dc, handle, 2, x, y, c, 2); lines(dc, body, 4, x, y, c, 2);
}
static void icon_chevron(HDC dc, int x, int y, COLORREF c) {
    static const POINT p[] = { {0, 0}, {4, 4}, {8, 0} };
    lines(dc, p, 3, x, y, c, 2);
}
static void icon_close(HDC dc, int x, int y, COLORREF c) {
    static const POINT a[] = { {1, 1}, {12, 12} }, b[] = { {12, 1}, {1, 12} };
    lines(dc, a, 2, x, y, c, 2); lines(dc, b, 2, x, y, c, 2);
}
/* State glyph inside a filled circle centred at cx, cy (radius ~30). */
static void state_glyph(HDC dc, int cx, int cy, KpProtection protection) {
    if (protection == KP_ACTIVE) {
        static const POINT p[] = { {-11, 0}, {-3, 8}, {12, -8} };
        lines(dc, p, 3, cx, cy, C_WHITE, 4);
    } else if (protection == KP_PAUSED) {
        static const POINT a[] = { {-6, -10}, {-6, 10} }, b[] = { {6, -10}, {6, 10} };
        lines(dc, a, 2, cx, cy, C_WHITE, 5); lines(dc, b, 2, cx, cy, C_WHITE, 5);
    } else if (protection == KP_PREPARING) {
        circle(dc, cx - 10, cy, 3, C_WHITE, NONE, 1); circle(dc, cx, cy, 3, C_WHITE, NONE, 1); circle(dc, cx + 10, cy, 3, C_WHITE, NONE, 1);
    } else {
        static const POINT p[] = { {0, -12}, {0, 3} };
        lines(dc, p, 2, cx, cy, C_WHITE, 5); circle(dc, cx, cy + 11, 3, C_WHITE, NONE, 1);
    }
}

/* ---------- widgets ---------- */
static void hit(Ui *u, int x, int y, int w, int h, int action, uint64_t param) {
    Hit *t;
    if (u->hit_count >= MAX_HITS || w <= 0 || h <= 0) return;
    t = &u->hits[u->hit_count++]; t->x = x; t->y = y; t->w = w; t->h = h; t->action = action; t->param = param;
}
static int hovered(const Ui *u, int action, uint64_t param) { return u->hover_action == action && u->hover_param == param; }
static void button(Ui *u, HDC dc, const wchar_t *label, int x, int y, int w, int h, int style, int action, uint64_t param) {
    int hover = hovered(u, action, param);
    COLORREF fill = C_WHITE, line = C_BORDER, color = C_TEXT;
    if (style == STYLE_PRIMARY) { fill = hover ? C_TEAL_DARK : C_TEAL; line = NONE; color = C_WHITE; }
    else if (style == STYLE_GRAY) { fill = hover ? C_NAV : C_GRAY_LIGHT; line = NONE; }
    else if (style == STYLE_ACCENT) { fill = hover ? C_TEAL_LIGHT : C_WHITE; color = C_TEAL; }
    else if (style == STYLE_DANGER) { fill = hover ? C_RED_LIGHT : C_WHITE; color = C_RED; }
    else if (hover) fill = C_GRAY_LIGHT;
    box(dc, x, y, w, h, 8, fill, line);
    text(dc, style == STYLE_PRIMARY ? u->f_bold : u->f_body, color, label, x, y, w, h, LINE | DT_CENTER);
    hit(u, x, y, w, h, action, param);
}
static void badge(Ui *u, HDC dc, const wchar_t *label, int right, int y, COLORREF fg, COLORREF bg) {
    int w = text_width(dc, u->f_badge, label) + 20;
    box(dc, right - w, y, w, 22, 11, bg, NONE);
    text(dc, u->f_badge, fg, label, right - w, y, w, 22, LINE | DT_CENTER);
}
static void toggle(Ui *u, HDC dc, int x, int y, int on, int action) {
    box(dc, x, y, 42, 24, 12, on ? C_TEAL : C_TOGGLE_OFF, NONE);
    circle(dc, on ? x + 30 : x + 12, y + 12, 9, C_WHITE, NONE, 1);
    hit(u, x - 4, y - 4, 50, 32, action, 0);
}
static void card(HDC dc, int x, int y, int w, int h) { box(dc, x, y, w, h, 12, C_WHITE, C_BORDER); }
static void separator(HDC dc, int x, int y, int w) { box(dc, x, y, w, 1, 0, C_BORDER, NONE); }
static void header(Ui *u, HDC dc, const wchar_t *title, const wchar_t *subtitle, COLORREF sub_color, int x, int y, int w) {
    text(dc, u->f_title, C_TEXT, title, x, y, w, 29, LINE);
    text(dc, u->f_body, sub_color, subtitle, x, y + 33, w, 16, LINE);
}

/* ---------- log rows (home + activity log) ---------- */
static void log_texts(const KpLog *row, wchar_t *title, wchar_t *sub, size_t cap) {
    wchar_t device[KP_NAME];
    if (row->device_name[0]) utf8(row->device_name, device, KP_NAME); else wcscpy(device, row->kind >= KP_LOG_SYSTEM ? L"Keyper 시스템" : L"알 수 없는 장치");
    if (row->kind == KP_LOG_NORMAL) {
        wcscpy(title, L"입력 패턴 정상");
        swprintf(sub, cap, L"%ls · 분석 구간 %llu개", device, (unsigned long long)row->window_count);
    } else if (row->kind == KP_LOG_SUSPICIOUS) {
        wcscpy(title, row->active ? L"의심 입력 패턴 감지 · 진행 중" : L"의심 입력 패턴 감지");
        swprintf(sub, cap, L"%ls · 최고 점수 %.3f", device, row->peak_score);
    } else {
        utf8(row->summary, title, cap);
        wcsncpy(sub, device, cap - 1); sub[cap - 1] = 0;
    }
}
static void kind_colors(KpLogKind kind, COLORREF *fg, COLORREF *bg) {
    if (kind == KP_LOG_NORMAL) { *fg = C_TEAL; *bg = C_TEAL_LIGHT; }
    else if (kind == KP_LOG_SUSPICIOUS) { *fg = C_AMBER; *bg = C_AMBER_LIGHT; }
    else if (kind == KP_LOG_ERROR) { *fg = C_RED; *bg = C_RED_LIGHT; }
    else { *fg = C_SUB; *bg = C_GRAY_LIGHT; }
}
static void log_row(Ui *u, HDC dc, const KpLog *row, int x, int y, int w, int h) {
    wchar_t title[KP_TEXT], sub[KP_TEXT], when[32];
    COLORREF fg, bg;
    int middle = y + h / 2;
    if (hovered(u, A_ROW, row->id)) box(dc, x - 12, y + 3, w + 24, h - 6, 8, C_GRAY_LIGHT, NONE);
    kind_colors(row->kind, &fg, &bg);
    circle(dc, x + 7, middle, 7, bg, fg, 2); circle(dc, x + 7, middle, 2, fg, NONE, 1);
    log_texts(row, title, sub, KP_TEXT);
    text(dc, u->f_bold, C_TEXT, title, x + 29, middle - 16, w - 29 - 150, 16, LINE);
    text(dc, u->f_small, C_SUB, sub, x + 29, middle + 2, w - 29 - 150, 14, LINE);
    badge(u, dc, kind_name(row->kind), x + w - 78, middle - 11, fg, bg);
    row_time(row->last_utc, when, 32);
    text(dc, u->f_small, C_SUB, when, x + w - 72, middle - 7, 72, 14, LINE | DT_RIGHT);
    hit(u, x - 12, y, w + 24, h, A_ROW, row->id);
}
static int log_list(Ui *u, HDC dc, const KpLogPage *page, int x, int y, int w, int row_h, const wchar_t *empty) {
    size_t i;
    if (!page->count) { text(dc, u->f_body, C_MUTED, empty, x, y, w, row_h, LINE | DT_CENTER); return row_h; }
    for (i = 0; i < page->count; ++i) {
        if (i) separator(dc, x, y + (int)i * row_h, w);
        log_row(u, dc, &page->rows[i], x, y + (int)i * row_h, w, row_h);
    }
    return (int)page->count * row_h;
}

/* ---------- sidebar ---------- */
static void paint_sidebar(Ui *u, HDC dc) {
    static const wchar_t *names[] = { L"홈", L"활동 로그", L"설정" };
    wchar_t last[64]; int i, y;
    box(dc, 0, 0, SIDEBAR, u->view_h, 0, C_WHITE, NONE);
    box(dc, SIDEBAR - 1, 0, 1, u->view_h, 0, C_BORDER, NONE);
    box(dc, 25, 29, 18, 30, 9, C_TEAL, NONE);
    text(dc, u->f_brand, C_TEXT, L"Keyper", 53, 32, 150, 23, LINE);
    for (i = 0; i < 3; ++i) {
        int selected = u->page == i; COLORREF icon = selected ? C_TEAL : C_TEXT;
        y = 78 + i * 42;
        if (selected || hovered(u, A_NAV, (uint64_t)i)) box(dc, 15, y, 202, 38, 8, selected ? C_NAV : C_GRAY_LIGHT, NONE);
        if (i == 0) icon_home(dc, 27, y + 10, icon); else if (i == 1) icon_pulse(dc, 27, y + 10, icon); else icon_gear(dc, 27, y + 10, icon);
        text(dc, selected ? u->f_bold : u->f_body, C_TEXT, names[i], 57, y + 10, 150, 18, LINE);
        hit(u, 15, y, 202, 38, A_NAV, (uint64_t)i);
    }
    box(dc, 15, 218, 202, 55, 8, C_GRAY_LIGHT, NONE);
    text(dc, u->f_small, C_SUB, L"마지막 분석", 27, 230, 180, 14, LINE);
    format_time(u->snapshot.last_analysis_utc, L"%Y.%m.%d %H:%M", last, 64);
    text(dc, u->f_small, C_TEXT, u->snapshot.last_analysis_utc ? last : L"아직 분석 기록 없음", 27, 247, 180, 14, LINE);
    if (u->snapshot.ai_mode == KP_AI_DEMO) badge(u, dc, L"DEMO 모드", 217, 290, C_AMBER, C_AMBER_LIGHT);
    if (u->status[0]) text(dc, u->f_small, u->status_error ? C_RED : C_SUB, u->status, 15, u->view_h - 110, 202, 96, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
}

/* ---------- pages ---------- */
static int connected_keyboards(const Ui *u) {
    size_t i; int n = 0;
    for (i = 0; i < u->snapshot.device_count; ++i) if (u->snapshot.devices[i].connected) ++n;
    return n;
}
static int paint_home(Ui *u, HDC dc, int x, int y, int w) {
    const KpSnapshot *s = &u->snapshot;
    const wchar_t *title, *button_text = NULL; wchar_t desc[KP_TEXT + 64], model[KP_TEXT], value[64];
    COLORREF color, light; int action = A_NONE, style = STYLE_OUTLINE, cy, stat_w, list_h;
    int demo = s->ai_mode == KP_AI_DEMO;
    header(u, dc, L"실시간 보호 상태", demo ? L"DEMO 모드 · 모의 판정이며 실제 AI 탐지가 아닙니다" : L"키보드로 들어오는 입력을 상시 분석해 비정상적인 자동 입력을 감지합니다", demo ? C_AMBER : C_SUB, x, y, w);
    if (demo) {
        button(u, dc, L"DEMO 정상 입력", x + w - 268, y + 8, 128, 34, STYLE_OUTLINE, A_DEMO, 0);
        button(u, dc, L"DEMO 의심 입력", x + w - 132, y + 8, 132, 34, STYLE_OUTLINE, A_DEMO, 1);
    }
    /* status card */
    cy = y + 75;
    card(dc, x, cy, w, 170);
    switch (s->protection) {
    case KP_ACTIVE: color = C_TEAL; light = C_TEAL_LIGHT; title = L"보호 활성화됨";
        swprintf(desc, KP_TEXT + 64, L"키보드 입력을 실시간으로 분석하고 있습니다 · 연결된 키보드 %d대", connected_keyboards(u));
        button_text = L"보호 중지"; action = A_PAUSE; break;
    case KP_PAUSED: color = C_SUB; light = C_GRAY_LIGHT; title = L"보호 중지됨";
        wcscpy(desc, L"입력 분석이 중지되었습니다. 재개하면 새 입력부터 다시 분석합니다");
        button_text = L"보호 재개"; action = A_RESUME; style = STYLE_PRIMARY; break;
    case KP_PREPARING: color = C_AMBER; light = C_AMBER_LIGHT; title = L"준비 중";
        wcscpy(desc, L"AI 모델과 입력 수신을 준비하고 있습니다"); break;
    default: color = C_RED; light = C_RED_LIGHT; title = L"보호 오류";
        utf8(s->model_status, model, KP_TEXT);
        swprintf(desc, KP_TEXT + 64, L"AI: %ls · 입력: %ls", model, s->input_ready ? L"준비됨" : L"준비되지 않음");
        button_text = L"다시 연결"; action = A_RECONNECT; break;
    }
    circle(dc, x + 90, cy + 85, 54, light, NONE, 1);
    circle(dc, x + 90, cy + 85, 30, color, NONE, 1);
    state_glyph(dc, x + 90, cy + 85, s->protection);
    text(dc, u->f_card, C_TEXT, title, x + 179, cy + 63, w - 179 - 160, 22, LINE);
    text(dc, u->f_small, C_SUB, desc, x + 179, cy + 90, w - 179 - 160, 16, LINE);
    if (button_text) button(u, dc, button_text, x + w - 35 - 97, cy + 64, 97, 41, style, action, 0);
    /* statistics */
    cy += 196; stat_w = (w - 18) / 2;
    card(dc, x, cy, stat_w, 92);
    text(dc, u->f_small, C_SUB, L"이번 실행에서 분석한 입력", x + 21, cy + 19, stat_w - 42, 15, LINE);
    count_text(s->received_events, value, 64); text(dc, u->f_stat, C_TEXT, value, x + 21, cy + 42, stat_w - 42, 31, LINE);
    card(dc, x + stat_w + 18, cy, w - stat_w - 18, 92);
    text(dc, u->f_small, C_SUB, L"탐지된 이상 입력", x + stat_w + 39, cy + 19, stat_w - 42, 15, LINE);
    count_text(s->suspicious_events, value, 64); text(dc, u->f_stat, s->suspicious_events ? C_AMBER : C_TEXT, value, x + stat_w + 39, cy + 42, stat_w - 42, 31, LINE);
    /* recent events */
    cy += 118;
    list_h = u->recent.count ? (int)u->recent.count * 56 : 56;
    card(dc, x, cy, w, 50 + list_h + 17);
    text(dc, u->f_bold, C_TEXT, L"최근 입력 이벤트", x + 25, cy + 23, 300, 17, LINE);
    log_list(u, dc, &u->recent, x + 25, cy + 50, w - 50, 56, L"아직 기록된 이벤트가 없습니다");
    return cy + 50 + list_h + 17;
}
static int paint_logs(Ui *u, HDC dc, int x, int y, int w) {
    static const KpLogKind kinds[] = { KP_LOG_ALL, KP_LOG_NORMAL, KP_LOG_SUSPICIOUS };
    const KpLogPage *page = &u->logs; wchar_t value[64]; uint64_t all = 0, counts[3];
    int i, cw, cy, list_h, bottom;
    header(u, dc, L"활동 로그", L"지금까지 감지된 모든 입력 이벤트 기록입니다", C_SUB, x, y, w);
    for (i = 0; i < 4; ++i) all += page->counts[i];
    counts[0] = all; counts[1] = page->counts[KP_LOG_NORMAL]; counts[2] = page->counts[KP_LOG_SUSPICIOUS];
    cy = y + 71; cw = (w - 28) / 3;
    for (i = 0; i < 3; ++i) {
        int cx = x + i * (cw + 14), selected = u->filter.kind == kinds[i];
        box(dc, cx, cy, cw, 84, 12, selected ? C_TEAL_LIGHT : hovered(u, A_FILTER, (uint64_t)i) ? C_GRAY_LIGHT : C_WHITE, selected ? C_TEAL : C_BORDER);
        text(dc, u->f_small, selected ? C_TEAL : C_SUB, kind_name(kinds[i]), cx + 19, cy + 17, cw - 38, 15, LINE);
        count_text(counts[i], value, 64); text(dc, u->f_count, C_TEXT, value, cx + 19, cy + 38, cw - 38, 29, LINE);
        hit(u, cx, cy, cw, 84, A_FILTER, (uint64_t)i);
    }
    cy += 106;
    list_h = page->count ? (int)page->count * 58 : 58;
    card(dc, x, cy, w, list_h + 18);
    log_list(u, dc, page, x + 25, cy + 9, w - 50, 58, L"조건에 맞는 기록이 없습니다");
    bottom = cy + list_h + 18;
    if (page->total > KP_PAGE_SIZE) {
        wchar_t pages[128];
        swprintf(pages, 128, L"%llu / %llu 페이지 · 총 %llu건", (unsigned long long)(u->filter.offset / KP_PAGE_SIZE + 1), (unsigned long long)((page->total + KP_PAGE_SIZE - 1) / KP_PAGE_SIZE), (unsigned long long)page->total);
        text(dc, u->f_small, C_SUB, pages, x, bottom + 14, w - 160, 32, LINE);
        if (u->filter.offset) button(u, dc, L"이전", x + w - 148, bottom + 14, 70, 32, STYLE_OUTLINE, A_PREV, 0);
        if (u->filter.offset + KP_PAGE_SIZE < page->total) button(u, dc, L"다음", x + w - 70, bottom + 14, 70, 32, STYLE_OUTLINE, A_NEXT, 0);
        bottom += 46;
    }
    return bottom;
}
static int paint_settings(Ui *u, HDC dc, int x, int y, int w) {
    static const wchar_t *levels[] = { L"낮음", L"중간", L"높음" };
    const KpSettings *settings = &u->snapshot.settings;
    int cy, rw = w - 50, rx = x + 25, i, seg, list_h; size_t a, d; wchar_t name[KP_NAME], sub[128], date[32], days[16];
    header(u, dc, L"설정", L"Keyper의 동작 방식을 조정합니다", C_SUB, x, y, w);
    /* general */
    cy = y + 71;
    card(dc, x, cy, w, 193);
    text(dc, u->f_bold, C_TEXT, L"일반", rx, cy + 23, 200, 17, LINE);
    text(dc, u->f_body, C_TEXT, L"Windows 로그인 시 자동 실행", rx, cy + 68, rw - 70, 16, LINE);
    text(dc, u->f_small, C_SUB, L"다음 Windows 로그인부터 Keyper가 자동으로 함께 실행됩니다", rx, cy + 87, rw - 70, 14, LINE);
    toggle(u, dc, rx + rw - 42, cy + 72, settings->autostart, A_AUTOSTART);
    separator(dc, rx, cy + 113, rw);
    text(dc, u->f_body, C_TEXT, L"이상 입력 감지 시 알림 표시", rx, cy + 125, rw - 70, 16, LINE);
    text(dc, u->f_small, C_SUB, L"의심스러운 입력이 감지되면 바로 알림을 띄웁니다. 꺼도 분석과 기록은 계속됩니다", rx, cy + 144, rw - 70, 14, LINE);
    toggle(u, dc, rx + rw - 42, cy + 129, settings->notifications, A_NOTIFY);
    /* sensitivity */
    cy += 215;
    card(dc, x, cy, w, 131);
    text(dc, u->f_bold, C_TEXT, L"탐지 민감도", rx, cy + 23, 200, 17, LINE);
    text(dc, u->f_small, C_SUB, L"민감도가 높을수록 더 적극적으로 의심 입력을 표시합니다. 다음 분석 구간부터 적용됩니다", rx, cy + 40, rw, 14, LINE);
    seg = (rw - 16) / 3;
    for (i = 0; i < 3; ++i) {
        int sx = rx + i * (seg + 8);
        if ((int)settings->sensitivity == i) {
            box(dc, sx, cy + 70, seg, 38, 8, C_TEAL, NONE);
            text(dc, u->f_bold, C_WHITE, levels[i], sx, cy + 70, seg, 38, LINE | DT_CENTER);
        } else {
            box(dc, sx, cy + 70, seg, 38, 8, hovered(u, A_SENS, (uint64_t)i) ? C_GRAY_LIGHT : C_WHITE, C_BORDER);
            text(dc, u->f_body, C_TEXT, levels[i], sx, cy + 70, seg, 38, LINE | DT_CENTER);
        }
        hit(u, sx, cy + 70, seg, 38, A_SENS, (uint64_t)i);
    }
    /* allowed devices */
    cy += 153;
    list_h = settings->allowed_count ? (int)settings->allowed_count * 54 : 54;
    card(dc, x, cy, w, 76 + list_h + 23);
    text(dc, u->f_bold, C_TEXT, L"허용된 장치", rx, cy + 29, rw - 100, 17, LINE);
    button(u, dc, L"+ 장치 추가", rx + rw - 96, cy + 21, 96, 32, STYLE_ACCENT, A_ADD, 0);
    text(dc, u->f_small, C_SUB, L"여기 등록된 장치는 탐지 대상에서 제외됩니다", rx, cy + 52, rw - 100, 14, LINE);
    if (!settings->allowed_count) text(dc, u->f_body, C_MUTED, L"등록된 장치가 없습니다", rx, cy + 76, rw, 54, LINE | DT_CENTER);
    for (a = 0; a < settings->allowed_count; ++a) {
        const KpAllowed *allowed = &settings->allowed[a]; int ry = cy + 76 + (int)a * 54, connected = 0;
        for (d = 0; d < u->snapshot.device_count; ++d) if (u->snapshot.devices[d].connected && !strcmp(allowed->stable_id, u->snapshot.devices[d].stable_id)) connected = 1;
        if (a) separator(dc, rx, ry, rw);
        utf8(allowed->name, name, KP_NAME);
        format_time(allowed->added_utc, L"%Y.%m.%d", date, 32);
        swprintf(sub, 128, L"%ls · 등록일 %ls", connected ? L"연결됨" : L"연결 안 됨", date);
        text(dc, u->f_body, C_TEXT, name, rx, ry + 11, rw - 40, 16, LINE);
        text(dc, u->f_small, C_SUB, sub, rx, ry + 29, rw - 40, 14, LINE);
        if (hovered(u, A_REMOVE, (uint64_t)a)) box(dc, rx + rw - 22, ry + 13, 28, 28, 6, C_RED_LIGHT, NONE);
        icon_trash(dc, rx + rw - 16, ry + 19, hovered(u, A_REMOVE, (uint64_t)a) ? C_RED : C_SUB);
        hit(u, rx + rw - 24, ry + 11, 32, 32, A_REMOVE, (uint64_t)a);
    }
    /* retention */
    cy += 76 + list_h + 23 + 22;
    card(dc, x, cy, w, 82);
    text(dc, u->f_bold, C_TEXT, L"로그 보관 기간", rx, cy + 24, rw - 220, 17, LINE);
    text(dc, u->f_small, C_SUB, L"설정한 기간이 지난 입력 기록은 자동으로 삭제됩니다", rx, cy + 44, rw - 220, 14, LINE);
    button(u, dc, L"로그 전체 삭제", rx + rw - 76 - 12 - 116, cy + 23, 116, 36, STYLE_DANGER, A_DELETE, 0);
    box(dc, rx + rw - 76, cy + 23, 76, 36, 8, hovered(u, A_RETENTION, 0) ? C_GRAY_LIGHT : C_WHITE, C_BORDER);
    swprintf(days, 16, L"%d일", settings->retention_days);
    text(dc, u->f_body, C_TEXT, days, rx + rw - 63, cy + 23, 40, 36, LINE);
    icon_chevron(dc, rx + rw - 23, cy + 39, C_TEXT);
    hit(u, rx + rw - 76, cy + 23, 76, 36, A_RETENTION, 0);
    return cy + 82;
}

static void set_transform(HDC dc, double scale, double dy) {
    XFORM form; memset(&form, 0, sizeof(form));
    form.eM11 = form.eM22 = (FLOAT)scale; form.eDy = (FLOAT)dy;
    SetWorldTransform(dc, &form);
}
static void paint(Ui *u, HDC target) {
    RECT client; HDC dc; HBITMAP bitmap; HGDIOBJ old; HRGN clip; int width, height, w, bottom, max_scroll;
    GetClientRect(u->hwnd, &client); width = client.right; height = client.bottom;
    if (width <= 0 || height <= 0) return;
    dc = CreateCompatibleDC(target); bitmap = CreateCompatibleBitmap(target, width, height); old = SelectObject(dc, bitmap);
    SetGraphicsMode(dc, GM_ADVANCED); SetBkMode(dc, TRANSPARENT);
    u->view_w = (int)(width / u->scale); u->view_h = (int)(height / u->scale);
    u->hit_count = 0;
    set_transform(dc, u->scale, 0);
    box(dc, 0, 0, u->view_w + 1, u->view_h + 1, 0, C_BG, NONE);
    paint_sidebar(u, dc);
    clip = CreateRectRgn((int)(SIDEBAR * u->scale), 0, width, height); SelectClipRgn(dc, clip); DeleteObject(clip);
    w = u->view_w - SIDEBAR - 2 * MARGIN; if (w < 640) w = 640;
    if (u->page == 0) bottom = paint_home(u, dc, SIDEBAR + MARGIN, 36 - u->scroll[0], w);
    else if (u->page == 1) bottom = paint_logs(u, dc, SIDEBAR + MARGIN, 36 - u->scroll[1], w);
    else bottom = paint_settings(u, dc, SIDEBAR + MARGIN, 36 - u->scroll[2], w);
    SelectClipRgn(dc, NULL);
    u->content_h[u->page] = bottom + u->scroll[u->page] + 40;
    ModifyWorldTransform(dc, NULL, MWT_IDENTITY);
    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
    u->painted = 1;
    max_scroll = u->content_h[u->page] - u->view_h; if (max_scroll < 0) max_scroll = 0;
    if (u->scroll[u->page] > max_scroll) { u->scroll[u->page] = max_scroll; InvalidateRect(u->hwnd, NULL, FALSE); }
}
static const Hit *find_hit(const Ui *u, int x, int y) {
    int i;
    for (i = u->hit_count - 1; i >= 0; --i) {
        const Hit *t = &u->hits[i];
        if (x >= t->x && x < t->x + t->w && y >= t->y && y < t->y + t->h) return t;
    }
    return NULL;
}

/* ---------- dialogs and menus (Figma "Frame 11 · 기본 창 · 오류 창") ----------
   Custom modal windows replace MessageBox/TrackPopupMenu. Dialog results use
   the MessageBox ids (IDOK/IDYES/IDNO, IDCANCEL for Esc or the close button). */
#define DIALOG_CLASS L"Keyper.Dialog.1"
#define MENU_CLASS L"Keyper.Menu.1"
#define DIALOG_W 420
#define DIALOG_TW 314
#define DIALOG_TX 70
#define D_TEXT RGB(26, 29, 35)
#define D_SUB RGB(75, 85, 99)
#define D_MUTED RGB(107, 114, 128)
#define D_BORDER RGB(227, 231, 237)
#define D_CONTROL RGB(215, 219, 227)
#define D_SOFT RGB(246, 247, 249)
#define D_NAV RGB(238, 241, 245)
#define D_TEAL RGB(13, 148, 136)
#define D_TEAL_LIGHT RGB(226, 242, 241)
#define D_LOGO RGB(212, 244, 240)
#define D_AMBER RGB(242, 176, 30)
#define D_AMBER_LIGHT RGB(253, 243, 221)
#define D_AMBER_TEXT RGB(161, 98, 7)
#define D_RED RGB(199, 23, 23)
#define D_RED_LIGHT RGB(248, 226, 226)
#define D_RED_BUTTON RGB(209, 75, 75)
#define D_RED_HOVER RGB(186, 58, 58)
enum { ICON_INFO, ICON_QUESTION, ICON_WARNING, ICON_DANGER, ICON_ERROR };
enum { BUTTON_PRIMARY, BUTTON_SECONDARY, BUTTON_DANGER };
typedef struct { const wchar_t *label; int style, result; } DialogButton;
typedef struct {
    const wchar_t *header, *title, *body, *note;
    int icon;
    const wchar_t *const *rows; int row_count; /* key/value pairs */
    const wchar_t *box_title, *box_text;       /* device box when box_title is set, else a plain text box */
    const wchar_t *stat_label, *stat_value;
    DialogButton buttons[2]; int button_count, default_button;
} Dialog;
typedef struct { Ui *u; const Dialog *d; int done, result, hover, focus, keyboard, height; RECT button[2]; } DialogState;
typedef struct { const wchar_t *label, *sub; int checked; } MenuItem;
typedef struct { Ui *u; const MenuItem *items; const wchar_t *title; int count, width, height, done, result, hover, top[KP_MAX_DEVICES], h[KP_MAX_DEVICES]; } MenuState;

static int imax(int a, int b) { return a > b ? a : b; }
/* DrawText may break Korean between any two syllables; pre-break at spaces so words stay whole. */
static void break_words(HDC dc, HFONT font, const wchar_t *s, int width, wchar_t *out, size_t cap) {
    size_t n = wcslen(s), i, line_start = 0, last_space = 0; int has_space = 0; SIZE size;
    if (n >= cap) n = cap - 1;
    wmemcpy(out, s, n); out[n] = 0;
    SelectObject(dc, font);
    for (i = 0; i < n; ++i) {
        if (out[i] == L'\n') { line_start = i + 1; has_space = 0; continue; }
        if (out[i] == L' ') { last_space = i; has_space = last_space > line_start; }
        GetTextExtentPoint32W(dc, out + line_start, (int)(i - line_start + 1), &size);
        if (size.cx > width && has_space) { out[last_space] = L'\n'; line_start = last_space + 1; has_space = 0; }
    }
}
static int text_height(HDC dc, HFONT font, const wchar_t *s, int width) {
    RECT r = { 0, 0, width, 0 }; wchar_t lines_buf[1024];
    break_words(dc, font, s, width, lines_buf, 1024);
    DrawTextW(dc, lines_buf, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    return r.bottom;
}
static int wrapped(HDC dc, HFONT font, COLORREF color, const wchar_t *s, int x, int y, int width, int draw) {
    wchar_t lines_buf[1024]; int h = text_height(dc, font, s, width);
    if (draw) { break_words(dc, font, s, width, lines_buf, 1024); text(dc, font, color, lines_buf, x, y, width, h + 2, DT_WORDBREAK | DT_EDITCONTROL); }
    return h;
}
static void modal_loop(const int *done) {
    MSG message;
    while (!*done) {
        int r = GetMessageW(&message, NULL, 0, 0);
        if (r <= 0) { if (!r) PostQuitMessage((int)message.wParam); break; }
        TranslateMessage(&message); DispatchMessageW(&message);
    }
}
static void dialog_icon(Ui *u, HDC dc, int kind, int x, int y) {
    int cx = x + 20, cy = y + 20;
    COLORREF color = kind <= ICON_QUESTION ? D_TEAL : kind == ICON_WARNING ? D_AMBER : D_RED;
    box(dc, x, y, 40, 40, 8, kind <= ICON_QUESTION ? D_TEAL_LIGHT : kind == ICON_WARNING ? D_AMBER_LIGHT : D_RED_LIGHT, NONE);
    if (kind == ICON_INFO) {
        static const POINT p[] = { {0, -1}, {0, 4} };
        circle(dc, cx, cy, 9, NONE, color, 2); lines(dc, p, 2, cx, cy, color, 2); circle(dc, cx, cy - 5, 1, color, color, 2);
    } else if (kind == ICON_QUESTION) {
        circle(dc, cx, cy, 9, NONE, color, 2); text(dc, u->f_dlg_btn, color, L"?", x, y, 40, 40, LINE | DT_CENTER);
    } else if (kind == ICON_WARNING) {
        static const POINT t[] = { {0, -8}, {9, 8}, {-9, 8}, {0, -8} }, m[] = { {0, -2}, {0, 2} };
        lines(dc, t, 4, cx, cy, color, 2); lines(dc, m, 2, cx, cy, color, 2); circle(dc, cx, cy + 5, 1, color, color, 2);
    } else if (kind == ICON_DANGER) {
        static const POINT lid[] = { {-8, -5}, {8, -5} }, handle[] = { {-3, -5}, {-3, -7}, {3, -7}, {3, -5} },
            body[] = { {-6, -5}, {-5, 8}, {5, 8}, {6, -5} }, a[] = { {-2, -1}, {-2, 4} }, b[] = { {2, -1}, {2, 4} };
        lines(dc, lid, 2, cx, cy, color, 2); lines(dc, handle, 4, cx, cy, color, 2); lines(dc, body, 4, cx, cy, color, 2);
        lines(dc, a, 2, cx, cy, color, 2); lines(dc, b, 2, cx, cy, color, 2);
    } else {
        static const POINT a[] = { {-3, -3}, {3, 3} }, b[] = { {3, -3}, {-3, 3} };
        circle(dc, cx, cy, 9, NONE, color, 2); lines(dc, a, 2, cx, cy, color, 2); lines(dc, b, 2, cx, cy, color, 2);
    }
}
/* Lays out (draw=0) or paints (draw=1) a dialog in design units; returns its height. */
static int dialog_draw(DialogState *s, HDC dc, int draw) {
    Ui *u = s->u; const Dialog *d = s->d;
    int ty = 46, h, i, x, y, rh[16], rows = d->row_count < 16 ? d->row_count : 16;
    if (draw) {
        static const POINT shield[] = { {5, 4}, {8, 3}, {11, 4}, {11, 8}, {8, 12}, {5, 8}, {5, 4} };
        box(dc, 0, 0, DIALOG_W, s->height, 12, C_WHITE, D_BORDER);
        box(dc, 18, 14, 16, 16, 4, D_LOGO, NONE); lines(dc, shield, 7, 18, 14, D_TEAL, 1);
        text(dc, u->f_small, D_SUB, d->header, 42, 14, 320, 16, LINE);
        icon_close(dc, 389, 16, s->hover == 2 ? D_TEXT : D_SUB);
        dialog_icon(u, dc, d->icon, 18, 46);
    }
    ty += wrapped(dc, u->f_dlg_title, D_TEXT, d->title, DIALOG_TX, ty, DIALOG_TW, draw) + 6;
    if (d->body) ty += wrapped(dc, u->f_dlg_body, D_SUB, d->body, DIALOG_TX, ty, DIALOG_TW, draw) + 6;
    if (rows) {
        for (h = 20, i = 0; i < rows; ++i) {
            rh[i] = imax(text_height(dc, u->f_small, d->rows[2 * i], 84), text_height(dc, u->f_badge, d->rows[2 * i + 1], 198));
            h += rh[i] + (i ? 6 : 0);
        }
        if (draw) {
            box(dc, DIALOG_TX, ty, DIALOG_TW, h, 8, D_SOFT, NONE);
            for (y = ty + 10, i = 0; i < rows; y += rh[i] + 6, ++i) {
                wrapped(dc, u->f_small, D_MUTED, d->rows[2 * i], DIALOG_TX + 12, y, 84, 1);
                wrapped(dc, u->f_badge, D_TEXT, d->rows[2 * i + 1], DIALOG_TX + 104, y, 198, 1);
            }
        }
        ty += h + 6;
    }
    if (d->box_text) {
        int title_h = d->box_title ? text_height(dc, u->f_dlg_btn, d->box_title, DIALOG_TW - 24) + 2 : 0;
        h = 20 + title_h + text_height(dc, u->f_small, d->box_text, DIALOG_TW - 24);
        if (draw) {
            box(dc, DIALOG_TX, ty, DIALOG_TW, h, 8, D_SOFT, NONE);
            if (d->box_title) wrapped(dc, u->f_dlg_btn, D_TEXT, d->box_title, DIALOG_TX + 12, ty + 10, DIALOG_TW - 24, 1);
            wrapped(dc, u->f_small, d->box_title ? D_MUTED : D_SUB, d->box_text, DIALOG_TX + 12, ty + 10 + title_h, DIALOG_TW - 24, 1);
        }
        ty += h + 6;
    }
    if (d->stat_label) {
        if (draw) {
            box(dc, DIALOG_TX, ty, DIALOG_TW, 40, 8, D_AMBER_LIGHT, NONE);
            text(dc, u->f_dlg_body, D_SUB, d->stat_label, DIALOG_TX + 12, ty, 200, 40, LINE);
            text(dc, u->f_dlg_title, D_AMBER_TEXT, d->stat_value, DIALOG_TX + 12, ty, DIALOG_TW - 24, 40, LINE | DT_RIGHT);
        }
        ty += 46;
    }
    if (d->note) ty += wrapped(dc, u->f_small, D_MUTED, d->note, DIALOG_TX, ty, DIALOG_TW, draw) + 6;
    y = imax(46 + 40, ty - 6) + 16;
    for (x = DIALOG_W - 18, i = d->button_count - 1; i >= 0; --i) {
        const DialogButton *b = &d->buttons[i];
        int w = imax(64, text_width(dc, u->f_dlg_btn, b->label) + 40), hover = s->hover == i;
        COLORREF fill = hover ? D_SOFT : C_WHITE, line = D_CONTROL, color = D_TEXT;
        x -= w; SetRect(&s->button[i], x, y, x + w, y + 36);
        if (draw) {
            if (b->style == BUTTON_PRIMARY) { fill = hover ? C_TEAL_DARK : D_TEAL; line = NONE; color = C_WHITE; }
            else if (b->style == BUTTON_DANGER) { fill = hover ? D_RED_HOVER : D_RED_BUTTON; line = NONE; color = C_WHITE; }
            if (s->keyboard && s->focus == i) box(dc, x - 3, y - 3, w + 6, 42, 10, NONE, D_TEAL);
            box(dc, x, y, w, 36, 8, fill, line);
            text(dc, u->f_dlg_btn, color, b->label, x, y, w, 36, LINE | DT_CENTER);
        }
        x -= 8;
    }
    return y + 36 + 18;
}
static int dialog_hit(const DialogState *s, int x, int y) {
    POINT p = { x, y }; int i;
    if (x >= 380 && x < 410 && y >= 6 && y < 36) return 2;
    for (i = 0; i < s->d->button_count; ++i) if (PtInRect(&s->button[i], p)) return i;
    return -1;
}
static void dialog_finish(DialogState *s, int result) { if (!s->done) { s->result = result; s->done = 1; } }
static void paint_scaled(HWND hwnd, HDC target, double scale, void (*draw)(void *, HDC), void *state) {
    RECT client; HDC dc; HBITMAP bitmap; HGDIOBJ old;
    GetClientRect(hwnd, &client);
    dc = CreateCompatibleDC(target); bitmap = CreateCompatibleBitmap(target, client.right, client.bottom); old = SelectObject(dc, bitmap);
    SetGraphicsMode(dc, GM_ADVANCED); SetBkMode(dc, TRANSPARENT); set_transform(dc, scale, 0);
    draw(state, dc);
    ModifyWorldTransform(dc, NULL, MWT_IDENTITY);
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
}
static void draw_dialog(void *state, HDC dc) { dialog_draw((DialogState *)state, dc, 1); }
static LRESULT CALLBACK dialog_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    DialogState *s = (DialogState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (message == WM_NCCREATE) { s = ((CREATESTRUCTW *)lp)->lpCreateParams; SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s); }
    if (!s) return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); paint_scaled(hwnd, dc, s->u->scale, draw_dialog, s); EndPaint(hwnd, &ps); return 0; }
    case WM_NCHITTEST: {
        LRESULT hit_test = DefWindowProcW(hwnd, message, wp, lp);
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &p);
        if (hit_test == HTCLIENT && p.y / s->u->scale < 40 && p.x / s->u->scale < 376) return HTCAPTION; /* drag by the header */
        return hit_test;
    }
    case WM_MOUSEMOVE: {
        int h = dialog_hit(s, (int)((short)LOWORD(lp) / s->u->scale), (int)((short)HIWORD(lp) / s->u->scale));
        if (h != s->hover) { s->hover = h; InvalidateRect(hwnd, NULL, FALSE); }
        if (h >= 0) { TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 }; TrackMouseEvent(&track); }
        return 0;
    }
    case WM_MOUSELEAVE: if (s->hover != -1) { s->hover = -1; InvalidateRect(hwnd, NULL, FALSE); } return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(NULL, s->hover >= 0 ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_LBUTTONUP: {
        int h = dialog_hit(s, (int)((short)LOWORD(lp) / s->u->scale), (int)((short)HIWORD(lp) / s->u->scale));
        if (h == 2) dialog_finish(s, IDCANCEL); else if (h >= 0) dialog_finish(s, s->d->buttons[h].result);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) dialog_finish(s, IDCANCEL);
        else if (wp == VK_RETURN || wp == VK_SPACE) dialog_finish(s, s->d->buttons[s->focus].result);
        else if (wp == VK_TAB || wp == VK_LEFT || wp == VK_RIGHT) { s->focus = (s->focus + 1) % s->d->button_count; s->keyboard = 1; InvalidateRect(hwnd, NULL, FALSE); }
        return 0;
    case WM_COMMAND: dialog_finish(s, LOWORD(wp)); return 0;
    case WM_CLOSE: dialog_finish(s, IDCANCEL); return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
static int show_dialog(Ui *u, HWND owner, const Dialog *d) {
    DialogState s; HDC dc; HWND hwnd; RECT area, parent; int w, h;
    memset(&s, 0, sizeof(s)); s.u = u; s.d = d; s.hover = -1; s.focus = d->default_button; s.result = IDCANCEL;
    dc = CreateCompatibleDC(NULL); s.height = dialog_draw(&s, dc, 0); DeleteDC(dc);
    w = (int)(DIALOG_W * u->scale); h = (int)(s.height * u->scale);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    if (owner && IsWindowVisible(owner) && !IsIconic(owner)) GetWindowRect(owner, &parent); else parent = area;
    hwnd = CreateWindowExW(owner ? 0 : WS_EX_APPWINDOW, DIALOG_CLASS, d->header, WS_POPUP,
        (parent.left + parent.right - w) / 2, (parent.top + parent.bottom - h) / 2, w, h, owner, NULL, GetModuleHandleW(NULL), &s);
    if (!hwnd) return IDCANCEL;
    SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, w + 1, h + 1, (int)(24 * u->scale), (int)(24 * u->scale)), FALSE);
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); SetFocus(hwnd);
    modal_loop(&s.done);
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    DestroyWindow(hwnd);
    return s.result;
}
static void dialog_ok(Dialog *d, const wchar_t *header, int icon, const wchar_t *title, const wchar_t *body, const wchar_t *button) {
    memset(d, 0, sizeof(*d)); d->header = header; d->icon = icon; d->title = title; d->body = body;
    d->button_count = 1; d->buttons[0].label = button; d->buttons[0].style = BUTTON_PRIMARY; d->buttons[0].result = IDOK;
}
/* Confirmation with a cancel button (IDNO) and an action button (IDYES); Enter picks cancel. */
static void dialog_confirm(Dialog *d, const wchar_t *header, int icon, const wchar_t *title, const wchar_t *body, const wchar_t *cancel, const wchar_t *action, int action_style) {
    dialog_ok(d, header, icon, title, body, cancel);
    d->button_count = 2; d->buttons[0].style = BUTTON_SECONDARY; d->buttons[0].result = IDNO;
    d->buttons[1].label = action; d->buttons[1].style = action_style; d->buttons[1].result = IDYES;
}
static void error_box(Ui *u, const char *error) {
    wchar_t detail[KP_TEXT]; Dialog d;
    utf8(error, detail, KP_TEXT);
    dialog_ok(&d, L"Keyper · 오류", ICON_ERROR, L"작업을 완료하지 못했습니다", L"요청한 작업을 처리하는 중 문제가 생겼습니다. 잠시 후 다시 시도하세요.", L"확인");
    d.box_text = detail;
    show_dialog(u, u->hwnd, &d);
}

static int menu_hit(const MenuState *s, int x, int y) {
    int i;
    if (x < 6 || x >= s->width - 6) return -1;
    for (i = 0; i < s->count; ++i) if (y >= s->top[i] && y < s->top[i] + s->h[i]) return i;
    return -1;
}
static void menu_finish(MenuState *s, int result) { if (!s->done) { s->result = result; s->done = 1; } }
static void draw_menu(void *state, HDC dc) {
    MenuState *s = state; Ui *u = s->u; int i;
    box(dc, 0, 0, s->width, s->height, 10, C_WHITE, D_BORDER);
    if (s->title) text(dc, u->f_small, D_MUTED, s->title, 16, 10, s->width - 32, 16, LINE);
    for (i = 0; i < s->count; ++i) {
        const MenuItem *it = &s->items[i]; int top = s->top[i], h = s->h[i], right = it->checked ? 34 : 12;
        HFONT font = it->checked ? u->f_bold : u->f_body; COLORREF color = it->checked ? D_TEAL : D_TEXT;
        if (s->hover == i) box(dc, 6, top, s->width - 12, h, 7, D_NAV, NONE);
        if (it->sub) {
            text(dc, font, color, it->label, 16, top + 7, s->width - 16 - right, 18, LINE);
            text(dc, u->f_small, D_MUTED, it->sub, 16, top + 26, s->width - 16 - right, 15, LINE);
        } else text(dc, font, color, it->label, 16, top, s->width - 16 - right, h, LINE);
        if (it->checked) { static const POINT check[] = { {0, 5}, {4, 9}, {12, 1} }; lines(dc, check, 3, s->width - 30, top + h / 2 - 5, D_TEAL, 2); }
    }
}
static LRESULT CALLBACK menu_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    MenuState *s = (MenuState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (message == WM_NCCREATE) { s = ((CREATESTRUCTW *)lp)->lpCreateParams; SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s); }
    if (!s) return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); paint_scaled(hwnd, dc, s->u->scale, draw_menu, s); EndPaint(hwnd, &ps); return 0; }
    case WM_MOUSEMOVE: {
        int h = menu_hit(s, (int)((short)LOWORD(lp) / s->u->scale), (int)((short)HIWORD(lp) / s->u->scale));
        if (h != s->hover) { s->hover = h; InvalidateRect(hwnd, NULL, FALSE); }
        SetCursor(LoadCursorW(NULL, h >= 0 ? IDC_HAND : IDC_ARROW));
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp); RECT client;
        GetClientRect(hwnd, &client);
        if (x < 0 || y < 0 || x >= client.right || y >= client.bottom) menu_finish(s, 0); /* click outside closes */
        return 0;
    }
    case WM_LBUTTONUP: {
        int h = menu_hit(s, (int)((short)LOWORD(lp) / s->u->scale), (int)((short)HIWORD(lp) / s->u->scale));
        if (h >= 0) menu_finish(s, h + 1);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) menu_finish(s, 0);
        else if (wp == VK_DOWN) { s->hover = (s->hover + 1) % s->count; InvalidateRect(hwnd, NULL, FALSE); }
        else if (wp == VK_UP) { s->hover = s->hover <= 0 ? s->count - 1 : s->hover - 1; InvalidateRect(hwnd, NULL, FALSE); }
        else if (wp == VK_RETURN && s->hover >= 0) menu_finish(s, s->hover + 1);
        return 0;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) menu_finish(s, 0); return 0;
    case WM_CAPTURECHANGED: if ((HWND)lp != hwnd) menu_finish(s, 0); return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
/* Opens a menu right-aligned under the clicked control; returns the 1-based item or 0. */
static int popup_menu(Ui *u, const Hit *anchor, const MenuItem *items, int count, const wchar_t *title, int width) {
    MenuState s; POINT p; HWND hwnd; int i, y, w, h;
    memset(&s, 0, sizeof(s)); s.u = u; s.items = items; s.title = title; s.width = width; s.hover = -1;
    s.count = count < KP_MAX_DEVICES ? count : KP_MAX_DEVICES;
    if (!s.count) return 0;
    for (y = title ? 32 : 6, i = 0; i < s.count; ++i) { s.top[i] = y; s.h[i] = items[i].sub ? 48 : 34; y += s.h[i] + 2; }
    s.height = y - 2 + 6;
    p.x = (LONG)((anchor->x + anchor->w - width) * u->scale); p.y = (LONG)((anchor->y + anchor->h + 6) * u->scale);
    ClientToScreen(u->hwnd, &p);
    w = (int)(width * u->scale); h = (int)(s.height * u->scale);
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, MENU_CLASS, L"Keyper 메뉴", WS_POPUP, p.x, p.y, w, h, u->hwnd, NULL, GetModuleHandleW(NULL), &s);
    if (!hwnd) return 0;
    SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, w + 1, h + 1, (int)(20 * u->scale), (int)(20 * u->scale)), FALSE);
    ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); SetFocus(hwnd); SetCapture(hwnd);
    modal_loop(&s.done);
    if (GetCapture() == hwnd) ReleaseCapture();
    DestroyWindow(hwnd);
    return s.result;
}

/* ---------- data refresh ---------- */
static void refresh_logs(Ui *u) {
    KpLogFilter filter; char error[KP_TEXT];
    memset(&filter, 0, sizeof(filter)); filter.kind = KP_LOG_ALL; filter.limit = 4;
    if (!kp_app_query_logs(u->app, &filter, &u->recent, error, sizeof(error))) { set_status(u, error, 1); return; }
    if (!kp_app_query_logs(u->app, &u->filter, &u->logs, error, sizeof(error))) { set_status(u, error, 1); return; }
    if (!u->logs.count && u->filter.offset && u->logs.total <= u->filter.offset) {
        u->filter.offset = u->logs.total ? (size_t)((u->logs.total - 1) / KP_PAGE_SIZE) * KP_PAGE_SIZE : 0;
        kp_app_query_logs(u->app, &u->filter, &u->logs, error, sizeof(error));
    }
}
static void show_page(Ui *u, int target) { u->page = target; refresh_logs(u); InvalidateRect(u->hwnd, NULL, FALSE); }
static void dash_if_empty(wchar_t *text_buf) { if (!text_buf[0]) wcscpy(text_buf, L"—"); }
static void details(Ui *u, uint64_t id) {
    KpLog log; char error[KP_TEXT]; Dialog d;
    wchar_t title[KP_TEXT], sub[KP_TEXT], heading[KP_TEXT + 32], name[KP_NAME], model[128], preprocess[128], device[KP_ID], first[64], last[64], windows[32], peak[32], threshold[32];
    if (!kp_app_get_log(u->app, id, &log, error, sizeof(error))) {
        dialog_ok(&d, L"Keyper · 로그 상세", ICON_INFO, L"로그를 찾을 수 없습니다", L"해당 로그가 삭제되었거나 지금 조회할 수 없습니다. 활동 로그 목록을 확인하세요.", L"확인");
        show_dialog(u, u->hwnd, &d); return;
    }
    log_texts(&log, title, sub, KP_TEXT);
    swprintf(heading, KP_TEXT + 32, L"로그 #%llu · %ls", (unsigned long long)log.id, title);
    utf8(log.device_name, name, KP_NAME); utf8(log.model_version, model, 128); utf8(log.preprocess_version, preprocess, 128); utf8(log.device_id, device, KP_ID);
    dash_if_empty(name); dash_if_empty(model); dash_if_empty(preprocess); dash_if_empty(device);
    local_time_text(log.first_utc, first, 64); local_time_text(log.last_utc, last, 64);
    swprintf(windows, 32, L"%llu", (unsigned long long)log.window_count);
    swprintf(peak, 32, L"%.4f", log.peak_score); swprintf(threshold, 32, L"%.4f", log.threshold);
    {
        const wchar_t *rows[] = { L"장치", name, L"장치 ID", device, L"첫 발생", first, L"마지막 발생", last, L"분석 구간 수", windows,
            L"최고 위험 점수", peak, L"적용 임계값", threshold, L"민감도", log.sensitivity == KP_LOW ? L"낮음" : log.sensitivity == KP_HIGH ? L"높음" : L"중간",
            L"모델 버전", model, L"전처리 버전", preprocess };
        dialog_ok(&d, L"Keyper · 로그 상세", ICON_INFO, heading, NULL, L"확인");
        d.rows = rows; d.row_count = 10; d.note = L"위험 점수는 검증된 공격 확률을 의미하지 않습니다.";
        show_dialog(u, u->hwnd, &d);
    }
}

/* ---------- alert toast ---------- */
enum { ALERT_CLOSE = 1, ALERT_VIEW, ALERT_DISMISS };
static int alert_hit(int x, int y) {
    if (x >= 328 && x < 352 && y >= 10 && y < 34) return ALERT_CLOSE;
    if (y >= 110 && y < 145 && x >= 16 && x < 177) return ALERT_VIEW;
    if (y >= 110 && y < 145 && x >= 185 && x < 346) return ALERT_DISMISS;
    return 0;
}
static void paint_alert(HWND hwnd, AlertContext *context, HDC target) {
    Ui *u = context->ui; RECT client; HDC dc; HBITMAP bitmap; HGDIOBJ old;
    wchar_t name[KP_NAME], when[32], message[512];
    static const POINT triangle[] = { {10, 0}, {21, 19}, {0, 19}, {10, 0} }, mark[] = { {10, 7}, {10, 12} };
    GetClientRect(hwnd, &client);
    dc = CreateCompatibleDC(target); bitmap = CreateCompatibleBitmap(target, client.right, client.bottom); old = SelectObject(dc, bitmap);
    SetGraphicsMode(dc, GM_ADVANCED); SetBkMode(dc, TRANSPARENT); set_transform(dc, u->scale, 0);
    box(dc, 0, 0, ALERT_W, ALERT_H, 0, C_WHITE, C_BORDER);
    box(dc, 16, 14, 16, 16, 4, C_TEAL_LIGHT, NONE); box(dc, 21, 17, 6, 10, 3, C_TEAL, NONE);
    text(dc, u->f_small, C_SUB, u->snapshot.ai_mode == KP_AI_DEMO ? L"Keyper · DEMO 모의 경고" : L"Keyper", 40, 14, 270, 16, LINE);
    icon_close(dc, 333, 16, context->hover == ALERT_CLOSE ? C_TEXT : C_SUB);
    box(dc, 16, 40, 37, 40, 8, C_AMBER_LIGHT, NONE);
    lines(dc, triangle, 4, 24, 50, C_AMBER, 2); lines(dc, mark, 2, 24, 50, C_AMBER, 2); circle(dc, 34, 66, 1, C_AMBER, C_AMBER, 1);
    text(dc, u->f_bold, C_TEXT, L"비정상 입력 감지", 65, 40, 281, 17, LINE);
    utf8(context->alert.device_name, name, KP_NAME); format_time(context->alert.utc, L"%H:%M:%S", when, 32);
    swprintf(message, 512, L"%ls 장치에서 의심스러운 입력 패턴이 감지되었습니다. (%ls)", name, when);
    text(dc, u->f_small, C_SUB, message, 65, 60, 281, 38, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    box(dc, 16, 110, 161, 35, 8, context->hover == ALERT_VIEW ? C_TEAL_DARK : C_TEAL, NONE);
    text(dc, u->f_bold, C_WHITE, L"로그 보기", 16, 110, 161, 35, LINE | DT_CENTER);
    box(dc, 185, 110, 161, 35, 8, context->hover == ALERT_DISMISS ? C_NAV : C_GRAY_LIGHT, NONE);
    text(dc, u->f_body, C_TEXT, L"무시", 185, 110, 161, 35, LINE | DT_CENTER);
    ModifyWorldTransform(dc, NULL, MWT_IDENTITY);
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
}
static LRESULT CALLBACK alert_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    AlertContext *context = (AlertContext *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (message) {
    case WM_NCCREATE: context = ((CREATESTRUCTW *)lp)->lpCreateParams; SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)context); break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); if (context) paint_alert(hwnd, context, dc); EndPaint(hwnd, &ps); return 0; }
    case WM_MOUSEMOVE: if (context) {
        int h = alert_hit((int)((short)LOWORD(lp) / context->ui->scale), (int)((short)HIWORD(lp) / context->ui->scale));
        if (h != context->hover) { context->hover = h; InvalidateRect(hwnd, NULL, FALSE); }
        SetCursor(LoadCursorW(NULL, h ? IDC_HAND : IDC_ARROW));
    } return 0;
    case WM_LBUTTONUP: if (context) {
        int h = alert_hit((int)((short)LOWORD(lp) / context->ui->scale), (int)((short)HIWORD(lp) / context->ui->scale));
        if (h == ALERT_VIEW) { Ui *u = context->ui; uint64_t id = context->alert.log_id; DestroyWindow(hwnd); ShowWindow(u->hwnd, SW_RESTORE); SetForegroundWindow(u->hwnd); show_page(u, 1); details(u, id); }
        else if (h) DestroyWindow(hwnd);
    } return 0;
    case WM_DESTROY: if (context) { context->ui->alerts--; free(context); SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); } return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
static void alerts(Ui *u) {
    KpAlert alert;
    while (kp_app_pop_alert(u->app, &alert)) {
        AlertContext *context; HWND popup; RECT area; int w = (int)(ALERT_W * u->scale), h = (int)(ALERT_H * u->scale), gap = (int)(12 * u->scale);
        if (u->alerts >= 3 || (alert.log_id && alert.log_id == u->last_alert)) continue;
        u->last_alert = alert.log_id;
        context = calloc(1, sizeof(*context)); if (!context) continue; context->ui = u; context->alert = alert;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
        popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, ALERT_CLASS, L"Keyper · 비정상 입력 감지", WS_POPUP,
            area.right - w - gap * 2, area.bottom - (h + gap) * (u->alerts + 1) - gap, w, h, u->hwnd, NULL, GetModuleHandleW(NULL), context);
        if (popup) {
            SetWindowRgn(popup, CreateRoundRectRgn(0, 0, w + 1, h + 1, (int)(24 * u->scale), (int)(24 * u->scale)), FALSE);
            u->alerts++; ShowWindow(popup, SW_SHOWNOACTIVATE); FlashWindow(u->hwnd, TRUE);
        } else free(context);
    }
}

static void refresh(Ui *u) {
    kp_app_snapshot(u->app, &u->snapshot);
    if (u->snapshot.command_serial != u->command_serial) { u->command_serial = u->snapshot.command_serial; set_status(u, u->snapshot.command_status, 0); refresh_logs(u); }
    if (u->snapshot.error[0]) set_status(u, u->snapshot.error, 1);
    if (u->startup_error[0]) set_status(u, u->startup_error, 1);
    alerts(u);
    if (!(u->ticks++ % 4)) refresh_logs(u);
    InvalidateRect(u->hwnd, NULL, FALSE);
}
static void request_result(Ui *u, int accepted) {
    wcscpy(u->status, accepted ? L"요청 처리 중…" : L"요청을 받지 못했습니다. 잠시 후 다시 시도하세요.");
    u->status_error = !accepted;
    SetTimer(u->hwnd, 3, 120, NULL); /* pick up the worker result quickly */
}

/* ---------- actions ---------- */
static void apply_settings(Ui *u, const KpSettings *settings) { request_result(u, kp_app_set_settings(u->app, settings)); }
static void choose_retention(Ui *u, const Hit *t) {
    static const int options[] = { 7, 30, 90 };
    MenuItem items[3] = { { L"7일", NULL, 0 }, { L"30일", NULL, 0 }, { L"90일", NULL, 0 } };
    KpSettings settings; uint64_t count; char error[KP_TEXT]; wchar_t title[64], body[256], stat[32]; int i, choice; Dialog d;
    for (i = 0; i < 3; ++i) items[i].checked = u->snapshot.settings.retention_days == options[i];
    choice = popup_menu(u, t, items, 3, NULL, 132);
    if (choice < 1) return;
    kp_app_snapshot(u->app, &u->snapshot); settings = u->snapshot.settings;
    settings.retention_days = options[choice - 1];
    if (settings.retention_days == u->snapshot.settings.retention_days) return;
    if (settings.retention_days < u->snapshot.settings.retention_days) {
        if (!kp_app_count_expired(u->app, settings.retention_days, &count, error, sizeof(error))) { error_box(u, error); return; }
        swprintf(title, 64, L"보관 기간을 %d일로 줄일까요?", settings.retention_days);
        swprintf(body, 256, L"마지막 발생 시각이 %d일 이전인 로그가 지금 삭제됩니다. 삭제된 기록은 복구할 수 없습니다.", settings.retention_days);
        count_text(count, stat, 32);
        dialog_confirm(&d, L"Keyper · 로그 보관 기간", ICON_WARNING, title, body, L"취소", L"줄이고 삭제", BUTTON_DANGER);
        d.stat_label = L"삭제 대상 로그"; d.stat_value = stat; d.note = L"처리 시점의 새 기록에 따라 건수가 달라질 수 있습니다.";
        if (show_dialog(u, u->hwnd, &d) != IDYES) return;
    }
    apply_settings(u, &settings);
}
static void add_device(Ui *u, const Hit *t) {
    MenuItem items[KP_MAX_DEVICES]; wchar_t names[KP_MAX_DEVICES][KP_NAME], stable[KP_ID]; size_t map[KP_MAX_DEVICES], i, j;
    int candidates = 0, choice; Dialog d;
    for (i = 0; i < u->snapshot.device_count && candidates < KP_MAX_DEVICES; ++i) {
        const KpDeviceView *device = &u->snapshot.devices[i]; int allowed = 0;
        if (!device->connected || !device->stable_id[0]) continue;
        for (j = 0; j < u->snapshot.settings.allowed_count; ++j) if (!strcmp(u->snapshot.settings.allowed[j].stable_id, device->stable_id)) allowed = 1;
        if (allowed) continue;
        utf8(device->name, names[candidates], KP_NAME);
        items[candidates].label = names[candidates]; items[candidates].sub = L"연결됨 · 아직 허용되지 않음"; items[candidates].checked = 0;
        map[candidates++] = i;
    }
    if (!candidates) {
        dialog_ok(&d, L"Keyper · 장치 추가", ICON_INFO, L"추가할 수 있는 장치가 없습니다", L"허용 목록에 추가할 수 있는 연결된 키보드가 없습니다. 키보드를 연결한 뒤 다시 시도하세요.", L"확인");
        show_dialog(u, u->hwnd, &d); return;
    }
    choice = popup_menu(u, t, items, candidates, L"연결된 키보드", 248);
    if (choice < 1) return;
    i = map[choice - 1];
    utf8(u->snapshot.devices[i].stable_id, stable, KP_ID);
    dialog_confirm(&d, L"Keyper · 허용 장치 추가", ICON_WARNING, L"허용 장치로 추가할까요?", L"이 장치의 입력은 AI로 분석하지 않습니다. 허용 등록은 안전성 검증이나 입력 차단이 아닙니다.", L"취소", L"추가", BUTTON_PRIMARY);
    d.box_title = names[choice - 1]; d.box_text = stable;
    if (show_dialog(u, u->hwnd, &d) == IDYES) request_result(u, kp_app_allow(u->app, u->snapshot.devices[i].id, 1));
}
static void remove_device(Ui *u, size_t index) {
    const KpAllowed *allowed; wchar_t name[KP_NAME], date[32], sub[96]; size_t i; int connected = 0; Dialog d;
    if (index >= u->snapshot.settings.allowed_count) return;
    allowed = &u->snapshot.settings.allowed[index];
    for (i = 0; i < u->snapshot.device_count; ++i) if (u->snapshot.devices[i].connected && !strcmp(allowed->stable_id, u->snapshot.devices[i].stable_id)) connected = 1;
    utf8(allowed->name, name, KP_NAME); format_time(allowed->added_utc, L"%Y.%m.%d", date, 32);
    swprintf(sub, 96, L"%ls · 등록일 %ls", connected ? L"연결됨" : L"연결 안 됨", date);
    dialog_confirm(&d, L"Keyper · 허용 장치 제거", ICON_QUESTION, L"허용 목록에서 제거할까요?", L"제거하면 이 장치의 입력을 다시 분석합니다.", L"취소", L"제거", BUTTON_PRIMARY);
    d.box_title = name; d.box_text = sub;
    if (show_dialog(u, u->hwnd, &d) == IDYES) request_result(u, kp_app_remove_allowed(u->app, allowed->stable_id));
}
static void demo_input(Ui *u, int suspicious) {
    KpInputEvent event; unsigned i;
    if (u->snapshot.ai_mode != KP_AI_DEMO) return;
    kp_app_connect(u->app, "demo:keyboard", "keyper:synthetic-demo-keyboard:v1", "DEMO synthetic keyboard");
    memset(&event, 0, sizeof(event)); event.schema_version = 1; event.session_id = 0x4B505244454D4FULL; strcpy(event.device_id, "demo:keyboard");
    if (!u->demo_timestamp) u->demo_timestamp = 1000000;
    u->demo_timestamp += 10000000;
    for (i = 0; i < 96; ++i) { event.sequence_no = ++u->demo_sequence; u->demo_timestamp += suspicious ? 1000 : 45000 + (i % 7) * 9000; event.timestamp_us = u->demo_timestamp; event.key_code = (uint16_t)(30 + (i / 2) % 8); event.key_action = (uint8_t)(i % 2 == 0); kp_app_submit(u->app, &event); }
    SecureZeroMemory(&event, sizeof(event)); refresh(u);
}
static void reconnect(Ui *u) {
    if (!u->no_raw) {
        kp_raw_stop(u->raw); u->raw = NULL; u->startup_error[0] = 0;
        u->raw = kp_raw_start(u->hwnd, u->app, u->startup_error, sizeof(u->startup_error));
        if (!u->raw) kp_app_input_fault(u->app, u->startup_error);
    } else kp_app_set_input_ready(u->app, u->snapshot.ai_mode == KP_AI_DEMO);
    refresh(u);
}
static void click(Ui *u, const Hit *t) {
    KpSettings settings = u->snapshot.settings;
    switch (t->action) {
    case A_NAV: show_page(u, (int)t->param); break;
    case A_PAUSE: request_result(u, kp_app_pause(u->app)); break;
    case A_RESUME: request_result(u, kp_app_resume(u->app)); break;
    case A_RECONNECT: reconnect(u); break;
    case A_DEMO: demo_input(u, (int)t->param); break;
    case A_ROW: details(u, t->param); break;
    case A_FILTER: { static const KpLogKind kinds[] = { KP_LOG_ALL, KP_LOG_NORMAL, KP_LOG_SUSPICIOUS }; u->filter.kind = kinds[t->param]; u->filter.offset = 0; u->scroll[1] = 0; refresh_logs(u); break; }
    case A_PREV: if (u->filter.offset >= KP_PAGE_SIZE) u->filter.offset -= KP_PAGE_SIZE; u->scroll[1] = 0; refresh_logs(u); break;
    case A_NEXT: if (u->filter.offset + KP_PAGE_SIZE < u->logs.total) u->filter.offset += KP_PAGE_SIZE; u->scroll[1] = 0; refresh_logs(u); break;
    case A_AUTOSTART: settings.autostart = !settings.autostart; apply_settings(u, &settings); break;
    case A_NOTIFY: settings.notifications = !settings.notifications; apply_settings(u, &settings); break;
    case A_SENS: settings.sensitivity = (KpSensitivity)t->param; if (settings.sensitivity != u->snapshot.settings.sensitivity) apply_settings(u, &settings); break;
    case A_ADD: add_device(u, t); break;
    case A_REMOVE: remove_device(u, (size_t)t->param); break;
    case A_RETENTION: choose_retention(u, t); break;
    case A_DELETE: {
        Dialog d;
        dialog_confirm(&d, L"Keyper · 로그 전체 삭제", ICON_DANGER, L"모든 활동 로그를 삭제할까요?", L"저장된 활동 로그 전체와 대기 중인 이전 기록을 삭제합니다. 삭제한 기록은 복구할 수 없습니다.", L"취소", L"전체 삭제", BUTTON_DANGER);
        d.note = L"설정 · 허용 장치 · 이번 실행 통계는 유지됩니다.";
        if (show_dialog(u, u->hwnd, &d) == IDYES) request_result(u, kp_app_delete_logs(u->app));
        break;
    }
    }
    InvalidateRect(u->hwnd, NULL, FALSE);
}

static HFONT font(int size, int weight) {
    return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"맑은 고딕");
}
static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    Ui *u = &ui;
    switch (message) {
    case WM_CREATE: u->hwnd = hwnd; return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); paint(u, dc); EndPaint(hwnd, &ps); return 0; }
    case WM_SIZE: InvalidateRect(hwnd, NULL, FALSE); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO *)lp)->ptMinTrackSize.x = (LONG)(1000 * u->scale); ((MINMAXINFO *)lp)->ptMinTrackSize.y = (LONG)(640 * u->scale); return 0;
    case WM_MOUSEMOVE: {
        const Hit *t = find_hit(u, (int)((short)LOWORD(lp) / u->scale), (int)((short)HIWORD(lp) / u->scale));
        int action = t ? t->action : A_NONE; uint64_t param = t ? t->param : 0;
        if (action != u->hover_action || param != u->hover_param) { u->hover_action = action; u->hover_param = param; InvalidateRect(hwnd, NULL, FALSE); }
        if (action != A_NONE) { TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 }; TrackMouseEvent(&track); }
        return 0;
    }
    case WM_MOUSELEAVE: if (u->hover_action != A_NONE) { u->hover_action = A_NONE; InvalidateRect(hwnd, NULL, FALSE); } return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(NULL, u->hover_action != A_NONE ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_LBUTTONUP: {
        const Hit *t = find_hit(u, (int)((short)LOWORD(lp) / u->scale), (int)((short)HIWORD(lp) / u->scale));
        if (t) { Hit copy = *t; click(u, &copy); }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp), max_scroll = u->content_h[u->page] - u->view_h;
        u->scroll[u->page] -= delta * 60 / WHEEL_DELTA;
        if (u->scroll[u->page] > max_scroll) u->scroll[u->page] = max_scroll;
        if (u->scroll[u->page] < 0) u->scroll[u->page] = 0;
        InvalidateRect(hwnd, NULL, FALSE); return 0;
    }
    case WM_INPUT: kp_raw_message(u->raw, message, wp, lp); return DefWindowProcW(hwnd, message, wp, lp);
    case WM_INPUT_DEVICE_CHANGE: kp_raw_message(u->raw, message, wp, lp); return 0;
    case WM_TIMER:
        if (wp == 1) refresh(u);
        else if (wp == 3) { KillTimer(hwnd, 3); refresh(u); }
        else if (wp == 2) {
            kp_app_snapshot(u->app, &u->snapshot);
            if (!u->painted || !u->hit_count) u->exit_code = 3;
            if (u->snapshot.ai_mode == KP_AI_DEMO && (u->snapshot.completed_windows == 0 || u->snapshot.received_events < 96)) u->exit_code = 4;
            if (u->snapshot.ai_mode == KP_AI_UNAVAILABLE && u->snapshot.protection == KP_ACTIVE) u->exit_code = 5;
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_CLOSE: {
        Dialog d;
        dialog_confirm(&d, L"Keyper · 종료", ICON_QUESTION, L"Keyper를 종료할까요?", L"종료하면 입력 분석과 보호가 중지됩니다. 계속 실행하려면 창을 최소화하세요.", L"계속 실행", L"종료", BUTTON_DANGER);
        if (u->smoke || show_dialog(u, hwnd, &d) == IDYES) DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY: KillTimer(hwnd, 1); KillTimer(hwnd, 2); KillTimer(hwnd, 3); kp_raw_stop(u->raw); u->raw = NULL; PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line, int show) {
    KpOptions options; WNDCLASSEXW cls; HWND hwnd; MSG message; HANDLE mutex; HDC screen; RECT frame, area; Dialog dialog;
    wchar_t executable[MAX_PATH], database[MAX_PATH], directory[MAX_PATH], startup_error[KP_TEXT], **arguments;
    char error[KP_TEXT]; int count, i, result = 0, width, height;
    (void)previous; (void)command_line;
    memset(&ui, 0, sizeof(ui)); memset(&options, 0, sizeof(options)); ui.filter.kind = KP_LOG_ALL; ui.filter.limit = KP_PAGE_SIZE;
    options.mode = KP_AI_UNAVAILABLE;
    /* Scale, fonts and window classes come first so startup errors can use Keyper dialogs. */
    SetProcessDPIAware();
    screen = GetDC(NULL); ui.scale = GetDeviceCaps(screen, LOGPIXELSY) / 96.0; ReleaseDC(NULL, screen);
    if (ui.scale < 1) ui.scale = 1;
    ui.f_title = font(24, FW_BOLD); ui.f_card = font(18, FW_BOLD); ui.f_stat = font(26, FW_BOLD); ui.f_count = font(24, FW_BOLD);
    ui.f_brand = font(19, FW_BOLD); ui.f_body = font(14, FW_NORMAL); ui.f_bold = font(14, FW_SEMIBOLD); ui.f_small = font(12, FW_NORMAL); ui.f_badge = font(12, FW_SEMIBOLD);
    ui.f_dlg_title = font(15, FW_BOLD); ui.f_dlg_body = font(13, FW_NORMAL); ui.f_dlg_btn = font(13, FW_SEMIBOLD);
    memset(&cls, 0, sizeof(cls)); cls.cbSize = sizeof(cls); cls.hInstance = instance; cls.lpfnWndProc = window_proc; cls.lpszClassName = APP_CLASS; cls.hCursor = LoadCursorW(NULL, IDC_ARROW); cls.hIcon = LoadIconW(NULL, IDI_SHIELD); RegisterClassExW(&cls);
    cls.style = CS_DROPSHADOW;
    cls.lpszClassName = ALERT_CLASS; cls.lpfnWndProc = alert_proc; RegisterClassExW(&cls);
    cls.lpszClassName = DIALOG_CLASS; cls.lpfnWndProc = dialog_proc; RegisterClassExW(&cls);
    cls.lpszClassName = MENU_CLASS; cls.lpfnWndProc = menu_proc; RegisterClassExW(&cls);
    arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (i = 1; i < count; ++i) {
        if (!wcscmp(arguments[i], L"--demo")) options.mode = KP_AI_DEMO;
        else if (!wcscmp(arguments[i], L"--no-raw")) ui.no_raw = 1;
        else if (!wcscmp(arguments[i], L"--smoke-test")) ui.smoke = 1;
        else if (!wcscmp(arguments[i], L"--onnx") && i + 2 < count) { options.mode = KP_AI_ONNX; options.model_path = arguments[++i]; options.contract_path = arguments[++i]; }
        else {
            static const wchar_t *const usage[] = { L"Keyper.exe", L"일반 실행", L"--demo", L"DEMO 모드 (모의 판정)", L"--onnx", L"AI 모델 연결\nMODEL.onnx CONTRACT.txt",
                L"--no-raw", L"키보드 수집 끄기 (개발 확인용)", L"--smoke-test", L"자동 확인 후 종료 (개발 확인용)" };
            dialog_ok(&dialog, L"Keyper · 실행 옵션", ICON_INFO, L"실행 옵션", L"알 수 없는 옵션으로 실행했습니다. 아래 옵션 중 하나로 실행하세요.", L"확인");
            dialog.rows = usage; dialog.row_count = 5;
            show_dialog(&ui, NULL, &dialog); LocalFree(arguments); return 2;
        }
    }
    mutex = CreateMutexW(NULL, FALSE, ui.smoke ? L"Local\\Keyper.Smoke.Test" : L"Local\\Keyper.Single.Instance");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(APP_CLASS, NULL); if (existing) { ShowWindow(existing, SW_RESTORE); SetForegroundWindow(existing); }
        if (mutex) CloseHandle(mutex);
        LocalFree(arguments); return 0;
    }
    if (!GetModuleFileNameW(NULL, executable, MAX_PATH) || wcslen(executable) >= MAX_PATH - 40) {
        dialog_ok(&dialog, L"Keyper · 오류", ICON_ERROR, L"실행 파일 경로가 너무 깁니다", L"Keyper 폴더를 더 짧은 경로로 옮긴 뒤 다시 실행하세요.", L"닫기");
        dialog.box_text = L"예: C:\\Keyper\\build\\Keyper.exe";
        show_dialog(&ui, NULL, &dialog); CloseHandle(mutex); LocalFree(arguments); return 1;
    }
    { wchar_t *slash = wcsrchr(executable, L'\\'); if (slash) *slash = 0; }
    swprintf(directory, MAX_PATH, L"%ls\\data", executable); CreateDirectoryW(directory, NULL);
    swprintf(database, MAX_PATH, ui.smoke ? L"%ls\\smoke-test.db" : options.mode == KP_AI_DEMO ? L"%ls\\demo.db" : L"%ls\\keyper.db", directory); options.database_path = database;
    ui.app = kp_app_create(&options, error, sizeof(error));
    if (!ui.app) {
        utf8(error, startup_error, KP_TEXT);
        dialog_ok(&dialog, L"Keyper · 오류", ICON_ERROR, L"Keyper를 시작할 수 없습니다", L"프로그램을 준비하는 중 문제가 생겼습니다. 다시 실행해 보고, 계속되면 아래 내용을 알려 주세요.", L"닫기");
        dialog.box_text = startup_error;
        show_dialog(&ui, NULL, &dialog); CloseHandle(mutex); LocalFree(arguments); return 1;
    }
    frame.left = 0; frame.top = 0; frame.right = (LONG)(DESIGN_W * ui.scale); frame.bottom = (LONG)(DESIGN_H * ui.scale);
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    width = frame.right - frame.left; height = frame.bottom - frame.top;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    if (width > area.right - area.left) width = area.right - area.left;
    if (height > area.bottom - area.top) height = area.bottom - area.top;
    hwnd = CreateWindowExW(0, APP_CLASS, L"Keyper", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, width, height, NULL, NULL, instance, NULL);
    if (!hwnd) { result = 1; goto cleanup; }
    if (!ui.no_raw) ui.raw = kp_raw_start(hwnd, ui.app, ui.startup_error, sizeof(ui.startup_error));
    else kp_app_set_input_ready(ui.app, options.mode == KP_AI_DEMO);
    if (!ui.raw && !ui.no_raw) kp_app_input_fault(ui.app, ui.startup_error);
    refresh(&ui); ShowWindow(hwnd, show); UpdateWindow(hwnd); SetTimer(hwnd, 1, 500, NULL);
    if (ui.smoke) { if (options.mode == KP_AI_DEMO) demo_input(&ui, 0); SetTimer(hwnd, 2, 2500, NULL); }
    while (GetMessageW(&message, NULL, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
cleanup:
    kp_app_destroy(ui.app);
    DeleteObject(ui.f_title); DeleteObject(ui.f_card); DeleteObject(ui.f_stat); DeleteObject(ui.f_count); DeleteObject(ui.f_brand);
    DeleteObject(ui.f_body); DeleteObject(ui.f_bold); DeleteObject(ui.f_small); DeleteObject(ui.f_badge);
    DeleteObject(ui.f_dlg_title); DeleteObject(ui.f_dlg_body); DeleteObject(ui.f_dlg_btn);
    CloseHandle(mutex); LocalFree(arguments); return result ? result : ui.exit_code;
}
