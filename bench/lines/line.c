// The C port of bpx.line, and the timer for every implementation with a C
// calling convention (Blood's, this one, the assembly one).
#define _POSIX_C_SOURCE 199309L
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef void line_fn(uint8_t *, size_t, uint32_t, float, float, float, float, float, uint32_t);
line_fn bpx_line, box_line, asm_line;

static inline uint8_t mix(float src, uint8_t under, float keep) {
    float v = src + (float)under * keep + 0.5f;
    return (uint8_t)(v < 255.0f ? v : 255.0f);
}

static inline size_t clamp_to(float v, size_t limit) { return (size_t)fminf(fmaxf(v, 0.0f), (float)limit); }

static void c_line(uint8_t *out, size_t len, uint32_t w, float x0, float y0, float x1, float y1, float width, uint32_t rgba) {
    size_t h = len / ((size_t)w * 4);
    float half = width / 2.0f, pad = half + 1.0f;
    float outer = (half + 0.5f) * (half + 0.5f);
    float inner = half > 0.5f ? (half - 0.5f) * (half - 0.5f) : -1.0f;
    float vx = x1 - x0, vy = y1 - y0, len2 = vx * vx + vy * vy;
    float r = (float)(rgba >> 24), g = (float)(rgba >> 16 & 255), b = (float)(rgba >> 8 & 255), ink = (float)(rgba & 255);
    size_t left = clamp_to(fminf(x0, x1) - pad, w), right = clamp_to(fmaxf(x0, x1) + pad + 1.0f, w);
    size_t top = clamp_to(fminf(y0, y1) - pad, h), bottom = clamp_to(fmaxf(y0, y1) + pad + 1.0f, h);
    for (size_t y = top; y < bottom; y++) {
        float py = (float)y + 0.5f - y0;
        for (size_t x = left; x < right; x++) {
            float px = (float)x + 0.5f - x0;
            float t = len2 > 0.0f ? fminf(fmaxf((px * vx + py * vy) / len2, 0.0f), 1.0f) : 0.0f;
            float dx = px - vx * t, dy = py - vy * t, d2 = dx * dx + dy * dy;
            if (d2 >= outer) continue;
            float cover = d2 <= inner ? 1.0f : fminf(half + 0.5f - sqrtf(d2), 1.0f);
            float a = cover * ink / 255.0f, keep = 1.0f - a;
            uint8_t *p = out + (y * w + x) * 4;
            p[0] = mix(r * a, p[0], keep);
            p[1] = mix(g * a, p[1], keep);
            p[2] = mix(b * a, p[2], keep);
            p[3] = mix(a * 255.0f, p[3], keep);
        }
    }
}

enum { W = 440, BYTES = W * W * 4, CALLS = 2000 };
static uint8_t px[BYTES];

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

static uint64_t fnv(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603u;
    while (n--) h = (h ^ *p++) * 1099511628211u;
    return h;
}

int main(int argc, char **argv) {
    const char *who = argc > 1 ? argv[1] : "c";
    // "blood" is the same kernel as the others; "bpx" is the library's, which skips empty pixels.
    line_fn *volatile f = !strcmp(who, "blood") ? box_line : !strcmp(who, "bpx") ? bpx_line : !strcmp(who, "asm") ? asm_line : c_line;
    double best = 1e18;
    for (int round = 0; round < 5; round++) {
        memset(px, 0, sizeof px);
        double start = now();
        for (int i = 0; i < CALLS; i++) f(px, BYTES, W, 20.0f, 30.0f, 420.0f, 410.0f, 8.0f, 0xE8DCC8C0u);
        double took = (now() - start) / CALLS;
        if (took < best) best = took;
    }
    memset(px, 0, sizeof px);  // the check: one line on a clear buffer
    f(px, BYTES, W, 20.0f, 30.0f, 420.0f, 410.0f, 8.0f, 0xE8DCC8C0u);
    printf("%.0f %016llx\n", best, (unsigned long long)fnv(px, sizeof px));
    return 0;
}
