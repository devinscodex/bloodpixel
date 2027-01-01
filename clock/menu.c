// The clock's Windows parts: its menu, style folder and date strip.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#include "palette.h"

// Shared with the face picker.
wchar_t presets[MAX_PATH], favorites[MAX_PATH];
static wchar_t chosen[MAX_PATH];  // the theme picked in the menu

enum { QUIT = 1, TOGGLE_SECONDS = 3, TOGGLE_DATE = 4, TOGGLE_TOP = 6, FACES = 7, EDIT_THEME = 8, THEME = 9, FOLDER = 10, TOGGLE_WEATHER = 11, TOGGLE_LOCK = 12, STARTUP = 13, PLACE = 44, PICK_THEME = 60, NUMERALS = 80, RESIZE = 1000,
       LIVE = 90, FILLS = 94, DRAINS = 95,
       TOGGLE_DIALS = 14, WATCH_TOGGLE = 15, WATCH_RESET = 16, TIMER_CANCEL = 17, TIMER_CUSTOM = 18, MY_PC = 20, TIMER = 10000 };
enum { THEMES = 16 };
extern wchar_t theme_name[64];


void weather_init(const wchar_t *beside);
void weather_text(wchar_t *out, int n);
void agenda_init(const wchar_t *beside);
void agenda_menu(HMENU top, HMENU options);
int agenda_choose(uint32_t choice);
void agenda_ask_timer(HWND clock);
void clock_tick(void);
void faces_open(HWND owner, const wchar_t *name);
void theme_begin(HWND owner, HMENU menu);
void theme_end(HWND owner);

static void wide(wchar_t *out, const uint8_t *text, size_t n) {
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)n, out, MAX_PATH - 1) : 0;
    out[chars] = 0;
}

// The themes folder, beside the favorites file.
static void theme_folder(wchar_t out[MAX_PATH]) {
    lstrcpynW(out, favorites, MAX_PATH - 80);
    wchar_t *slash = wcsrchr(out, L'/');
    if (slash) slash[1] = 0;
    lstrcatW(out, L"themes");
}

// Blood, Forest and each file in the folder; returns how many.
static int list_themes(wchar_t names[THEMES][64]) {
    lstrcpyW(names[0], L"Blood");
    lstrcpyW(names[1], L"Forest");
    int n = 2;
    wchar_t pattern[MAX_PATH];
    theme_folder(pattern);
    lstrcatW(pattern, L"/*.theme");
    WIN32_FIND_DATAW f;
    HANDLE find = FindFirstFileW(pattern, &f);
    if (find == INVALID_HANDLE_VALUE) return n;
    do {
        wchar_t *dot = wcsrchr(f.cFileName, L'.');
        if (dot) *dot = 0;
        if (n < THEMES && lstrlenW(f.cFileName) < 64 && lstrcmpiW(f.cFileName, L"Blood") && lstrcmpiW(f.cFileName, L"Forest"))
            lstrcpyW(names[n++], f.cFileName);
    } while (FindNextFileW(find, &f));
    FindClose(find);
    return n;
}

// Open the current theme's file in Notepad, writing it first if need be. The
// colours are read again whenever the menu opens.
static void edit_theme(void) {
    wchar_t file[MAX_PATH], command[MAX_PATH + 16];
    theme_folder(file);
    CreateDirectoryW(file, NULL);
    wsprintfW(file + lstrlenW(file), L"/%s.theme", theme_name);
    HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char text[256];
        int len = wsprintfA(text, "; Colours as #RRGGBB. Save, then right-click the clock.\r\n"
                            "back=#%06X\r\ncard=#%06X\r\naccent=#%06X\r\ntext=#%06X\r\nmuted=#%06X\r\n",
                            shade(INK_BACK), shade(INK_CARD), shade(INK_ACCENT), shade(INK_TEXT), shade(INK_MUTED));
        DWORD put;
        WriteFile(f, text, (DWORD)len, &put, NULL);
        CloseHandle(f);
    }
    wsprintfW(command, L"notepad.exe \"%s\"", file);
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION process;
    if (CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &start, &process))
        CloseHandle(process.hThread), CloseHandle(process.hProcess);
}

// "Start with Windows" is a value under the user's Run key naming this program.
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_NAME L"BloodClock"

static void own_command(wchar_t out[MAX_PATH + 2]) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) exe[0] = 0;
    wsprintfW(out, L"\"%s\"", exe);
}

static int starts_with_windows(void) {
    wchar_t mine[MAX_PATH + 2], set[MAX_PATH + 2];
    DWORD bytes = sizeof set;
    own_command(mine);
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, RRF_RT_REG_SZ, NULL, set, &bytes) == ERROR_SUCCESS
        && !lstrcmpiW(set, mine);
}

static void toggle_startup(void) {
    if (starts_with_windows()) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME);
        return;
    }
    wchar_t mine[MAX_PATH + 2];
    own_command(mine);
    RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, REG_SZ, mine, (DWORD)(lstrlenW(mine) + 1) * sizeof *mine);
}

// One clock per settings folder: 0 when one already runs, which comes forward.
uint32_t clock_single(void) {
    wchar_t name[MAX_PATH + 16];
    wsprintfW(name, L"BloodClock %s", favorites);
    for (wchar_t *c = name; *c; c++)
        if (*c == L'\\') *c = L'/';  // not allowed in the name of a mutex
    CreateMutexW(NULL, FALSE, name);  // held until the program ends
    if (GetLastError() != ERROR_ALREADY_EXISTS) return 1;
    HWND other = FindWindowW(L"bpx", NULL);
    if (other) SetForegroundWindow(other), BringWindowToTop(other);
    return 0;
}

uint32_t clock_has_faces(const uint8_t *folder, size_t n) {
    wchar_t pattern[MAX_PATH + 8];
    wide(pattern, folder, n);
    lstrcatW(pattern, L"/*.png");
    WIN32_FIND_DATAW f;
    HANDLE find = FindFirstFileW(pattern, &f);
    if (find == INVALID_HANDLE_VALUE) return 0;
    FindClose(find);
    return 1;
}

// bloodpc.exe in the clock's own folder; 0 when it is not there.
static int my_pc(wchar_t out[MAX_PATH]) {
    DWORD n = GetModuleFileNameW(NULL, out, MAX_PATH);
    wchar_t *slash = n && n < MAX_PATH ? wcsrchr(out, L'\\') : NULL;
    if (!slash || slash - out + 13 >= MAX_PATH) return 0;
    lstrcpyW(slash + 1, L"bloodpc.exe");
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static void open_my_pc(void) {
    wchar_t exe[MAX_PATH];
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION process;
    if (my_pc(exe) && CreateProcessW(exe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &start, &process))
        CloseHandle(process.hThread), CloseHandle(process.hProcess);
}

// The clock's loop stands still while the menu is open: alarms need a timer.
static void CALLBACK tick_in_menu(HWND h, UINT m, UINT_PTR id, DWORD ms) {
    (void)h, (void)m, (void)id, (void)ms;
    clock_tick();
}

// The face window, for a clock showing the face `name`.
void clock_faces(uint64_t owner, const uint8_t *name, size_t n) {
    wchar_t style[MAX_PATH];
    wide(style, name, n);
    faces_open((HWND)(uintptr_t)owner, style);
}

uint32_t clock_menu(uint64_t owner, uint32_t size, uint32_t flags, const uint8_t *name, size_t n) {
    HWND h = (HWND)(uintptr_t)owner;
    uint32_t result = 0;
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
    static wchar_t themes[THEMES][64];
    int themed = list_themes(themes);
    HMENU looks = CreatePopupMenu();
    for (int i = 0; i < themed; i++) AppendMenuW(looks, MF_STRING | (lstrcmpiW(themes[i], theme_name) ? 0 : MF_CHECKED), PICK_THEME + i, themes[i]);
    AppendMenuW(looks, MF_SEPARATOR, 0, NULL);
    AppendMenuW(looks, MF_STRING, EDIT_THEME, L"Edit this theme...");
    AppendMenuW(looks, MF_STRING, FOLDER, L"Open clock folder");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)looks, L"Theme");
    HMENU show = CreatePopupMenu(), options = CreatePopupMenu();
    AppendMenuW(show, MF_STRING | (flags & 1 ? MF_CHECKED : 0), TOGGLE_SECONDS, L"Seconds");
    AppendMenuW(show, MF_STRING | (flags & 2 ? MF_CHECKED : 0), TOGGLE_DATE, L"Date");
    AppendMenuW(show, MF_STRING | (flags & 8 ? MF_CHECKED : 0), TOGGLE_WEATHER, L"Weather");
    AppendMenuW(show, MF_STRING, PLACE, L"Weather location...");
    // In the order of the sets in numerals.blood.
    static const wchar_t *const sets[] = {L"As painted", L"None", L"1-12", L"Roman", L"Runes", L"Cistercian", L"Pentadic", L"Kanji"};
    HMENU numerals = CreatePopupMenu();
    int swap = flags & 32, set = swap ? (int)(flags >> 8 & 15) : 0;
    for (int i = 0; i < 8; i++)
        AppendMenuW(numerals, MF_STRING | (i == set ? MF_CHECKED : 0) | (i && !swap ? MF_GRAYED : 0), NUMERALS + i, sets[i]);
    if (!swap) {
        AppendMenuW(numerals, MF_SEPARATOR, 0, NULL);
        AppendMenuW(numerals, MF_STRING | MF_GRAYED, 0, L"Part of this face's picture");
    }
    AppendMenuW(show, MF_POPUP, (UINT_PTR)numerals, L"Numerals");
    AppendMenuW(show, MF_STRING | (flags & 64 ? MF_CHECKED : 0), TOGGLE_DIALS, L"Chronograph dials");
    // In the order of the effects in live.blood.
    static const wchar_t *const effects[] = {L"None", L"Blood fill", L"Hourglass", L"Clockwork"};
    HMENU live = CreatePopupMenu();
    int effect = (int)(flags >> 14 & 3);
    for (int i = 0; i < 4; i++) AppendMenuW(live, MF_STRING | (i == effect ? MF_CHECKED : 0), LIVE + i, effects[i]);
    AppendMenuW(live, MF_SEPARATOR, 0, NULL);
    AppendMenuW(live, MF_STRING | (effect == 1 && !(flags & 65536) ? MF_CHECKED : 0), FILLS, L"Blood fills with the day");
    AppendMenuW(live, MF_STRING | (effect == 1 && flags & 65536 ? MF_CHECKED : 0), DRAINS, L"Blood drains with the day");
    AppendMenuW(show, MF_POPUP, (UINT_PTR)live, L"Live effect");
    HMENU timing = CreatePopupMenu();
    AppendMenuW(timing, MF_STRING, WATCH_TOGGLE, flags & 128 ? L"Pause stopwatch" : L"Start stopwatch");
    AppendMenuW(timing, MF_STRING | (flags & 8192 ? 0 : MF_GRAYED), WATCH_RESET, L"Reset stopwatch");
    AppendMenuW(timing, MF_SEPARATOR, 0, NULL);
    static const int presets_of[] = {1, 5, 10, 25};
    for (int i = 0; i < 4; i++) {
        wchar_t text[32];
        wsprintfW(text, L"Timer: %d minute%s", presets_of[i], presets_of[i] > 1 ? L"s" : L"");
        AppendMenuW(timing, MF_STRING, TIMER + presets_of[i], text);
    }
    AppendMenuW(timing, MF_STRING, TIMER_CUSTOM, L"Timer: Custom...");
    AppendMenuW(timing, MF_STRING | (flags & 4096 ? 0 : MF_GRAYED), TIMER_CANCEL, L"Cancel timer");
    AppendMenuW(options, MF_STRING | (flags & 4 ? MF_CHECKED : 0), TOGGLE_TOP, L"Always on top");
    AppendMenuW(options, MF_STRING | (flags & 16 ? MF_CHECKED : 0), TOGGLE_LOCK, L"Lock position and size");
    AppendMenuW(options, MF_STRING | (starts_with_windows() ? MF_CHECKED : 0), STARTUP, L"Start with Windows");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)show, L"Show");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)timing, L"Stopwatch && timer");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    agenda_menu(top, options);
    wchar_t pc[MAX_PATH];
    AppendMenuW(top, MF_STRING | (my_pc(pc) ? 0 : MF_GRAYED), MY_PC, L"My PC...");
    AppendMenuW(top, MF_POPUP, (UINT_PTR)options, L"Options");
    AppendMenuW(top, MF_SEPARATOR, 0, NULL);
    AppendMenuW(top, MF_STRING, QUIT, L"Quit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);  // so the menu closes on an outside click
    theme_begin(h, top);
    UINT_PTR ticking = SetTimer(NULL, 0, 1000, tick_in_menu);
    uint32_t choice = (uint32_t)TrackPopupMenu(top, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    KillTimer(NULL, ticking);
    theme_end(h);
    DestroyMenu(top);
    if (choice == STARTUP) toggle_startup();
    else if (choice == TIMER_CUSTOM) agenda_ask_timer(h);
    else if (choice == FACES) clock_faces(owner, name, n);
    else if (choice == MY_PC) open_my_pc();
    else if (choice == EDIT_THEME) edit_theme();
    else if (choice == FOLDER) {
        wchar_t command[MAX_PATH + 32];
        theme_folder(command);
        wchar_t *end = wcsrchr(command, L'/');
        if (end) *end = 0;
        for (wchar_t *c = command; *c; c++)
            if (*c == L'/') *c = L'\\';
        wchar_t line[MAX_PATH + 48];
        wsprintfW(line, L"explorer.exe \"%s\"", command);
        STARTUPINFOW start = {sizeof start};
        PROCESS_INFORMATION process;
        if (CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &start, &process))
            CloseHandle(process.hThread), CloseHandle(process.hProcess);
    } else if (choice >= PICK_THEME && choice < PICK_THEME + THEMES) {
        lstrcpyW(chosen, themes[choice - PICK_THEME]);
        result = THEME;
    } else if (!agenda_choose(choice)) result = choice;
    return result;
}

uint64_t clock_now(void) {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 10000u;
}

void clock_paths(const uint8_t *styles_dir, size_t a, const uint8_t *favorites_file, size_t b) {
    wide(presets, styles_dir, a);
    wide(favorites, favorites_file, b);
    agenda_init(favorites);
    weather_init(favorites);
}

// The theme picked in the menu, as UTF-8.
uint32_t clock_chosen(uint8_t *out, size_t n) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, chosen, -1, (char *)out, (int)n, NULL, NULL);
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

// The 1-12, Roman and kanji numerals (sets 2, 3 and 7 in numerals.blood) in a
// Windows font at the size shown, white on the clear `w` pixel square `p`, their
// middles `radius` from (`cx`, `cy`).
void clock_glyphs(uint8_t *p, size_t n, uint32_t w, uint32_t set, float cx, float cy, float radius) {
    static const wchar_t *const arabic[] = {L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10", L"11", L"12"};
    static const wchar_t *const roman[] = {L"I", L"II", L"III", L"IIII", L"V", L"VI", L"VII", L"VIII", L"IX", L"X", L"XI", L"XII"};
    static const wchar_t *const kanji[] = {L"\x4E00", L"\x4E8C", L"\x4E09", L"\x56DB", L"\x4E94", L"\x516D", L"\x4E03", L"\x516B", L"\x4E5D", L"\x5341", L"\x5341\x4E00", L"\x5341\x4E8C"};
    if (!w || n < (size_t)w * w * 4) return;
    const wchar_t *const *text = set == 3 ? roman : set == 7 ? kanji : arabic;
    const wchar_t *face = set == 3 ? L"Times New Roman" : set == 7 ? L"Yu Gothic" : L"Segoe UI";
    double em = w * (set == 3 ? 0.086 : set == 7 ? 0.095 : 0.105);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)w;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    uint8_t *mask;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP b = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&mask, NULL, 0);
    if (b) {
        HGDIOBJ old = SelectObject(dc, b);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SetTextAlign(dc, TA_CENTER | TA_BASELINE);
        for (int hour = 1; hour <= 12; hour++) {
            const wchar_t *s = text[hour - 1];
            // Two kanji side by side are smaller, to stay in their place.
            int size = (int)(em * (set == 7 && hour > 10 ? 0.8 : 1) + 0.5);
            HFONT font = CreateFontW(-size, 0, 0, 0, set == 2 ? FW_SEMIBOLD : FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                                     OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
            HGDIOBJ was = SelectObject(dc, font);
            // The middle of the ink, from a letter of the full height.
            GLYPHMETRICS m;
            MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
            if (GetGlyphOutlineW(dc, set == 3 ? L'X' : set == 7 ? 0x7530 : L'0', GGO_METRICS, &m, 0, NULL, &same) == GDI_ERROR)
                m.gmptGlyphOrigin.y = size * 7 / 10, m.gmBlackBoxY = size * 7 / 10;
            double angle = hour * 3.14159265358979 / 6;
            double x = cx + sin(angle) * radius, y = cy - cos(angle) * radius;
            double middle = m.gmptGlyphOrigin.y - m.gmBlackBoxY / 2.0;
            TextOutW(dc, (int)(x + 0.5), (int)(y + middle + 0.5), s, lstrlenW(s));
            SelectObject(dc, was);
            DeleteObject(font);
        }
        GdiFlush();
        for (size_t i = 0; i < (size_t)w * w * 4; i += 4)
            p[i] = p[i + 1] = p[i + 2] = p[i + 3] = mask[i + 1];
        SelectObject(dc, old);
        DeleteObject(b);
    }
    DeleteDC(dc);
}

// How much of the pixel centred on (x, y) lies in the rounded box.
static double inside(double x, double y, double left, double top, double right, double bottom, double radius) {
    double dx = fmax(fmax(left + radius - x, x - (right - radius)), 0);
    double dy = fmax(fmax(top + radius - y, y - (bottom - radius)), 0);
    double cover = radius + 0.5 - sqrt(dx * dx + dy * dy);
    cover = fmin(cover, fmin(x - left, right - x) + 0.5);
    cover = fmin(cover, fmin(y - top, bottom - y) + 0.5);
    return fmax(0, fmin(1, cover));
}

static HFONT strip_font(int size) {
    return CreateFontW(-size, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
}

// The date and weather on a rounded plate in the theme's colours, from row
// `top` down, one line each, in letters that fit the line and the width.
void clock_strip(uint8_t *p, size_t n, uint32_t w, uint32_t top, uint32_t lines) {
    size_t row = (size_t)w * 4;
    uint32_t count = (lines & 1) + (lines >> 1 & 1);
    if (!row || n / row <= top || !count) return;
    uint32_t h = (uint32_t)(n / row) - top;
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
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        int each = (int)(h / count), pad = each / 2, size = each * 5 / 8, widest = 0;
        for (uint32_t i = 0; i < count; i++) {
            int fit = size;
            HFONT font = strip_font(fit);
            HGDIOBJ was = SelectObject(dc, font);
            SIZE s = {0};
            GetTextExtentPoint32W(dc, text[i], lstrlenW(text[i]), &s);
            int room = (int)w - pad - 4;
            if (s.cx > room && room > 0) {  // a long report: smaller letters
                fit = size * room / s.cx;
                SelectObject(dc, was);
                DeleteObject(font);
                font = strip_font(fit);
                SelectObject(dc, font);
                GetTextExtentPoint32W(dc, text[i], lstrlenW(text[i]), &s);
            }
            if (s.cx > widest) widest = s.cx;
            RECT r = {2, (LONG)(each * i), (LONG)w - 2, (LONG)(each * (i + 1))};
            DrawTextW(dc, text[i], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, was);
            DeleteObject(font);
        }
        GdiFlush();
        double wide_by = fmin(widest + pad * 2, w), left = (w - wide_by) / 2, radius = fmin(each * 0.45, h / 2.0 - 1);
        double edge = fmax(1, each / 20.0);
        uint32_t card = shade(INK_CARD), rim = shade(INK_ACCENT), ink = shade(INK_TEXT);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                size_t i = ((size_t)y * w + x) * 4;
                double px = x + 0.5, py = y + 0.5;
                double plate = inside(px, py, left, 1, left + wide_by, h - 1.0, radius);
                double core = inside(px, py, left + edge, 1 + edge, left + wide_by - edge, h - 1.0 - edge, radius - edge);
                double glyph = mask[i + 1] / 255.0;
                // The letters over the plate, the plate's middle over its rim.
                double a = plate * 0.93;
                a = glyph + a * (1 - glyph);
                uint8_t *out = p + (size_t)top * row + i;
                for (int c = 0; c < 3; c++) {
                    int shift = 16 - c * 8;
                    double fill = plate > 0 ? ((rim >> shift & 255) * (plate - core) + (card >> shift & 255) * core) / plate : 0;
                    out[c] = (uint8_t)((ink >> shift & 255) * glyph + fill * plate * 0.93 * (1 - glyph) + 0.5);
                }
                out[3] = (uint8_t)(a * 255 + 0.5);
            }
        SelectObject(dc, old);
        DeleteObject(b);
    }
    DeleteDC(dc);
}

void clock_fail(void) {
    MessageBoxW(NULL, L"The clock could not start. Is ClocX installed, or did you pass a styles folder?", L"bpx", MB_OK);
}
