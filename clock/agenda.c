// Calendar and alarms. The calendar is drawn here, in the clock's colours. Its events are calendar.ics
// beside the settings (events.c). Alarms are lines of alarms.txt there:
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
#include <commdlg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "events.h"
#include "palette.h"

enum { CALENDAR = 40, NEW_ALARM = 41, ATTACH = 42, WHOLE_YEAR = 43, PLACE = 44, PLANNER = 45, IMPORT = 46, DELETE_ALARM = 50000, LIMIT = 64, TEXT = 128 };
void weather_tick(void);
void weather_refresh(void);
void weather_place(wchar_t *out, int n);
void blood_frame(HWND h);
void theme_begin(HWND owner, HMENU menu);
void theme_end(HWND owner);
enum { DATE_ID = 100, TIME_ID, DAILY_ID, MESSAGE_ID };

typedef struct {
    int daily, year, month, day, hour, minute;
    wchar_t text[TEXT];
} Alarm;

static wchar_t path[MAX_PATH], layout[MAX_PATH], place_file[MAX_PATH], store[MAX_PATH];
static volatile LONG open_place;
static volatile LONG shown, attached;
enum { MONTH, YEAR, PLAN };  // one month, twelve small ones, or a row each
static volatile LONG view;
static HWND anchor;  // the clock's window
static SRWLOCK lock = SRWLOCK_INIT;
static int64_t checked;  // local time of the last check, in minutes
static int64_t checked_events;  // the same as cal_minutes
// Reminders of single events up to this time have rung; calendar.ini keeps it.
static int64_t reminded;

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

static DWORD WINAPI ring(void *p);  // the window, with the others below

static void start(LPTHREAD_START_ROUTINE run, void *arg) {
    HANDLE t = CreateThread(NULL, 0, run, arg, 0, NULL);
    if (t) CloseHandle(t);
}

static void restore_calendar(void);
static void remember(const wchar_t *key, int value);
static void changed(void);

// ---- the calendar's events ----

// The store as last read; `lock` guards it.
static Cal *cal;
static FILETIME cal_time;
static DWORD cal_size;

static int64_t local_now(const SYSTEMTIME *t) {
    return cal_minutes(t->wYear, t->wMonth, t->wDay, t->wHour, t->wMinute);
}

// A whole file, NULL when it cannot be read.
static char *read_all(const wchar_t *name, DWORD *n) {
    HANDLE f = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(f, NULL), got = 0;
    char *text = size <= 64u << 20 ? malloc((size_t)size + 1) : NULL;
    if (text && (!ReadFile(f, text, size, &got, NULL) || got != size)) free(text), text = NULL;
    CloseHandle(f);
    *n = size;
    return text;
}

// Read the store again if it changed; 0 when it is there but cannot be read, so
// that nothing gets written over it.
static int refresh(void) {
    WIN32_FILE_ATTRIBUTE_DATA d = {0};
    if (!GetFileAttributesExW(store, GetFileExInfoStandard, &d)) {
        DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return 0;
    }
    if (cal && !CompareFileTime(&d.ftLastWriteTime, &cal_time) && d.nFileSizeLow == cal_size) return 1;
    DWORD n = 0;
    char *text = d.dwFileAttributes ? read_all(store, &n) : NULL;
    if (d.dwFileAttributes && !text) return 0;
    Cal *next = cal_parse(text ? text : "", n);
    free(text);
    if (!next) return 0;
    cal_free(cal);
    cal = next, cal_time = d.ftLastWriteTime, cal_size = d.nFileSizeLow;
    return 1;
}

// Replace the store in one step.
static int commit_store(void) {
    wchar_t next[MAX_PATH + 4];
    wsprintfW(next, L"%s.new", store);
    size_t n;
    char *text = cal_write(cal, &n);
    int ok = 0;
    HANDLE f = text ? CreateFileW(next, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD put;
        ok = WriteFile(f, text, (DWORD)n, &put, NULL) && put == n && FlushFileBuffers(f);
        CloseHandle(f);
        ok = ok && MoveFileExW(next, store, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(next);
    }
    free(text);
    // Read back next time: what is in memory may differ from the file.
    cal_free(cal);
    cal = NULL;
    return ok;
}

// Ring event i, starting at `start`, the way an alarm does.
static void ring_event(int i, int64_t start_at, const SYSTEMTIME *now) {
    Alarm *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *a);
    if (!a) return;
    cal_date(start_at, &a->year, &a->month, &a->day);
    int in_day = (int)(start_at - cal_minutes(a->year, a->month, a->day, 0, 0));
    a->hour = in_day / 60, a->minute = in_day % 60;
    wchar_t title[TEXT];
    if (!MultiByteToWideChar(CP_UTF8, 0, cal_event(cal, i)->summary, -1, title, TEXT)) title[TEXT - 1] = 0;
    if (a->year == now->wYear && a->month == now->wMonth && a->day == now->wDay) lstrcpynW(a->text, title, TEXT);
    else swprintf(a->text, TEXT, L"%.110ls\n%04d-%02d-%02d", title, a->year, a->month, a->day);
    start(ring, a);
}

// Reminders due since the last check. As with alarms, a single one missed while
// the clock was closed rings at the next start. Called with `lock` held.
static void remind(const SYSTEMTIME *now_time) {
    int64_t now = local_now(now_time);
    if (!refresh()) return;
    for (int i = 0, n = cal_count(cal); i < n; i++) {
        int64_t at;
        if (cal_due(cal, i, reminded, checked_events, now, &at)) ring_event(i, at, now_time);
    }
    checked_events = now;
    if (now > reminded) remember(L"reminded", (int)(reminded = now));
}

// Ring what fell due since the last check, including while the PC slept. A
// one-time alarm missed while the clock was closed rings at the next start.
// The clock calls this each time it wakes, so no timer of its own wakes it.
void clock_tick(void) {
    restore_calendar();
    weather_tick();
    SYSTEMTIME now_time;
    GetLocalTime(&now_time);
    static int today_was;  // the calendar marks today: draw it again
    if (today_was != now_time.wDay) today_was = now_time.wDay, changed();
    int64_t now = minutes(&now_time);
    static int looked;
    if (looked && now == checked) return;
    Alarm *a = malloc(LIMIT * sizeof *a);
    if (!a) return;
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
    remind(&now_time);
    ReleaseSRWLockExclusive(&lock);
    free(a);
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
        lstrcpynW(store, path, (int)(slash - path) + 2);
        lstrcatW(store, L"calendar.ics");
    }
    shown = (LONG)GetPrivateProfileIntW(L"calendar", L"shown", 0, layout);
    attached = (LONG)GetPrivateProfileIntW(L"calendar", L"attached", 1, layout);
    view = (LONG)GetPrivateProfileIntW(L"calendar", L"view", MONTH, layout);
    if (view < MONTH || view > PLAN) view = MONTH;
    SYSTEMTIME t;
    GetLocalTime(&t);
    checked = minutes(&t);
    checked_events = local_now(&t);
    reminded = (int)GetPrivateProfileIntW(L"calendar", L"reminded", (int)checked_events, layout);
    // The PC's clock was set back by more than a day.
    if (reminded > checked_events + 1440) reminded = checked_events;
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

// The month on show, and where the calendar's parts are. TOP clears the drops.
static int year, month;
static int hover;  // the day under the pointer, yyyymmdd, or 0
enum { HEAD = 40, TOP = HEAD + 15, FOOT = 26, DAYS = 22, ROWS = 6, EDGE = 12, MINI_W = 192, MINI_H = 166,
       LABEL = 48, COLUMN = 26, COLUMNS = 37, LINE = 30 };

static void size_of(HWND h, int width, int *w, int *tall) {
    if (view == YEAR) {
        *w = scaled(EDGE) * 2 + scaled(MINI_W) * 4;
        *tall = scaled(TOP) + scaled(MINI_H) * 3 + scaled(FOOT);
    } else if (view == PLAN) {
        *w = scaled(EDGE) * 2 + scaled(LABEL) + scaled(COLUMN) * COLUMNS;
        *tall = scaled(TOP) + scaled(DAYS) + scaled(LINE) * 12 + scaled(6) + scaled(FOOT);
        // No larger than the screen: the cells shrink with the window.
        MONITORINFO screen = {sizeof screen};
        GetMonitorInfoW(MonitorFromWindow(attached ? anchor : h, MONITOR_DEFAULTTONEAREST), &screen);
        if (*w > screen.rcWork.right - screen.rcWork.left) *w = screen.rcWork.right - screen.rcWork.left;
        if (*tall > screen.rcWork.bottom - screen.rcWork.top) *tall = screen.rcWork.bottom - screen.rcWork.top;
    } else {
        if (width < scaled(300)) width = scaled(300);
        if (width > scaled(420)) width = scaled(420);
        *w = width;
        *tall = scaled(TOP) + scaled(DAYS) + ROWS * (width / 9) + scaled(4) + scaled(FOOT);
    }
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
    if (y < screen.rcWork.top) y = screen.rcWork.top;
    if (x + w > screen.rcWork.right) x = screen.rcWork.right - w;
    if (x < screen.rcWork.left) x = screen.rcWork.left;
    RECT was;
    GetWindowRect(h, &was);
    SetWindowPos(h, NULL, x, y, w, tall, SWP_NOZORDER | SWP_NOACTIVATE);
    if (was.right - was.left != w || was.bottom - was.top != tall) shape(h, w, tall), InvalidateRect(h, NULL, FALSE);
}

static void turn_month(HWND h, int by) {
    if (view) by *= by == 12 || by == -12 ? 10 : 12;  // years, or decades
    int m = year * 12 + month - 1 + by;
    year = m / 12;
    month = m % 12 + 1;
    hover = 0;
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

static void put(HDC dc, const wchar_t *s, int x, int y, int w, int tall, COLORREF color) {
    RECT r = {x, y, x + w, y + tall};
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
}

static void fill_rect(HDC dc, RECT r, int ink) {
    SetBkColor(dc, tint(ink));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, NULL, 0, NULL);
}

static void frame(HDC dc, RECT r, int ink) {
    SetDCBrushColor(dc, tint(ink));
    FrameRect(dc, &r, GetStockObject(DC_BRUSH));
}

static void write_in(HDC dc, const wchar_t *text, RECT r, COLORREF color, UINT how) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, how | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_EXPANDTABS);
}

static HFONT segoe(int px, int weight) {
    return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

// A title as one line.
static void title_of(wchar_t *out, const Event *e) {
    if (!MultiByteToWideChar(CP_UTF8, 0, e->summary, -1, out, TEXT)) out[TEXT - 1] = 0;
    for (; *out; out++)
        if (*out == L'\n' || *out == L'\r') *out = L' ';
}

// Header arrows, left to right: year back, month back, month on, year on.
static int arrow_x(int i, int width) {
    int at[] = {scaled(8), scaled(34), width - scaled(62), width - scaled(36)};
    return at[i];
}

// A small blood drop whose bulb is centred on (x, y): the mark of a day with events.
static void drop(HDC dc, int x, int y, int r, COLORREF color) {
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, color);
    POINT tip[3] = {{x, y - r * 2}, {x + r, y}, {x - r, y}};
    Polygon(dc, tip, 3);
    Ellipse(dc, x - r, y - r, x + r + 1, y + r + 1);
}

// Bit d set for each day of the month with events.
static uint32_t marks(int y, int m) {
    AcquireSRWLockExclusive(&lock);
    uint32_t bits = refresh() ? cal_marks(cal, y, m) : 0;
    ReleaseSRWLockExclusive(&lock);
    return bits;
}

// A day: its number, today on blood (a drop of it where there is room), and a
// bar under the number when it has events.
static void day_cell(HDC dc, RECT r, int d, COLORREF ink, int is_today, int marked, int as_drop) {
    int cx = (r.left + r.right) / 2, box = r.bottom - r.top - scaled(6);
    RECT digits = {r.left, r.top, r.right, r.top + box};
    if (is_today) {
        SetDCBrushColor(dc, tint(INK_ACCENT));
        SetDCPenColor(dc, tint(INK_ACCENT));
        if (as_drop) {
            int rad = box * 2 / 5, cy = r.top + box - rad - 1;
            POINT tip[3] = {{cx, cy - rad * 8 / 5}, {cx + rad * 4 / 5, cy - rad / 2}, {cx - rad * 4 / 5, cy - rad / 2}};
            Polygon(dc, tip, 3);
            Ellipse(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
            digits.top = cy - rad, digits.bottom = cy + rad + 1;
        } else RoundRect(dc, r.left + 1, r.top, r.right - 1, r.top + box + 1, scaled(8), scaled(8));
        ink = RGB(255, 255, 255);
    }
    wchar_t text[8];
    wsprintfW(text, L"%d", d);
    put(dc, text, digits.left, digits.top, digits.right - digits.left, digits.bottom - digits.top, ink);
    if (marked) {
        RECT bar = {cx - scaled(6), r.bottom - scaled(5), cx + scaled(6), r.bottom - scaled(1)};
        fill_rect(dc, bar, is_today ? INK_TEXT : INK_ACCENT);
    }
}

// Where the month view's grid is.
static int month_grid(int width, int *left, int *top) {
    int cell = width / 9;
    *left = (width - cell * 7) / 2;
    *top = scaled(TOP) + scaled(DAYS);
    return cell;
}

static const wchar_t *const weekdays[] = {L"Su", L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa"};

static void paint_month(HDC dc, HFONT digit, HFONT small, const SYSTEMTIME *now, int width) {
    int left, top, cell = month_grid(width, &left, &top);
    for (int i = 0; i < 7; i += 6) {  // the weekend
        RECT shade_at = {left + i * cell, scaled(TOP), left + (i + 1) * cell, top + ROWS * cell};
        fill_rect(dc, shade_at, INK_CARD);
    }
    SelectObject(dc, small);
    for (int i = 0; i < 7; i++) put(dc, weekdays[i], left + i * cell, scaled(TOP), cell, scaled(DAYS), tint(INK_ACCENT));
    SelectObject(dc, digit);
    int start = weekday(year, month, 1), length = cal_days_in(year, month);
    int before_y = month == 1 ? year - 1 : year, before_m = month == 1 ? 12 : month - 1;
    int after_y = month == 12 ? year + 1 : year, after_m = month == 12 ? 1 : month + 1;
    int before = cal_days_in(before_y, before_m);
    uint32_t mine_marks = marks(year, month), before_marks = marks(before_y, before_m), after_marks = marks(after_y, after_m);
    for (int i = 0; i < ROWS * 7; i++) {
        int d = i - start + 1, mine = d >= 1 && d <= length;
        int y = d < 1 ? before_y : d > length ? after_y : year, m = d < 1 ? before_m : d > length ? after_m : month;
        uint32_t bits = d < 1 ? before_marks : d > length ? after_marks : mine_marks;
        d = d < 1 ? before + d : d > length ? d - length : d;
        RECT r = {left + i % 7 * cell, top + i / 7 * cell, left + (i % 7 + 1) * cell, top + (i / 7 + 1) * cell};
        if (y * 10000 + m * 100 + d == hover) fill_rect(dc, r, INK_HOVER);
        int is_today = mine && d == now->wDay && m == now->wMonth && y == now->wYear;
        day_cell(dc, r, d, tint(mine ? INK_TEXT : INK_FAINT), is_today, bits >> d & 1, 1);
    }
}

// Where mini month `m` (0 to 11) sits.
static RECT mini(int m) {
    RECT r;
    r.left = scaled(EDGE) + m % 4 * scaled(MINI_W);
    r.top = scaled(TOP) + m / 4 * scaled(MINI_H);
    r.right = r.left + scaled(MINI_W);
    r.bottom = r.top + scaled(MINI_H);
    return r;
}

// Where the day in slot `i` (week * 7 + weekday) of mini month `m` sits.
static RECT mini_slot(int m, int i) {
    RECT r = mini(m);
    int cell = scaled(24), tall = scaled(20);
    int x = r.left + (r.right - r.left - cell * 7) / 2 + i % 7 * cell, y = r.top + scaled(40) + i / 7 * tall;
    RECT out = {x, y, x + cell, y + tall};
    return out;
}

static RECT mini_day(int m, int d) { return mini_slot(m, weekday(year, m + 1, 1) + d - 1); }

// A month's name, on deep blood when it is this month.
static void month_name(HDC dc, int m, RECT r, const wchar_t *format, int this_month) {
    SYSTEMTIME first = {(WORD)year, (WORD)(m + 1), 0, 1};
    wchar_t text[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &first, format, text, 64, NULL);
    if (this_month) {
        SetDCBrushColor(dc, tint(INK_DEEP));
        SetDCPenColor(dc, tint(INK_ACCENT));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, scaled(10), scaled(10));
    }
    put(dc, text, r.left, r.top, r.right - r.left, r.bottom - r.top, tint(INK_TEXT));
}

static void paint_year(HDC dc, HFONT label, HFONT digit, HFONT small, const SYSTEMTIME *now) {
    static const wchar_t *const initial[] = {L"S", L"M", L"T", L"W", L"T", L"F", L"S"};
    for (int m = 0; m < 12; m++) {
        RECT r = mini(m);
        int this_month = m + 1 == now->wMonth && year == now->wYear;
        for (int i = 0; i < 7; i += 6) {  // the weekend
            RECT a = mini_slot(m, i), b = mini_slot(m, i + 35);
            RECT shade_at = {a.left, r.top + scaled(23), a.right, b.bottom};
            fill_rect(dc, shade_at, INK_CARD);
        }
        SelectObject(dc, label);
        RECT name = {mini_slot(m, 0).left, r.top + scaled(1), mini_slot(m, 6).right, r.top + scaled(22)};
        month_name(dc, m, name, L"MMMM", this_month);
        SelectObject(dc, small);
        for (int i = 0; i < 7; i++) put(dc, initial[i], mini_slot(m, i).left, r.top + scaled(23), scaled(24), scaled(16), tint(INK_MUTED));
        SelectObject(dc, digit);
        int length = cal_days_in(year, m + 1);
        uint32_t bits = marks(year, m + 1);
        for (int d = 1; d <= length; d++) {
            RECT at = mini_day(m, d);
            if (year * 10000 + (m + 1) * 100 + d == hover) fill_rect(dc, at, INK_HOVER);
            day_cell(dc, at, d, tint(INK_TEXT), this_month && d == now->wDay, bits >> d & 1, 0);
        }
    }
}

// The planner: a row for each month, days running across, each column a weekday.
// Its cells are as large as the window allows.
static int column_px, line_px;

static void plan_cells(HWND h) {
    RECT c;
    GetClientRect(h, &c);
    column_px = (c.right - scaled(EDGE) * 2 - scaled(LABEL)) / COLUMNS;
    line_px = (c.bottom - scaled(TOP) - scaled(DAYS) - scaled(6) - scaled(FOOT)) / 12;
    if (column_px > scaled(COLUMN)) column_px = scaled(COLUMN);
    if (line_px > scaled(LINE)) line_px = scaled(LINE);
}

static RECT plan_day(int m, int column) {
    RECT r;
    r.left = scaled(EDGE) + scaled(LABEL) + column * column_px;
    r.top = scaled(TOP) + scaled(DAYS) + m * line_px;
    r.right = r.left + column_px;
    r.bottom = r.top + line_px;
    return r;
}

static void paint_plan(HDC dc, HFONT label, HFONT digit, HFONT small, const SYSTEMTIME *now) {
    SelectObject(dc, small);
    for (int i = 0; i < COLUMNS; i++) {
        RECT r = plan_day(0, i);
        int weekend = i % 7 == 0 || i % 7 == 6;
        if (weekend) {
            RECT shade_at = {r.left, scaled(TOP), r.right, plan_day(11, i).bottom};
            fill_rect(dc, shade_at, INK_CARD);
        }
        put(dc, weekdays[i % 7], r.left, scaled(TOP), column_px, scaled(DAYS), tint(weekend ? INK_TEXT : INK_MUTED));
    }
    for (int m = 0; m < 12; m++) {
        RECT row = plan_day(m, 0);
        int this_month = m + 1 == now->wMonth && year == now->wYear;
        SelectObject(dc, label);
        RECT name = {scaled(EDGE) - scaled(4), row.top + scaled(2), row.left - scaled(4), row.bottom - scaled(2)};
        month_name(dc, m, name, L"MMM", this_month);
        SelectObject(dc, digit);
        int start = weekday(year, m + 1, 1), length = cal_days_in(year, m + 1);
        uint32_t bits = marks(year, m + 1);
        for (int d = 1; d <= length; d++) {
            RECT r = plan_day(m, start + d - 1);
            if (year * 10000 + (m + 1) * 100 + d == hover) fill_rect(dc, r, INK_HOVER);
            day_cell(dc, r, d, tint(INK_TEXT), this_month && d == now->wDay, bits >> d & 1, 0);
        }
    }
}

// The line at the foot: the day under the pointer, else today, and its events.
static void paint_foot(HDC dc, RECT client, const SYSTEMTIME *now) {
    int date = hover ? hover : now->wYear * 10000 + now->wMonth * 100 + now->wDay;
    int y = date / 10000, m = date / 100 % 100, d = date % 100;
    SYSTEMTIME day = {(WORD)y, (WORD)m, 0, (WORD)d};
    wchar_t text[TEXT + 64] = L"", more[24] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &day, L"ddd d MMM", text, 64, NULL);
    AcquireSRWLockExclusive(&lock);
    if (refresh()) {
        int n = 0, first = -1, first_at = 24 * 60;
        for (int i = 0, all = cal_count(cal); i < all; i++) {
            if (!cal_occurs(cal, i, y, m, d)) continue;
            const Event *e = cal_event(cal, i);
            int at = e->all_day ? -1 : e->hour * 60 + e->minute;
            if (!n++ || at < first_at) first = i, first_at = at;
        }
        if (n) {
            const Event *e = cal_event(cal, first);
            wchar_t title[TEXT], time[16] = L"";
            title_of(title, e);
            if (!e->all_day) wsprintfW(time, L"%02d:%02d ", e->hour, e->minute);
            int used = lstrlenW(text);
            swprintf(text + used, TEXT + 64 - used, L"  %ls%ls", time, title);
            if (n > 1) wsprintfW(more, L"  +%d more", n - 1);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    int top = client.bottom - scaled(FOOT);
    RECT line = {scaled(12), top, client.right - scaled(12), top + 1};
    fill_rect(dc, line, INK_DEEP);
    // The count stays in sight when the title is cut short.
    SIZE said = {0}, rest = {0};
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &said);
    GetTextExtentPoint32W(dc, more, lstrlenW(more), &rest);
    RECT r = {scaled(12), top + 1, client.right - scaled(attached ? 12 : 30), client.bottom - 1};
    if (r.left + said.cx > r.right - rest.cx) said.cx = r.right - rest.cx - r.left;
    RECT main_at = {r.left, r.top, r.left + said.cx, r.bottom}, more_at = {r.left + said.cx, r.top, r.right, r.bottom};
    write_in(dc, text, main_at, tint(INK_TEXT), DT_LEFT);
    write_in(dc, more, more_at, tint(INK_MUTED), DT_LEFT);
}

static void paint_calendar(HWND h, HDC screen) {
    RECT client;
    GetClientRect(h, &client);
    int width = client.right;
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
    if (view == PLAN) plan_cells(h);
    int digit_px = scaled(view == YEAR ? 14 : 15);
    if (view == PLAN && column_px * 3 / 5 < digit_px) digit_px = column_px * 3 / 5;
    HFONT head = segoe(scaled(16), FW_SEMIBOLD), label = segoe(scaled(14), FW_SEMIBOLD);
    HFONT digit = segoe(digit_px, FW_NORMAL), small = segoe(scaled(13), FW_NORMAL);
    HFONT first = SelectObject(dc, head);
    wchar_t text[64];
    SYSTEMTIME shown_month = {(WORD)year, (WORD)month, 0, 1};
    if (view) wsprintfW(text, L"%d", year);
    else GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &shown_month, L"MMMM yyyy", text, 64, NULL);
    COLORREF bone = tint(INK_TEXT);
    put(dc, text, 0, 0, width, scaled(HEAD - 7), bone);
    static const wchar_t *const arrows[] = {L"\x00AB", L"\x2039", L"\x203A", L"\x00BB"};
    for (int i = 0; i < 4; i++) put(dc, arrows[i], arrow_x(i, width), 0, scaled(26), scaled(HEAD) - scaled(3), bone);
    for (int i = 0; i < 3; i++) {  // which of the three views this is
        int x = width / 2 + (i - 1) * scaled(11), y = scaled(HEAD - 6), r = scaled(3);
        SetDCBrushColor(dc, tint(i == view ? INK_TEXT : INK_FAINT));
        SetDCPenColor(dc, tint(i == view ? INK_TEXT : INK_MUTED));
        Ellipse(dc, x - r, y - r, x + r + 1, y + r + 1);
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (view == YEAR) paint_year(dc, label, digit, small, &now);
    else if (view == PLAN) paint_plan(dc, label, digit, small, &now);
    else paint_month(dc, digit, small, &now, width);
    SelectObject(dc, small);
    paint_foot(dc, client, &now);
    if (!attached) put(dc, L"\x00D7", width - scaled(26), client.bottom - scaled(22), scaled(20), scaled(18), tint(INK_MUTED));
    BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, first);
    DeleteObject(head);
    DeleteObject(label);
    DeleteObject(digit);
    DeleteObject(small);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    SelectObject(dc, old);
    DeleteObject(back);
    DeleteDC(dc);
}

// The day under a client point as yyyymmdd, or 0; `open` gets the month (1 to
// 12) whose name or blank space was hit, else 0.
static int day_at(HWND h, int x, int y, int *open) {
    POINT p = {x, y};
    *open = 0;
    if (view == YEAR) {
        for (int m = 0; m < 12; m++) {
            RECT r = mini(m);
            if (!PtInRect(&r, p)) continue;
            for (int d = 1, length = cal_days_in(year, m + 1); d <= length; d++) {
                RECT at = mini_day(m, d);
                if (PtInRect(&at, p)) return year * 10000 + (m + 1) * 100 + d;
            }
            *open = m + 1;
        }
    } else if (view == PLAN) {
        plan_cells(h);
        for (int m = 0; m < 12; m++) {
            RECT r = plan_day(m, 0);
            if (y < r.top || y >= r.bottom) continue;
            if (x < r.left) *open = m + 1;
            else {
                int d = (x - r.left) / column_px - weekday(year, m + 1, 1) + 1;
                if (d >= 1 && d <= cal_days_in(year, m + 1)) return year * 10000 + (m + 1) * 100 + d;
            }
        }
    } else {
        RECT client;
        GetClientRect(h, &client);
        int left, top, cell = month_grid(client.right, &left, &top);
        if (x < left || x >= left + cell * 7 || y < top || y >= top + cell * ROWS) return 0;
        int i = (y - top) / cell * 7 + (x - left) / cell, yy, mm, dd;
        cal_date(cal_minutes(year, month, 1, 0, 0) + (int64_t)(i - weekday(year, month, 1)) * 1440, &yy, &mm, &dd);
        return yy * 10000 + mm * 100 + dd;
    }
    return 0;
}

// Switch views, keeping the window on screen.
static void reshape(HWND h) {
    remember(L"view", view);
    hover = 0;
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

// Month, year, planner, and round again.
static void cycle(HWND h) {
    view = (view + 1) % 3;
    reshape(h);
}

// ---- the day window and the event editor ----

enum { LIST_ID = 200, ADD_ID, DELETE_ID, TITLE_ID, WHEN_ID, CLOCK_ID, ALL_DAY_ID, REPEAT_ID, REMIND_ID, QUICK_ID, EDIT_ID, SHOWN = 200 };

typedef struct {
    int date;  // yyyymmdd
    int n;
    char *keys[SHOWN];
    wchar_t text[SHOWN][TEXT];
    HWND focus;  // where the keyboard was when the window was left
} Day;

typedef struct {
    Event e, was;
    char *key;  // NULL for a new event
    wchar_t title[TEXT];  // as first shown
} Edit;

static volatile LONG day_wanted, day_running;
static HWND volatile day_window;
static wchar_t typed[32];  // typed at the calendar, for the day's box; `lock` guards it

static void changed(void) {
    HWND h = calendar_window;
    if (h) InvalidateRect(h, NULL, FALSE);
}

static void redraw(HWND h) { RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN); }

// The theme changed: theme.c calls this so open windows take the new colours.
void agenda_recolour(void) {
    changed();
    HWND h = day_window;
    if (h) blood_frame(h), redraw(h);
}

static void complain(HWND h, const wchar_t *what) {
    MessageBoxW(h, what, L"Calendar", MB_OK | MB_ICONWARNING);
}

typedef struct { int i, at; } Entry;

static int by_time(const void *a, const void *b) { return ((const Entry *)a)->at - ((const Entry *)b)->at; }

// List the events of the window's day.
static void fill(HWND h, Day *day) {
    HWND list = GetDlgItem(h, LIST_ID);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    while (day->n) free(day->keys[--day->n]);
    int y = day->date / 10000, m = day->date / 100 % 100, d = day->date % 100, n = 0;
    static Entry found[SHOWN];  // one day window at a time
    AcquireSRWLockExclusive(&lock);
    if (refresh()) {
        for (int i = 0, all = cal_count(cal); i < all && n < SHOWN; i++) {
            const Event *e = cal_event(cal, i);
            if (cal_occurs(cal, i, y, m, d)) found[n].i = i, found[n++].at = e->all_day ? -1 : e->hour * 60 + e->minute;
        }
        qsort(found, (size_t)n, sizeof *found, by_time);
        for (int k = 0; k < n; k++) {
            const Event *e = cal_event(cal, found[k].i);
            wchar_t title[TEXT], time[16] = L"All day";
            title_of(title, e);
            if (!e->all_day) wsprintfW(time, L"%02d:%02d", e->hour, e->minute);
            swprintf(day->text[day->n], TEXT, L"%-7ls\t%.90ls%ls", time, title, e->repeat ? L"  \x21BB" : L"");
            char *key = _strdup(cal_key(cal, found[k].i));
            if (!key) break;
            day->keys[day->n] = key;
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)day->text[day->n++]);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    if (day->n) SendMessageW(list, LB_SETCURSEL, 0, 0);
    EnableWindow(GetDlgItem(h, EDIT_ID), day->n != 0);
    EnableWindow(GetDlgItem(h, DELETE_ID), day->n != 0);
    redraw(h);
}

static void push(HWND parent, const wchar_t *text, int id, int x, int y, int w, HFONT f) {
    child(parent, L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, id, x, y, w, 26, f);
}

// What both windows share: the theme's colours on their controls. Returns 1 when
// handled.
static int themed(HWND h, UINT msg, WPARAM w, LPARAM l, LRESULT *out) {
    HDC dc = (HDC)w;
    if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
        int ink = msg == WM_CTLCOLORSTATIC ? INK_BACK : INK_CARD;
        SetTextColor(dc, tint(msg == WM_CTLCOLORSTATIC ? INK_MUTED : INK_TEXT));
        SetBkColor(dc, tint(ink));
        SetDCBrushColor(dc, tint(ink));
        *out = (LRESULT)GetStockObject(DC_BRUSH);
        return 1;
    }
    if (msg != WM_DRAWITEM) return 0;
    DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)l;
    RECT r = d->rcItem;
    HGDIOBJ old = SelectObject(d->hDC, (HFONT)SendMessageW(d->hwndItem, WM_GETFONT, 0, 0));
    wchar_t text[TEXT] = L"";
    *out = TRUE;
    if (d->CtlType == ODT_LISTBOX) {
        fill_rect(d->hDC, r, d->itemState & ODS_SELECTED ? INK_DEEP : INK_CARD);
        if (d->itemID != (UINT)-1) {
            SendMessageW(d->hwndItem, LB_GETTEXT, d->itemID, (LPARAM)text);
            r.left += scaled(8), r.right -= scaled(4);
            write_in(d->hDC, text, r, tint(INK_TEXT), DT_LEFT);
        }
    } else {
        GetWindowTextW(d->hwndItem, text, TEXT);
        fill_rect(d->hDC, r, d->itemState & ODS_SELECTED ? INK_ACCENT : INK_DEEP);
        if (d->itemState & ODS_FOCUS) frame(d->hDC, r, INK_ACCENT);
        COLORREF ink = tint(d->itemState & ODS_DISABLED ? INK_MUTED : INK_TEXT);
        if (d->CtlID == REPEAT_ID || d->CtlID == REMIND_ID) {
            r.left += scaled(8), r.right -= scaled(8);
            write_in(d->hDC, text, r, ink, DT_LEFT);
            write_in(d->hDC, L"\x25BE", r, ink, DT_RIGHT);
        } else write_in(d->hDC, text, r, ink, DT_CENTER);
        if (d->CtlID == ALL_DAY_ID && ((Edit *)GetWindowLongPtrW(h, GWLP_USERDATA))->e.all_day) {
            HGDIOBJ brush = SelectObject(d->hDC, GetStockObject(DC_BRUSH)), pen = SelectObject(d->hDC, GetStockObject(DC_PEN));
            drop(d->hDC, d->rcItem.left + scaled(12), (d->rcItem.top + d->rcItem.bottom) / 2 + scaled(2), scaled(4), tint(INK_TEXT));
            SelectObject(d->hDC, pen);
            SelectObject(d->hDC, brush);
        }
    }
    SelectObject(d->hDC, old);
    return 1;
}

// The editor's text fields, at 96 dpi: id, x, y, width.
static const int field_at[][4] = {{TITLE_ID, 88, 14, 238}, {WHEN_ID, 88, 50, 110}, {CLOCK_ID, 88, 86, 60}};

static void repeat_name(wchar_t out[32], int repeat, int interval) {
    static const wchar_t *const unit[] = {L"", L"week", L"month", L"year"};
    if (!repeat) lstrcpyW(out, L"Never");
    else if (interval > 1) wsprintfW(out, L"Every %d %ss", interval, unit[repeat]);
    else wsprintfW(out, L"Every %s", unit[repeat]);
}

static const int reminders[] = {NO_REMINDER, 0, 10, 60, 1440};

static void remind_name(wchar_t out[32], int before) {
    if (before == NO_REMINDER) lstrcpyW(out, L"None");
    else if (!before) lstrcpyW(out, L"At the time");
    else if (before == 60) lstrcpyW(out, L"1 hour before");
    else if (before == 1440) lstrcpyW(out, L"1 day before");
    else if (before < 0) wsprintfW(out, L"%d minutes after", -before);
    else wsprintfW(out, L"%d minutes before", before);
}

// A themed popup under button `id`; the choice's index, or -1.
static int choose(HWND h, int id, const wchar_t names[][32], int n, int checked_one) {
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < n; i++) AppendMenuW(menu, MF_STRING | (i == checked_one ? MF_CHECKED : 0), i + 1, names[i]);
    RECT r;
    GetWindowRect(GetDlgItem(h, id), &r);
    theme_begin(h, menu);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD, r.left, r.bottom, 0, h, NULL);
    theme_end(h);
    DestroyMenu(menu);
    return choice - 1;
}

// Add (`key` NULL) or change an event and ring what is already due; 0, having
// said so, when the file could not be saved. `stored` gets the event's key.
static int store_event(HWND h, const Event *e, const char *key, int anew, char **stored) {
    SYSTEMTIME now_time;
    GetLocalTime(&now_time);
    int64_t now = local_now(&now_time);
    AcquireSRWLockExclusive(&lock);
    int ok = refresh();
    if (ok) {
        int i = cal_put(cal, key ? cal_find(cal, key) : -1, e);
        int64_t at, after = now - e->reminder - (e->all_day ? 1440 : 1);
        if (i >= 0 && anew && e->reminder != NO_REMINDER && cal_due(cal, i, after, after, now, &at)) ring_event(i, at, &now_time);
        if (i >= 0 && stored) *stored = _strdup(cal_key(cal, i));
        ok = i >= 0 && commit_store();
        if (!ok) cal_free(cal), cal = NULL;
    }
    ReleaseSRWLockExclusive(&lock);
    if (!ok) { complain(h, L"The calendar file could not be saved."); return 0; }
    changed();
    return 1;
}

// A leading time, "14:30", "2pm" or "2:30 pm": the characters it takes, or 0.
static int time_at(const wchar_t *s, int *hour, int *minute) {
    int n = 0, h = 0, m = 0, colon = 0;
    while (n < 2 && s[n] >= L'0' && s[n] <= L'9') h = h * 10 + s[n++] - L'0';
    if (!n) return 0;
    if (s[n] == L':' && s[n + 1] >= L'0' && s[n + 1] <= L'9' && s[n + 2] >= L'0' && s[n + 2] <= L'9')
        m = (s[n + 1] - L'0') * 10 + s[n + 2] - L'0', n += 3, colon = 1;
    int k = n;
    while (s[k] == L' ') k++;
    int half = s[k] | 32;
    if ((half == L'a' || half == L'p') && (s[k + 1] | 32) == L'm' && (!s[k + 2] || s[k + 2] == L' ') && h >= 1 && h <= 12)
        h = h % 12 + (half == L'p' ? 12 : 0), n = k + 2;
    else if (!colon || (s[n] && s[n] != L' ')) return 0;
    if (h > 23 || m > 59) return 0;
    *hour = h, *minute = m;
    return n;
}

// Enter in the day's box: add what it says to the day, and select it.
static void quick_add(HWND h, Day *day) {
    HWND box = GetDlgItem(h, QUICK_ID);
    wchar_t line[TEXT], *s = line;
    GetWindowTextW(box, line, TEXT);
    while (*s == L' ') s++;
    Event e = {0};
    e.year = day->date / 10000, e.month = day->date / 100 % 100, e.day = day->date % 100;
    e.interval = 1;
    int used = time_at(s, &e.hour, &e.minute);
    s += used;
    e.all_day = !used, e.reminder = used ? 0 : NO_REMINDER;
    while (*s == L' ') s++;
    for (int n = lstrlenW(s); n && s[n - 1] == L' ';) s[--n] = 0;
    if (!*s || !WideCharToMultiByte(CP_UTF8, 0, s, -1, e.summary, sizeof e.summary, NULL, NULL)) return;
    char *key = NULL;
    if (store_event(h, &e, NULL, 1, &key)) {
        SetWindowTextW(box, L"");
        fill(h, day);
        for (int i = 0; key && i < day->n; i++)
            if (!strcmp(day->keys[i], key)) SendDlgItemMessageW(h, LIST_ID, LB_SETCURSEL, (WPARAM)i, 0);
    }
    free(key);
}

// Save the editor's fields; 0 leaves it open.
static int save_event(HWND h, Edit *edit) {
    Event *e = &edit->e;
    wchar_t title[TEXT], date[24], time[16], rest[2];
    GetDlgItemTextW(h, TITLE_ID, title, TEXT);
    GetDlgItemTextW(h, WHEN_ID, date, 24);
    GetDlgItemTextW(h, CLOCK_ID, time, 16);
    if (!title[0]) { complain(h, L"Give the event a title."); return 0; }
    if (swscanf(date, L"%d-%d-%d %1ls", &e->year, &e->month, &e->day, rest) != 3 || e->year < 1601 || e->year > 9999
        || e->month < 1 || e->month > 12 || e->day < 1 || e->day > cal_days_in(e->year, e->month)) {
        complain(h, L"Write the date as year-month-day, like 2027-01-31.");
        return 0;
    }
    if (e->all_day) e->hour = e->minute = 0;
    else if (swscanf(time, L"%d:%d %1ls", &e->hour, &e->minute, rest) != 2 || e->hour < 0 || e->hour > 23 || e->minute < 0 || e->minute > 59) {
        complain(h, L"Write the time as hours:minutes, like 14:30.");
        return 0;
    }
    // An untouched title keeps the stored one, which may be longer.
    if (wcscmp(title, edit->title) && !WideCharToMultiByte(CP_UTF8, 0, title, -1, e->summary, sizeof e->summary, NULL, NULL)) return 0;
    const Event *was = &edit->was;
    // Ring at once when the reminder of a new or moved event is already past.
    int anew = !edit->key || was->reminder != e->reminder || was->year != e->year || was->month != e->month || was->day != e->day
        || was->all_day != e->all_day || was->hour != e->hour || was->minute != e->minute;
    return store_event(h, e, edit->key, anew, NULL);
}

static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    Edit *edit = (Edit *)GetWindowLongPtrW(h, GWLP_USERDATA);
    LRESULT out;
    if (!edit) return DefWindowProcW(h, msg, w, l);
    if (themed(h, msg, w, l, &out)) return out;
    switch (msg) {
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT: {
        RECT r;
        GetClientRect(h, &r);
        fill_rect((HDC)w, r, INK_BACK);
        for (int i = 0; i < 3; i++) {  // the fields' boxes
            RECT box = {scaled(field_at[i][1] - 6), scaled(field_at[i][2]), scaled(field_at[i][1] + field_at[i][3] + 6), scaled(field_at[i][2] + 26)};
            fill_rect((HDC)w, box, INK_CARD);
            frame((HDC)w, box, INK_DEEP);
        }
        return 1;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDCANCEL || (LOWORD(w) == IDOK && save_event(h, edit))) DestroyWindow(h);
        else if (LOWORD(w) == ALL_DAY_ID) {
            edit->e.all_day = !edit->e.all_day;
            EnableWindow(GetDlgItem(h, CLOCK_ID), !edit->e.all_day);
            InvalidateRect(GetDlgItem(h, ALL_DAY_ID), NULL, FALSE);
        } else if (LOWORD(w) == REPEAT_ID) {
            wchar_t names[4][32];
            for (int i = 0; i < 4; i++) repeat_name(names[i], i, i == edit->was.repeat ? edit->was.interval : 1);
            int i = choose(h, REPEAT_ID, names, 4, edit->e.repeat);
            if (i >= 0) {
                edit->e.repeat = i;
                SetDlgItemTextW(h, REPEAT_ID, names[i]);
            }
        } else if (LOWORD(w) == REMIND_ID) {
            wchar_t names[5][32];
            int now_at = -1;
            for (int i = 0; i < 5; i++) {
                remind_name(names[i], reminders[i]);
                if (reminders[i] == edit->e.reminder) now_at = i;
            }
            int i = choose(h, REMIND_ID, names, 5, now_at);
            if (i >= 0) {
                edit->e.reminder = reminders[i];
                SetDlgItemTextW(h, REMIND_ID, names[i]);
            }
        }
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

// Edit the event `key`, or a new one on `date`, over the day window.
static void edit_event(HWND owner, const char *key, int date, HFONT f) {
    static Edit edit;  // one day window at a time
    ZeroMemory(&edit, sizeof edit);
    edit.e.year = date / 10000, edit.e.month = date / 100 % 100, edit.e.day = date % 100;
    edit.e.hour = 9, edit.e.interval = 1, edit.e.reminder = NO_REMINDER;
    if (key) {
        AcquireSRWLockExclusive(&lock);
        int i = refresh() ? cal_find(cal, key) : -1;
        if (i >= 0) edit.e = *cal_event(cal, i), edit.key = _strdup(key);
        ReleaseSRWLockExclusive(&lock);
        if (!edit.key) return;
    }
    edit.was = edit.e;
    title_of(edit.title, &edit.e);
    HWND h = open_window(L"bc_event", key ? L"Edit event" : L"New event", edit_proc, scaled(340), scaled(238));
    if (h) {
        SetWindowLongPtrW(h, GWLP_HWNDPARENT, (LONG_PTR)owner);  // stays over the day
        blood_frame(h);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)&edit);
        static const wchar_t *const labels[] = {L"Title", L"Date", L"Time", L"Repeat", L"Reminder"};
        for (int i = 0; i < 5; i++) child(h, L"STATIC", labels[i], 0, 0, 14, 19 + i * 36, 62, 20, f);
        wchar_t value[3][TEXT];
        lstrcpyW(value[0], edit.title);
        wsprintfW(value[1], L"%04d-%02d-%02d", edit.e.year, edit.e.month, edit.e.day);
        wsprintfW(value[2], L"%02d:%02d", edit.e.all_day ? 9 : edit.e.hour, edit.e.minute);
        for (int i = 0; i < 3; i++) {
            const int *at = field_at[i];
            HWND box = CreateWindowExW(0, L"EDIT", value[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, scaled(at[1]), scaled(at[2] + 5), scaled(at[3]), scaled(18), h, (HMENU)(INT_PTR)at[0], NULL, NULL);
            SendMessageW(box, WM_SETFONT, (WPARAM)f, TRUE);
            SendMessageW(box, EM_SETLIMITTEXT, i ? 10 : TEXT - 1, 0);
        }
        EnableWindow(GetDlgItem(h, CLOCK_ID), !edit.e.all_day);
        push(h, L"All day", ALL_DAY_ID, 222, 50, 110, f);
        wchar_t name[32];
        repeat_name(name, edit.e.repeat, edit.e.interval);
        push(h, name, REPEAT_ID, 82, 122, 250, f);
        remind_name(name, edit.e.reminder);
        push(h, name, REMIND_ID, 82, 158, 250, f);
        push(h, L"Save", IDOK, 166, 200, 80, f);
        push(h, L"Cancel", IDCANCEL, 252, 200, 80, f);
        EnableWindow(owner, FALSE);
        SetFocus(GetDlgItem(h, TITLE_ID));
        serve(h);
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    free(edit.key);
}

static void delete_event(HWND h, const char *listed_key) {
    // A copy: another day clicked while the question is up frees the list.
    char *key = _strdup(listed_key);
    if (!key) return;
    wchar_t title[TEXT], question[TEXT + 64];
    AcquireSRWLockExclusive(&lock);
    int i = refresh() ? cal_find(cal, key) : -1, repeats = 0;
    if (i >= 0) title_of(title, cal_event(cal, i)), repeats = cal_event(cal, i)->repeat;
    ReleaseSRWLockExclusive(&lock);
    if (i < 0) { free(key); return; }
    swprintf(question, TEXT + 64, repeats ? L"Delete every repeat of \x201C%ls\x201D?" : L"Delete \x201C%ls\x201D?", title);
    if (MessageBoxW(h, question, L"Calendar", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) { free(key); return; }
    AcquireSRWLockExclusive(&lock);
    int ok = refresh();
    if (ok && (i = cal_find(cal, key)) >= 0) {
        cal_remove(cal, i);
        ok = commit_store();
    }
    ReleaseSRWLockExclusive(&lock);
    free(key);
    if (!ok) complain(h, L"The calendar file could not be saved.");
    changed();
}

// Put what was typed at the calendar at the end of the box.
static void take_typed(HWND box) {
    wchar_t text[32];
    AcquireSRWLockExclusive(&lock);
    lstrcpyW(text, typed);
    typed[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    if (!text[0]) return;
    int end = GetWindowTextLengthW(box);
    SendMessageW(box, EM_SETSEL, (WPARAM)end, end);
    SendMessageW(box, EM_REPLACESEL, TRUE, (LPARAM)text);
}

static LRESULT CALLBACK day_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    Day *day = (Day *)GetWindowLongPtrW(h, GWLP_USERDATA);
    LRESULT out;
    if (!day) return DefWindowProcW(h, msg, w, l);
    if (themed(h, msg, w, l, &out)) return out;
    switch (msg) {
    case WM_MEASUREITEM: ((MEASUREITEMSTRUCT *)l)->itemHeight = scaled(26); return TRUE;
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT: {
        HDC dc = (HDC)w;
        RECT r;
        GetClientRect(h, &r);
        fill_rect(dc, r, INK_BACK);
        r.bottom = scaled(40);
        fill_rect(dc, r, INK_DEEP);
        RECT quick = {scaled(12), scaled(50), scaled(328), scaled(78)};
        fill_rect(dc, quick, INK_CARD);
        frame(dc, quick, INK_ACCENT);
        SYSTEMTIME t = {(WORD)(day->date / 10000), (WORD)(day->date / 100 % 100), 0, (WORD)(day->date % 100)};
        wchar_t text[64];
        if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, L"dddd d MMMM yyyy", text, 64, NULL)) text[0] = 0;
        HFONT big = segoe(scaled(17), FW_SEMIBOLD);
        HGDIOBJ old = SelectObject(dc, big);
        write_in(dc, text, r, tint(INK_TEXT), DT_CENTER);
        SelectObject(dc, old);
        DeleteObject(big);
        RECT list = {scaled(11), scaled(87), scaled(329), scaled(265)};
        frame(dc, list, INK_DEEP);
        return 1;
    }
    case WM_APP:  // another day was clicked, or something typed at the calendar
        day->date = day_wanted;
        fill(h, day);
        take_typed(GetDlgItem(h, QUICK_ID));
        if (IsWindowEnabled(h)) SetFocus(GetDlgItem(h, QUICK_ID));
        return 0;
    case WM_ACTIVATE:  // the keyboard goes back where it was
        if (LOWORD(w) == WA_INACTIVE) {
            if (IsChild(h, GetFocus())) day->focus = GetFocus();
        } else if (IsWindowEnabled(h)) SetFocus(day->focus ? day->focus : GetDlgItem(h, QUICK_ID));
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(w), at = (int)SendDlgItemMessageW(h, LIST_ID, LB_GETCURSEL, 0, 0);
        const char *key = at >= 0 && at < day->n ? day->keys[at] : NULL;
        HFONT f = (HFONT)SendDlgItemMessageW(h, LIST_ID, WM_GETFONT, 0, 0);
        if (id == IDOK) {  // Enter, wherever the keyboard is
            HWND focus = GetFocus();
            id = IsChild(h, focus) ? GetDlgCtrlID(focus) : 0;
            if (id == QUICK_ID) quick_add(h, day);
            else if (id == LIST_ID) id = EDIT_ID;
        }
        if (id == IDCANCEL) DestroyWindow(h);
        else if (id == DELETE_ID && key) delete_event(h, key), fill(h, day);
        else if (id == ADD_ID) edit_event(h, NULL, day->date, f), fill(h, day);
        else if (key && (id == EDIT_ID || (id == LIST_ID && HIWORD(w) == LBN_DBLCLK))) edit_event(h, key, day->date, f), fill(h, day);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, w, l);
}

static DWORD WINAPI day_thread(void *unused) {
    (void)unused;
    load_controls();
    static Day day;
    day.date = day_wanted;
    day.focus = NULL;
    HWND h = open_window(L"bc_day", L"Day", day_proc, scaled(340), scaled(314));
    if (h) {
        HFONT f = font();
        blood_frame(h);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)&day);
        HWND box = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, scaled(18), scaled(55), scaled(304), scaled(18), h, (HMENU)(INT_PTR)QUICK_ID, NULL, NULL);
        SendMessageW(box, WM_SETFONT, (WPARAM)f, TRUE);
        SendMessageW(box, EM_SETLIMITTEXT, TEXT - 1, 0);
        SendMessageW(box, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Type an event, e.g. 2:30pm Dentist, then Enter");
        child(h, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT, LIST_ID, 12, 88, 316, 176, f);
        push(h, L"Add", ADD_ID, 12, 276, 90, f);
        push(h, L"Edit", EDIT_ID, 125, 276, 90, f);
        push(h, L"Delete", DELETE_ID, 238, 276, 90, f);
        day_window = h;
        fill(h, &day);
        take_typed(box);
        SetFocus(box);
        serve(h);
        day_window = NULL;
        DeleteObject(f);
    }
    while (day.n) free(day.keys[--day.n]);
    day_running = 0;
    return 0;
}

static void open_day(int date) {
    day_wanted = date;
    if (!InterlockedExchange(&day_running, 1)) start(day_thread, NULL);
    else if (day_window) PostMessageW(day_window, WM_APP, 0, 0), SetForegroundWindow(GetLastActivePopup(day_window));
}

// A character typed at the calendar starts today's event.
static void type_today(wchar_t c) {
    AcquireSRWLockExclusive(&lock);
    int n = lstrlenW(typed);
    if (n < 31) typed[n] = c, typed[n + 1] = 0;
    ReleaseSRWLockExclusive(&lock);
    SYSTEMTIME t;
    GetLocalTime(&t);
    open_day(t.wYear * 10000 + t.wMonth * 100 + t.wDay);
}

// ---- ringing ----

enum { SNOOZE_ID = 300, SNOOZE_MINUTES = 10 };

// Again in ten minutes, as a one-time alarm, so it outlives the program.
static int snooze(const Alarm *rung) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    FILETIME f;
    if (!SystemTimeToFileTime(&now, &f)) return 0;
    ULARGE_INTEGER t = {{f.dwLowDateTime, f.dwHighDateTime}};
    t.QuadPart += SNOOZE_MINUTES * 600000000ull;
    f.dwLowDateTime = t.LowPart, f.dwHighDateTime = t.HighPart;
    if (!FileTimeToSystemTime(&f, &now)) return 0;
    Alarm x = {0, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, {0}};
    lstrcpynW(x.text, rung->text, TEXT);
    for (wchar_t *c = x.text; *c; c++)
        if (*c == L'\n' || *c == L'\r') *c = L' ';  // a line of the file
    Alarm *a = malloc(LIMIT * sizeof *a);
    if (!a) return 0;
    AcquireSRWLockExclusive(&lock);
    int n = load(a), ok = n < LIMIT;
    if (ok) a[n] = x, save(a, n + 1);
    ReleaseSRWLockExclusive(&lock);
    free(a);
    return ok;
}

static LRESULT CALLBACK ring_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    const Alarm *a = (const Alarm *)GetWindowLongPtrW(h, GWLP_USERDATA);
    LRESULT out;
    if (!a) return DefWindowProcW(h, msg, w, l);
    if (themed(h, msg, w, l, &out)) return out;
    switch (msg) {
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT: {
        HDC dc = (HDC)w;
        RECT r;
        GetClientRect(h, &r);
        fill_rect(dc, r, INK_BACK);
        RECT head = {0, 0, r.right, scaled(48)};
        fill_rect(dc, head, INK_DEEP);
        static const int drip[][3] = {{7, 6, 10}, {18, 4, 5}, {39, 7, 15}, {62, 4, 6}, {81, 6, 12}, {93, 4, 8}};
        HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH)), pen = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, tint(INK_DEEP));
        SetDCPenColor(dc, tint(INK_DEEP));
        for (int i = 0; i < 6; i++) {
            int x = r.right * drip[i][0] / 100, wide_by = scaled(drip[i][1]);
            RoundRect(dc, x, head.bottom - wide_by, x + wide_by, head.bottom + scaled(drip[i][2]), wide_by, wide_by);
        }
        drop(dc, scaled(26), scaled(28), scaled(8), tint(INK_ACCENT));
        SelectObject(dc, pen);
        SelectObject(dc, brush);
        wchar_t title[32];
        wsprintfW(title, L"Alarm %02d:%02d", a->hour, a->minute);
        HFONT big = segoe(scaled(22), FW_BOLD), plain = segoe(scaled(16), FW_NORMAL);
        HGDIOBJ old = SelectObject(dc, big);
        write_in(dc, title, head, tint(INK_TEXT), DT_CENTER);
        SelectObject(dc, plain);
        RECT said = {scaled(16), scaled(70), r.right - scaled(16), scaled(134)};
        SetTextColor(dc, tint(INK_TEXT));
        DrawTextW(dc, a->text[0] ? a->text : L"Alarm", -1, &said, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS | DT_EDITCONTROL);
        SelectObject(dc, old);
        DeleteObject(big);
        DeleteObject(plain);
        return 1;
    }
    case WM_COMMAND:
        if (LOWORD(w) == SNOOZE_ID && !snooze(a)) complain(h, L"There is no room for another alarm.");
        else if (LOWORD(w) == SNOOZE_ID || LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

// Each ringing alarm has its window, in the middle of the screen, on its own
// thread until answered.
static DWORD WINAPI ring(void *p) {
    Alarm *a = p;
    wchar_t title[32];
    wsprintfW(title, L"Alarm %02d:%02d", a->hour, a->minute);
    HWND h = open_window(L"bc_ring", title, ring_proc, scaled(320), scaled(184));
    if (h) {
        HFONT f = font();
        blood_frame(h);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)a);
        push(h, L"Snooze 10 min", SNOOZE_ID, 30, 146, 124, f);
        push(h, L"Dismiss", IDOK, 166, 146, 124, f);
        RECT r, work;
        GetWindowRect(h, &r);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        SetWindowPos(h, NULL, (work.left + work.right - (r.right - r.left)) / 2, (work.top + work.bottom - (r.bottom - r.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        SetFocus(GetDlgItem(h, IDOK));
        MessageBeep(MB_ICONINFORMATION);
        serve(h);
        DeleteObject(f);
    }
    HeapFree(GetProcessHeap(), 0, a);
    return 0;
}

// ---- importing ----

static volatile LONG importing;

static DWORD WINAPI import_file(void *unused) {
    (void)unused;
    load_controls();
    wchar_t name[MAX_PATH] = L"";
    OPENFILENAMEW open = {sizeof open};
    open.lpstrFilter = L"Calendar files (*.ics)\0*.ics\0All files\0*.*\0";
    open.lpstrFile = name;
    open.nMaxFile = MAX_PATH;
    open.lpstrTitle = L"Import calendar file";
    open.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    // Loaded here only: it brings the shell's libraries with it.
    HMODULE lib = LoadLibraryW(L"comdlg32.dll");
    BOOL(WINAPI * ask)(OPENFILENAMEW *) = lib ? (void *)GetProcAddress(lib, "GetOpenFileNameW") : NULL;
    if (ask && ask(&open)) {
        DWORD n = 0;
        char *text = read_all(name, &n);
        Cal *from = text ? cal_parse(text, n) : NULL;
        Imported done = {0};
        int ok = from != NULL;
        free(text);
        if (ok && cal_count(from)) {
            AcquireSRWLockExclusive(&lock);
            ok = refresh() && cal_import(cal, from, &done) && commit_store();
            if (!ok) cal_free(cal), cal = NULL;
            ReleaseSRWLockExclusive(&lock);
        }
        cal_free(from);
        wchar_t said[320];
        if (!ok) lstrcpyW(said, L"The file could not be imported.");
        else {
            wsprintfW(said, L"Events added: %d\nEvents updated: %d", done.added, done.updated);
            if (done.single) wsprintfW(said + lstrlenW(said), L"\n\nOn their first date only, as their repeat rule is not supported: %d", done.single);
        }
        MessageBoxW(NULL, said, L"Import calendar", MB_OK | MB_TOPMOST | MB_SETFOREGROUND | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
        changed();
    }
    importing = 0;
    return 0;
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
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK: {  // a click on the head, unless it drags
        POINT p = {x, y};
        if (w != HTCAPTION || DragDetect(h, p)) break;
        cycle(h);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int m, date = day_at(h, x, y, &m);
        TRACKMOUSEEVENT leave = {sizeof leave, TME_LEAVE, h, 0};
        TrackMouseEvent(&leave);
        if (date != hover) hover = date, InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover) hover = 0, InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_SETCURSOR: {  // a hand on what can be clicked
        int hit = LOWORD(l), on = hit == HTCAPTION;
        if (hit == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            RECT client;
            GetClientRect(h, &client);
            int m = 0;
            on = p.y < scaled(HEAD) || day_at(h, p.x, p.y, &m) || m
                || (!attached && p.x > client.right - scaled(28) && p.y > client.bottom - scaled(24));
        }
        if (!on) break;
        SetCursor(LoadCursorW(NULL, IDC_HAND));
        return TRUE;
    }
    case WM_LBUTTONUP: {
        RECT client;
        GetClientRect(h, &client);
        int arrow = arrow_at(h, x, y);
        static const int step[] = {-12, -1, 1, 12};
        if (arrow >= 0) turn_month(h, step[arrow]);
        else if (!attached && x > client.right - scaled(28) && y > client.bottom - scaled(24)) dismiss(h);
        else if (y < scaled(HEAD)) cycle(h);
        else {
            int m, date = day_at(h, x, y, &m);
            if (date) open_day(date);
            else if (m) month = m, view = MONTH, reshape(h);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: turn_month(h, GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1); return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) dismiss(h);
        else if (w == VK_LEFT) turn_month(h, -1);
        else if (w == VK_RIGHT) turn_month(h, 1);
        else if (w == VK_HOME) today(h);
        else if (w == VK_SPACE) cycle(h);
        return 0;
    case WM_CHAR:
        if (w > L' ' && w != 127) type_today((wchar_t)w);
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
        SetWindowPos(h, NULL, at.x, at.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);  // size_of asks its screen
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

// The timer rings the way an alarm does.
void clock_ring(uint32_t minutes) {
    Alarm *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *a);
    if (!a) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    a->hour = now.wHour, a->minute = now.wMinute;
    swprintf(a->text, TEXT, L"The %u-minute timer is over.", minutes);
    start(ring, a);
}

// "Custom..." asks on its own thread, then wakes the clock, which takes the
// minutes from here.
static volatile LONG open_timer, custom_minutes;
static HWND timed;

uint32_t clock_custom(void) { return (uint32_t)InterlockedExchange(&custom_minutes, 0); }

static LRESULT CALLBACK timer_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
        UINT n = GetDlgItemInt(h, MESSAGE_ID, NULL, FALSE);
        if (n < 1 || n > 1440) {
            MessageBoxW(h, L"From 1 to 1440 minutes.", L"Timer", MB_OK | MB_ICONWARNING);
            return 0;
        }
        InterlockedExchange(&custom_minutes, (LONG)n);
        PostMessageW(timed, WM_APP + 1, 0, 0);
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDCANCEL) { DestroyWindow(h); return 0; }
    return DefWindowProcW(h, msg, w, l);
}

static DWORD WINAPI ask_timer(void *unused) {
    (void)unused;
    load_controls();
    HWND h = open_window(L"bc_timer", L"Timer", timer_proc, scaled(220), scaled(90));
    HFONT f = font();
    child(h, L"STATIC", L"Minutes", 0, 0, 12, 15, 60, 20, f);
    HWND edit = child(h, L"EDIT", L"15", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, MESSAGE_ID, 80, 12, 128, 24, f);
    SendMessageW(edit, EM_SETLIMITTEXT, 4, 0);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    child(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 42, 52, 80, 26, f);
    child(h, L"BUTTON", L"Cancel", WS_TABSTOP, IDCANCEL, 128, 52, 80, 26, f);
    SetFocus(edit);
    serve(h);
    DeleteObject(f);
    open_timer = 0;
    return 0;
}

void agenda_ask_timer(HWND clock) {
    timed = clock;
    if (!InterlockedExchange(&open_timer, 1)) start(ask_timer, NULL);
}

// The alarms as the menu last listed them; allocated at the first menu.
static Alarm *listed;

// Add "Calendar" and "Alarms" to the clock's menu, and the calendar's setting to
// its options.
void agenda_menu(HMENU top, HMENU options) {
    if (!listed) listed = malloc(LIMIT * sizeof *listed);
    Alarm *a = listed;
    HMENU alarms = CreatePopupMenu();
    AppendMenuW(alarms, MF_STRING, NEW_ALARM, L"New alarm...");
    AcquireSRWLockShared(&lock);
    int n = a ? load(a) : 0;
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
    AppendMenuW(top, MF_STRING | (shown && view == YEAR ? MF_CHECKED : 0), WHOLE_YEAR, L"Year calendar");
    AppendMenuW(top, MF_STRING | (shown && view == PLAN ? MF_CHECKED : 0), PLANNER, L"Year planner");
    AppendMenuW(top, MF_STRING, IMPORT, L"Import calendar file...");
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
    } else if (choice == WHOLE_YEAR || choice == PLANNER) {
        int want = choice == PLANNER ? PLAN : YEAR;
        view = shown && view == want ? MONTH : want;
        shown = 1;
        remember(L"shown", 1);
        remember(L"view", view);
        if (calendar_window) PostMessageW(calendar_window, WM_APP, 1, 0);
        else restore_calendar();
    } else if (choice == ATTACH) {
        attached = !attached;
        remember(L"attached", attached);
        if (calendar_window) PostMessageW(calendar_window, WM_APP, 0, 0);  // reopens
    } else if (choice == IMPORT) {
        if (!InterlockedExchange(&importing, 1)) start(import_file, NULL);
    } else if (choice == PLACE) {
        if (!InterlockedExchange(&open_place, 1)) start(ask_place, NULL);
    } else if (choice == NEW_ALARM) {
        if (!InterlockedExchange(&open_alarm, 1)) start(new_alarm, NULL);
    } else if (choice >= DELETE_ALARM && choice < DELETE_ALARM + LIMIT) {
        Alarm *a = malloc(LIMIT * sizeof *a);
        if (!a) return 1;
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
        free(a);
    } else return 0;
    return 1;
}
