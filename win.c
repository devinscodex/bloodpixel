// Layered window for px: premultiplied RGBA in, per-pixel alpha on screen.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

static HWND window;
static HDC memory;
static uint8_t *bits;
static SIZE size;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: return HTCAPTION;  // drag from anywhere
    case WM_NCRBUTTONUP: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

uint32_t px_open(uint32_t w, uint32_t h) {
    SetProcessDPIAware();
    WNDCLASSW c = {0};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(NULL);
    c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    c.lpszClassName = L"px";
    RegisterClassW(&c);
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"px", L"px",
                             WS_POPUP, 80, 80, (int)w, (int)h, NULL, NULL, c.hInstance, NULL);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;  // top down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    memory = CreateCompatibleDC(NULL);
    HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!window || !bitmap) return 0;
    SelectObject(memory, bitmap);
    size.cx = (LONG)w;
    size.cy = (LONG)h;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return 1;
}

void px_present(const uint8_t *p, size_t n) {
    if (n != (size_t)size.cx * (size_t)size.cy * 4) return;
    for (size_t i = 0; i < n; i += 4) {  // RGBA to BGRA
        bits[i] = p[i + 2];
        bits[i + 1] = p[i + 1];
        bits[i + 2] = p[i];
        bits[i + 3] = p[i + 3];
    }
    POINT origin = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window, NULL, NULL, &size, memory, &origin, 0, &blend, ULW_ALPHA);
}

uint32_t px_wait(uint32_t ms) {
    ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) return 1;
            DispatchMessageW(&m);
        }
        ULONGLONG now = GetTickCount64();
        if (now >= end) return 0;
        MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(end - now), QS_ALLINPUT);
    }
}

uint32_t px_now_ms(void) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return ((t.wHour * 60u + t.wMinute) * 60u + t.wSecond) * 1000u + t.wMilliseconds;
}
