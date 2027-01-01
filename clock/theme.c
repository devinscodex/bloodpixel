// The theme's colours, set from Blood, and the menu drawn in them.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "palette.h"

void agenda_recolour(void);

wchar_t theme_name[64] = L"Blood";
static uint32_t given[5] = {0x110809, 0x1D0D0F, 0xB3121F, 0xE8DCC8, 0x8F7B72};  // back card accent text muted

static uint32_t mix(uint32_t a, uint32_t b, int percent) {
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8)
        out |= ((((a >> shift) & 255) * (100 - percent) + ((b >> shift) & 255) * percent) / 100) << shift;
    return out;
}

uint32_t shade(int role) {
    switch (role) {
    case INK_BACK: return given[0];
    case INK_CARD: return given[1];
    case INK_HOVER: return mix(given[1], given[2], 22);
    case INK_ACCENT: return given[2];
    case INK_DEEP: return mix(given[2], given[0], 48);
    case INK_TEXT: return given[3];
    case INK_MUTED: return given[4];
    default: return mix(given[4], given[0], 40);  // FAINT
    }
}

COLORREF tint(int role) {
    uint32_t c = shade(role);
    return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
}

static HBRUSH back;

void clock_theme(uint32_t b, uint32_t card, uint32_t accent, uint32_t text, uint32_t muted, const uint8_t *name, size_t n) {
    uint32_t next[5] = {b, card, accent, text, muted};
    int recoloured = memcmp(given, next, sizeof given);
    memcpy(given, next, sizeof given);
    int chars = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)name, (int)n, theme_name, 63) : 0;
    theme_name[chars] = 0;
    if (back) DeleteObject(back), back = NULL;
    if (recoloured) agenda_recolour();
}

enum { ITEMS = 160 };

typedef struct {
    wchar_t text[96];
    int separator, submenu;
} Item;

static Item *items;  // while a menu is open
static int used;
static HFONT font;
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
        box(d->hDC, r, (d->itemState & ODS_SELECTED) && !it->separator ? tint(INK_DEEP) : tint(INK_BACK));
        if (it->separator) {
            RECT line = {r.left + dpi(12), (r.top + r.bottom) / 2, r.right - dpi(12), (r.top + r.bottom) / 2 + 1};
            box(d->hDC, line, tint(INK_DEEP));
            return TRUE;
        }
        HGDIOBJ old = SelectObject(d->hDC, font), brush = SelectObject(d->hDC, GetStockObject(DC_BRUSH)), pen = SelectObject(d->hDC, GetStockObject(NULL_PEN));
        SetDCBrushColor(d->hDC, tint(INK_ACCENT));
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, tint(INK_TEXT));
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
            SetDCBrushColor(d->hDC, tint(INK_TEXT));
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
    if (!back) back = CreateSolidBrush(tint(INK_BACK));
    if (!font) {
        dark_menus();
        font = CreateFontW(-dpi(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    }
    used = 0;
    items = malloc(ITEMS * sizeof *items);
    if (items) take(menu);  // else the menu keeps Windows' look
    below = (WNDPROC)SetWindowLongPtrW(owner, GWLP_WNDPROC, (LONG_PTR)drawing);
}

void theme_end(HWND owner) {
    SetWindowLongPtrW(owner, GWLP_WNDPROC, (LONG_PTR)below);
    free(items);
    items = NULL;
}
