// The face gallery: every style with its hands at 10:09, in the colours of the
// clock. Tabs, type-to-search, a drop on each card for favorites, and a footer
// of numerals and effects; whatever is chosen changes the clock at once. GDI+
// loads on first use.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <commdlg.h>
#include <shellapi.h>
#include "pack.h"
#include "palette.h"

void load_controls(void);
int scaled(int v);

extern wchar_t presets[MAX_PATH], favorites[MAX_PATH];
static wchar_t current[MAX_PATH];  // the face the clock shows, or was just asked to

#define ARGB(a, role) (((DWORD)(a) << 24) | shade(role))

static wchar_t (*names)[MAX_PATH];
static uint32_t count;
static HWND clock_window;
static HWND picker_window;

// What was chosen here and the clock has yet to take, a slot for each setting so
// that no click hides another: 0 for none, else the value plus one.
enum { PICK_FACE, PICK_NUMERALS, PICK_EFFECT, PICK_DIAL, PICKS };
// The clock's settings that the footer shows, as in the flags of clock_menu.
enum { SWAP = 32, DIAL = 64, NUMERALS_AT = 8, EFFECT_AT = 14, DRAINING = 65536, BLOOD = 1,
       SHOWN = SWAP | DIAL | 15 << NUMERALS_AT | 3 << EFFECT_AT | DRAINING };
// The gallery is a process of its own, so that all it takes goes back when it
// closes: this is what it and the clock tell each other.
typedef struct {
    volatile LONG lock;  // over `picked`
    volatile LONG settings, picks[PICKS];
    HWND picker;
    wchar_t picked[MAX_PATH], current[MAX_PATH], presets[MAX_PATH], favorites[MAX_PATH];
} Shared;

static Shared own, *shared = &own;  // mapped from the first opening on

static Shared *map_shared(HWND clock) {
    wchar_t name[64];
    wsprintfW(name, L"BloodClock faces %u", (unsigned)(uintptr_t)clock);
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(Shared), name);
    return map ? MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(Shared)) : NULL;  // held until the program ends
}

static void lock_picked(void) {
    while (InterlockedExchange(&shared->lock, 1)) Sleep(1);
}

static void unlock_picked(void) { InterlockedExchange(&shared->lock, 0); }

#define settings (shared->settings)

static int numerals(void) { return settings >> NUMERALS_AT & 15; }
static int effect(void) { return settings >> EFFECT_AT & 3; }
static int drains(void) { return (settings & DRAINING) != 0; }

static int pending(void) {
    for (int i = 0; i < PICKS; i++)
        if (shared->picks[i]) return 1;
    return 0;
}

// The clock's settings, each pass of its loop. They are old while a click is on
// its way, and left alone then.
void clock_state(uint32_t flags) {
    LONG now = (LONG)(flags & SHOWN);
    if (!pending() && InterlockedExchange(&settings, now) != now && shared->picker) InvalidateRect(shared->picker, NULL, FALSE);
}

uint32_t clock_pending(void) { return (uint32_t)pending(); }

uint32_t clock_pick(uint32_t slot) { return slot < PICKS ? (uint32_t)InterlockedExchange(&shared->picks[slot], 0) : 0; }

// The face chosen in the gallery, as UTF-8; 0 when none is waiting.
uint32_t clock_picked_face(uint8_t *out, size_t n) {
    if (!InterlockedExchange(&shared->picks[PICK_FACE], 0)) return 0;
    lock_picked();
    int bytes = WideCharToMultiByte(CP_UTF8, 0, shared->picked, -1, (char *)out, (int)n, NULL, NULL);
    unlock_picked();
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

static void pick(int slot, int value) {
    InterlockedExchange(&shared->picks[slot], value + 1);
    PostMessageW(clock_window, WM_APP, 0, 0);
}

static void pick_face(const wchar_t *name) {
    lock_picked();
    lstrcpyW(shared->picked, name);
    unlock_picked();
    lstrcpyW(current, name);
    pick(PICK_FACE, 0);
}

// Each of these shows the new setting here at once and asks the clock for it.
static void show(LONG next) {
    InterlockedExchange(&settings, next);
    InvalidateRect(picker_window, NULL, FALSE);
}

static void set_numerals(int set) {
    pick(PICK_NUMERALS, set);
    show((settings & ~(15 << NUMERALS_AT)) | set << NUMERALS_AT);
}

static void set_effect(int which, int drain) {
    pick(PICK_EFFECT, which | drain << 2);
    show((settings & ~(3 << EFFECT_AT | DRAINING)) | which << EFFECT_AT | (drain ? DRAINING : 0));
}

static void set_dial(int on) {
    pick(PICK_DIAL, on);
    show(on ? settings | DIAL : settings & ~DIAL);
}

static int by_name(const void *a, const void *b) { return lstrcmpiW(a, b); }

// Style names (file names less .png or .bmp) in the presets folder, sorted and
// without repeats.
static void list_styles(void) {
    wchar_t pattern[MAX_PATH + 8];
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
                void *more = realloc(names, room * sizeof *names);
                if (!more) break;
                names = more;
            }
            lstrcpynW(names[n], f.cFileName, MAX_PATH);
            wchar_t *dot = wcsrchr(names[n], L'.');
            if (dot) *dot = 0;
            n++;
        } while (FindNextFileW(find, &f));
        FindClose(find);
    }
    if (n) qsort(names, n, sizeof *names, by_name);
    count = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!count || lstrcmpiW(names[count - 1], names[i])) {
            if (count != i) lstrcpyW(names[count], names[i]);
            count++;
        }
}

// The style at `index` in name order, as UTF-8; 0 past the last.
uint32_t clock_style_at(uint32_t index, uint8_t *out, size_t n) {
    list_styles();
    int bytes = index < count ? WideCharToMultiByte(CP_UTF8, 0, names[index], -1, (char *)out, (int)n, NULL, NULL) : 0;
    free(names);
    names = NULL;
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

static int is_favorite(const wchar_t *name) {
    FILE *file = _wfopen(favorites, L"r, ccs=UTF-8");
    if (!file) return 0;
    wchar_t line[MAX_PATH];
    int found = 0;
    while (!found && fgetws(line, MAX_PATH, file)) {
        line[wcscspn(line, L"\r\n")] = 0;
        found = !lstrcmpiW(line, name);
    }
    fclose(file);
    return found;
}

// Add or drop one name; other lines stay, whether or not their style is here.
static void set_favorite(const wchar_t *name, int on) {
    wchar_t(*kept)[MAX_PATH] = malloc(512 * sizeof *kept);
    if (!kept) return;
    int n = 0;
    FILE *file = _wfopen(favorites, L"r, ccs=UTF-8");
    if (file) {
        while (n < 511 && fgetws(kept[n], MAX_PATH, file)) {
            kept[n][wcscspn(kept[n], L"\r\n")] = 0;
            if (kept[n][0] && lstrcmpiW(kept[n], name)) n++;
        }
        fclose(file);
    }
    if (on) lstrcpynW(kept[n++], name, MAX_PATH);
    file = _wfopen(favorites, L"w, ccs=UTF-8");
    if (file) {
        for (int i = 0; i < n; i++) fwprintf(file, L"%ls\n", kept[i]);
        fclose(file);
    }
    free(kept);
}

// Dark, crimson title bar where Windows offers it.
void blood_frame(HWND h) {
    HMODULE lib = LoadLibraryW(L"dwmapi.dll");
    HRESULT(WINAPI * set)(HWND, DWORD, const void *, DWORD) = lib ? (void *)GetProcAddress(lib, "DwmSetWindowAttribute") : NULL;
    if (!set) return;
    BOOL dark = TRUE;
    COLORREF caption = tint(INK_DEEP), text = tint(INK_TEXT), border = tint(INK_ACCENT);
    set(h, 20, &dark, sizeof dark);
    set(h, 34, &border, sizeof border);
    set(h, 35, &caption, sizeof caption);
    set(h, 36, &text, sizeof text);
    // The program's own icon, which the build adds as resource 1.
    HICON icon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    if (icon) SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)icon), SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)icon);
}

// GDI+, through its flat interface.
#define GP(X) \
    X(startup, GdiplusStartup, (ULONG_PTR *, const void *, void *)) \
    X(from_file, GdipCreateBitmapFromFile, (const wchar_t *, void **)) \
    X(from_scan, GdipCreateBitmapFromScan0, (int, int, int, int, void *, void **)) \
    X(width, GdipGetImageWidth, (void *, UINT *)) \
    X(height, GdipGetImageHeight, (void *, UINT *)) \
    X(of_image, GdipGetImageGraphicsContext, (void *, void **)) \
    X(of_dc, GdipCreateFromHDC, (HDC, void **)) \
    X(smoothing, GdipSetSmoothingMode, (void *, int)) \
    X(interpolation, GdipSetInterpolationMode, (void *, int)) \
    X(offset, GdipSetPixelOffsetMode, (void *, int)) \
    X(move, GdipTranslateWorldTransform, (void *, float, float, int)) \
    X(turn, GdipRotateWorldTransform, (void *, float, int)) \
    X(reset, GdipResetWorldTransform, (void *)) \
    X(image, GdipDrawImageRect, (void *, void *, float, float, float, float)) \
    X(keyed, GdipDrawImageRectRectI, (void *, void *, int, int, int, int, int, int, int, int, int, void *, void *, void *)) \
    X(attributes, GdipCreateImageAttributes, (void **)) \
    X(color_key, GdipSetImageAttributesColorKeys, (void *, int, BOOL, DWORD, DWORD)) \
    X(dispose_attributes, GdipDisposeImageAttributes, (void *)) \
    X(pen, GdipCreatePen1, (DWORD, float, int, void **)) \
    X(caps, GdipSetPenLineCap197819, (void *, int, int, int)) \
    X(line, GdipDrawLine, (void *, void *, float, float, float, float)) \
    X(delete_pen, GdipDeletePen, (void *)) \
    X(brush, GdipCreateSolidFill, (DWORD, void **)) \
    X(delete_brush, GdipDeleteBrush, (void *)) \
    X(path, GdipCreatePath, (int, void **)) \
    X(arc, GdipAddPathArcI, (void *, int, int, int, int, float, float)) \
    X(bezier, GdipAddPathBezierI, (void *, int, int, int, int, int, int, int, int)) \
    X(close, GdipClosePathFigure, (void *)) \
    X(fill_path, GdipFillPath, (void *, void *, void *)) \
    X(draw_path, GdipDrawPath, (void *, void *, void *)) \
    X(delete_path, GdipDeletePath, (void *)) \
    X(fill_box, GdipFillRectangleI, (void *, void *, int, int, int, int)) \
    X(fill_oval, GdipFillEllipseI, (void *, void *, int, int, int, int)) \
    X(delete_graphics, GdipDeleteGraphics, (void *)) \
    X(dispose, GdipDisposeImage, (void *))

#define MEMBER(field, symbol, args) int(WINAPI *field) args;
static struct { GP(MEMBER) } gp;

static int load_gdiplus(void) {
    HMODULE lib = LoadLibraryW(L"gdiplus.dll");
    if (!lib) return 0;
#define LOAD(field, symbol, args) if (!(gp.field = (void *)GetProcAddress(lib, #symbol))) return 0;
    GP(LOAD)
    struct { UINT32 version; void *log; BOOL a, b; } in = {1, NULL, FALSE, FALSE};
    ULONG_PTR token;
    return !gp.startup(&token, &in, NULL);
}

// Value of `key` as a number, or `other`; comments start at `;`.
static double ini_number(const wchar_t *ini, const wchar_t *key, double other) {
    wchar_t value[64];
    if (!GetPrivateProfileStringW(L"Settings", key, L"", value, 64, ini)) return other;
    wchar_t *end;
    unsigned long n = wcstoul(value, &end, 0);
    return end == value ? other : (double)n;
}

// Faces come from strangers: only a PNG or BMP of a sensible size reaches GDI+,
// which would otherwise open whatever a file turns out to be.
static int load_image(const wchar_t *file, void **image, UINT *w, UINT *h) {
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    BYTE head[4] = {0};
    DWORD got = 0;
    LARGE_INTEGER size = {0};
    ReadFile(f, head, 4, &got, NULL);
    GetFileSizeEx(f, &size);
    CloseHandle(f);
    int png = got == 4 && !memcmp(head, "\x89PNG", 4), bmp = got >= 2 && !memcmp(head, "BM", 2);
    if ((!png && !bmp) || size.QuadPart > 8000000) return 0;
    return !gp.from_file(file, image) && !gp.width(*image, w) && !gp.height(*image, h) && *w && *h && *w <= 2048 && *h <= 2048;
}

static void draw_hand(void *g, const wchar_t *ini, const wchar_t *hand, double side, double k, float cx, float cy, double turn, double length, double width) {
    wchar_t key[32], file[MAX_PATH], full[MAX_PATH * 2];
    wsprintfW(key, L"%sPNG", hand);
    GetPrivateProfileStringW(L"Settings", key, L"", file, MAX_PATH, ini);
    wchar_t *comment = wcschr(file, L';');
    if (comment) *comment = 0;
    for (size_t n = wcslen(file); n && iswspace(file[n - 1]); n--) file[n - 1] = 0;
    if (file[0] && !wcschr(file, L'/') && !wcschr(file, L'\\')) {
        void *art = NULL;
        UINT w = 0, h = 0;
        swprintf(full, MAX_PATH * 2, L"%ls\\%ls", presets, file);
        if (load_image(full, &art, &w, &h)) {
            wsprintfW(key, L"%sPNGCenterDist", hand);
            double ax = w / 2.0 - ini_number(ini, key, ((double)w - h) / 2.0);
            gp.move(g, cx, cy, 0);
            gp.turn(g, (float)((turn - 0.25) * 360.0), 0);
            gp.image(g, art, (float)(-ax * k), (float)(-(h / 2.0) * k), (float)(w * k), (float)(h * k));
            gp.reset(g);
        }
        if (art) gp.dispose(art);
        return;
    }
    wsprintfW(key, L"%sColor", hand);
    unsigned long bgr = (unsigned long)ini_number(ini, key, 0);
    wsprintfW(key, L"%sLength", hand);
    double reach = ini_number(ini, key, side * length);
    wsprintfW(key, L"%sLap", hand);
    double lap = ini_number(ini, key, 0);
    wsprintfW(key, L"%sWidth", hand);
    double thick = ini_number(ini, key, width) * k;
    void *pen = NULL;
    double s = sin(turn * 6.283185307), c = cos(turn * 6.283185307);
    gp.pen(0xFF000000u | ((bgr & 0xFF) << 16) | (bgr & 0xFF00) | ((bgr >> 16) & 0xFF), (float)(thick < 1 ? 1 : thick), 2, &pen);
    gp.caps(pen, 2, 2, 0);
    gp.line(g, pen, (float)(cx - s * lap * k), (float)(cy + c * lap * k), (float)(cx + s * reach * k), (float)(cy - c * reach * k));
    gp.delete_pen(pen);
}

// The style's dial with its hands at 10:09:36, `side` pixels square.
static void *thumbnail(const wchar_t *name, int side) {
    wchar_t file[MAX_PATH * 2 + 8], ini[MAX_PATH * 2 + 8];
    void *image = NULL, *canvas = NULL, *g = NULL, *keys = NULL;
    int bmp = 0;
    swprintf(file, MAX_PATH * 2 + 8, L"%ls\\%ls.png", presets, name);
    if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) {
        swprintf(file, MAX_PATH * 2 + 8, L"%ls\\%ls.bmp", presets, name);
        bmp = 1;
    }
    swprintf(ini, MAX_PATH * 2 + 8, L"%ls\\%ls.ini", presets, name);
    if (gp.from_scan(side, side, 0, 0x26200A /* 32bpp ARGB */, NULL, &canvas)) return NULL;
    gp.of_image(canvas, &g);
    UINT w = 0, h = 0;
    if (load_image(file, &image, &w, &h)) {
        if (bmp) {  // the cut colour (BGR) is see-through
            unsigned long bgr = (unsigned long)ini_number(ini, L"CutColor", 255);
            DWORD cut = 0xFF000000u | ((bgr & 0xFF) << 16) | (bgr & 0xFF00) | ((bgr >> 16) & 0xFF);
            gp.attributes(&keys);
            gp.color_key(keys, 0, TRUE, cut, cut);
        }
        double large = w > h ? w : h, k = side / large;
        double left = (side - w * k) / 2.0, top = (side - h * k) / 2.0;
        gp.interpolation(g, bmp ? 5 /* nearest: no fringe of cut colour */ : 7 /* bicubic */);
        gp.offset(g, 4 /* half */);
        gp.keyed(g, image, (int)left, (int)top, (int)(w * k), (int)(h * k), 0, 0, (int)w, (int)h, 2 /* pixels */, keys, NULL, NULL);
        gp.interpolation(g, 7);
        gp.smoothing(g, 4 /* anti-alias */);
        if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) swprintf(ini, MAX_PATH * 2 + 8, L"%ls\\default.ini", presets);
        float cx = (float)(left + ini_number(ini, L"CenterX", w / 2.0) * k), cy = (float)(top + ini_number(ini, L"CenterY", h / 2.0) * k);
        draw_hand(g, ini, L"Hour", large, k, cx, cy, 10.15 / 12.0, 0.25, 3);
        draw_hand(g, ini, L"Minute", large, k, cx, cy, 9.0 / 60.0, 0.35, 2);
        draw_hand(g, ini, L"Second", large, k, cx, cy, 36.0 / 60.0, 0.38, 1);
    }
    if (keys) gp.dispose_attributes(keys);
    if (image) gp.dispose(image);
    gp.delete_graphics(g);
    return canvas;
}

// A face whose ini starts `; Group: Name` gets a tab of that name.
enum { GROUPS = 4 };
static wchar_t groups[GROUPS][24];

// What the first line of a face's ini says about it.
static int kind_of(const wchar_t *name) {
    wchar_t ini[MAX_PATH * 2 + 8];
    swprintf(ini, MAX_PATH * 2 + 8, L"%ls\\%ls.ini", presets, name);
    FILE *file = _wfopen(ini, L"r");
    if (!file) return 0;
    wchar_t line[128] = L"";
    if (!fgetws(line, 128, file)) line[0] = 0;
    fclose(file);
    line[wcscspn(line, L"\r\n")] = 0;
    // Editors on Windows may put a byte order mark first.
    const wchar_t *start = wcschr(line, L';');
    if (start && !wcsncmp(start, L"; Group: ", 9)) {
        for (int g = 0; g < GROUPS; g++) {
            if (!groups[g][0]) lstrcpynW(groups[g], start + 9, 24);
            if (!_wcsnicmp(groups[g], start + 9, 23)) return 2 + g;
        }
        return 0;  // no tab left: it lists under Classic
    }
    return wcsstr(line, L"Bludklok") ? 1 : 0;
}

enum { TAB_FAVORITES, TAB_OURS, TAB_GROUP, TAB_CLASSIC = TAB_GROUP + GROUPS, TAB_ALL, TABS };
static const wchar_t *tab_names[TABS] = {L"Favorites", L"BloodClock", groups[0], groups[1], groups[2], groups[3], L"Classic", L"All"};

// Sizes at 96 dpi.
enum { HEADER = 108, CELL_W = 152, CELL_H = 172, THUMB = 128, PAD = 14, SEARCH_W = 200,
       FOOTER = 130, CHIP_H = 26, CHIP_ROW = 32, CHIP_GAP = 6 };

// The footer's chips, a row each: numeral sets in the order of numerals.blood;
// effects in the order of live.blood, with the blood's two ways and the seconds
// dial; then what brings faces in and takes them out.
enum { SETS = 8, EFFECTS = 4, CHIP_FILLS = SETS + EFFECTS, CHIP_DRAINS, CHIP_DIAL, CHIP_IMPORT, CHIP_EXPORT, CHIPS, ROWS = 3 };
static const wchar_t *const chip_names[CHIPS] = {L"As painted", L"None", L"1-12", L"Roman", L"Runes", L"Cistercian", L"Pentadic", L"Kanji",
                                                 L"None", L"Blood fill", L"Hourglass", L"Clockwork", L"Fills", L"Drains", L"Seconds dial",
                                                 L"Import...", L"Export..."};
static const wchar_t *const row_names[ROWS] = {L"Numerals", L"Effect", L"Face"};
static const int row_first[ROWS] = {0, SETS, CHIP_IMPORT};
static int chip_wide[CHIPS], row_label;

typedef struct {
    int favorite, kind, tried;  // kind: 0 classic, 1 ours, 2 group
    void *thumb;
} Face;

static Face *faces;
static uint32_t *shown_faces, shown_count;  // indices that pass the tab and search
static int tab, scroll, hover, hover_drop, drag_bar, chosen_at;
static int grab;  // where on the scroll bar's thumb it was taken
static int tab_wide[TABS];  // 0: no such tab
static wchar_t opened_with[MAX_PATH];  // the face Escape goes back to
static LONG opened_settings;           // and the rest
static HWND search;
static HFONT title_font, text_font;

static int columns(HWND h, int *left) {
    RECT r;
    GetClientRect(h, &r);
    int n = (r.right - scaled(PAD) * 2) / scaled(CELL_W);
    if (n < 1) n = 1;
    if (left) *left = (r.right - n * scaled(CELL_W)) / 2;
    return n;
}

// Where the cards end and the footer begins.
static int view_bottom(HWND h) {
    RECT r;
    GetClientRect(h, &r);
    return r.bottom - scaled(FOOTER);
}

static int overflow(HWND h) {
    int n = columns(h, NULL);
    int over = (int)((shown_count + n - 1) / n) * scaled(CELL_H) + scaled(PAD) * 2 - (view_bottom(h) - scaled(HEADER));
    return over > 0 ? over : 0;
}

static void clamp(HWND h) {
    int over = overflow(h);
    if (scroll > over) scroll = over;
    if (scroll < 0) scroll = 0;
}

// Card `i` of the shown ones, in client pixels.
static RECT card(HWND h, uint32_t i) {
    int left, n = columns(h, &left);
    RECT r;
    r.left = left + (int)(i % n) * scaled(CELL_W);
    r.top = scaled(HEADER) + scaled(PAD) + (int)(i / n) * scaled(CELL_H) - scroll;
    r.right = r.left + scaled(CELL_W);
    r.bottom = r.top + scaled(CELL_H);
    return r;
}

static void reveal(HWND h, int i) {
    if (i < 0) return;
    RECT r = card(h, (uint32_t)i);
    if (r.top < scaled(HEADER) + scaled(PAD)) scroll -= scaled(HEADER) + scaled(PAD) - r.top;
    if (r.bottom > view_bottom(h)) scroll += r.bottom - view_bottom(h);
    clamp(h);
}

static void filter(HWND h) {
    wchar_t want[64] = L"";
    GetWindowTextW(search, want, 64);
    CharLowerW(want);
    shown_count = 0;
    chosen_at = -1;
    for (uint32_t i = 0; i < count; i++) {
        // A search looks through every face, whatever the tab.
        if (want[0]) {
            wchar_t name[MAX_PATH];
            lstrcpyW(name, names[i]);
            CharLowerW(name);
            if (!wcsstr(name, want)) continue;
        } else if ((tab == TAB_FAVORITES && !faces[i].favorite) || (tab == TAB_OURS && faces[i].kind != 1) || (tab >= TAB_GROUP && tab < TAB_CLASSIC && faces[i].kind != 2 + tab - TAB_GROUP) || (tab == TAB_CLASSIC && faces[i].kind)) {
            continue;
        }
        if (!lstrcmpiW(names[i], current)) chosen_at = (int)shown_count;
        shown_faces[shown_count++] = i;
    }
    scroll = 0;
    hover = -1;
    clamp(h);
    reveal(h, chosen_at);
    InvalidateRect(h, NULL, FALSE);
}

static void choose(HWND h, int i) {
    if (i < 0 || i >= (int)shown_count) return;
    chosen_at = i;
    const wchar_t *name = names[shown_faces[i]];
    if (lstrcmpiW(name, current)) pick_face(name);
    reveal(h, i);
    InvalidateRect(h, NULL, FALSE);
}

static void toggle(HWND h, int i) {
    if (i < 0 || i >= (int)shown_count) return;
    Face *f = &faces[shown_faces[i]];
    f->favorite = !f->favorite;
    set_favorite(names[shown_faces[i]], f->favorite);
    if (tab == TAB_FAVORITES && !GetWindowTextLengthW(search)) {
        int keep = scroll;
        filter(h);
        scroll = keep;
        clamp(h);
    }
    InvalidateRect(h, NULL, FALSE);
}

static void drop_thumbs(void) {
    for (uint32_t i = 0; faces && i < count; i++)
        if (faces[i].thumb) gp.dispose(faces[i].thumb);
    free(faces);
    free(shown_faces);
    free(names);
    faces = NULL;
    shown_faces = NULL;
    names = NULL;
}

// Read the folder's faces; also after one has been imported.
static int load_faces(void) {
    drop_thumbs();
    list_styles();
    faces = calloc(count ? count : 1, sizeof *faces);
    shown_faces = calloc(count ? count : 1, sizeof *shown_faces);
    if (!faces || !shown_faces) return 0;
    ZeroMemory(groups, sizeof groups);
    for (uint32_t i = 0; i < count; i++) {
        faces[i].favorite = is_favorite(names[i]);
        faces[i].kind = kind_of(names[i]);
    }
    return 1;
}

// The tab that holds the current face.
static int tab_of_current(void) {
    for (uint32_t i = 0; i < count; i++)
        if (!lstrcmpiW(names[i], current))
            return faces[i].favorite ? TAB_FAVORITES : faces[i].kind >= 2 ? TAB_GROUP + faces[i].kind - 2 : faces[i].kind ? TAB_OURS : TAB_CLASSIC;
    return TAB_ALL;
}

static int measure_tabs(void);

static void tell(HWND h, const wchar_t *what) { MessageBoxW(h, what, L"BloodClock", MB_OK | MB_ICONWARNING); }

// Bring in one `.bloodface` file and wear it.
static void import_face(HWND h, const wchar_t *file) {
    wchar_t name[64];
    int got = face_import(presets, file, name);
    if (got != 1) {
        tell(h, got == FACE_UNREADABLE ? L"That is not a face file." : L"The face could not be saved in the styles folder.");
        return;
    }
    if (!load_faces()) {
        DestroyWindow(h);
        return;
    }
    pick_face(name);
    tab = tab_of_current();
    SetWindowTextW(search, L"");
    measure_tabs();
    filter(h);
}

// The system's file dialog, loaded only when asked for.
static int ask_file(HWND h, int save, wchar_t file[MAX_PATH]) {
    HMODULE lib = LoadLibraryW(L"comdlg32.dll");
    BOOL(WINAPI * ask)(OPENFILENAMEW *) = lib ? (void *)GetProcAddress(lib, save ? "GetSaveFileNameW" : "GetOpenFileNameW") : NULL;
    OPENFILENAMEW open = {sizeof open};
    open.hwndOwner = h;
    open.lpstrFilter = L"BloodClock faces (*.bloodface)\0*.bloodface\0";
    open.lpstrFile = file;
    open.nMaxFile = MAX_PATH;
    open.lpstrDefExt = L"bloodface";
    open.lpstrTitle = save ? L"Export face" : L"Import face";
    open.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return ask && ask(&open);
}

static void import_dialog(HWND h) {
    wchar_t file[MAX_PATH] = L"";
    if (ask_file(h, 0, file)) import_face(h, file);
}

// The face the clock wears goes out.
static void export_dialog(HWND h) {
    wchar_t name[MAX_PATH], file[MAX_PATH];
    lstrcpyW(name, current);
    wsprintfW(file, L"%.200s.bloodface", name);
    if (ask_file(h, 1, file) && !face_export(presets, name, file)) tell(h, L"This face could not be exported.");
}

// Face files dropped on the gallery.
static void dropped(HWND h, WPARAM w) {
    HMODULE lib = LoadLibraryW(L"shell32.dll");
    UINT(WINAPI * query)(WPARAM, UINT, wchar_t *, UINT) = lib ? (void *)GetProcAddress(lib, "DragQueryFileW") : NULL;
    void(WINAPI * done)(WPARAM) = lib ? (void *)GetProcAddress(lib, "DragFinish") : NULL;
    if (!query || !done) return;
    wchar_t file[MAX_PATH];
    UINT n = query(w, 0xFFFFFFFF, NULL, 0);
    for (UINT i = 0; i < n && i < 32; i++)
        if (query(w, i, file, MAX_PATH)) import_face(h, file);
    done(w);
}

static void rounded(void *path, int x, int y, int w, int h, int r) {
    int d = r * 2;
    gp.arc(path, x, y, d, d, 180, 90);
    gp.arc(path, x + w - d, y, d, d, 270, 90);
    gp.arc(path, x + w - d, y + h - d, d, d, 0, 90);
    gp.arc(path, x, y + h - d, d, d, 90, 90);
    gp.close(path);
}

static void fill_round(void *g, int x, int y, int w, int h, int r, DWORD color) {
    void *path = NULL, *brush = NULL;
    gp.path(0, &path);
    rounded(path, x, y, w, h, r);
    gp.brush(color, &brush);
    gp.fill_path(g, brush, path);
    gp.delete_brush(brush);
    gp.delete_path(path);
}

static void ring(void *g, int x, int y, int w, int h, int r, DWORD color, float width) {
    void *path = NULL, *pen = NULL;
    gp.path(0, &path);
    rounded(path, x, y, w, h, r);
    gp.pen(color, width, 2, &pen);
    gp.draw_path(g, pen, path);
    gp.delete_pen(pen);
    gp.delete_path(path);
}

// A drop of blood, point up: filled for a favorite, else its outline.
static void drop(void *g, int cx, int cy, int r, int filled) {
    void *path = NULL, *paint = NULL;
    gp.path(0, &path);
    gp.bezier(path, cx, cy - r * 2, cx + r / 3, cy - r, cx + r, cy - r * 2 / 3, cx + r, cy);
    gp.arc(path, cx - r, cy - r, r * 2, r * 2, 0, 180);
    gp.bezier(path, cx - r, cy, cx - r, cy - r * 2 / 3, cx - r / 3, cy - r, cx, cy - r * 2);
    gp.close(path);
    if (filled) {
        gp.brush(ARGB(255, INK_ACCENT), &paint);
        gp.fill_path(g, paint, path);
        gp.delete_brush(paint);
        gp.brush(0x96FFFFFFu, &paint);
        gp.fill_oval(g, paint, cx - r / 2, cy - r / 3, r / 2, r / 2);
        gp.delete_brush(paint);
    } else {
        gp.pen(ARGB(220, INK_MUTED), 1.5f, 2, &paint);
        gp.draw_path(g, paint, path);
        gp.delete_pen(paint);
    }
    gp.delete_path(path);
}

// Blood running off the header's lower edge.
static void drips(void *g, int width, int top) {
    void *brush = NULL;
    gp.brush(ARGB(255, INK_DEEP), &brush);
    gp.fill_box(g, brush, 0, top - scaled(5), width, scaled(5));
    static const int shape[][3] = {{26, 12, 16}, {71, 7, 7}, {138, 10, 24}, {190, 6, 9}, {262, 14, 11}, {347, 8, 20}, {401, 11, 6},
                                   {468, 7, 14}, {529, 13, 9}, {611, 8, 26}, {668, 11, 8}, {734, 6, 15}};
    for (int tile = 0; tile < width; tile += scaled(780))
        for (int i = 0; i < 12; i++) {
            int x = tile + scaled(shape[i][0]), w = scaled(shape[i][1]), len = scaled(shape[i][2]);
            gp.fill_box(g, brush, x, top - 1, w, len - w / 2);
            gp.fill_oval(g, brush, x - 1, top + len - w, w + 2, w + 2);
        }
    gp.delete_brush(brush);
}

// Each tab as wide as its name asks; returns the client width they need.
static int measure_tabs(void) {
    HDC dc = GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, text_font);
    int all = scaled(PAD * 2 - 8);
    for (int i = 0; i < TABS; i++) {
        SIZE s = {0};
        const wchar_t *name = tab_names[i];
        // A kind of face nobody has gets no tab.
        if (i == TAB_OURS || i == TAB_CLASSIC) {
            uint32_t n = 0;
            while (n < count && faces[n].kind != (i == TAB_OURS)) n++;
            if (n == count) name = L"";
        }
        if (name[0]) GetTextExtentPoint32W(dc, name, lstrlenW(name), &s);
        tab_wide[i] = name[0] ? max(s.cx + scaled(28), scaled(52)) : 0;
        if (name[0]) all += tab_wide[i] + scaled(8);
    }
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    return all;
}

static RECT tab_rect(int i) {
    RECT r = {scaled(PAD), scaled(58), 0, scaled(86)};
    for (int n = 0; n < i; n++)
        if (tab_wide[n]) r.left += tab_wide[n] + scaled(8);
    r.right = r.left + tab_wide[i];
    return r;
}

static int chip_row(int i) { return i < SETS ? 0 : i < CHIP_IMPORT ? 1 : 2; }

// Measures the footer; returns the client width its longest row needs.
static int measure_chips(void) {
    HDC dc = GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, text_font);
    int wide[ROWS] = {0};
    SIZE s = {0};
    row_label = 0;
    for (int i = 0; i < ROWS; i++) {
        GetTextExtentPoint32W(dc, row_names[i], lstrlenW(row_names[i]), &s);
        row_label = max(row_label, s.cx + scaled(12));
    }
    for (int i = 0; i < CHIPS; i++) {
        GetTextExtentPoint32W(dc, chip_names[i], lstrlenW(chip_names[i]), &s);
        chip_wide[i] = s.cx + scaled(18);
        wide[chip_row(i)] += chip_wide[i] + scaled(CHIP_GAP);
    }
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    return scaled(PAD * 2 - CHIP_GAP) + row_label + max(max(wide[0], wide[1]), wide[2]);
}

// Fills and Drains belong to the blood.
static int chip_shown(int i) { return (i != CHIP_FILLS && i != CHIP_DRAINS) || effect() == BLOOD; }

// A face with painted numerals has no choice of them.
static int chip_usable(int i) { return chip_shown(i) && (i >= SETS || settings & SWAP); }

static int chip_on(int i) {
    if (i < SETS) return settings & SWAP && numerals() == i;
    if (i < CHIP_FILLS) return effect() == i - SETS;
    if (i == CHIP_DIAL) return (settings & DIAL) != 0;
    return i <= CHIP_DRAINS && drains() == (i == CHIP_DRAINS);
}

static RECT chip_rect(HWND h, int i) {
    RECT r = {0, 0, 0, 0};
    if (!chip_shown(i)) return r;
    int row = chip_row(i), x = scaled(PAD) + row_label, top = view_bottom(h) + scaled(10 + row * CHIP_ROW);
    for (int n = row_first[row]; n < i; n++)
        if (chip_shown(n)) x += chip_wide[n] + scaled(CHIP_GAP);
    SetRect(&r, x, top, x + chip_wide[i], top + scaled(CHIP_H));
    return r;
}

// The chip that a click at this point would work, or -1.
static int chip_at(HWND h, POINT p) {
    for (int i = 0; i < CHIPS; i++) {
        RECT r = chip_rect(h, i);
        if (chip_usable(i) && PtInRect(&r, p)) return i;
    }
    return -1;
}

static void choose_chip(HWND h, int i) {
    if (i < 0) return;
    if (i < SETS) set_numerals(i);
    else if (i < CHIP_FILLS) set_effect(i - SETS, drains());
    else if (i == CHIP_DIAL) set_dial(!(settings & DIAL));
    else if (i == CHIP_IMPORT) import_dialog(h);
    else if (i == CHIP_EXPORT) export_dialog(h);
    else set_effect(BLOOD, i == CHIP_DRAINS);
}

// The scroll bar's track and its thumb; meaningful while the cards overflow.
static void bar_rects(HWND h, RECT *track, RECT *thumb) {
    RECT client;
    GetClientRect(h, &client);
    SetRect(track, client.right - scaled(12), scaled(HEADER) + scaled(4), client.right - scaled(3), view_bottom(h) - scaled(4));
    int over = overflow(h), length = track->bottom - track->top;
    int bar = over ? (int)((long long)length * length / (length + over)) : length;
    if (bar < scaled(36)) bar = scaled(36);
    *thumb = *track;
    thumb->top += over ? (int)((long long)(length - bar) * scroll / over) : 0;
    thumb->bottom = thumb->top + bar;
}

static void text_in(HDC dc, const wchar_t *s, RECT r, COLORREF color, HFONT f, UINT how) {
    SelectObject(dc, f);
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &r, how | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static void paint(HWND h, HDC screen) {
    RECT client;
    GetClientRect(h, &client);
    if (client.right <= 0 || client.bottom <= 0) return;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP back = CreateCompatibleBitmap(screen, client.right, client.bottom);
    HGDIOBJ old = SelectObject(dc, back);
    HBRUSH black = CreateSolidBrush(tint(INK_BACK));
    FillRect(dc, &client, black);
    SetBkMode(dc, TRANSPARENT);
    void *g = NULL;
    gp.of_dc(dc, &g);
    gp.smoothing(g, 4);
    int side = scaled(THUMB), bottom = view_bottom(h);
    for (uint32_t i = 0; i < shown_count; i++) {
        RECT r = card(h, i);
        if (r.bottom < scaled(HEADER) || r.top > bottom) continue;
        Face *f = &faces[shown_faces[i]];
        if (!f->tried) f->thumb = thumbnail(names[shown_faces[i]], side), f->tried = 1;
        int x = r.left + scaled(4), y = r.top + scaled(4), w = r.right - r.left - scaled(8), tall = r.bottom - r.top - scaled(8);
        int picked = (int)i == chosen_at, over = (int)i == hover;
        fill_round(g, x, y, w, tall, scaled(12), ARGB(255, over ? INK_HOVER : INK_CARD));
        if (picked) {
            for (int glow = 3; glow >= 1; glow--) ring(g, x - glow, y - glow, w + glow * 2, tall + glow * 2, scaled(12) + glow, ARGB(70 - glow * 15, INK_ACCENT), 2.0f);
            ring(g, x, y, w, tall, scaled(12), ARGB(255, INK_ACCENT), 2.0f);
        }
        if (f->thumb) gp.image(g, f->thumb, (float)(r.left + (r.right - r.left - side) / 2), (float)(r.top + scaled(10)), (float)side, (float)side);
        if (f->favorite || over) drop(g, x + w - scaled(14), y + scaled(20), scaled(7), f->favorite);
    }
    gp.delete_graphics(g);
    for (uint32_t i = 0; i < shown_count; i++) {
        RECT r = card(h, i);
        if (r.bottom < scaled(HEADER) || r.top > bottom) continue;
        RECT label = {r.left + scaled(8), r.top + scaled(142), r.right - scaled(8), r.bottom - scaled(8)};
        text_in(dc, names[shown_faces[i]], label, (int)i == chosen_at ? RGB(255, 255, 255) : tint(INK_TEXT), text_font, DT_CENTER | DT_VCENTER);
    }
    if (!shown_count) {
        RECT r = {0, scaled(HEADER), client.right, scaled(HEADER) + scaled(80)};
        text_in(dc, GetWindowTextLengthW(search) ? L"No face by that name." : L"Nothing here yet. Click the drop on a face to keep it.", r, tint(INK_MUTED), text_font, DT_CENTER | DT_VCENTER);
    }
    // The header and footer go on last, over cards scrolled under them.
    RECT head = {0, 0, client.right, scaled(HEADER) - scaled(6)};
    RECT foot = {0, bottom, client.right, client.bottom};
    RECT edge = {0, bottom, client.right, bottom + scaled(3)};
    HBRUSH head_fill = CreateSolidBrush(tint(INK_CARD)), edge_fill = CreateSolidBrush(tint(INK_DEEP));
    FillRect(dc, &head, head_fill);
    FillRect(dc, &foot, head_fill);
    FillRect(dc, &edge, edge_fill);
    gp.of_dc(dc, &g);
    gp.smoothing(g, 4);
    drips(g, client.right, scaled(HEADER) - scaled(6));
    fill_round(g, client.right - scaled(PAD + SEARCH_W), scaled(14), scaled(SEARCH_W), scaled(30), scaled(14), ARGB(255, INK_HOVER));
    ring(g, client.right - scaled(PAD + SEARCH_W), scaled(14), scaled(SEARCH_W), scaled(30), scaled(14), ARGB(255, INK_DEEP), 1.5f);
    for (int i = 0; i < TABS; i++) {
        RECT r = tab_rect(i);
        if (r.right == r.left) continue;
        if (i == tab && !GetWindowTextLengthW(search))
            fill_round(g, r.left, r.top, r.right - r.left, r.bottom - r.top, scaled(13), ARGB(255, INK_ACCENT));
        else
            ring(g, r.left, r.top, r.right - r.left, r.bottom - r.top, scaled(13), ARGB(255, INK_DEEP), 1.5f);
    }
    for (int i = 0; i < CHIPS; i++) {
        if (!chip_shown(i)) continue;
        RECT r = chip_rect(h, i);
        if (chip_on(i))
            fill_round(g, r.left, r.top, r.right - r.left, r.bottom - r.top, scaled(12), ARGB(255, INK_ACCENT));
        else
            ring(g, r.left, r.top, r.right - r.left, r.bottom - r.top, scaled(12), ARGB(chip_usable(i) ? 255 : 110, INK_DEEP), 1.5f);
    }
    if (overflow(h)) {
        RECT track, thumb;
        bar_rects(h, &track, &thumb);
        fill_round(g, track.left, track.top, track.right - track.left, track.bottom - track.top, scaled(4), ARGB(255, INK_HOVER));
        fill_round(g, thumb.left, thumb.top, thumb.right - thumb.left, thumb.bottom - thumb.top, scaled(4), drag_bar ? ARGB(255, INK_TEXT) : ARGB(255, INK_ACCENT));
    }
    gp.delete_graphics(g);
    RECT title = {scaled(PAD), scaled(10), client.right - scaled(PAD * 2 + SEARCH_W), scaled(48)};
    text_in(dc, L"Choose a face", title, tint(INK_TEXT), title_font, DT_LEFT | DT_VCENTER);
    for (int i = 0; i < TABS; i++) text_in(dc, tab_names[i], tab_rect(i), tint(INK_TEXT), text_font, DT_CENTER | DT_VCENTER);
    for (int row = 0; row < ROWS; row++) {
        RECT r = chip_rect(h, row_first[row]);
        r.left = scaled(PAD), r.right = scaled(PAD) + row_label;
        text_in(dc, row_names[row], r, tint(row || settings & SWAP ? INK_TEXT : INK_FAINT), text_font, DT_LEFT | DT_VCENTER);
    }
    for (int i = 0; i < CHIPS; i++)
        if (chip_shown(i)) text_in(dc, chip_names[i], chip_rect(h, i), tint(chip_usable(i) ? INK_TEXT : INK_FAINT), text_font, DT_CENTER | DT_VCENTER);
    RECT line = {scaled(PAD), bottom + scaled(10 + CHIP_ROW * ROWS), client.right - scaled(PAD), client.bottom - scaled(4)};
    if (!(settings & SWAP)) text_in(dc, L"This face's numerals are part of its picture", line, tint(INK_MUTED), text_font, DT_LEFT | DT_VCENTER);
    text_in(dc, L"Ctrl+N numerals   Ctrl+E effect   Ctrl+H dial   Ctrl+I import   Ctrl+S export", line, tint(INK_MUTED), text_font, DT_RIGHT | DT_VCENTER);
    BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    DeleteObject(head_fill);
    DeleteObject(edge_fill);
    DeleteObject(black);
    SelectObject(dc, old);
    DeleteObject(back);
    DeleteDC(dc);
}

// The card under a point, or -1; `on_drop` when over its favorite mark.
static int card_at(HWND h, POINT p, int *on_drop) {
    *on_drop = 0;
    if (p.y < scaled(HEADER) || p.y >= view_bottom(h)) return -1;
    for (uint32_t i = 0; i < shown_count; i++) {
        RECT r = card(h, i);
        if (!PtInRect(&r, p)) continue;
        *on_drop = p.x > r.right - scaled(32) && p.y < r.top + scaled(36);
        return (int)i;
    }
    return -1;
}

// Back to the face and settings the window opened with.
static void put_back(void) {
    int was = opened_settings >> NUMERALS_AT & 15, which = opened_settings >> EFFECT_AT & 3;
    int drain = (opened_settings & DRAINING) != 0, dial = (opened_settings & DIAL) != 0;
    if (lstrcmpiW(current, opened_with)) pick_face(opened_with);
    if (numerals() != was) set_numerals(was);
    if (effect() != which || drains() != drain) set_effect(which, drain);
    if (((settings & DIAL) != 0) != dial) set_dial(dial);
}

// Ctrl and a letter; 0 for a letter that does nothing.
static int command(HWND h, WPARAM k) {
    if (k == 'D') toggle(h, chosen_at);
    else if (k == 'F') SetFocus(search);
    else if (k == 'N') {
        if (settings & SWAP) set_numerals((numerals() + 1) % SETS);
    } else if (k == 'E') set_effect((effect() + 1) % EFFECTS, drains());
    else if (k == 'H') set_dial(!(settings & DIAL));
    else if (k == 'I') import_dialog(h);
    else if (k == 'S') export_dialog(h);
    else return 0;
    return 1;
}

static void key(HWND h, WPARAM k) {
    int n = columns(h, NULL), at = chosen_at;
    int page = n * ((view_bottom(h) - scaled(HEADER)) / scaled(CELL_H));
    if (k == VK_ESCAPE) put_back();
    if (k == VK_ESCAPE || k == VK_RETURN) { DestroyWindow(h); return; }
    if (GetKeyState(VK_CONTROL) < 0 && command(h, k)) return;
    if (k == VK_TAB) {
        int step = GetKeyState(VK_SHIFT) < 0 ? TABS - 1 : 1;
        tab = (tab + step) % TABS;
        while (!tab_wide[tab]) tab = (tab + step) % TABS;
        SetWindowTextW(search, L"");
        SetFocus(h);
        filter(h);
        return;
    }
    if (k == VK_RIGHT) at++;
    else if (k == VK_LEFT) at--;
    else if (k == VK_DOWN) at = at < 0 ? 0 : at + n;
    else if (k == VK_UP) at -= n;
    else if (k == VK_NEXT) at += page;
    else if (k == VK_PRIOR) at -= page;
    else if (k == VK_HOME) at = 0;
    else if (k == VK_END) at = (int)shown_count - 1;
    else return;
    if (at >= (int)shown_count) at = (int)shown_count - 1;
    if (at < 0) at = 0;
    choose(h, at);
}

static void place_search(HWND h) {
    RECT r;
    GetClientRect(h, &r);
    MoveWindow(search, r.right - scaled(PAD + SEARCH_W) + scaled(12), scaled(20), scaled(SEARCH_W) - scaled(24), scaled(19), TRUE);
}

static HBRUSH field;  // the search box's background
static int tabs_need;  // the window width that shows every tab

static LRESULT CALLBACK picker_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    int on_drop;
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint(h, (HDC)w); return 0;
    case WM_SIZE:
        if (search) place_search(h), clamp(h), InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)l)->ptMinTrackSize.x = max(scaled(520), tabs_need);
        ((MINMAXINFO *)l)->ptMinTrackSize.y = scaled(400 + FOOTER);
        return 0;
    case WM_CTLCOLOREDIT:
        if (!field) field = CreateSolidBrush(tint(INK_HOVER));
        SetTextColor((HDC)w, tint(INK_TEXT));
        SetBkColor((HDC)w, tint(INK_HOVER));
        return (LRESULT)field;
    case WM_COMMAND:
        if ((HWND)l == search && HIWORD(w) == EN_CHANGE) filter(h);
        return 0;
    case WM_MOUSEWHEEL:
        scroll -= GET_WHEEL_DELTA_WPARAM(w) * scaled(CELL_H) / 2 / WHEEL_DELTA;
        clamp(h);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        for (int i = 0; i < TABS; i++) {
            RECT r = tab_rect(i);
            if (PtInRect(&r, p)) {
                tab = i;
                SetWindowTextW(search, L"");
                filter(h);
                return 0;
            }
        }
        if (p.y >= view_bottom(h)) {
            choose_chip(h, chip_at(h, p));
            return 0;
        }
        RECT track, thumb;
        bar_rects(h, &track, &thumb);
        if (p.x >= track.left - scaled(4) && p.y > scaled(HEADER) && overflow(h)) {
            // Taken where it is held; a click beside it brings its middle there.
            grab = p.y >= thumb.top && p.y < thumb.bottom ? p.y - thumb.top : (thumb.bottom - thumb.top) / 2;
            drag_bar = 1;
            SetCapture(h);
            SendMessageW(h, WM_MOUSEMOVE, w, l);
            return 0;
        }
        int i = card_at(h, p, &on_drop);
        if (on_drop) toggle(h, i);
        else choose(h, i);
        return 0;
    }
    case WM_LBUTTONUP:
        if (drag_bar) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        drag_bar = 0;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (drag_bar) {
            RECT track, thumb;
            bar_rects(h, &track, &thumb);
            int travel = (track.bottom - track.top) - (thumb.bottom - thumb.top);
            scroll = travel > 0 ? (int)((long long)(p.y - grab - track.top) * overflow(h) / travel) : 0;
            clamp(h);
            InvalidateRect(h, NULL, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        int i = card_at(h, p, &on_drop);
        if (i != hover || on_drop != hover_drop) hover = i, hover_drop = on_drop, InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE: hover = -1; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT && (HWND)w == h) {
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            int hand = card_at(h, p, &on_drop) >= 0 || chip_at(h, p) >= 0;
            for (int i = 0; i < TABS; i++) {
                RECT r = tab_rect(i);
                if (PtInRect(&r, p)) hand = 1;
            }
            SetCursor(LoadCursorW(NULL, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_DROPFILES: dropped(h, w); return 0;
    case WM_TIMER:  // the clock has quit
        if (!IsWindow(clock_window)) DestroyWindow(h);
        return 0;
    case WM_KEYDOWN: key(h, w); return 0;
    case WM_CHAR:  // typing anywhere searches
        if (w >= 32) SetFocus(search), SendMessageW(search, WM_CHAR, w, l);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static HFONT make_font(int size, int weight, const wchar_t *face) {
    return CreateFontW(-scaled(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
}

static void picker(void) {
    load_controls();
    if (!load_faces() || !load_gdiplus()) return;
    tab = tab_of_current();
    title_font = make_font(24, FW_BOLD, L"Segoe UI");
    text_font = make_font(13, FW_NORMAL, L"Segoe UI");
    int tabs_client = max(measure_tabs(), measure_chips());
    WNDCLASSW c = {0};
    c.lpfnWndProc = picker_proc;
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.lpszClassName = L"bc_faces";
    RegisterClassW(&c);
    // Beside the clock, so the face being tried stays in view: four cards wide,
    // three rows tall.
    lstrcpyW(opened_with, current);
    opened_settings = settings;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = {0, 0, max(scaled(CELL_W * 4 + PAD * 3), tabs_client), scaled(HEADER + CELL_H * 3 + PAD + FOOTER)};
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_TOPMOST);
    int w = r.right - r.left, tall = r.bottom - r.top;
    RECT bare = {0, 0, tabs_client, 0};
    AdjustWindowRectEx(&bare, style, FALSE, WS_EX_TOPMOST);
    tabs_need = bare.right - bare.left;
    RECT face;
    GetWindowRect(clock_window, &face);
    MONITORINFO screen = {sizeof screen};
    GetMonitorInfoW(MonitorFromWindow(clock_window, MONITOR_DEFAULTTONEAREST), &screen);
    if (tall > screen.rcWork.bottom - screen.rcWork.top) tall = screen.rcWork.bottom - screen.rcWork.top;
    if (w > screen.rcWork.right - screen.rcWork.left) w = screen.rcWork.right - screen.rcWork.left;
    POINT at = {face.right + scaled(8), face.top};
    if (at.x + w > screen.rcWork.right) at.x = face.left - w - scaled(8);
    if (at.x < screen.rcWork.left) at.x = screen.rcWork.left;
    if (at.y + tall > screen.rcWork.bottom) at.y = screen.rcWork.bottom - tall;
    if (at.y < screen.rcWork.top) at.y = screen.rcWork.top;
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_ACCEPTFILES, c.lpszClassName, L"BloodClock", style, at.x, at.y, w, tall, NULL, NULL, NULL, NULL);
    if (h) {
        picker_window = shared->picker = h;
        SetTimer(h, 1, 1000, NULL);
        blood_frame(h);
        search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, h, NULL, NULL, NULL);
        SendMessageW(search, WM_SETFONT, (WPARAM)text_font, TRUE);
        SendMessageW(search, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Type to search");
        SendMessageW(search, EM_SETLIMITTEXT, 60, 0);
        place_search(h);
        hover = -1;
        filter(h);
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
        SetFocus(h);
        MSG m;
        while (IsWindow(h) && GetMessageW(&m, NULL, 0, 0) > 0) {
            // In the search box, these still move about the gallery.
            if (m.message == WM_KEYDOWN && m.hwnd == search) {
                // Ctrl+I would otherwise type a tab into the search, Ctrl+H rub out a letter.
                if (GetKeyState(VK_CONTROL) < 0 && m.wParam != 'F' && command(h, m.wParam)) continue;
                if (m.wParam == VK_DOWN || m.wParam == VK_UP || m.wParam == VK_TAB) {
                    if (m.wParam != VK_TAB) SetFocus(h);
                    key(h, m.wParam);
                    continue;
                }
                if (m.wParam == VK_RETURN) {  // take the match and close
                    if (chosen_at < 0) choose(h, 0);
                    DestroyWindow(h);
                    continue;
                }
                if (m.wParam == VK_ESCAPE) {
                    SetWindowTextW(search, L"");
                    SetFocus(h);
                    continue;
                }
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        shared->picker = NULL;
    }
}

// Open the gallery for the clock window `owner`, which shows the face `name`;
// one already open comes forward.
void faces_open(HWND owner, const wchar_t *name) {
    static HANDLE gallery;
    if (gallery && WaitForSingleObject(gallery, 0) == WAIT_TIMEOUT) {
        if (shared->picker) SetForegroundWindow(shared->picker);
        return;
    }
    if (gallery) CloseHandle(gallery), gallery = NULL;
    if (shared == &own) {
        Shared *mapped = map_shared(owner);
        if (!mapped) return;
        *mapped = own;
        shared = mapped;
    }
    shared->picker = NULL;
    lstrcpynW(shared->current, name, MAX_PATH);
    lstrcpyW(shared->presets, presets);
    lstrcpyW(shared->favorites, favorites);
    wchar_t exe[MAX_PATH], line[MAX_PATH + 48];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return;
    wsprintfW(line, L"\"%s\" --faces %u", exe, (unsigned)(uintptr_t)owner);
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION process;
    if (CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, NULL, &start, &process))
        CloseHandle(process.hThread), gallery = process.hProcess;
}

// In the process faces_open started, show the gallery until it is closed and
// return 1; in any other, 0.
uint32_t clock_gallery(void) {
    const wchar_t *asked = wcsstr(GetCommandLineW(), L"\" --faces ");
    if (!asked) return 0;
    clock_window = (HWND)(uintptr_t)wcstoul(asked + 10, NULL, 10);
    Shared *mapped = map_shared(clock_window);
    if (!mapped) return 1;
    shared = mapped;
    lstrcpyW(presets, shared->presets);
    lstrcpyW(favorites, shared->favorites);
    lstrcpyW(current, shared->current);
    SetProcessDPIAware();
    picker();
    return 1;
}
