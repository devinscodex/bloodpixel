// The clock's menu in its own colours: every item is drawn here.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>

#define BACK RGB(0x17, 0x0A, 0x0C)
#define PICK RGB(0x6E, 0x0C, 0x16)
#define BLOOD RGB(0xD0, 0x1C, 0x2A)
#define BONE RGB(0xE8, 0xDC, 0xC8)
#define RULE RGB(0x4A, 0x12, 0x18)

enum { ITEMS = 160 };

typedef struct {
    wchar_t text[96];
    int separator, submenu;
} Item;

static Item items[ITEMS];
static int used;
static HFONT font;
static HBRUSH back;
static WNDPROC below;

static int dpi(int v) {
    HDC dc = GetDC(NULL);
    int d = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return MulDiv(v, d, 96);
}

static void take(HMENU menu) {
    MENUINFO info = {sizeof info, MIM_BACKGROUND, 0, 0, back};
    SetMenuInfo(menu, &info);
    int n = GetMenuItemCount(menu);
    for (int i = 0; i < n && used < ITEMS; i++) {
        Item *it = &items[used];
        MENUITEMINFOW m = {sizeof m};
        m.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU;
        m.dwTypeData = it->text;
        m.cch = 96;
        it->text[0] = 0;
        if (!GetMenuItemInfoW(menu, i, TRUE, &m)) continue;
        it->separator = (m.fType & MFT_SEPARATOR) != 0;
        it->submenu = m.hSubMenu != NULL;
        HMENU sub = m.hSubMenu;
        m.fMask = MIIM_FTYPE | MIIM_DATA;
        m.fType = MFT_OWNERDRAW | (it->separator ? MFT_SEPARATOR : 0);
        m.dwItemData = (ULONG_PTR)it;
        SetMenuItemInfoW(menu, i, TRUE, &m);
        used++;
        if (sub) take(sub);
    }
}

static void box(HDC dc, RECT r, COLORREF color) {
    SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, NULL, 0, NULL);
}

static LRESULT CALLBACK drawing(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_MEASUREITEM && ((MEASUREITEMSTRUCT *)l)->CtlType == ODT_MENU) {
        MEASUREITEMSTRUCT *m = (MEASUREITEMSTRUCT *)l;
        Item *it = (Item *)m->itemData;
        HDC dc = GetDC(h);
        HGDIOBJ old = SelectObject(dc, font);
        SIZE size = {0};
        GetTextExtentPoint32W(dc, it->text, lstrlenW(it->text), &size);
        SelectObject(dc, old);
        ReleaseDC(h, dc);
        m->itemWidth = size.cx + dpi(56);
        m->itemHeight = it->separator ? dpi(9) : dpi(28);
        return TRUE;
    }
    if (msg == WM_DRAWITEM && ((DRAWITEMSTRUCT *)l)->CtlType == ODT_MENU) {
        DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)l;
        Item *it = (Item *)d->itemData;
        RECT r = d->rcItem;
        box(d->hDC, r, (d->itemState & ODS_SELECTED) && !it->separator ? PICK : BACK);
        if (it->separator) {
            RECT line = {r.left + dpi(12), (r.top + r.bottom) / 2, r.right - dpi(12), (r.top + r.bottom) / 2 + 1};
            box(d->hDC, line, RULE);
            return TRUE;
        }
        HGDIOBJ old = SelectObject(d->hDC, font), brush = SelectObject(d->hDC, GetStockObject(DC_BRUSH)), pen = SelectObject(d->hDC, GetStockObject(NULL_PEN));
        SetDCBrushColor(d->hDC, BLOOD);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, BONE);
        int mid = (r.top + r.bottom) / 2;
        if (d->itemState & ODS_CHECKED) {  // a drop of blood
            int x = r.left + dpi(17), size = dpi(5);
            POINT point[3] = {{x, mid - size * 2 + 1}, {x + size - 1, mid - 1}, {x - size + 1, mid - 1}};
            Polygon(d->hDC, point, 3);
            Ellipse(d->hDC, x - size, mid - size + dpi(1), x + size + 1, mid + size + dpi(2));
        }
        RECT text = {r.left + dpi(32), r.top, r.right - dpi(20), r.bottom};
        DrawTextW(d->hDC, it->text, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        if (it->submenu) {
            SetDCBrushColor(d->hDC, BONE);
            int x = r.right - dpi(14), size = dpi(4);
            POINT point[3] = {{x, mid - size}, {x + size, mid}, {x, mid + size}};
            Polygon(d->hDC, point, 3);
        }
        SelectObject(d->hDC, pen);
        SelectObject(d->hDC, brush);
        SelectObject(d->hDC, old);
        // Keeps Windows from drawing its own arrow over ours.
        ExcludeClipRect(d->hDC, r.left, r.top, r.right, r.bottom);
        return TRUE;
    }
    return CallWindowProcW(below, h, msg, w, l);
}

// The menu's frame follows the app's dark mode, which Windows only offers by
// ordinal (uxtheme 135). Without it the menu keeps a light edge.
static void dark_menus(void) {
    HMODULE lib = LoadLibraryW(L"uxtheme.dll");
    int(WINAPI * prefer)(int) = lib ? (void *)GetProcAddress(lib, MAKEINTRESOURCEA(135)) : NULL;
    if (prefer) prefer(2);
}

// Draw `menu` for `owner` until theme_end.
void theme_begin(HWND owner, HMENU menu) {
    if (!back) {
        dark_menus();
        back = CreateSolidBrush(BACK);
        font = CreateFontW(-dpi(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    }
    used = 0;
    take(menu);
    below = (WNDPROC)SetWindowLongPtrW(owner, GWLP_WNDPROC, (LONG_PTR)drawing);
}

void theme_end(HWND owner) { SetWindowLongPtrW(owner, GWLP_WNDPROC, (LONG_PTR)below); }
