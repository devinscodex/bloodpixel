// The theme's colours by use.
#include <windows.h>
#include <stdint.h>

enum { INK_BACK, INK_CARD, INK_HOVER, INK_ACCENT, INK_DEEP, INK_TEXT, INK_MUTED, INK_FAINT };

uint32_t shade(int role);  // 0xRRGGBB
COLORREF tint(int role);
