// The application window of bpx/app: Windows Ink pointers, keys, a menu, a
// zoomed view of an opaque RGBA picture, dialogs and saving.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

enum { DOWN = 1, MOVE, UP, HOVER, CANCEL, KEY, WHEEL, MENU, RESIZE, CLOSE, TIMER };
enum { MOUSE, PEN, ERASER, TOUCH };
enum { CTRL = 1, SHIFT = 2, ALT = 4, SPACE = 8 };

// The layouts of Event, View and Rect in the .blood files.
typedef struct {
    uint64_t time_us;
    uint32_t kind, tool, id, buttons, mods, code, has_pressure;
    float pressure;
    int32_t tilt_x, tilt_y;
    uint32_t rotation;
    float x, y, wheel;
} Event;
typedef struct { float zoom, ox, oy; uint32_t mirror, left, background, top, right, bottom; } View;
typedef struct { int32_t x0, y0, x1, y1; } Rect;

#define QUEUE 4096u
#define SAMPLES 256

static HWND window;
static HCURSOR cursor;
static wchar_t caption[128];
static Event queue[QUEUE];
static uint32_t head, tail;
// What the client area shows, so that repainting needs no help from the program.
static uint32_t *shown;
static int shown_w, shown_h;
static uint32_t around = 0x404040;  // 0xRRGGBB

static uint32_t mods(void) {
    return (GetKeyState(VK_CONTROL) < 0 ? CTRL : 0) | (GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0) |
           (GetKeyState(VK_MENU) < 0 ? ALT : 0) | (GetKeyState(VK_SPACE) < 0 ? SPACE : 0);
}

static uint64_t microseconds(uint64_t count) {
    static LARGE_INTEGER rate;
    if (!rate.QuadPart) QueryPerformanceFrequency(&rate);
    uint64_t r = (uint64_t)rate.QuadPart;
    return count / r * 1000000u + count % r * 1000000u / r;
}

static Event event(uint32_t kind) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    Event e = {0};
    e.kind = kind, e.mods = mods(), e.time_us = microseconds((uint64_t)now.QuadPart);
    return e;
}

static void push(Event e) {
    if (tail - head < QUEUE) queue[tail++ % QUEUE] = e;
}

static void place(Event *e, POINT screen) {
    ScreenToClient(window, &screen);
    e->x = (float)screen.x, e->y = (float)screen.y;
}

static Event sample(const POINTER_INFO *p, uint32_t kind) {
    if (kind == MOVE && !(p->pointerFlags & POINTER_FLAG_INCONTACT)) kind = HOVER;
    Event e = event(kind);
    if (p->PerformanceCount) e.time_us = microseconds(p->PerformanceCount);
    e.id = p->pointerId;
    e.buttons = (p->pointerFlags >> 4) & 0x1f;
    e.tool = p->pointerType == PT_TOUCH ? TOUCH : MOUSE;
    place(&e, p->ptPixelLocation);
    return e;
}

static void pen(const POINTER_PEN_INFO *s, uint32_t kind) {
    Event e = sample(&s->pointerInfo, kind);
    e.tool = (s->penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) ? ERASER : PEN;
    e.has_pressure = (s->penMask & PEN_MASK_PRESSURE) != 0;
    if (e.has_pressure) e.pressure = (float)s->pressure / 1024.0f;
    if (s->penMask & PEN_MASK_TILT_X) e.tilt_x = s->tiltX;
    if (s->penMask & PEN_MASK_TILT_Y) e.tilt_y = s->tiltY;
    if (s->penMask & PEN_MASK_ROTATION) e.rotation = s->rotation;
    push(e);
}

// Moves bring every sample since the last message, oldest first.
static void pointer(WPARAM w, LPARAM l, uint32_t kind) {
    UINT32 id = GET_POINTERID_WPARAM(w), n = kind == MOVE ? SAMPLES : 1;
    POINTER_INPUT_TYPE type = PT_POINTER;
    GetPointerType(id, &type);
    if (type == PT_PEN) {
        static POINTER_PEN_INFO s[SAMPLES];
        if (kind == MOVE ? GetPointerPenInfoHistory(id, &n, s) : GetPointerPenInfo(id, s)) {
            for (UINT32 i = n > SAMPLES ? SAMPLES : n; i-- > 0;) pen(&s[i], kind);
            return;
        }
    } else {
        static POINTER_INFO s[SAMPLES];
        if (kind == MOVE ? GetPointerInfoHistory(id, &n, s) : GetPointerInfo(id, s)) {
            for (UINT32 i = n > SAMPLES ? SAMPLES : n; i-- > 0;) push(sample(&s[i], kind));
            return;
        }
    }
}

static void resized(void) {
    if (tail != head && queue[(tail - 1) % QUEUE].kind == RESIZE) return;
    push(event(RESIZE));
}

// `shown` onto `dc` within `r`, and the background beyond it.
static void blit(HDC dc, RECT r) {
    int x1 = r.right < shown_w ? r.right : shown_w, y1 = r.bottom < shown_h ? r.bottom : shown_h;
    if (r.left >= x1 || r.top >= y1) return;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = shown_w;
    info.bmiHeader.biHeight = -(y1 - r.top);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, r.left, r.top, x1 - r.left, y1 - r.top, r.left, 0, 0, y1 - r.top,
                      shown + (size_t)r.top * shown_w, &info, DIB_RGB_COLORS);
}

static void repaint(HDC dc, RECT r) {
    blit(dc, r);
    int saved = SaveDC(dc);
    ExcludeClipRect(dc, 0, 0, shown_w, shown_h);
    SetDCBrushColor(dc, RGB(around >> 16 & 255, around >> 8 & 255, around & 255));
    FillRect(dc, &r, GetStockObject(DC_BRUSH));
    RestoreDC(dc, saved);
}

// The dark menu bar. Windows has no public way to colour one: these are the
// messages its theme engine sends to a window.
enum { UAH_BAR = 0x0091, UAH_ITEM = 0x0092 };
typedef struct { HMENU menu; HDC dc; DWORD flags; } UahMenu;
typedef struct {
    DRAWITEMSTRUCT item;
    UahMenu bar;
    int position;
} UahItem;

// 0xRRGGBB, set by bpxapp_menu_colors; Windows' own menus until then.
static int themed;
static COLORREF menu_back, menu_hot, menu_text;

static COLORREF colour_of(uint32_t rgb) { return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }

static void fill(HDC dc, const RECT *r, COLORREF colour) {
    SetDCBrushColor(dc, colour);
    FillRect(dc, r, GetStockObject(DC_BRUSH));
}

static void menu_bar(HWND h, const UahMenu *m) {
    MENUBARINFO info = {sizeof info};
    RECT at, r;
    if (!GetMenuBarInfo(h, OBJID_MENU, 0, &info) || !GetWindowRect(h, &at)) return;
    r = info.rcBar;
    OffsetRect(&r, -at.left, -at.top);
    fill(m->dc, &r, menu_back);
}

static void menu_item(const UahItem *u) {
    wchar_t text[64];
    int n = GetMenuStringW(u->bar.menu, (UINT)u->position, text, 64, MF_BYPOSITION);
    RECT r = u->item.rcItem;
    UINT state = u->item.itemState;
    fill(u->bar.dc, &r, state & (ODS_HOTLIGHT | ODS_SELECTED) ? menu_hot : menu_back);
    SetBkMode(u->bar.dc, TRANSPARENT);
    SetTextColor(u->bar.dc, state & (ODS_GRAYED | ODS_DISABLED) ? RGB(128, 128, 132) : menu_text);
    DrawTextW(u->bar.dc, text, n, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | (state & ODS_NOACCEL ? DT_HIDEPREFIX : 0));
}

// Windows leaves a light line between the menu bar and the client area.
static void menu_edge(HWND h) {
    RECT client, at;
    if (!themed || !GetMenu(h) || !GetClientRect(h, &client) || !GetWindowRect(h, &at)) return;
    MapWindowPoints(h, NULL, (POINT *)&client, 2);
    OffsetRect(&client, -at.left, -at.top);
    client.bottom = client.top;
    client.top -= 1;
    HDC dc = GetWindowDC(h);
    fill(dc, &client, menu_back);
    ReleaseDC(h, dc);
}

// Dark drop-down menus (Windows 10 1903 and later), looked up by ordinal as
// uxtheme does not export these by name.
static void dark_popups(void) {
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    typedef int (WINAPI *Mode)(int);
    typedef void (WINAPI *Flush)(void);
    Mode mode = (Mode)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    Flush flush = (Flush)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (mode) mode(2);  // force dark
    if (flush) flush();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_POINTERDOWN: pointer(w, l, DOWN); return 0;
    case WM_POINTERUPDATE: pointer(w, l, MOVE); return 0;
    case WM_POINTERUP: pointer(w, l, UP); return 0;
    case WM_POINTERCAPTURECHANGED: {
        Event e = event(CANCEL);
        e.id = GET_POINTERID_WPARAM(w);
        push(e);
        return 0;
    }
    case WM_POINTERWHEEL: {
        Event e = event(WHEEL);
        POINT at = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        place(&e, at);
        e.id = GET_POINTERID_WPARAM(w);
        e.wheel = (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
        push(e);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        Event e = event(KEY);
        e.code = (uint32_t)w;
        push(e);
        if (m == WM_SYSKEYDOWN) break;  // Alt+F4 and the menu keys
        return 0;
    }
    case WM_COMMAND: {
        Event e = event(MENU);
        e.code = LOWORD(w);
        push(e);
        return 0;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) resized();
        return 0;
    case WM_DPICHANGED: {
        const RECT *to = (const RECT *)l;
        SetWindowPos(h, NULL, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
        resized();
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT p;
        HDC dc = BeginPaint(h, &p);
        repaint(dc, p.rcPaint);
        EndPaint(h, &p);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT r;
        GetClientRect(h, &r);
        repaint((HDC)w, r);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SETCURSOR:
        if (LOWORD(l) != HTCLIENT) break;
        SetCursor(cursor);
        return TRUE;
    case WM_CLOSE: push(event(CLOSE)); return 0;
    case WM_TIMER: {
        // One pending tick is enough.
        MSG more;
        while (PeekMessageW(&more, window, WM_TIMER, WM_TIMER, PM_REMOVE)) {}
        push(event(TIMER));
        return 0;
    }
    case UAH_BAR:
        if (!themed) break;
        menu_bar(h, (const UahMenu *)l);
        return 1;
    case UAH_ITEM:
        if (!themed) break;
        menu_item((const UahItem *)l);
        return 1;
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        LRESULT done = DefWindowProcW(h, m, w, l);
        menu_edge(h);
        return done;
    }
    case 0x02CC: return 0x00010019;  // pen: no press-and-hold, flicks or tap feedback
    }
    return DefWindowProcW(h, m, w, l);
}

// NUL-terminated UTF-16 of a UTF-8 string; empty, and 0, when it does not fit.
static int widen(const uint8_t *text, size_t n, wchar_t *out, int cap) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)n, out, cap - 1) : 0;
    out[chars] = 0;
    return chars;
}

void bpxapp_cursor(uint32_t shape) {
    cursor = LoadCursorW(NULL, shape == 1 ? (LPCWSTR)IDC_CROSS : (LPCWSTR)IDC_ARROW);
    POINT at;
    RECT r;
    if (window && GetCursorPos(&at) && WindowFromPoint(at) == window && ScreenToClient(window, &at) &&
        GetClientRect(window, &r) && PtInRect(&r, at))
        SetCursor(cursor);
}

uint32_t bpxapp_open(const uint8_t *name, size_t n, uint32_t width, uint32_t height, uint32_t flags) {
    if (window) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    EnableMouseInPointer(TRUE);
    bpxapp_cursor(0);
    widen(name, n, caption, 128);
    WNDCLASSW c = {0};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(NULL);
    c.lpszClassName = L"bpxapp";
    RegisterClassW(&c);
    window = CreateWindowExW(0, L"bpxapp", caption, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, c.hInstance, NULL);
    if (!window) return 0;
    // A dark title bar (attribute 20), looked up so nothing new is linked.
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *Set)(HWND, DWORD, LPCVOID, DWORD);
        Set set = (Set)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
        BOOL dark = TRUE;
        if (set) set(window, 20, &dark, sizeof dark);
    }
    if (width && height) {
        UINT dpi = GetDpiForWindow(window);
        RECT r = {0, 0, MulDiv((int)width, (int)dpi, 96), MulDiv((int)height, (int)dpi, 96)};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        SetWindowPos(window, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    ShowWindow(window, flags & 1 ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    return 1;
}

void bpxapp_next(Event *out) {
    MSG m;
    while (head == tail) {
        if (!window || GetMessageW(&m, NULL, 0, 0) <= 0) {
            *out = event(CLOSE);
            return;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    *out = queue[head++ % QUEUE];
}

void bpxapp_client(uint32_t *w, uint32_t *h, uint32_t *dpi) {
    RECT r = {0};
    GetClientRect(window, &r);
    *w = (uint32_t)r.right, *h = (uint32_t)r.bottom;
    *dpi = GetDpiForWindow(window);
}

void bpxapp_title(const uint8_t *text, size_t n) {
    wchar_t wide[1024];
    widen(text, n, wide, 1024);
    SetWindowTextW(window, wide);
}

// Make `shown` the size of the client area; 0 when there is nothing to draw on.
static int room(void) {
    RECT r;
    if (!GetClientRect(window, &r) || r.right <= 0 || r.bottom <= 0) return 0;
    if (r.right == shown_w && r.bottom == shown_h) return 1;
    size_t count = (size_t)r.right * r.bottom;
    uint32_t *grown = realloc(shown, count * 4);
    if (!grown) return 0;
    shown = grown, shown_w = r.right, shown_h = r.bottom;
    for (size_t i = 0; i < count; i++) shown[i] = around;
    return 1;
}

static void flush(int x0, int y0, int x1, int y1) {
    RECT r = {x0, y0, x1, y1};
    HDC dc = GetDC(window);
    blit(dc, r);
    ReleaseDC(window, dc);
}

// Canvas column x - left shows picture column ox + (x - left) / zoom, counted
// from the client's right edge when mirrored. Zoomed out, 2x2 samples are averaged.
void bpxapp_present(const uint8_t *p, size_t n, uint32_t w, uint32_t h, const View *v, const Rect *area) {
    around = v->background;
    if (n != (size_t)w * h * 4 || !room()) return;
    int left = (int)v->left, top = (int)v->top;
    int right = shown_w - (int)v->right, bottom = shown_h - (int)v->bottom;
    int x0 = area->x0 > left ? area->x0 : left, y0 = area->y0 > top ? area->y0 : top;
    int x1 = area->x1 < right ? area->x1 : right, y1 = area->y1 < bottom ? area->y1 : bottom;
    if (x0 >= x1 || y0 >= y1) return;
    float step = 1 / v->zoom, half = v->zoom < 1 ? step / 2 : 0;
    for (int y = y0; y < y1; y++) {
        float fy = v->oy + (y - top) * step;
        uint32_t *row = shown + (size_t)y * shown_w;
        for (int x = x0; x < x1; x++) {
            int column = v->mirror ? right - 1 - x : x - left;
            float fx = v->ox + column * step;
            uint32_t out = v->background;
            if (fx >= 0 && fy >= 0 && fx < w && fy < h) {
                uint32_t xa = (uint32_t)fx, ya = (uint32_t)fy;
                uint32_t xb = fx + half < w ? (uint32_t)(fx + half) : xa;
                uint32_t yb = fy + half < h ? (uint32_t)(fy + half) : ya;
                const uint8_t *a = p + ((size_t)ya * w + xa) * 4, *b = p + ((size_t)ya * w + xb) * 4;
                const uint8_t *c = p + ((size_t)yb * w + xa) * 4, *d = p + ((size_t)yb * w + xb) * 4;
                out = (uint32_t)((a[0] + b[0] + c[0] + d[0]) / 4) << 16 | (uint32_t)((a[1] + b[1] + c[1] + d[1]) / 4) << 8 |
                      (uint32_t)((a[2] + b[2] + c[2] + d[2]) / 4);
            }
            row[x] = out;
        }
    }
    flush(x0, y0, x1, y1);
}

void bpxapp_blit(const uint8_t *p, size_t n, uint32_t w, uint32_t h, uint32_t x, uint32_t y) {
    if (n != (size_t)w * h * 4 || !room() || x >= (uint32_t)shown_w || y >= (uint32_t)shown_h) return;
    int across = (int)w < shown_w - (int)x ? (int)w : shown_w - (int)x;
    int down = (int)h < shown_h - (int)y ? (int)h : shown_h - (int)y;
    for (int row = 0; row < down; row++) {
        const uint8_t *from = p + (size_t)row * w * 4;
        uint32_t *to = shown + (size_t)(y + row) * shown_w + x;
        for (int i = 0; i < across; i++, from += 4) to[i] = (uint32_t)from[0] << 16 | (uint32_t)from[1] << 8 | from[2];
    }
    flush((int)x, (int)y, (int)x + across, (int)y + down);
}

void bpxapp_strip(const uint8_t *p, size_t n, uint32_t w, uint32_t h) { bpxapp_blit(p, n, w, h, 0, 0); }

void bpxapp_timer(uint32_t ms) {
    if (ms) SetTimer(window, 1, ms, NULL);
    else KillTimer(window, 1);
}

void bpxapp_menu_colors(uint32_t back, uint32_t hot, uint32_t text) {
    menu_back = colour_of(back);
    menu_hot = colour_of(hot);
    menu_text = colour_of(text);
    themed = 1;
    // Drop-downs follow the bar: dark ones for a dark bar.
    if (((back >> 16 & 255) + (back >> 8 & 255) + (back & 255)) < 384) dark_popups();
    if (window) {
        DrawMenuBar(window);
        RedrawWindow(window, NULL, NULL, RDW_FRAME | RDW_INVALIDATE);
    }
}

static HMENU menu;  // the last one started

void bpxapp_submenu(const uint8_t *label, size_t n) {
    wchar_t wide[256];
    widen(label, n, wide, 256);
    HMENU bar = GetMenu(window), fresh = bar ? NULL : CreateMenu();
    menu = CreatePopupMenu();
    AppendMenuW(fresh ? fresh : bar, MF_POPUP, (UINT_PTR)menu, wide);
    if (fresh) {  // the bar takes a row of the client area: give it back
        RECT before, after, frame;
        GetClientRect(window, &before);
        SetMenu(window, fresh);
        GetClientRect(window, &after);
        GetWindowRect(window, &frame);
        if (!IsZoomed(window))
            SetWindowPos(window, NULL, 0, 0, frame.right - frame.left,
                         frame.bottom - frame.top + before.bottom - after.bottom, SWP_NOMOVE | SWP_NOZORDER);
    }
    DrawMenuBar(window);
}

void bpxapp_item(uint32_t id, const uint8_t *label, size_t n) {
    wchar_t wide[256];
    widen(label, n, wide, 256);
    AppendMenuW(menu, id ? MF_STRING : MF_SEPARATOR, id, wide);
}

void bpxapp_check(uint32_t id, uint32_t on) { CheckMenuItem(GetMenu(window), id, on ? MF_CHECKED : MF_UNCHECKED); }

uint32_t bpxapp_ask(const uint8_t *text, size_t n) {
    wchar_t wide[1024];
    widen(text, n, wide, 1024);
    int got = MessageBoxW(window, wide, caption, MB_YESNOCANCEL | MB_ICONWARNING);
    return got == IDYES ? 1 : got == IDNO ? 2 : 0;
}

void bpxapp_message(const uint8_t *text, size_t n) {
    wchar_t wide[1024];
    widen(text, n, wide, 1024);
    MessageBoxW(window, wide, caption, MB_OK | MB_ICONINFORMATION);
}

uint32_t bpxapp_pick(uint32_t save, const uint8_t *filter, size_t n, uint8_t *out, size_t cap) {
    wchar_t kinds[512], extension[16] = L"", path[MAX_PATH] = L"";
    int chars = widen(filter, n, kinds, 511);
    kinds[chars + 1] = 0;  // the list ends with two
    for (int i = 0; i < chars; i++)
        if (kinds[i] == L'|') kinds[i] = 0;
    const wchar_t *first = kinds + lstrlenW(kinds) + 1;
    if (first < kinds + chars && first[0] == L'*' && first[1] == L'.') {
        int len = 0;
        for (first += 2; first[len] && first[len] != L';' && first[len] != L'*' && len < 15; len++) extension[len] = first[len];
        extension[len] = 0;
    }
    OPENFILENAMEW o = {0};
    o.lStructSize = sizeof o;
    o.hwndOwner = window;
    o.lpstrFilter = kinds;
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = extension[0] ? extension : NULL;
    o.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o))) return 0;
    int got = WideCharToMultiByte(CP_UTF8, 0, path, -1, (char *)out, (int)cap, NULL, NULL);
    return got > 0 ? (uint32_t)got - 1 : 0;
}

// Written and flushed beside the file, then renamed over it.
uint32_t bpxapp_file_write(const uint8_t *path, size_t n, const uint8_t *data, size_t size) {
    wchar_t to[MAX_PATH], part[MAX_PATH + 8];
    if (!widen(path, n, to, MAX_PATH) || size > 0xFFFFFFFFu) return 0;
    lstrcpyW(part, to);
    lstrcatW(part, L".part");
    HANDLE file = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD done = 0;
    BOOL ok = WriteFile(file, data, (DWORD)size, &done, NULL) && done == size && FlushFileBuffers(file);
    ok = CloseHandle(file) && ok;
    ok = ok && MoveFileExW(part, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(part);
    return ok != 0;
}

// For programs linked with /SUBSYSTEM:WINDOWS (no console): run their main.
int main(int argc, char **argv);
int WINAPI WinMain(HINSTANCE h, HINSTANCE previous, LPSTR line, int show) { return main(__argc, __argv); }
