// Layered window for bpx: premultiplied RGBA in, per-pixel alpha on screen.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

// The Blood runtime keeps freed blocks cached, about 1.5 MB here. It reads this
// switch at its first allocation, so set it before main. Re-check the switch
// when upgrading Blood (tools/mem.ps1).
static void no_block_cache(void) { _putenv_s("BLOOD_RT_NOCACHE", "1"); SetEnvironmentVariableW(L"BLOOD_RT_NOCACHE", L"1"); }
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) void (*bpx_before_main)(void) = no_block_cache;

static HWND window;
static HDC memory;
static HBITMAP bitmap;
static uint8_t *bits;
static SIZE size;
static uint32_t event;

enum { CLOSE = 1, MOVED = 2, MENU = 3, RESIZE = 4, REDRAW = 5 };
static uint32_t wanted;          // the width asked for by the wheel or an edge drag
static int resizable, sizing;
static POINT centre;             // of the face while an edge is dragged

static uint32_t root(uint32_t v) {
    uint32_t r = 0;
    for (uint32_t bit = 1u << 15; bit; bit >>= 1)
        if ((uint64_t)(r + bit) * (r + bit) <= v) r += bit;
    return r;
}

// The resize edge under a point of the rim of the round face, or the caption.
static LRESULT hit(HWND h, int x, int y) {
    RECT r;
    GetWindowRect(h, &r);
    int d = r.right - r.left, dx = x - (r.left + d / 2), dy = y - (r.top + d / 2);
    if (!resizable || (int64_t)(dx * dx + dy * dy) * 400 < (int64_t)d * d * 72) return HTCAPTION;  // inner 85%
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (ax > 2 * ay) return dx < 0 ? HTLEFT : HTRIGHT;
    if (ay > 2 * ax) return dy < 0 ? HTTOP : HTBOTTOM;
    return dy < 0 ? (dx < 0 ? HTTOPLEFT : HTTOPRIGHT) : (dx < 0 ? HTBOTTOMLEFT : HTBOTTOMRIGHT);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: return hit(h, (short)LOWORD(l), (short)HIWORD(l));  // drag from anywhere inside
    case WM_NCLBUTTONDOWN:
        if (w >= HTLEFT && w <= HTBOTTOMRIGHT) {
            RECT r;
            GetWindowRect(h, &r);
            centre.x = (r.left + r.right) / 2, centre.y = r.top + (r.right - r.left) / 2;
            sizing = 1;
            SetCapture(h);
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if (sizing) {
            POINT p;
            GetCursorPos(&p);
            int dx = p.x - centre.x, dy = p.y - centre.y;
            wanted = 2 * root((uint32_t)(dx * dx + dy * dy));
            event = RESIZE;
        }
        break;
    case WM_LBUTTONUP:
        if (sizing) sizing = 0, ReleaseCapture();
        break;
    case WM_CAPTURECHANGED: sizing = 0; break;
    case WM_APP: event = REDRAW; return 0;  // posted by the application's threads
    case WM_MOUSEWHEEL:
        if (resizable) {
            int to = size.cx + (short)HIWORD(w) * 12 / WHEEL_DELTA;
            wanted = to > 0 ? (uint32_t)to : 1;
            event = RESIZE;
        }
        return 0;
    // Windows' own caption handling can swallow the button release.
    case WM_NCRBUTTONDOWN: return 0;
    case WM_NCRBUTTONUP: event = MENU; return 0;
    case WM_EXITSIZEMOVE: event = MOVED; return 0;
    case WM_CLOSE: event = CLOSE; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

uint32_t bpx_open(uint32_t w, uint32_t h, int32_t x, int32_t y) {
    if (!window) {
        SetProcessDPIAware();
        ImmDisableIME((DWORD)-1);  // a clock takes no text; this skips the input-method DLLs
        WNDCLASSW c = {0};
        c.lpfnWndProc = proc;
        c.hInstance = GetModuleHandleW(NULL);
        c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        c.lpszClassName = L"bpx";
        RegisterClassW(&c);
        // A saved position on a monitor that is gone falls back to the first.
        POINT at = {x + (int)w / 2, y + (int)h / 2};
        if (!MonitorFromPoint(at, MONITOR_DEFAULTTONULL)) x = y = 80;
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"bpx", L"bpx",
                                 WS_POPUP, x, y, (int)w, (int)h, NULL, NULL, c.hInstance, NULL);
        memory = CreateCompatibleDC(NULL);
    } else {
        SetWindowPos(window, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;  // top down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    HBITMAP next = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!window || !next) return 0;
    SelectObject(memory, next);
    if (bitmap) DeleteObject(bitmap);
    bitmap = next;
    size.cx = (LONG)w;
    size.cy = (LONG)h;
    return 1;
}

void bpx_present(const uint8_t *p, size_t n, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    if (n != (size_t)size.cx * (size_t)size.cy * 4 || x1 > (uint32_t)size.cx || y1 > (uint32_t)size.cy) return;
    for (uint32_t y = y0; y < y1; y++) {  // RGBA to BGRA
        for (size_t i = ((size_t)y * size.cx + x0) * 4, end = ((size_t)y * size.cx + x1) * 4; i < end; i += 4) {
            bits[i] = p[i + 2];
            bits[i + 1] = p[i + 1];
            bits[i + 2] = p[i];
            bits[i + 3] = p[i + 3];
        }
    }
    POINT origin = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    RECT dirty = {(LONG)x0, (LONG)y0, (LONG)x1, (LONG)y1};
    UPDATELAYEREDWINDOWINFO u = {sizeof u, NULL, NULL, &size, memory, &origin, 0, &blend, ULW_ALPHA, &dirty};
    UpdateLayeredWindowIndirect(window, &u);
    if (!IsWindowVisible(window)) {  // shown only once it has pixels
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateLayeredWindowIndirect(window, &u);
    }
}

void bpx_position(int32_t *x, int32_t *y) {
    RECT r;
    if (GetWindowRect(window, &r)) {
        *x = r.left;
        *y = r.top;
    }
}

void bpx_topmost(uint32_t on) {
    SetWindowPos(window, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// NUL-terminated UTF-16 of a UTF-8 string; empty when too long.
static wchar_t *wide_path(const uint8_t *s, size_t n, wchar_t out[MAX_PATH]) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, out, MAX_PATH - 1) : 0;
    out[chars] = 0;
    return out;
}

static uint32_t utf8_out(const wchar_t *s, int chars, uint8_t *out, size_t cap) {
    return chars > 0 ? (uint32_t)WideCharToMultiByte(CP_UTF8, 0, s, chars, (char *)out, (int)cap, NULL, NULL) : 0;
}

uint32_t bpx_file_size(const uint8_t *path, size_t n) {
    wchar_t name[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(wide_path(path, n, name), GetFileExInfoStandard, &a)
        || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || a.nFileSizeHigh) return 0xFFFFFFFFu;
    return a.nFileSizeLow;
}

uint32_t bpx_file_read(const uint8_t *path, size_t n, uint8_t *out, size_t cap) {
    wchar_t name[MAX_PATH];
    HANDLE file = CreateFileW(wide_path(path, n, name), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD got = 0;
    if (!ReadFile(file, out, (DWORD)cap, &got, NULL)) got = 0;
    CloseHandle(file);
    return got;
}

void bpx_file_write(const uint8_t *path, size_t n, const uint8_t *data, size_t size) {
    wchar_t name[MAX_PATH], temp[MAX_PATH + 4];
    wide_path(path, n, name);
    lstrcpyW(temp, name);
    lstrcatW(temp, L".new");
    HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD put = 0;
    BOOL ok = WriteFile(file, data, (DWORD)size, &put, NULL) && put == size;
    CloseHandle(file);
    if (ok) MoveFileExW(temp, name, MOVEFILE_REPLACE_EXISTING);
}

void bpx_make_dir(const uint8_t *path, size_t n) {
    wchar_t name[MAX_PATH];
    CreateDirectoryW(wide_path(path, n, name), NULL);
}

uint32_t bpx_env(const uint8_t *key, size_t n, uint8_t *out, size_t cap) {
    wchar_t name[MAX_PATH], value[1024];
    DWORD chars = GetEnvironmentVariableW(wide_path(key, n, name), value, 1024);
    return chars < 1024 ? utf8_out(value, (int)chars, out, cap) : 0;
}

// The word at `index` of the command line, split on spaces outside quotes.
// Skips shell32's parser, which would load another library.
uint32_t bpx_arg(uint32_t index, uint8_t *out, size_t cap) {
    const wchar_t *s = GetCommandLineW();
    wchar_t word[1024];
    for (uint32_t i = 0;; i++) {
        while (*s == L' ' || *s == L'\t') s++;
        if (!*s) return 0;
        int len = 0, quoted = 0;
        for (; *s && (quoted || (*s != L' ' && *s != L'\t')); s++) {
            if (*s == L'"') quoted = !quoted;
            else if (len < 1023) word[len++] = *s;
        }
        if (i == index) return utf8_out(word, len, out, cap);
    }
}

// Let the wheel and the rim ask for a new width.
void bpx_resizable(uint32_t on) { resizable = (int)on; }
uint32_t bpx_wanted(void) { return wanted; }

uint64_t bpx_handle(void) { return (uint64_t)(uintptr_t)window; }

uint32_t bpx_wait(uint32_t ms) {
    ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        if (event) {
            uint32_t e = event;
            event = 0;
            return e;
        }
        ULONGLONG now = GetTickCount64();
        if (now >= end) return 0;
        MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(end - now), QS_ALLINPUT);
    }
}

uint32_t bpx_now_ms(void) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return ((t.wHour * 60u + t.wMinute) * 60u + t.wSecond) * 1000u + t.wMilliseconds;
}

// A windowed program has no console: keep what it writes to stderr.
void bpx_log_to(const uint8_t *path, size_t n) {
    wchar_t wide[MAX_PATH];
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)n, wide, MAX_PATH - 1) : 0;
    wide[chars] = 0;
    HANDLE file = CreateFileW(wide, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) SetStdHandle(STD_ERROR_HANDLE, file);
}
