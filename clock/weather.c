// The weather line, from wttr.in. curl.exe (part of Windows) does the request,
// so no network or TLS library is ever loaded into the clock.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

static wchar_t place[MAX_PATH], text[96];
static SRWLOCK lock = SRWLOCK_INIT;
static HWND clock_window;
static int shown;
static ULONGLONG next;
static volatile LONG busy;

void weather_init(const wchar_t *beside) {
    lstrcpynW(place, beside, MAX_PATH);
    wchar_t *slash = wcsrchr(place, L'/'), *back = wcsrchr(place, L'\\');
    if (back > slash) slash = back;
    if (slash && (size_t)(slash - place) + 13 < MAX_PATH) lstrcpyW(slash + 1, L"weather.txt");
}

// The place named in weather.txt; empty means "wherever this address is".
void weather_place(wchar_t *out, int n) {
    out[0] = 0;
    FILE *file = _wfopen(place, L"r, ccs=UTF-8");
    if (!file) return;
    if (fgetws(out, n, file)) out[wcscspn(out, L"\r\n")] = 0;
    fclose(file);
}

// Every byte but letters and digits is escaped, so the place stays one URL part.
static void escaped(const wchar_t *from, char *out, size_t n) {
    char utf8[256];
    int len = WideCharToMultiByte(CP_UTF8, 0, from, -1, utf8, sizeof utf8, NULL, NULL);
    size_t at = 0;
    for (int i = 0; i + 1 < len && at + 4 < n; i++) {
        unsigned char c = (unsigned char)utf8[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out[at++] = (char)c;
        else at += (size_t)sprintf(out + at, "%%%02X", c);
    }
    out[at] = 0;
}

static DWORD WINAPI fetch(void *unused) {
    (void)unused;
    wchar_t where[64], command[1200], system[MAX_PATH], us[2] = L"0";
    char url[800], got[256];
    weather_place(where, 64);
    escaped(where, url, sizeof url);
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IMEASURE, us, 2);
    GetSystemDirectoryW(system, MAX_PATH);
    swprintf(command, 1200, L"\"%ls\\curl.exe\" -s -f -m 15 \"https://wttr.in/%hs?%ls&format=%%25t++%%25C\"", system, url, us[0] == L'1' ? L"u" : L"m");
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    HANDLE read, write;
    DWORD len = 0;
    if (CreatePipe(&read, &write, &inherit, 0)) {
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si = {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = write;
        PROCESS_INFORMATION pi;
        if (CreateProcessW(NULL, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(write);
            write = NULL;
            DWORD n;
            while (len < sizeof got - 1 && ReadFile(read, got + len, (DWORD)(sizeof got - 1 - len), &n, NULL) && n) len += n;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (write) CloseHandle(write);
        CloseHandle(read);
    }
    got[len] = 0;
    wchar_t wide[96] = L"";
    // A report starts with a signed temperature; anything else is an error page.
    if (len && len < 90 && (got[0] == '+' || got[0] == '-' || (got[0] >= '0' && got[0] <= '9')))
        MultiByteToWideChar(CP_UTF8, 0, got, -1, wide, 96);
    wide[wcscspn(wide, L"\r\n")] = 0;
    AcquireSRWLockExclusive(&lock);
    if (wide[0]) lstrcpyW(text, wide[0] == L'+' ? wide + 1 : wide);
    ReleaseSRWLockExclusive(&lock);
    next = GetTickCount64() + (wide[0] ? 30 : 5) * 60000ull;
    PostMessageW(clock_window, WM_APP + 1, 0, 0);  // redraw
    busy = 0;
    return 0;
}

void weather_tick(void) {
    if (!shown || GetTickCount64() < next || InterlockedExchange(&busy, 1)) return;
    HANDLE t = CreateThread(NULL, 0, fetch, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else busy = 0;
}

// Ask again now, after the place changed.
void weather_refresh(void) {
    AcquireSRWLockExclusive(&lock);
    text[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    next = 0;
    weather_tick();
}

void clock_weather(uint32_t on, uint64_t window) {
    clock_window = (HWND)(uintptr_t)window;
    shown = (int)on;
    weather_tick();
}

void weather_text(wchar_t *out, int n) {
    AcquireSRWLockShared(&lock);
    lstrcpynW(out, text[0] ? text : L"Weather...", n);
    ReleaseSRWLockShared(&lock);
}
