// The face picker: a thumbnail of every style, favorites first. Choosing one
// changes the clock at once. GDI+ and the common controls load on first use.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

enum { FAVORITE_ID = 100, LIST_ID };
enum { FAVORITES, OURS, OTHERS };
enum { WIDTH = 660, HEIGHT = 540, THUMB = 96 };

void load_controls(void);
int scaled(int v);
HFONT font(void);
HWND child(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int id, int x, int y, int w, int h, HFONT f);
HWND open_window(const wchar_t *kind, const wchar_t *title, WNDPROC proc, int w, int h);
void serve(HWND h);

extern wchar_t presets[MAX_PATH], favorites[MAX_PATH], current[MAX_PATH], chosen[MAX_PATH];

static wchar_t (*names)[MAX_PATH];
static uint32_t count;
static HWND clock_window;
static volatile LONG open_picker;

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
    static wchar_t kept[512][MAX_PATH];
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
    if (!file) return;
    for (int i = 0; i < n; i++) fwprintf(file, L"%ls\n", kept[i]);
    fclose(file);
}

static int ours(const wchar_t *name) { return !_wcsnicmp(name, L"bk-", 3); }

// "bk-sounding-chart" reads "Sounding Chart"; other names are shown as they are.
static void title(const wchar_t *name, wchar_t out[MAX_PATH]) {
    if (!ours(name)) {
        lstrcpynW(out, name, MAX_PATH);
        return;
    }
    lstrcpynW(out, name + 3, MAX_PATH);
    int first = 1;
    for (wchar_t *c = out; *c; c++) {
        if (*c == L'-') *c = L' ';
        else if (first) *c = towupper(*c);
        first = *c == L' ';
    }
}

// GDI+, through its flat interface.
static struct {
    int(WINAPI *startup)(ULONG_PTR *, const void *, void *);
    int(WINAPI *from_file)(const wchar_t *, void **);
    int(WINAPI *width)(void *, UINT *);
    int(WINAPI *height)(void *, UINT *);
    int(WINAPI *from_scan)(int, int, int, int, void *, void **);
    int(WINAPI *graphics)(void *, void **);
    int(WINAPI *interpolation)(void *, int);
    int(WINAPI *clear)(void *, DWORD);
    int(WINAPI *attributes)(void **);
    int(WINAPI *color_key)(void *, int, BOOL, DWORD, DWORD);
    int(WINAPI *draw)(void *, void *, int, int, int, int, int, int, int, int, int, void *, void *, void *);
    int(WINAPI *to_bitmap)(void *, HBITMAP *, DWORD);
    int(WINAPI *delete_graphics)(void *);
    int(WINAPI *dispose)(void *);
    int(WINAPI *dispose_attributes)(void *);
} gp;

static int load_gdiplus(void) {
    static int ready;
    if (ready) return 1;
    HMODULE lib = LoadLibraryW(L"gdiplus.dll");
    if (!lib) return 0;
    static const char *const symbols[] = {"GdiplusStartup", "GdipCreateBitmapFromFile", "GdipGetImageWidth", "GdipGetImageHeight",
        "GdipCreateBitmapFromScan0", "GdipGetImageGraphicsContext", "GdipSetInterpolationMode", "GdipGraphicsClear",
        "GdipCreateImageAttributes", "GdipSetImageAttributesColorKeys", "GdipDrawImageRectRectI", "GdipCreateHBITMAPFromBitmap",
        "GdipDeleteGraphics", "GdipDisposeImage", "GdipDisposeImageAttributes"};
    FARPROC *slot = (FARPROC *)&gp;
    for (int i = 0; i < (int)(sizeof symbols / sizeof *symbols); i++)
        if (!(slot[i] = GetProcAddress(lib, symbols[i]))) return 0;
    struct { UINT32 version; void *log; BOOL a, b; } in = {1, NULL, FALSE, FALSE};
    ULONG_PTR token;
    ready = !gp.startup(&token, &in, NULL);
    return ready;
}

// The style's dial, `side` pixels square, on the list's background.
static HBITMAP thumbnail(const wchar_t *name, int side) {
    wchar_t file[MAX_PATH * 2 + 8];
    void *image = NULL, *canvas = NULL, *g = NULL, *keys = NULL;
    int bmp = 0;
    swprintf(file, MAX_PATH * 2 + 8, L"%ls\\%ls.png", presets, name);
    if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) {
        swprintf(file, MAX_PATH * 2 + 8, L"%ls\\%ls.bmp", presets, name);
        bmp = 1;
    }
    HBITMAP out = NULL;
    COLORREF window = GetSysColor(COLOR_WINDOW);
    DWORD back = 0xFF000000u | (GetRValue(window) << 16) | (GetGValue(window) << 8) | GetBValue(window);
    if (gp.from_scan(side, side, 0, 0x26200A /* 32bpp ARGB */, NULL, &canvas)) return NULL;
    gp.graphics(canvas, &g);
    gp.clear(g, back);
    UINT w = 0, h = 0;
    if (!gp.from_file(file, &image) && !gp.width(image, &w) && !gp.height(image, &h) && w && h) {
        if (bmp) {  // the cut colour (BGR) is see-through
            wchar_t ini[MAX_PATH * 2 + 8], value[32];
            swprintf(ini, MAX_PATH * 2 + 8, L"%ls\\%ls.ini", presets, name);
            GetPrivateProfileStringW(L"Settings", L"CutColor", L"255", value, 32, ini);
            unsigned long bgr = wcstoul(value, NULL, 0);
            DWORD cut = 0xFF000000u | ((bgr & 0xFF) << 16) | (bgr & 0xFF00) | ((bgr >> 16) & 0xFF);
            gp.attributes(&keys);
            gp.color_key(keys, 0, TRUE, cut, cut);
        }
        gp.interpolation(g, bmp ? 5 /* nearest: no fringe of cut colour */ : 7 /* bicubic */);
        UINT large = w > h ? w : h;
        int dw = (int)((uint64_t)w * side / large), dh = (int)((uint64_t)h * side / large);
        gp.draw(g, image, (side - dw) / 2, (side - dh) / 2, dw, dh, 0, 0, (int)w, (int)h, 2 /* pixels */, keys, NULL, NULL);
    }
    gp.to_bitmap(canvas, &out, back);
    if (keys) gp.dispose_attributes(keys);
    if (image) gp.dispose(image);
    gp.delete_graphics(g);
    gp.dispose(canvas);
    return out;
}

// Image lists, taken from the common controls load_controls brought in.
static struct {
    HIMAGELIST(WINAPI *create)(int, int, UINT, int, int);
    int(WINAPI *add)(HIMAGELIST, HBITMAP, HBITMAP);
    BOOL(WINAPI *destroy)(HIMAGELIST);
} il;

static int load_image_lists(void) {
    HMODULE lib = GetModuleHandleW(L"comctl32.dll");
    if (!lib) return 0;
    il.create = (void *)GetProcAddress(lib, "ImageList_Create");
    il.add = (void *)GetProcAddress(lib, "ImageList_Add");
    il.destroy = (void *)GetProcAddress(lib, "ImageList_Destroy");
    return il.create && il.add && il.destroy;
}

static int selected_item(HWND list, LVITEMW *item) {
    ZeroMemory(item, sizeof *item);
    item->iItem = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    item->mask = LVIF_PARAM;
    return item->iItem >= 0 && ListView_GetItem(list, item);
}

static LRESULT CALLBACK picker_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    HWND list = GetDlgItem(h, LIST_ID), button = GetDlgItem(h, FAVORITE_ID);
    LVITEMW item;
    if (msg == WM_NOTIFY && ((NMHDR *)l)->idFrom == LIST_ID && ((NMHDR *)l)->code == LVN_ITEMCHANGED) {
        NMLISTVIEW *change = (NMLISTVIEW *)l;
        if ((change->uNewState & LVIS_SELECTED) && !(change->uOldState & LVIS_SELECTED)) {
            const wchar_t *name = names[change->lParam];
            SetWindowTextW(button, is_favorite(name) ? L"Remove from favorites" : L"Add to favorites");
            EnableWindow(button, TRUE);
            if (lstrcmpiW(name, current)) {
                lstrcpyW(current, name);
                lstrcpyW(chosen, name);
                PostMessageW(clock_window, WM_APP, 0, 0);
            }
        }
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == FAVORITE_ID && selected_item(list, &item)) {
        const wchar_t *name = names[item.lParam];
        int on = !is_favorite(name);
        set_favorite(name, on);
        item.mask = LVIF_GROUPID;
        item.iGroupId = on ? FAVORITES : ours(name) ? OURS : OTHERS;
        ListView_SetItem(list, &item);
        ListView_EnsureVisible(list, item.iItem, FALSE);
        SetWindowTextW(button, on ? L"Remove from favorites" : L"Add to favorites");
        SetFocus(list);
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDCANCEL) { DestroyWindow(h); return 0; }
    return DefWindowProcW(h, msg, w, l);
}

static void fill(HWND list, HIMAGELIST images, int side) {
    static wchar_t *const headers[] = {L"Favorites", L"BloodClock", L"Other faces"};
    for (int i = 0; i < 3; i++) {
        LVGROUP group = {sizeof group};
        group.mask = LVGF_HEADER | LVGF_GROUPID;
        group.pszHeader = headers[i];
        group.iGroupId = i;
        ListView_InsertGroup(list, -1, &group);
    }
    ListView_EnableGroupView(list, TRUE);
    int at = -1;
    for (uint32_t i = 0; i < count; i++) {
        HBITMAP b = images && load_gdiplus() ? thumbnail(names[i], side) : NULL;
        int image = b ? il.add(images, b, NULL) : -1;
        if (b) DeleteObject(b);
        wchar_t label[MAX_PATH];
        title(names[i], label);
        LVITEMW item = {0};
        item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM | LVIF_GROUPID;
        item.iItem = (int)i;
        item.pszText = label;
        item.iImage = image;
        item.lParam = i;
        item.iGroupId = is_favorite(names[i]) ? FAVORITES : ours(names[i]) ? OURS : OTHERS;
        int row = ListView_InsertItem(list, &item);
        if (!lstrcmpiW(names[i], current)) at = row;
    }
    if (at >= 0) {
        ListView_SetItemState(list, at, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, at, FALSE);
    }
}

static DWORD WINAPI picker(void *unused) {
    (void)unused;
    load_controls();
    list_styles();
    HWND h = open_window(L"bc_faces", L"Choose a face", picker_proc, scaled(WIDTH), scaled(HEIGHT));
    HFONT f = font();
    HWND list = child(h, WC_LISTVIEWW, L"", WS_TABSTOP | WS_VSCROLL | LVS_ICON | LVS_SINGLESEL | LVS_AUTOARRANGE | LVS_SHOWSELALWAYS,
                      LIST_ID, 0, 0, WIDTH, HEIGHT - 46, f);
    HWND button = child(h, L"BUTTON", L"Add to favorites", WS_TABSTOP, FAVORITE_ID, 12, HEIGHT - 36, 180, 26, f);
    child(h, L"BUTTON", L"Close", WS_TABSTOP, IDCANCEL, WIDTH - 92, HEIGHT - 36, 80, 26, f);
    EnableWindow(button, FALSE);
    int side = scaled(THUMB);
    HIMAGELIST images = load_image_lists() ? il.create(side, side, ILC_COLOR32, (int)count, 16) : NULL;
    ListView_SetExtendedListViewStyle(list, LVS_EX_DOUBLEBUFFER);
    ListView_SetImageList(list, images, LVSIL_NORMAL);
    ListView_SetIconSpacing(list, side + scaled(28), side + scaled(44));
    fill(list, images, side);
    SetFocus(list);
    serve(h);
    if (images) il.destroy(images);
    DeleteObject(f);
    free(names);
    names = NULL;
    open_picker = 0;
    return 0;
}

// The style at `index` in name order, as UTF-8; 0 past the last.
uint32_t clock_style_at(uint32_t index, uint8_t *out, size_t n) {
    list_styles();
    int bytes = index < count ? WideCharToMultiByte(CP_UTF8, 0, names[index], -1, (char *)out, (int)n, NULL, NULL) : 0;
    free(names);
    names = NULL;
    return bytes > 0 ? (uint32_t)bytes - 1 : 0;
}

// Open the picker for the clock window `owner`, once.
void faces_open(HWND owner) {
    clock_window = owner;
    if (InterlockedExchange(&open_picker, 1)) return;
    HANDLE t = CreateThread(NULL, 0, picker, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else open_picker = 0;
}
