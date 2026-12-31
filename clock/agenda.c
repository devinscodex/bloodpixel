// Calendar and alarms, in Windows' own controls. Alarms are lines of alarms.txt
// beside the settings:
//   once 2027-01-02 14:00 Message
//   daily 07:30 Message
// A thread timer checks them; the clock's message loop runs it. Each window has
// its own thread, so the clock keeps ticking while one is open.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

enum { CALENDAR = 40, NEW_ALARM = 41, PLACE = 42, DELETE_ALARM = 50000, LIMIT = 64, TEXT = 128 };
enum { DATE_ID = 100, TIME_ID, DAILY_ID, MESSAGE_ID };

typedef struct {
    int daily, year, month, day, hour, minute;
    wchar_t text[TEXT];
} Alarm;

void weather_tick(void);
void weather_refresh(void);
void weather_place(wchar_t *out, int n);

static wchar_t path[MAX_PATH], place_file[MAX_PATH];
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

static void save(const Alarm *a, int n) {
    FILE *file = _wfopen(path, L"w, ccs=UTF-8");
    if (!file) return;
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

// Ring what fell due since the last check, including while the PC slept. A
// one-time alarm missed while the clock was closed rings at the next start.
static void CALLBACK check(HWND h, UINT m, UINT_PTR id, DWORD ms) {
    (void)h, (void)m, (void)id, (void)ms;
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
    if (slash && (size_t)(slash - path) + 12 < MAX_PATH) lstrcpyW(slash + 1, L"alarms.txt");
    lstrcpynW(place_file, path, MAX_PATH);
    wchar_t *name = wcsstr(place_file, L"alarms.txt");
    if (name) lstrcpyW(name, L"weather.txt");
    SYSTEMTIME t;
    GetLocalTime(&t);
    checked = minutes(&t);
    SetTimer(NULL, 0, 1000, check);
}

// Common controls with the current look, loaded on first use only.
static void load_controls(void) {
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

static int scaled(int v) {
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return MulDiv(v, dpi, 96);
}

static HFONT font(void) {
    NONCLIENTMETRICSW m = {sizeof m};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0);
    return CreateFontIndirectW(&m.lfMessageFont);
}

static HWND child(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int id, int x, int y, int w, int h, HFONT f) {
    HWND c = CreateWindowExW(wcscmp(kind, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, kind, text, WS_CHILD | WS_VISIBLE | style, scaled(x), scaled(y), scaled(w), scaled(h), parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

// A fixed-size window of client size w by h near the pointer, inside its screen.
static HWND open_window(const wchar_t *kind, const wchar_t *title, WNDPROC proc, int w, int h) {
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
static void serve(HWND h) {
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

static volatile LONG open_calendar, open_alarm, open_place;
static SYSTEMTIME asked;  // the day a new alarm starts on; year 0 is today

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
    if (asked.wYear) SendMessageW(GetDlgItem(h, DATE_ID), DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&asked);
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

// The calendar, drawn here: a month of days, or a year of months.
enum { CELL = 42, ROW = 34, WIDE = 7 * CELL + 16, HIGH = 80 + 6 * ROW + 34 };

static int view_year, view_month, months_view;

static int month_days(int y, int m) {
    static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return n[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0));
}

static void step_month(int by) {
    int m = view_year * 12 + view_month - 1 + by;
    if (m < 1601 * 12 || m > 9999 * 12) return;
    view_year = m / 12, view_month = m % 12 + 1;
}

// Columns before the first of the month, counting from the locale's first weekday.
static int lead(int *first_weekday) {
    DWORD first = 6;
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, (wchar_t *)&first, 2);
    *first_weekday = (int)(first + 1) % 7;  // Sunday is 0
    SYSTEMTIME t = {(WORD)view_year, (WORD)view_month, 0, 1};
    FILETIME f;
    SystemTimeToFileTime(&t, &f);
    FileTimeToSystemTime(&f, &t);
    return (t.wDayOfWeek - *first_weekday + 7) % 7;
}

// The date in a cell of the month grid; returns its offset from this month.
static int cell_date(int cell, SYSTEMTIME *out) {
    int first, day = cell - lead(&first) + 1, shift = 0, y = view_year, m = view_month;
    if (day < 1) shift = -1;
    else if (day > month_days(y, m)) shift = 1, day -= month_days(y, m);
    m += shift;
    if (m < 1) m = 12, y--;
    if (m > 12) m = 1, y++;
    if (shift < 0) day += month_days(y, m);
    ZeroMemory(out, sizeof *out);
    out->wYear = (WORD)y, out->wMonth = (WORD)m, out->wDay = (WORD)day;
    return shift;
}

static void label(HDC dc, const wchar_t *s, int x, int y, int w, int h, COLORREF ink) {
    RECT r = {scaled(x), scaled(y), scaled(x + w), scaled(y + h)};
    SetTextColor(dc, ink);
    DrawTextW(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void fill(HDC dc, int x, int y, int w, int h, COLORREF c, int round) {
    HBRUSH b = CreateSolidBrush(c);
    HGDIOBJ old = SelectObject(dc, b), pen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, scaled(x), scaled(y), scaled(x + w) + 1, scaled(y + h) + 1, scaled(round), scaled(round));
    SelectObject(dc, old), SelectObject(dc, pen);
    DeleteObject(b);
}

static HFONT face_font(const wchar_t *name, int height, int weight) {
    return CreateFontW(-scaled(height), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, name);
}

static void draw_calendar(HDC dc) {
    const COLORREF stone = RGB(30, 27, 29), rim = RGB(112, 34, 36), ink = RGB(234, 226, 212), faint = RGB(120, 110, 106), blood = RGB(160, 28, 36), ember = RGB(232, 128, 62);
    fill(dc, 0, 0, WIDE, HIGH, rim, 0);
    fill(dc, 2, 2, WIDE - 4, HIGH - 4, stone, 0);
    SetBkMode(dc, TRANSPARENT);
    HFONT title = face_font(L"Georgia", 19, FW_BOLD), body = face_font(L"Segoe UI", 15, FW_NORMAL), small = face_font(L"Segoe UI", 12, FW_SEMIBOLD);
    HGDIOBJ old = SelectObject(dc, title);
    SYSTEMTIME now, shown = {(WORD)view_year, (WORD)view_month, 0, 1};
    GetLocalTime(&now);
    wchar_t s[80];
    if (months_view) wsprintfW(s, L"%d", view_year);
    else GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &shown, L"MMMM yyyy", s, 80, NULL);
    label(dc, s, 46, 8, WIDE - 92, 34, ink);
    label(dc, L"\x2039", 10, 6, 34, 34, ember);
    label(dc, L"\x203a", WIDE - 44, 6, 34, 34, ember);
    fill(dc, 16, 46, WIDE - 32, 1, rim, 0);
    if (months_view) {
        SelectObject(dc, body);
        for (int m = 0; m < 12; m++) {
            int x = 8 + m % 3 * (7 * CELL / 3), y = 60 + m / 4 * 0 + m / 3 * 56;
            SYSTEMTIME t = {(WORD)view_year, (WORD)(m + 1), 0, 1};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, L"MMM", s, 80, NULL);
            if (view_year == now.wYear && m + 1 == now.wMonth) fill(dc, x + 8, y + 6, 7 * CELL / 3 - 16, 40, blood, 12);
            label(dc, s, x, y, 7 * CELL / 3, 52, ink);
        }
    } else {
        static Alarm a[LIMIT];
        AcquireSRWLockShared(&lock);
        int alarms = load(a);
        ReleaseSRWLockShared(&lock);
        int first;
        lead(&first);
        SelectObject(dc, small);
        for (int i = 0; i < 7; i++) {
            SYSTEMTIME t = {2023, 1, 0, (WORD)(1 + (first + i) % 7)};  // 1 Jan 2023 was a Sunday
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, L"ddd", s, 80, NULL);
            label(dc, s, 8 + i * CELL, 52, CELL, 22, faint);
        }
        SelectObject(dc, body);
        for (int i = 0; i < 42; i++) {
            SYSTEMTIME t;
            int shift = cell_date(i, &t), x = 8 + i % 7 * CELL, y = 78 + i / 7 * ROW;
            int today = t.wYear == now.wYear && t.wMonth == now.wMonth && t.wDay == now.wDay;
            if (today) fill(dc, x + 6, y + 2, CELL - 12, ROW - 4, blood, 16);
            wsprintfW(s, L"%d", t.wDay);
            label(dc, s, x, y, CELL, ROW - 2, shift && !today ? faint : ink);
            for (int k = 0; k < alarms; k++)
                if (!a[k].daily && a[k].year == t.wYear && a[k].month == t.wMonth && a[k].day == t.wDay) {
                    fill(dc, x + CELL / 2 - 2, y + ROW - 7, 5, 5, ember, 5);
                    break;
                }
        }
    }
    SelectObject(dc, small);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, L"dddd d MMMM yyyy", s, 80, NULL);
    fill(dc, 16, HIGH - 36, WIDE - 32, 1, rim, 0);
    label(dc, s, 8, HIGH - 33, WIDE - 16, 28, ember);
    SelectObject(dc, old);
    DeleteObject(title), DeleteObject(body), DeleteObject(small);
}

static void this_month(void) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    view_year = now.wYear, view_month = now.wMonth, months_view = 0;
}

static DWORD WINAPI new_alarm(void *unused);

// Arrows and wheel step, the title switches between month and year, the footer
// returns to today, a double-clicked day starts an alarm on it. Closes on Esc or
// when another window takes over.
static LRESULT CALLBACK calendar_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    int x = MulDiv((short)LOWORD(l), 96, scaled(96)), y = MulDiv((short)HIWORD(l), 96, scaled(96));
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC out = BeginPaint(h, &ps), dc = CreateCompatibleDC(out);
        HBITMAP b = CreateCompatibleBitmap(out, scaled(WIDE), scaled(HIGH));
        HGDIOBJ old = SelectObject(dc, b);
        draw_calendar(dc);
        BitBlt(out, 0, 0, scaled(WIDE), scaled(HIGH), dc, 0, 0, SRCCOPY);
        SelectObject(dc, old);
        DeleteObject(b), DeleteDC(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (y < 46) {
            if (x < 46) step_month(months_view ? -12 : -1);
            else if (x > WIDE - 46) step_month(months_view ? 12 : 1);
            else months_view = !months_view;
        } else if (y >= HIGH - 36) this_month();
        else if (months_view) {
            int m = (y - 60) / 56 * 3 + (x - 8) / (7 * CELL / 3);
            if (y >= 60 && m >= 0 && m < 12) view_month = m + 1, months_view = 0;
        } else if (y >= 78 && x >= 8 && x < 8 + 7 * CELL) {
            SYSTEMTIME t;
            int shift = cell_date((y - 78) / ROW * 7 + (x - 8) / CELL, &t);
            if (msg == WM_LBUTTONDBLCLK) {
                if (!InterlockedExchange(&open_alarm, 1)) asked = t, start(new_alarm, NULL);
            } else if (shift) step_month(shift);
        }
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        step_month((short)HIWORD(w) > 0 ? -1 : 1);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (w == VK_LEFT) step_month(-1);
        else if (w == VK_RIGHT) step_month(1);
        else if (w == VK_UP) step_month(-12);
        else if (w == VK_DOWN) step_month(12);
        else if (w == VK_HOME) this_month();
        else if (w == VK_ESCAPE) DestroyWindow(h);
        if (IsWindow(h)) InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static DWORD WINAPI calendar(void *unused) {
    (void)unused;
    this_month();
    WNDCLASSW c = {0};
    c.style = CS_DBLCLKS | CS_DROPSHADOW;
    c.lpfnWndProc = calendar_proc;
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.lpszClassName = L"bc_calendar";
    RegisterClassW(&c);
    POINT p;
    GetCursorPos(&p);
    MONITORINFO screen = {sizeof screen};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &screen);
    int w = scaled(WIDE), h = scaled(HIGH);
    if (p.x + w > screen.rcWork.right) p.x = screen.rcWork.right - w;
    if (p.y + h > screen.rcWork.bottom) p.y = screen.rcWork.bottom - h;
    HWND win = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"bc_calendar", L"Calendar", WS_POPUP, p.x, p.y, w, h, NULL, NULL, NULL, NULL);
    ShowWindow(win, SW_SHOW);
    SetForegroundWindow(win);
    MSG m;
    while (IsWindow(win) && GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m);
    open_calendar = 0;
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

// Add "Calendar" and "Alarms" to the clock's menu.
void agenda_menu(HMENU top) {
    static Alarm a[LIMIT];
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
    AppendMenuW(top, MF_STRING, CALENDAR, L"Calendar");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)alarms, L"Alarms");
    AppendMenuW(top, MF_STRING, PLACE, L"Weather location...");
}

// Act on a menu choice; 0 when it is not one of ours.
int agenda_choose(uint32_t choice) {
    if (choice == CALENDAR) {
        if (!InterlockedExchange(&open_calendar, 1)) start(calendar, NULL);
    } else if (choice == PLACE) {
        if (!InterlockedExchange(&open_place, 1)) start(ask_place, NULL);
    } else if (choice == NEW_ALARM) {
        if (!InterlockedExchange(&open_alarm, 1)) asked.wYear = 0, start(new_alarm, NULL);
    } else if (choice >= DELETE_ALARM && choice < DELETE_ALARM + LIMIT) {
        static Alarm a[LIMIT];
        AcquireSRWLockExclusive(&lock);
        int n = load(a), i = (int)(choice - DELETE_ALARM);
        if (i < n) {
            memmove(a + i, a + i + 1, (size_t)(n - i - 1) * sizeof *a);
            save(a, n - 1);
        }
        ReleaseSRWLockExclusive(&lock);
    } else return 0;
    return 1;
}
