// The clock's Windows parts: its menu, style folder and date strip.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static wchar_t presets[MAX_PATH], favorites[MAX_PATH], current[MAX_PATH], chosen[MAX_PATH];

enum { QUIT = 1, TOGGLE_SECONDS = 3, TOGGLE_DATE = 4, STYLE = 5, TOGGLE_TOP = 6, ZOOM = 1000, PICK = 10000, FAVORITE = 20000, GROUP = 30 };

void agenda_init(const wchar_t *beside);
void agenda_menu(HMENU top);
int agenda_choose(uint32_t choice);

static void wide(wchar_t *out, const uint8_t *text, size_t n) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)n, out, MAX_PATH - 1) : 0;
    out[chars] = 0;
}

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

uint32_t clock_menu(uint64_t owner, uint32_t zoom, uint32_t flags, const uint8_t *name, size_t n) {
    HWND h = (HWND)(uintptr_t)owner;
    uint32_t result = 0;
    wide(current, name, n);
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
    AppendMenuW(top, MF_STRING | (flags & 4 ? MF_CHECKED : 0), TOGGLE_TOP, L"Always on top");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    agenda_menu(top);
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING, QUIT, L"Quit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);  // so the menu closes on an outside click
    uint32_t choice = (uint32_t)TrackPopupMenu(top, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    if (!count || !GetMenuItemCount(liked)) DestroyMenu(liked);  // not attached to top
    DestroyMenu(top);
    if (agenda_choose(choice)) {
    } else if (choice >= PICK) {
        uint32_t i = choice >= FAVORITE ? choice - FAVORITE : choice - PICK;
        if (i < count) {
            lstrcpyW(chosen, list[i]);
            result = STYLE;
        }
    } else if (choice) {
        result = choice;
    }
    free(list);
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
