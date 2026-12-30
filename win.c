// Layered window for px: premultiplied RGBA in, per-pixel alpha on screen.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdint.h>

static HWND window;
static HDC memory;
static HBITMAP bitmap;
static uint8_t *bits;
static SIZE size;
static uint32_t event;
static uint32_t zoom, flags;
static wchar_t presets[MAX_PATH], favorites[MAX_PATH], current[MAX_PATH], chosen[MAX_PATH];

enum { QUIT = 1, MOVED = 2, TOGGLE_SECONDS = 3, TOGGLE_DATE = 4, ZOOM = 1000, STYLE = 6, PICK = 10000, FAVORITE = 20000, GROUP = 30 };

static int by_name(const void *a, const void *b) { return lstrcmpiW(a, b); }

// Style names (file names less .png or .bmp) in the presets folder, sorted and
// without repeats. Read only while the menu or a step needs them.
static wchar_t (*list_styles(uint32_t *count))[MAX_PATH] {
    wchar_t pattern[MAX_PATH + 8], (*list)[MAX_PATH] = NULL;
    uint32_t n = 0, room = 0;
    static const wchar_t *const kinds[] = {L"png", L"bmp"};
    for (int k = 0; k < 2; k++) {
        WIN32_FIND_DATAW f;
        wsprintfW(pattern, L"%s\\*.%s", presets, kinds[k]);
        HANDLE find = FindFirstFileW(pattern, &f);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (n == room) {
                room = room ? room * 2 : 256;
                void *more = realloc(list, room * sizeof *list);
                if (!more) break;
                list = more;
            }
            lstrcpynW(list[n], f.cFileName, MAX_PATH);
            wchar_t *dot = wcsrchr(list[n], L'.');
            if (dot) *dot = 0;
            n++;
        } while (FindNextFileW(find, &f));
        FindClose(find);
    }
    if (n) qsort(list, n, sizeof *list, by_name);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!kept || lstrcmpiW(list[kept - 1], list[i])) {
            if (kept != i) lstrcpyW(list[kept], list[i]);
            kept++;
        }
    *count = kept;
    return list;
}

// One name a line; only names that are present are listed.
static void add_favorites(HMENU into, wchar_t (*list)[MAX_PATH], uint32_t count) {
    FILE *file = _wfopen(favorites, L"r, ccs=UTF-8");
    if (!file) return;
    wchar_t line[MAX_PATH];
    while (fgetws(line, MAX_PATH, file)) {
        line[wcscspn(line, L"\r\n")] = 0;
        for (uint32_t i = 0; i < count; i++)
            if (!lstrcmpiW(line, list[i])) {
                AppendMenuW(into, MF_STRING | (lstrcmpiW(list[i], current) ? 0 : MF_CHECKED), FAVORITE + i, list[i]);
                break;
            }
    }
    fclose(file);
}

static void menu(HWND h) {
    static const uint32_t zooms[] = {75, 100, 125, 140, 160, 200, 250};
    uint32_t count = 0;
    wchar_t (*list)[MAX_PATH] = list_styles(&count);
    HMENU top = CreatePopupMenu(), sizes = CreatePopupMenu(), all = CreatePopupMenu(), liked = CreatePopupMenu();
    for (int i = 0; i < 7; i++) {
        wchar_t text[16];
        wsprintfW(text, L"%u%%", zooms[i]);
        AppendMenuW(sizes, MF_STRING | (zooms[i] == zoom ? MF_CHECKED : 0), ZOOM + zooms[i], text);
    }
    uint32_t at = 0;
    for (uint32_t first = 0; first < count; first += GROUP) {
        uint32_t last = first + GROUP < count ? first + GROUP : count;
        HMENU group = CreatePopupMenu();
        for (uint32_t i = first; i < last; i++) {
            int on = !lstrcmpiW(list[i], current);
            if (on) at = i;
            AppendMenuW(group, MF_STRING | (on ? MF_CHECKED : 0), PICK + i, list[i]);
        }
        wchar_t label[64];
        wsprintfW(label, L"%.24s - %.24s", list[first], list[last - 1]);
        AppendMenuW(all, MF_POPUP, (UINT_PTR)group, label);
    }
    add_favorites(liked, list, count);
    if (count) {
        if (GetMenuItemCount(liked)) AppendMenuW(top, MF_POPUP, (UINT_PTR)liked, L"Favorites");
        AppendMenuW(top, MF_POPUP, (UINT_PTR)all, L"All styles");
        AppendMenuW(top, MF_STRING, PICK + (at + count - 1) % count, L"Previous style");
        AppendMenuW(top, MF_STRING, PICK + (at + 1) % count, L"Next style");
    }
    AppendMenuW(top, MF_POPUP, (UINT_PTR)sizes, L"Zoom");
    AppendMenuW(top, MF_STRING | (flags & 1 ? MF_CHECKED : 0), TOGGLE_SECONDS, L"Show seconds");
    AppendMenuW(top, MF_STRING | (flags & 2 ? MF_CHECKED : 0), TOGGLE_DATE, L"Show date");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING, QUIT, L"Quit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);  // so the menu closes on an outside click
    uint32_t choice = (uint32_t)TrackPopupMenu(top, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    DestroyMenu(top);
    if (choice >= PICK) {
        uint32_t i = choice >= FAVORITE ? choice - FAVORITE : choice - PICK;
        if (i < count) {
            lstrcpyW(chosen, list[i]);
            event = STYLE;
        }
    } else if (choice) {
        event = choice;
    }
    free(list);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: return HTCAPTION;  // drag from anywhere
    // Windows' own caption handling can swallow the button release.
    case WM_NCRBUTTONDOWN: return 0;
    case WM_NCRBUTTONUP: menu(h); return 0;
    case WM_EXITSIZEMOVE: event = MOVED; return 0;
    case WM_CLOSE: event = QUIT; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

uint32_t px_open(uint32_t w, uint32_t h, int32_t x, int32_t y) {
    if (!window) {
        SetProcessDPIAware();
        ImmDisableIME((DWORD)-1);  // a clock takes no text; this skips the input-method DLLs
        WNDCLASSW c = {0};
        c.lpfnWndProc = proc;
        c.hInstance = GetModuleHandleW(NULL);
        c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        c.lpszClassName = L"px";
        RegisterClassW(&c);
        // A saved position on a monitor that is gone falls back to the first.
        POINT at = {x + (int)w / 2, y + (int)h / 2};
        if (!MonitorFromPoint(at, MONITOR_DEFAULTTONULL)) x = y = 80;
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"px", L"px",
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

void px_present(const uint8_t *p, size_t n, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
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

static void wide(wchar_t *out, const uint8_t *text, size_t n) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)n, out, MAX_PATH - 1) : 0;
    out[chars] = 0;
}

void px_paths(const uint8_t *styles_dir, size_t a, const uint8_t *favorites_file, size_t b) {
    wide(presets, styles_dir, a);
    wide(favorites, favorites_file, b);
}

// The style picked in the menu, as UTF-8.
uint32_t px_chosen(uint8_t *out, size_t n) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, chosen, -1, (char *)out, (int)n, NULL, NULL);
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

void px_position(int32_t *x, int32_t *y) {
    RECT r;
    if (GetWindowRect(window, &r)) {
        *x = r.left;
        *y = r.top;
    }
}

// Today's date in the system font, light on a dark strip, from row `top` down.
void px_date(uint8_t *p, size_t n, uint32_t w, uint32_t top) {
    size_t row = (size_t)w * 4;
    if (!row || n / row <= top) return;
    uint32_t h = (uint32_t)(n / row) - top;
    wchar_t text[64];
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, NULL, L"ddd d MMM yyyy", text, 64, NULL)) return;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    uint8_t *mask;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP b = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&mask, NULL, 0);
    if (b) {
        HGDIOBJ old = SelectObject(dc, b);
        HGDIOBJ font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT r = {0, 0, (LONG)w, (LONG)h};
        DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        GdiFlush();
        for (size_t i = 0; i < (size_t)h * row; i += 4) {
            uint32_t c = mask[i + 1], back = 200;
            uint8_t *out = p + (size_t)top * row + i;
            out[0] = out[1] = out[2] = (uint8_t)(c * 238 / 255);
            out[3] = (uint8_t)(back + (255 - back) * c / 255);
        }
        SelectObject(dc, font);
        SelectObject(dc, old);
        DeleteObject(b);
    }
    DeleteDC(dc);
}

uint32_t px_wait(uint32_t ms, uint32_t current_zoom, uint32_t current_flags, const uint8_t *name, size_t n) {
    zoom = current_zoom;
    flags = current_flags;
    wide(current, name, n);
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

uint32_t px_now_ms(void) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return ((t.wHour * 60u + t.wMinute) * 60u + t.wSecond) * 1000u + t.wMilliseconds;
}

void px_fail(void) {
    MessageBoxW(NULL, L"No clock style found. Install ClocX, or pass a folder of its styles.", L"px", MB_OK);
}
