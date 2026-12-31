// Calendar and alarms, in Windows' own controls. Alarms are lines of alarms.txt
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

enum { CALENDAR = 40, NEW_ALARM = 41, ATTACH = 42, DELETE_ALARM = 50000, LIMIT = 64, TEXT = 128 };
enum { DATE_ID = 100, TIME_ID, DAILY_ID, MESSAGE_ID };

typedef struct {
    int daily, year, month, day, hour, minute;
    wchar_t text[TEXT];
} Alarm;

static wchar_t path[MAX_PATH], layout[MAX_PATH];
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

static void restore_calendar(void);

// Ring what fell due since the last check, including while the PC slept. A
// one-time alarm missed while the clock was closed rings at the next start.
static void CALLBACK check(HWND h, UINT m, UINT_PTR id, DWORD ms) {
    (void)h, (void)m, (void)id, (void)ms;
    restore_calendar();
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
    if (slash && (size_t)(slash - path) + 14 < MAX_PATH) {
        lstrcpyW(slash + 1, L"alarms.txt");
        lstrcpyW(layout + (slash - path) + 1, L"calendar.ini");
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

// Centred under the clock, or above it where the screen ends.
static void dock(HWND h) {
    RECT c, r;
    if (!GetWindowRect(anchor, &c) || !GetWindowRect(h, &r)) return;
    int w = r.right - r.left, tall = r.bottom - r.top;
    MONITORINFO screen = {sizeof screen};
    GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST), &screen);
    int x = c.left + (c.right - c.left - w) / 2, y = c.bottom;
    if (y + tall > screen.rcWork.bottom) y = c.top - tall;
    if (x + w > screen.rcWork.right) x = screen.rcWork.right - w;
    if (x < screen.rcWork.left) x = screen.rcWork.left;
    SetWindowPos(h, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void CALLBACK clock_moved(HWINEVENTHOOK hook, DWORD event, HWND h, LONG object, LONG child_id, DWORD thread, DWORD ms) {
    (void)hook, (void)event, (void)child_id, (void)thread, (void)ms;
    if (h == anchor && object == OBJID_WINDOW && calendar_window) dock(calendar_window);
}

static LRESULT CALLBACK calendar_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    // Closed by its own button or Esc: stays closed at the next start.
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        shown = 0;
        remember(L"shown", 0);
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_APP) { DestroyWindow(h); return 0; }  // from the menu
    if (msg == WM_EXITSIZEMOVE) {
        RECT r;
        GetWindowRect(h, &r);
        remember(L"x", r.left);
        remember(L"y", r.top);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static void show_calendar(void) {
    int docked = attached;
    WNDCLASSW c = {0};
    c.lpfnWndProc = calendar_proc;
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    c.lpszClassName = L"bc_calendar";
    RegisterClassW(&c);
    DWORD style = docked ? WS_POPUP | WS_BORDER : WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_TOOLWINDOW | (docked ? 0 : WS_EX_TOPMOST);
    // Owned by the clock when docked, so it shares the clock's "Always on top".
    HWND h = CreateWindowExW(ex, L"bc_calendar", L"Calendar", style, 0, 0, 10, 10, docked ? anchor : NULL, NULL, NULL, NULL);
    if (!h) { shown = 0; return; }
    HWND month = CreateWindowExW(0, MONTHCAL_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, h, NULL, NULL, NULL);
    HFONT f = font();
    SendMessageW(month, WM_SETFONT, (WPARAM)f, TRUE);
    RECT need = {0};
    SendMessageW(month, MCM_GETMINREQRECT, 0, (LPARAM)&need);
    SetWindowPos(month, NULL, 0, 0, need.right, need.bottom, SWP_NOZORDER);
    AdjustWindowRectEx(&need, style, FALSE, ex);
    SetWindowPos(h, NULL, 0, 0, need.right - need.left, need.bottom - need.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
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
        SetWindowPos(h, NULL, at.x, at.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    calendar_window = h;
    ShowWindow(h, SW_SHOWNOACTIVATE);
    MSG m;
    while (IsWindow(h) && GetMessageW(&m, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(h, &m)) TranslateMessage(&m), DispatchMessageW(&m);
    calendar_window = NULL;
    if (hook) UnhookWinEvent(hook);
    DeleteObject(f);
}

static DWORD WINAPI calendar(void *unused) {
    (void)unused;
    load_controls();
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
    AppendMenuW(top, MF_STRING | (shown ? MF_CHECKED : 0), CALENDAR, L"Calendar");
    AppendMenuW(top, MF_STRING | (attached ? MF_CHECKED : 0), ATTACH, L"Attach calendar to clock");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)alarms, L"Alarms");
}

// Act on a menu choice; 0 when it is not one of ours.
int agenda_choose(uint32_t choice) {
    if (choice == CALENDAR) {
        shown = !shown;
        remember(L"shown", shown);
        if (shown) restore_calendar();
        else if (calendar_window) PostMessageW(calendar_window, WM_APP, 0, 0);
    } else if (choice == ATTACH) {
        attached = !attached;
        remember(L"attached", attached);
        if (calendar_window) PostMessageW(calendar_window, WM_APP, 0, 0);  // reopens
    } else if (choice == NEW_ALARM) {
        if (!InterlockedExchange(&open_alarm, 1)) start(new_alarm, NULL);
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
