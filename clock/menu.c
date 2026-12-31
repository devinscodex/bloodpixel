// The clock's Windows parts: its menu, style folder and date strip.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static wchar_t presets[MAX_PATH], favorites[MAX_PATH], current[MAX_PATH], chosen[MAX_PATH];
static wchar_t liked[256][MAX_PATH];

enum { QUIT = 1, TOGGLE_SECONDS = 3, TOGGLE_DATE = 4, STYLE = 5, TOGGLE_TOP = 6, FAVOURITE = 7, TOGGLE_WEATHER = 8, PICK = 10000, ROWS = 25 };

void agenda_init(const wchar_t *beside);
void agenda_menu(HMENU top);
int agenda_choose(uint32_t choice);
void weather_init(const wchar_t *beside);
void weather_text(wchar_t *out, int n);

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

// favorites.txt: one face name a line.
static int load_favorites(void) {
    FILE *file = _wfopen(favorites, L"r, ccs=UTF-8");
    if (!file) return 0;
    int n = 0;
    while (n < 256 && fgetws(liked[n], MAX_PATH, file)) {
        liked[n][wcscspn(liked[n], L"\r\n")] = 0;
        if (liked[n][0]) n++;
    }
    fclose(file);
    return n;
}

static int find_favorite(int n, const wchar_t *name) {
    for (int i = 0; i < n; i++)
        if (!lstrcmpiW(liked[i], name)) return i;
    return -1;
}

static void toggle_favorite(void) {
    int n = load_favorites(), at = find_favorite(n, current);
    FILE *file = _wfopen(favorites, L"w, ccs=UTF-8");
    if (!file) return;
    for (int i = 0; i < n; i++)
        if (i != at) fwprintf(file, L"%ls\n", liked[i]);
    if (at < 0) fwprintf(file, L"%ls\n", current);
    fclose(file);
}

// Favorites first, then the rest; long lists wrap into columns, and very long
// ones (a whole ClocX folder) go into lettered groups.
static HMENU face_menu(wchar_t (*list)[MAX_PATH], uint32_t count, int likes) {
    HMENU faces = CreatePopupMenu();
    uint32_t row = 0, rest = 0;
    for (uint32_t i = 0; i < count; i++)
        if (find_favorite(likes, list[i]) >= 0) {
            AppendMenuW(faces, MF_STRING | (lstrcmpiW(list[i], current) ? 0 : MF_CHECKED), PICK + i, list[i]);
            row++;
        } else rest++;
    if (row && rest) AppendMenuW(faces, MF_SEPARATOR, 0, NULL), row++;
    HMENU group = NULL;
    uint32_t in_group = 0, first = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (find_favorite(likes, list[i]) >= 0) continue;
        UINT flags = MF_STRING | (lstrcmpiW(list[i], current) ? 0 : MF_CHECKED);
        if (rest <= 3 * ROWS) {
            if (row >= ROWS) flags |= MF_MENUBARBREAK, row = 0;
            AppendMenuW(faces, flags, PICK + i, list[i]);
            row++;
            continue;
        }
        if (!group) group = CreatePopupMenu(), first = i, in_group = 0;
        AppendMenuW(group, flags, PICK + i, list[i]);
        uint32_t next = i + 1;
        while (next < count && find_favorite(likes, list[next]) >= 0) next++;
        if (++in_group == ROWS || next == count) {
            wchar_t label[64];
            wsprintfW(label, L"%.24s - %.24s", list[first], list[i]);
            AppendMenuW(faces, MF_POPUP, (UINT_PTR)group, label);
            group = NULL;
        }
    }
    return faces;
}

uint32_t clock_menu(uint64_t owner, uint32_t flags, const uint8_t *name, size_t n) {
    HWND h = (HWND)(uintptr_t)owner;
    uint32_t result = 0, count = 0;
    wide(current, name, n);
    wchar_t (*list)[MAX_PATH] = list_styles(&count);
    int likes = load_favorites();
    HMENU top = CreatePopupMenu();
    if (count) AppendMenuW(top, MF_POPUP, (UINT_PTR)face_menu(list, count, likes), L"Faces");
    AppendMenuW(top, MF_STRING | (find_favorite(likes, current) >= 0 ? MF_CHECKED : 0), FAVOURITE, L"Favorite this face");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    agenda_menu(top);
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING | (flags & 1 ? MF_CHECKED : 0), TOGGLE_SECONDS, L"Show seconds");
    AppendMenuW(top, MF_STRING | (flags & 2 ? MF_CHECKED : 0), TOGGLE_DATE, L"Show date");
    AppendMenuW(top, MF_STRING | (flags & 8 ? MF_CHECKED : 0), TOGGLE_WEATHER, L"Show weather");
    AppendMenuW(top, MF_STRING | (flags & 4 ? MF_CHECKED : 0), TOGGLE_TOP, L"Always on top");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING, QUIT, L"Quit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);  // so the menu closes on an outside click
    uint32_t choice = (uint32_t)TrackPopupMenu(top, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    DestroyMenu(top);
    if (agenda_choose(choice)) {
    } else if (choice >= PICK) {
        if (choice - PICK < count) {
            lstrcpyW(chosen, list[choice - PICK]);
            result = STYLE;
        }
    } else if (choice == FAVOURITE) {
        toggle_favorite();
    } else {
        result = choice;
    }
    free(list);
    return result;
}

void clock_paths(const uint8_t *styles_dir, size_t a, const uint8_t *favorites_file, size_t b) {
    wide(presets, styles_dir, a);
    wide(favorites, favorites_file, b);
    agenda_init(favorites);
    weather_init(favorites);
}

// The first face by name, as UTF-8; 0 when the folder has none.
uint32_t clock_first(uint8_t *out, size_t n) {
    uint32_t count = 0;
    wchar_t (*list)[MAX_PATH] = list_styles(&count);
    int bytes = count ? WideCharToMultiByte(CP_UTF8, 0, list[0], -1, (char *)out, (int)n, NULL, NULL) : 0;
    free(list);
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

// The style picked in the menu, as UTF-8.
uint32_t clock_chosen(uint8_t *out, size_t n) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, chosen, -1, (char *)out, (int)n, NULL, NULL);
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

// The date and weather in the system font, light on a dark strip, from row
// `top` down, one line each.
void clock_strip(uint8_t *p, size_t n, uint32_t w, uint32_t top, uint32_t lines) {
    size_t row = (size_t)w * 4;
    if (!row || n / row <= top) return;
    uint32_t h = (uint32_t)(n / row) - top, count = (lines & 1) + (lines >> 1 & 1);
    if (!count) return;
    wchar_t text[2][96];
    uint32_t at = 0;
    if (lines & 1) {
        if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, NULL, L"ddd d MMM yyyy", text[at], 96, NULL)) text[at][0] = 0;
        at++;
    }
    if (lines & 2) weather_text(text[at], 96);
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
        for (uint32_t i = 0; i < count; i++) {
            RECT r = {2, (LONG)(h * i / count), (LONG)w - 2, (LONG)(h * (i + 1) / count)};
            DrawTextW(dc, text[i], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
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
