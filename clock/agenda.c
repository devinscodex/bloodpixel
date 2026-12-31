// Calendar and alarms. The calendar is drawn here, in the clock's colours. Alarms are lines of alarms.txt
// beside the settings:
//   once 2027-01-02 14:00 Message
//   daily 07:30 Message
// A thread timer checks them; the clock's message loop runs it. Each window has
// its own thread, so the clock keeps ticking while one is open.
// The calendar is attached under the clock and follows it, unless detached;
// calendar.ini beside the settings remembers that.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include "palette.h"

enum { CALENDAR = 40, NEW_ALARM = 41, ATTACH = 42, WHOLE_YEAR = 43, PLACE = 44, DELETE_ALARM = 50000, LIMIT = 64, TEXT = 128 };
void weather_tick(void);
void weather_refresh(void);
void weather_place(wchar_t *out, int n);
enum { DATE_ID = 100, TIME_ID, DAILY_ID, MESSAGE_ID };

typedef struct {
    int daily, year, month, day, hour, minute;
    wchar_t text[TEXT];
} Alarm;

static wchar_t path[MAX_PATH], layout[MAX_PATH], place_file[MAX_PATH];
static volatile LONG open_place;
static volatile LONG shown, attached;
static HWND anchor;  // the clock's window
static SRWLOCK lock = SRWLOCK_INIT;
static int64_t checked;  // local time of the last check, in minutes

static int64_t minutes(const SYSTEMTIME *t) {
    FILETIME f;
    if (!SystemTimeToFileTime(t, &f)) return 0;
    return (int64_t)((((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 600000000u);
}

static int load(Alarm *a) {
    FILE *file = _wfopen(path, L"r, ccs=UTF-8");
    if (!file) return 0;
    wchar_t line[TEXT + 40];
    int n = 0;
    while (n < LIMIT && fgetws(line, TEXT + 40, file)) {
        line[wcscspn(line, L"\r\n")] = 0;
        Alarm *x = &a[n];
        ZeroMemory(x, sizeof *x);
        int at = 0;
        if (swscanf(line, L"once %d-%d-%d %d:%d%n", &x->year, &x->month, &x->day, &x->hour, &x->minute, &at) == 5) x->daily = 0;
        else if (swscanf(line, L"daily %d:%d%n", &x->hour, &x->minute, &at) == 2) x->daily = 1;
        else continue;
        while (line[at] == L' ') at++;
        lstrcpynW(x->text, line + at, TEXT);
        n++;
    }
    fclose(file);
    return n;
}

// Lines of the file that are not alarms: notes, or a slip to be fixed by hand.
static wchar_t others[16][TEXT + 40];

static int keep_others(void) {
    FILE *file = _wfopen(path, L"r, ccs=UTF-8");
    if (!file) return 0;
    int n = 0, a, b, c, d, e;
    while (n < 16 && fgetws(others[n], TEXT + 40, file)) {
        others[n][wcscspn(others[n], L"\r\n")] = 0;
        if (others[n][0] && swscanf(others[n], L"once %d-%d-%d %d:%d", &a, &b, &c, &d, &e) != 5 && swscanf(others[n], L"daily %d:%d", &a, &b) != 2) n++;
    }
    fclose(file);
    return n;
}

static void save(const Alarm *a, int n) {
    int notes = keep_others();
    FILE *file = _wfopen(path, L"w, ccs=UTF-8");
    if (!file) return;
    for (int i = 0; i < notes; i++) fwprintf(file, L"%ls\n", others[i]);
    for (int i = 0; i < n; i++)
        if (a[i].daily) fwprintf(file, L"daily %02d:%02d %ls\n", a[i].hour, a[i].minute, a[i].text);
        else fwprintf(file, L"once %04d-%02d-%02d %02d:%02d %ls\n", a[i].year, a[i].month, a[i].day, a[i].hour, a[i].minute, a[i].text);
    fclose(file);
}

static DWORD WINAPI ring(void *p) {
    Alarm *a = p;
    wchar_t title[32];
    wsprintfW(title, L"Alarm %02d:%02d", a->hour, a->minute);
    MessageBoxW(NULL, a->text[0] ? a->text : L"Alarm", title, MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    HeapFree(GetProcessHeap(), 0, a);
    return 0;
}

static void start(LPTHREAD_START_ROUTINE run, void *arg) {
    HANDLE t = CreateThread(NULL, 0, run, arg, 0, NULL);
    if (t) CloseHandle(t);
}

static void restore_calendar(void);

// Ring what fell due since the last check, including while the PC slept. A
// one-time alarm missed while the clock was closed rings at the next start.
static void CALLBACK check(HWND h, UINT m, UINT_PTR id, DWORD ms) {
    (void)h, (void)m, (void)id, (void)ms;
    restore_calendar();
    weather_tick();
    SYSTEMTIME now_time;
    GetLocalTime(&now_time);
    int64_t now = minutes(&now_time);
    static Alarm a[LIMIT];
    static int looked;
    if (looked && now == checked) return;
    AcquireSRWLockExclusive(&lock);
    int n = load(a), kept = 0;
    for (int i = 0; i < n; i++) {
        SYSTEMTIME t = now_time;
        if (!a[i].daily) t.wYear = (WORD)a[i].year, t.wMonth = (WORD)a[i].month, t.wDay = (WORD)a[i].day;
        t.wHour = (WORD)a[i].hour, t.wMinute = (WORD)a[i].minute, t.wSecond = 0, t.wMilliseconds = 0;
        int64_t due = minutes(&t);
        if (a[i].daily && due > now) due -= 24 * 60;  // yesterday's, if the check spans midnight
        int fire = due && due <= now && (!a[i].daily || due > checked);
        if (fire) {
            Alarm *copy = HeapAlloc(GetProcessHeap(), 0, sizeof *copy);
            if (copy) *copy = a[i], start(ring, copy);
        }
        if (a[i].daily || !fire) a[kept++] = a[i];
    }
    if (kept != n) save(a, kept);
    ReleaseSRWLockExclusive(&lock);
    checked = now;
    looked = 1;
}

void agenda_init(const wchar_t *beside) {
    lstrcpynW(path, beside, MAX_PATH);
    wchar_t *slash = wcsrchr(path, L'/'), *back = wcsrchr(path, L'\\');
    if (back > slash) slash = back;
    lstrcpynW(layout, path, MAX_PATH);
    lstrcpynW(place_file, path, MAX_PATH);
    if (slash && (size_t)(slash - path) + 14 < MAX_PATH) {
        lstrcpyW(slash + 1, L"alarms.txt");
        lstrcpyW(layout + (slash - path) + 1, L"calendar.ini");
        lstrcpyW(place_file + (slash - path) + 1, L"weather.txt");
    }
    shown = (LONG)GetPrivateProfileIntW(L"calendar", L"shown", 0, layout);
    attached = (LONG)GetPrivateProfileIntW(L"calendar", L"attached", 1, layout);
    SYSTEMTIME t;
    GetLocalTime(&t);
    checked = minutes(&t);
    SetTimer(NULL, 0, 1000, check);
}

// Common controls with the current look, loaded on first use only.
void load_controls(void) {
    ACTCTXW c = {sizeof c};
    wchar_t shell[MAX_PATH];
    GetSystemDirectoryW(shell, MAX_PATH - 16);
    lstrcatW(shell, L"\\shell32.dll");
    c.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
    c.lpSource = shell;
    c.lpResourceName = MAKEINTRESOURCEW(124);
    HANDLE context = CreateActCtxW(&c);
    ULONG_PTR cookie;
    if (context != INVALID_HANDLE_VALUE) ActivateActCtx(context, &cookie);  // for this thread's lifetime
    HMODULE lib = LoadLibraryW(L"comctl32.dll");
    BOOL(WINAPI * init)(const INITCOMMONCONTROLSEX *) = lib ? (void *)GetProcAddress(lib, "InitCommonControlsEx") : NULL;
    INITCOMMONCONTROLSEX want = {sizeof want, ICC_DATE_CLASSES | ICC_STANDARD_CLASSES};
    if (init) init(&want);
}

int scaled(int v) {
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return MulDiv(v, dpi, 96);
}

HFONT font(void) {
    NONCLIENTMETRICSW m = {sizeof m};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0);
    return CreateFontIndirectW(&m.lfMessageFont);
}

HWND child(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int id, int x, int y, int w, int h, HFONT f) {
    HWND c = CreateWindowExW(wcscmp(kind, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, kind, text, WS_CHILD | WS_VISIBLE | style, scaled(x), scaled(y), scaled(w), scaled(h), parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

// A fixed-size window of client size w by h near the pointer, inside its screen.
HWND open_window(const wchar_t *kind, const wchar_t *title, WNDPROC proc, int w, int h) {
    WNDCLASSW c = {0};
    c.lpfnWndProc = proc;
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    c.lpszClassName = kind;
    RegisterClassW(&c);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r = {0, 0, w, h};
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_TOPMOST);
    w = r.right - r.left, h = r.bottom - r.top;
    POINT p;
    GetCursorPos(&p);
    MONITORINFO screen = {sizeof screen};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &screen);
    int x = p.x, y = p.y;
    if (x + w > screen.rcWork.right) x = screen.rcWork.right - w;
    if (y + h > screen.rcWork.bottom) y = screen.rcWork.bottom - h;
    return CreateWindowExW(WS_EX_TOPMOST, kind, title, style, x, y, w, h, NULL, NULL, NULL, NULL);
}

// Show the window and serve it until closed; Esc closes, Tab moves between controls.
void serve(HWND h) {
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    MSG m;
    while (IsWindow(h) && GetMessageW(&m, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(h, &m)) TranslateMessage(&m), DispatchMessageW(&m);
}

static LRESULT CALLBACK alarm_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_COMMAND && LOWORD(w) == DAILY_ID) {
        EnableWindow(GetDlgItem(h, DATE_ID), !IsDlgButtonChecked(h, DAILY_ID));
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
        SYSTEMTIME date, time;
        SendMessageW(GetDlgItem(h, DATE_ID), DTM_GETSYSTEMTIME, 0, (LPARAM)&date);
        SendMessageW(GetDlgItem(h, TIME_ID), DTM_GETSYSTEMTIME, 0, (LPARAM)&time);
        Alarm x = {IsDlgButtonChecked(h, DAILY_ID) == BST_CHECKED, date.wYear, date.wMonth, date.wDay, time.wHour, time.wMinute, {0}};
        GetDlgItemTextW(h, MESSAGE_ID, x.text, TEXT);
        date.wHour = time.wHour, date.wMinute = time.wMinute, date.wSecond = 0, date.wMilliseconds = 0;
        SYSTEMTIME now;
        GetLocalTime(&now);
        if (!x.daily && minutes(&date) <= minutes(&now)) {
            MessageBoxW(h, L"That time has passed.", L"New alarm", MB_OK | MB_ICONWARNING);
            return 0;
        }
        static Alarm a[LIMIT];
        AcquireSRWLockExclusive(&lock);
        int n = load(a);
        if (n < LIMIT) a[n] = x, save(a, n + 1);
        ReleaseSRWLockExclusive(&lock);
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDCANCEL) { DestroyWindow(h); return 0; }
    return DefWindowProcW(h, msg, w, l);
}

static volatile LONG open_alarm;

// The calendar window; its thread lives while the calendar is shown.
static volatile LONG calendar_running;
static HWND volatile calendar_window;

static void remember(const wchar_t *key, int value) {
    wchar_t text[16];
    wsprintfW(text, L"%d", value);
    WritePrivateProfileStringW(L"calendar", key, text, layout);
}

// The month on show, and where the calendar's parts are.
static int year, month;
static volatile LONG whole_year;  // twelve months instead of one

enum { HEAD = 40, DAYS = 22, ROWS = 6, MINI_W = 156, MINI_H = 138, EDGE = 12, YEAR_W = EDGE * 2 + MINI_W * 4, YEAR_H = HEAD + 14 + MINI_H * 3 };

static void size_of(HWND h, int width, int *w, int *tall) {
    (void)h;
    if (whole_year) {
        *w = scaled(YEAR_W), *tall = scaled(YEAR_H);
        return;
    }
    if (width < scaled(252)) width = scaled(252);
    if (width > scaled(420)) width = scaled(420);
    *w = width;
    *tall = scaled(HEAD + DAYS + 10) + ROWS * (width / 9);
}

// Rounded corners at the window's present size.
static void shape(HWND h, int w, int tall) {
    SetWindowRgn(h, CreateRoundRectRgn(0, 0, w + 1, tall + 1, scaled(22), scaled(22)), TRUE);
}

// Centred under the clock, as wide as it within reason, or above it where the
// screen ends.
static void dock(HWND h) {
    RECT c;
    if (!GetWindowRect(anchor, &c)) return;
    int w, tall;
    size_of(h, c.right - c.left, &w, &tall);
    MONITORINFO screen = {sizeof screen};
    GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST), &screen);
    int x = c.left + (c.right - c.left - w) / 2, y = c.bottom + scaled(4);
    if (y + tall > screen.rcWork.bottom) y = c.top - tall - scaled(4);
    if (x + w > screen.rcWork.right) x = screen.rcWork.right - w;
    if (x < screen.rcWork.left) x = screen.rcWork.left;
    RECT was;
    GetWindowRect(h, &was);
    SetWindowPos(h, NULL, x, y, w, tall, SWP_NOZORDER | SWP_NOACTIVATE);
    if (was.right - was.left != w || was.bottom - was.top != tall) shape(h, w, tall), InvalidateRect(h, NULL, FALSE);
}

static void turn_month(HWND h, int by) {
    if (whole_year) by *= by == 12 || by == -12 ? 10 : 12;  // years, or decades
    int m = year * 12 + month - 1 + by;
    year = m / 12;
    month = m % 12 + 1;
    InvalidateRect(h, NULL, FALSE);
}

static void today(HWND h) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    year = t.wYear, month = t.wMonth;
    InvalidateRect(h, NULL, FALSE);
}

static int weekday(int y, int m, int d) {  // 0 is Sunday
    static const int shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + shift[m - 1] + d) % 7;
}

static int days_in(int y, int m) {
    static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return n[m - 1] + (m == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)));
}

static void put(HDC dc, const wchar_t *s, int x, int y, int w, int tall, COLORREF color) {
    RECT r = {x, y, x + w, y + tall};
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

// Header arrows, left to right: year back, month back, month on, year on.
static int arrow_x(int i, int width) {
    int at[] = {scaled(8), scaled(34), width - scaled(62), width - scaled(36)};
    return at[i];
}

static void paint_year(HDC dc, HFONT serif, HFONT tiny, const SYSTEMTIME *now);

static void paint_calendar(HWND h, HDC screen) {
    RECT client;
    GetClientRect(h, &client);
    int width = client.right, cell = width / 9, left = (width - cell * 7) / 2;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP back = CreateCompatibleBitmap(screen, client.right, client.bottom);
    HGDIOBJ old = SelectObject(dc, back);
    HBRUSH brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HPEN pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetBkMode(dc, TRANSPARENT);
    SetDCBrushColor(dc, tint(INK_BACK));
    SetDCPenColor(dc, tint(INK_DEEP));
    RoundRect(dc, 0, 0, client.right, client.bottom, scaled(22), scaled(22));
    // A blood-red head with drops running off it.
    SetDCBrushColor(dc, tint(INK_DEEP));
    SetDCPenColor(dc, tint(INK_DEEP));
    RoundRect(dc, 1, 1, client.right - 1, scaled(HEAD), scaled(20), scaled(20));
    Rectangle(dc, 1, scaled(HEAD) / 2, client.right - 1, scaled(HEAD));
    static const int drip[][3] = {{9, 5, 9}, {23, 3, 5}, {41, 6, 13}, {58, 3, 4}, {77, 5, 10}, {91, 3, 7}};
    for (int i = 0; i < 6; i++) {
        int x = width * drip[i][0] / 100, w = scaled(drip[i][1]), len = scaled(drip[i][2]);
        RoundRect(dc, x, scaled(HEAD) - w, x + w, scaled(HEAD) + len, w, w);
    }
    HFONT serif = CreateFontW(-scaled(17), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
    HFONT plain = CreateFontW(-scaled(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
    HFONT first = SelectObject(dc, serif);
    wchar_t text[64];
    SYSTEMTIME shown_month = {(WORD)year, (WORD)month, 0, 1};
    if (whole_year) wsprintfW(text, L"%d", year);
    else GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &shown_month, L"MMMM yyyy", text, 64, NULL);
    COLORREF bone = tint(INK_TEXT);
    put(dc, text, 0, 0, width, scaled(HEAD), bone);
    static const wchar_t *const arrows[] = {L"\x00AB", L"\x2039", L"\x203A", L"\x00BB"};
    for (int i = 0; i < 4; i++) put(dc, arrows[i], arrow_x(i, width), 0, scaled(26), scaled(HEAD) - scaled(3), bone);
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (whole_year) {
        HFONT tiny = CreateFontW(-scaled(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        paint_year(dc, plain, tiny, &now);
        SelectObject(dc, plain);
        DeleteObject(tiny);
        goto done;
    }
    SelectObject(dc, plain);
    static const wchar_t *const day[] = {L"Su", L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa"};
    int top = scaled(HEAD + 8);
    for (int i = 0; i < 7; i++) put(dc, day[i], left + i * cell, top, cell, scaled(DAYS), tint(INK_ACCENT));
    top += scaled(DAYS);
    int start = weekday(year, month, 1), length = days_in(year, month);
    int before = days_in(month == 1 ? year - 1 : year, month == 1 ? 12 : month - 1);
    for (int i = 0; i < ROWS * 7; i++) {
        int d = i - start + 1, mine = d >= 1 && d <= length;
        int x = left + i % 7 * cell, y = top + i / 7 * cell;
        int is_today = mine && d == now.wDay && month == now.wMonth && year == now.wYear;
        if (is_today) {  // today sits on a drop of blood
            int cx = x + cell / 2, cy = y + cell / 2 + cell / 14, r = cell * 9 / 20;
            SetDCBrushColor(dc, tint(INK_ACCENT));
            SetDCPenColor(dc, tint(INK_ACCENT));
            POINT tip[3] = {{cx, cy - r * 8 / 5}, {cx + r * 4 / 5, cy - r / 2}, {cx - r * 4 / 5, cy - r / 2}};
            Polygon(dc, tip, 3);
            Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
        }
        wsprintfW(text, L"%d", d < 1 ? before + d : d > length ? d - length : d);
        put(dc, text, x, y + (is_today ? cell / 14 : 0), cell, cell, is_today ? RGB(255, 255, 255) : mine ? tint(INK_TEXT) : tint(INK_FAINT));
    }
done:
    if (!attached) put(dc, L"\x00D7", width - scaled(26), client.bottom - scaled(22), scaled(20), scaled(18), tint(INK_MUTED));
    BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, first);
    DeleteObject(serif);
    DeleteObject(plain);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    SelectObject(dc, old);
    DeleteObject(back);
    DeleteDC(dc);
}

// Where mini month `m` (0 to 11) sits.
static RECT mini(int m) {
    RECT r;
    r.left = scaled(EDGE) + m % 4 * scaled(MINI_W);
    r.top = scaled(HEAD + 12) + m / 4 * scaled(MINI_H);
    r.right = r.left + scaled(MINI_W);
    r.bottom = r.top + scaled(MINI_H);
    return r;
}

static void paint_year(HDC dc, HFONT serif, HFONT tiny, const SYSTEMTIME *now) {
    for (int m = 0; m < 12; m++) {
        RECT r = mini(m);
        SYSTEMTIME first = {(WORD)year, (WORD)(m + 1), 0, 1};
        wchar_t text[64];
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &first, L"MMMM", text, 64, NULL);
        SelectObject(dc, serif);
        int this_month = m + 1 == now->wMonth && year == now->wYear;
        put(dc, text, r.left, r.top, r.right - r.left, scaled(22), this_month ? tint(INK_TEXT) : tint(INK_ACCENT));
        SelectObject(dc, tiny);
        int cell = scaled(20), tall = scaled(18), left = r.left + (r.right - r.left - cell * 7) / 2;
        int start = weekday(year, m + 1, 1), length = days_in(year, m + 1);
        for (int d = 1; d <= length; d++) {
            int i = start + d - 1, x = left + i % 7 * cell, y = r.top + scaled(24) + i / 7 * tall;
            int is_today = this_month && d == now->wDay;
            if (is_today) {
                SetDCBrushColor(dc, tint(INK_ACCENT));
                SetDCPenColor(dc, tint(INK_ACCENT));
                Ellipse(dc, x + 1, y, x + cell, y + tall + 1);
            }
            wsprintfW(text, L"%d", d);
            put(dc, text, x, y, cell, tall, is_today ? RGB(255, 255, 255) : i % 7 == 0 || i % 7 == 6 ? tint(INK_MUTED) : tint(INK_TEXT));
        }
    }
}

// Switch between one month and twelve, keeping the window on screen.
static void reshape(HWND h) {
    if (attached) dock(h);
    else {
        RECT r;
        GetWindowRect(h, &r);
        int w, tall;
        size_of(h, scaled(288), &w, &tall);
        MONITORINFO screen = {sizeof screen};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &screen);
        if (r.left + w > screen.rcWork.right) r.left = screen.rcWork.right - w;
        if (r.top + tall > screen.rcWork.bottom) r.top = screen.rcWork.bottom - tall;
        SetWindowPos(h, NULL, r.left, r.top, w, tall, SWP_NOZORDER | SWP_NOACTIVATE);
        shape(h, w, tall);
    }
    InvalidateRect(h, NULL, FALSE);
}

// Which header arrow is at a client point, or -1.
static int arrow_at(HWND h, int x, int y) {
    RECT client;
    GetClientRect(h, &client);
    for (int i = 0; i < 4; i++)
        if (y < scaled(HEAD) && x >= arrow_x(i, client.right) && x < arrow_x(i, client.right) + scaled(26)) return i;
    return -1;
}

static void CALLBACK clock_moved(HWINEVENTHOOK hook, DWORD event, HWND h, LONG object, LONG child_id, DWORD thread, DWORD ms) {
    (void)hook, (void)event, (void)child_id, (void)thread, (void)ms;
    if (h == anchor && object == OBJID_WINDOW && calendar_window) dock(calendar_window);
}

// Closed from the calendar itself: stays closed at the next start.
static void dismiss(HWND h) {
    shown = 0;
    remember(L"shown", 0);
    DestroyWindow(h);
}

static LRESULT CALLBACK calendar_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    int x = (short)LOWORD(l), y = (short)HIWORD(l);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint_calendar(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_calendar(h, (HDC)w); return 0;
    case WM_NCHITTEST: {  // detached, it is dragged by its head
        POINT p = {x, y};
        ScreenToClient(h, &p);
        return !attached && p.y < scaled(HEAD) && arrow_at(h, p.x, p.y) < 0 ? HTCAPTION : HTCLIENT;
    }
    case WM_LBUTTONUP: {
        RECT client;
        GetClientRect(h, &client);
        int arrow = arrow_at(h, x, y);
        static const int step[] = {-12, -1, 1, 12};
        if (arrow >= 0) turn_month(h, step[arrow]);
        else if (!attached && x > client.right - scaled(28) && y > client.bottom - scaled(24)) dismiss(h);
        else if (y < scaled(HEAD)) whole_year = !whole_year, reshape(h);
        else if (whole_year) {
            for (int m = 0; m < 12; m++) {
                RECT r = mini(m);
                POINT p = {x, y};
                if (PtInRect(&r, p)) month = m + 1, whole_year = 0, reshape(h);
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: SendMessageW(h, WM_LBUTTONUP, w, l); return 0;
    case WM_MOUSEWHEEL: turn_month(h, GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1); return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) dismiss(h);
        else if (w == VK_LEFT) turn_month(h, -1);
        else if (w == VK_RIGHT) turn_month(h, 1);
        else if (w == VK_HOME) today(h);
        else if (w == 'Y') whole_year = !whole_year, reshape(h);
        return 0;
    case WM_CLOSE: dismiss(h); return 0;
    case WM_APP:  // from the menu: close, or take up the other view
        if (w) reshape(h);
        else DestroyWindow(h);
        return 0;
    case WM_EXITSIZEMOVE: {
        RECT r;
        GetWindowRect(h, &r);
        remember(L"x", r.left);
        remember(L"y", r.top);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, w, l);
}

static void show_calendar(void) {
    int docked = attached;
    WNDCLASSW c = {0};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = calendar_proc;
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.lpszClassName = L"bc_calendar";
    RegisterClassW(&c);
    DWORD ex = WS_EX_TOOLWINDOW | (docked ? 0 : WS_EX_TOPMOST);
    SYSTEMTIME now;
    GetLocalTime(&now);
    year = now.wYear, month = now.wMonth;
    // Owned by the clock when docked, so it shares the clock's "Always on top".
    HWND h = CreateWindowExW(ex, L"bc_calendar", L"Calendar", WS_POPUP, 0, 0, 10, 10, docked ? anchor : NULL, NULL, NULL, NULL);
    if (!h) { shown = 0; return; }
    HWINEVENTHOOK hook = NULL;
    if (docked) {
        dock(h);
        hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, NULL, clock_moved, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    } else {
        // Where it was left; the first time, or off every screen, beside the clock.
        RECT clock = {0};
        GetWindowRect(anchor, &clock);
        POINT at = {(LONG)(int)GetPrivateProfileIntW(L"calendar", L"x", clock.right + 8, layout),
                    (LONG)(int)GetPrivateProfileIntW(L"calendar", L"y", clock.top, layout)};
        POINT grip = {at.x + 40, at.y + 10};
        if (!MonitorFromPoint(grip, MONITOR_DEFAULTTONULL)) at.x = at.y = 80;
        int wide_by, tall;
        size_of(h, scaled(288), &wide_by, &tall);
        SetWindowPos(h, NULL, at.x, at.y, wide_by, tall, SWP_NOZORDER | SWP_NOACTIVATE);
        shape(h, wide_by, tall);
    }
    calendar_window = h;
    ShowWindow(h, SW_SHOWNOACTIVATE);
    MSG m;
    while (IsWindow(h) && GetMessageW(&m, NULL, 0, 0) > 0) TranslateMessage(&m), DispatchMessageW(&m);
    calendar_window = NULL;
    if (hook) UnhookWinEvent(hook);
}

static DWORD WINAPI calendar(void *unused) {
    (void)unused;
    while (shown) show_calendar();  // again after attach or detach
    calendar_running = 0;
    return 0;
}

static BOOL CALLBACK find_clock(HWND h, LPARAM l) {
    wchar_t name[8];
    if (GetClassNameW(h, name, 8) && !wcscmp(name, L"bpx")) {
        *(HWND *)l = h;
        return FALSE;
    }
    return TRUE;
}

// Show the calendar if it should be and is not. Runs on the clock's thread.
static void restore_calendar(void) {
    if (!shown || calendar_running) return;
    if (!anchor) EnumThreadWindows(GetCurrentThreadId(), find_clock, (LPARAM)&anchor);
    if (anchor && !InterlockedExchange(&calendar_running, 1)) start(calendar, NULL);
}

static DWORD WINAPI new_alarm(void *unused) {
    (void)unused;
    load_controls();
    HWND h = open_window(L"bc_alarm", L"New alarm", alarm_proc, scaled(276), scaled(150));
    HFONT f = font();
    child(h, L"STATIC", L"Time", 0, 0, 12, 15, 60, 20, f);
    HWND time = child(h, DATETIMEPICK_CLASSW, L"", WS_TABSTOP | DTS_TIMEFORMAT | DTS_UPDOWN, TIME_ID, 80, 12, 80, 24, f);
    SendMessageW(time, DTM_SETFORMATW, 0, (LPARAM)L"HH:mm");
    child(h, L"STATIC", L"Date", 0, 0, 12, 47, 60, 20, f);
    child(h, DATETIMEPICK_CLASSW, L"", WS_TABSTOP | DTS_SHORTDATEFORMAT, DATE_ID, 80, 44, 120, 24, f);
    child(h, L"BUTTON", L"Every day", WS_TABSTOP | BS_AUTOCHECKBOX, DAILY_ID, 208, 46, 80, 20, f);
    child(h, L"STATIC", L"Message", 0, 0, 12, 79, 60, 20, f);
    HWND text = child(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, MESSAGE_ID, 80, 76, 184, 24, f);
    SendMessageW(text, EM_SETLIMITTEXT, TEXT - 1, 0);
    child(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 98, 114, 80, 26, f);
    child(h, L"BUTTON", L"Cancel", WS_TABSTOP, IDCANCEL, 184, 114, 80, 26, f);
    SetFocus(time);
    serve(h);
    DeleteObject(f);
    open_alarm = 0;
    return 0;
}

static LRESULT CALLBACK place_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
        wchar_t where[64];
        GetDlgItemTextW(h, MESSAGE_ID, where, 64);
        FILE *file = _wfopen(place_file, L"w, ccs=UTF-8");
        if (file) fwprintf(file, L"%ls\n", where), fclose(file);
        weather_refresh();
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDCANCEL) { DestroyWindow(h); return 0; }
    return DefWindowProcW(h, msg, w, l);
}

static DWORD WINAPI ask_place(void *unused) {
    (void)unused;
    load_controls();
    HWND h = open_window(L"bc_place", L"Weather location", place_proc, scaled(300), scaled(132));
    HFONT f = font();
    wchar_t where[64];
    weather_place(where, 64);
    child(h, L"STATIC", L"City or postcode; leave empty to go by internet address.", 0, 0, 12, 12, 280, 34, f);
    HWND edit = child(h, L"EDIT", where, WS_TABSTOP | ES_AUTOHSCROLL, MESSAGE_ID, 12, 52, 276, 24, f);
    SendMessageW(edit, EM_SETLIMITTEXT, 60, 0);
    child(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 122, 94, 80, 26, f);
    child(h, L"BUTTON", L"Cancel", WS_TABSTOP, IDCANCEL, 208, 94, 80, 26, f);
    SetFocus(edit);
    serve(h);
    DeleteObject(f);
    open_place = 0;
    return 0;
}

// The alarms as the menu last listed them.
static Alarm listed[LIMIT];

// Add "Calendar" and "Alarms" to the clock's menu, and the calendar's setting to
// its options.
void agenda_menu(HMENU top, HMENU options) {
    Alarm *a = listed;
    HMENU alarms = CreatePopupMenu();
    AppendMenuW(alarms, MF_STRING, NEW_ALARM, L"New alarm...");
    AcquireSRWLockShared(&lock);
    int n = load(a);
    ReleaseSRWLockShared(&lock);
    if (n) AppendMenuW(alarms, MF_SEPARATOR, 0, NULL);
    for (int i = 0; i < n; i++) {
        wchar_t label[96];
        if (a[i].daily) swprintf(label, 96, L"%02d:%02d every day  %.40ls", a[i].hour, a[i].minute, a[i].text);
        else swprintf(label, 96, L"%02d:%02d on %d/%d  %.40ls", a[i].hour, a[i].minute, a[i].month, a[i].day, a[i].text);
        HMENU one = CreatePopupMenu();
        AppendMenuW(one, MF_STRING, DELETE_ALARM + i, L"Delete");
        AppendMenuW(alarms, MF_POPUP, (UINT_PTR)one, label);
    }
    AppendMenuW(top, MF_STRING | (shown ? MF_CHECKED : 0), CALENDAR, L"Calendar");
    AppendMenuW(top, MF_STRING | (shown && whole_year ? MF_CHECKED : 0), WHOLE_YEAR, L"Year calendar");
    AppendMenuW(options, MF_STRING | (attached ? MF_CHECKED : 0), ATTACH, L"Attach calendar to clock");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)alarms, L"Alarms");
}

// Act on a menu choice; 0 when it is not one of ours.
int agenda_choose(uint32_t choice) {
    if (choice == CALENDAR) {
        shown = !shown;
        remember(L"shown", shown);
        if (shown) restore_calendar();
        else if (calendar_window) PostMessageW(calendar_window, WM_APP, 0, 0);
    } else if (choice == WHOLE_YEAR) {
        whole_year = !(shown && whole_year);
        shown = 1;
        remember(L"shown", 1);
        if (calendar_window) PostMessageW(calendar_window, WM_APP, 1, 0);
        else restore_calendar();
    } else if (choice == ATTACH) {
        attached = !attached;
        remember(L"attached", attached);
        if (calendar_window) PostMessageW(calendar_window, WM_APP, 0, 0);  // reopens
    } else if (choice == PLACE) {
        if (!InterlockedExchange(&open_place, 1)) start(ask_place, NULL);
    } else if (choice == NEW_ALARM) {
        if (!InterlockedExchange(&open_alarm, 1)) start(new_alarm, NULL);
    } else if (choice >= DELETE_ALARM && choice < DELETE_ALARM + LIMIT) {
        static Alarm a[LIMIT];
        AcquireSRWLockExclusive(&lock);
        // By content: one may have rung, and gone, while the menu was open.
        Alarm *want = &listed[choice - DELETE_ALARM];
        int n = load(a), i = 0;
        while (i < n && memcmp(&a[i], want, sizeof *want)) i++;
        if (i < n) {
            memmove(a + i, a + i + 1, (size_t)(n - i - 1) * sizeof *a);
            save(a, n - 1);
        }
        ReleaseSRWLockExclusive(&lock);
    } else return 0;
    return 1;
}
