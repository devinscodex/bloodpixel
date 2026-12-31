// The clock's Windows parts: its menu, style folder and date strip.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

// Shared with the face picker.
wchar_t presets[MAX_PATH], favorites[MAX_PATH], current[MAX_PATH], chosen[MAX_PATH];

enum { QUIT = 1, TOGGLE_SECONDS = 3, TOGGLE_DATE = 4, STYLE = 5, TOGGLE_TOP = 6, FACES = 7, RESIZE = 1000 };

void agenda_init(const wchar_t *beside);
void agenda_menu(HMENU top);
int agenda_choose(uint32_t choice);
void faces_open(HWND owner);
void theme_begin(HWND owner, HMENU menu);
void theme_end(HWND owner);

static void wide(wchar_t *out, const uint8_t *text, size_t n) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)n, out, MAX_PATH - 1) : 0;
    out[chars] = 0;
}

uint32_t clock_menu(uint64_t owner, uint32_t size, uint32_t flags, const uint8_t *name, size_t n) {
    HWND h = (HWND)(uintptr_t)owner;
    uint32_t result = 0;
    wide(current, name, n);
    static const uint32_t choices[] = {120, 160, 200, 260, 320, 400, 500, 640};
    HMENU top = CreatePopupMenu(), sizes = CreatePopupMenu();
    for (int i = 0; i < 8; i++) {
        wchar_t text[32];
        wsprintfW(text, L"%u pixels", choices[i]);
        AppendMenuW(sizes, MF_STRING | (choices[i] == size ? MF_CHECKED : 0), RESIZE + choices[i], text);
    }
    AppendMenuW(sizes, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sizes, MF_STRING | MF_GRAYED, 0, L"Or scroll over the clock");
    AppendMenuW(top, MF_STRING, FACES, L"Choose face...");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)sizes, L"Size");
    AppendMenuW(top, MF_STRING | (flags & 1 ? MF_CHECKED : 0), TOGGLE_SECONDS, L"Show seconds");
    AppendMenuW(top, MF_STRING | (flags & 2 ? MF_CHECKED : 0), TOGGLE_DATE, L"Show date");
    AppendMenuW(top, MF_STRING | (flags & 4 ? MF_CHECKED : 0), TOGGLE_TOP, L"Always on top");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    agenda_menu(top);
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING, QUIT, L"Quit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);  // so the menu closes on an outside click
    theme_begin(h, top);
    uint32_t choice = (uint32_t)TrackPopupMenu(top, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    theme_end(h);
    DestroyMenu(top);
    if (choice == FACES) faces_open(h);
    else if (!agenda_choose(choice)) result = choice;
    return result;
}

void clock_paths(const uint8_t *styles_dir, size_t a, const uint8_t *favorites_file, size_t b) {
    wide(presets, styles_dir, a);
    wide(favorites, favorites_file, b);
    agenda_init(favorites);
}

// The style picked in the menu, as UTF-8.
uint32_t clock_chosen(uint8_t *out, size_t n) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, chosen, -1, (char *)out, (int)n, NULL, NULL);
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

// Today's date in the system font, light on a dark strip, from row `top` down.
void clock_date(uint8_t *p, size_t n, uint32_t w, uint32_t top) {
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

void clock_fail(void) {
    MessageBoxW(NULL, L"The clock could not start. Is ClocX installed, or did you pass a styles folder?", L"bpx", MB_OK);
}
