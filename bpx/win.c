// Layered window for bpx: premultiplied RGBA in, per-pixel alpha on screen.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>
#include <stddef.h>
#include <stdint.h>

static HWND window;
static HDC memory;
static HBITMAP bitmap;
static uint8_t *bits;
static SIZE size;
static uint32_t event;

enum { CLOSE = 1, MOVED = 2, MENU = 3 };

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: return HTCAPTION;  // drag from anywhere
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
