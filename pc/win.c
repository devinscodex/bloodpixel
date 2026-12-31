// BloodPC's window: what this machine is, and the benchmarks measured in pc.blood.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <initguid.h>
#include <dxgi.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <iphlpapi.h>
#include <powrprof.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <intrin.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

// The blood theme (clock/theme.c).
#define BACK RGB(0x11, 0x08, 0x09)
#define CARD RGB(0x1D, 0x0D, 0x0F)
#define ACCENT RGB(0xB3, 0x12, 0x1F)
#define INK RGB(0xE8, 0xDC, 0xC8)
#define MUTED RGB(0x8F, 0x7B, 0x72)

#define GIB 1073741824.0

// Control ids start past IDOK and IDCANCEL, which Enter and Escape send.
enum { SUMMARY = 10, BENCH, GPU, COPY, RUN, TEXT, BUTTONS = TEXT - SUMMARY };
enum { TESTS = 8, STAGE = WM_APP, RESULT };

// In the order of the constants in pc.blood.
static const struct { const wchar_t *name, *unit, *key; int less; } tests[TESTS] = {
    {L"CPU 1 thread, integer", L"MOPS", L"int1", 0},
    {L"CPU 1 thread, float", L"MFLOPS", L"float1", 0},
    {L"CPU all threads, integer", L"MOPS", L"int", 0},
    {L"CPU all threads, float", L"MFLOPS", L"float", 0},
    {L"Memory read", L"GB/s", L"read", 0},
    {L"Memory write", L"GB/s", L"write", 0},
    {L"Memory copy", L"GB/s", L"copy", 0},
    {L"Memory latency", L"ns", L"latency", 1},
};

static HWND window, box, buttons[BUTTONS];
static HANDLE go;
static HFONT font, title;
static int page = SUMMARY, stage = -1, unit;
static double fresh[TESTS], best[TESTS];

static wchar_t text[16384];
static size_t used;

static void say(const wchar_t *format, ...) {
    va_list args;
    va_start(args, format);
    int n = _vsnwprintf(text + used, sizeof text / sizeof *text - 3 - used, format, args);
    va_end(args);
    used = n < 0 ? sizeof text / sizeof *text - 3 : used + n;
    wcscpy(text + used, L"\r\n");
    used += 2;
}

static void field(const wchar_t *label, const wchar_t *format, ...) {
    wchar_t value[512];
    va_list args;
    va_start(args, format);
    _vsnwprintf(value, 511, format, args);
    va_end(args);
    value[511] = 0;
    say(L"%-12ls %ls", label, value);
}

// A registry string under HKLM, without the padding some firmware adds; 0 when
// absent or empty.
static int reg_text(const wchar_t *key, const wchar_t *name, wchar_t *out, DWORD chars) {
    DWORD bytes = chars * sizeof *out;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, NULL, out, &bytes) != ERROR_SUCCESS) return 0;
    size_t n = wcslen(out);
    while (n && out[n - 1] == L' ') out[--n] = 0;
    return n != 0;
}

static void windows_lines(void) {
    const wchar_t *key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t name[128], version[32] = L"", build[16];
    DWORD revision, bytes = sizeof revision;
    if (reg_text(key, L"ProductName", name, 128) && reg_text(key, L"CurrentBuildNumber", build, 16)) {
        // The registry still says 10 on Windows 11.
        wchar_t *ten = wcsstr(name, L"Windows 10");
        if (ten && _wtoi(build) >= 22000) ten[9] = L'1';
        reg_text(key, L"DisplayVersion", version, 32);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"UBR", RRF_RT_REG_DWORD, NULL, &revision, &bytes) == ERROR_SUCCESS)
            field(L"Windows", L"%ls %ls (build %ls.%lu)", name, version, build, revision);
        else field(L"Windows", L"%ls %ls (build %ls)", name, version, build);
    }
    ULONGLONG minutes = GetTickCount64() / 60000;
    field(L"Uptime", L"%llu d %llu h %llu min", minutes / 1440, minutes / 60 % 24, minutes % 60);
}

static void board_lines(void) {
    const wchar_t *key = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    static const struct { const wchar_t *label, *maker, *model; } rows[] = {
        {L"System", L"SystemManufacturer", L"SystemProductName"},
        {L"Motherboard", L"BaseBoardManufacturer", L"BaseBoardProduct"},
        {L"BIOS", L"BIOSVendor", L"BIOSVersion"},
    };
    for (int i = 0; i < 3; i++) {
        wchar_t maker[128] = L"", model[128] = L"";
        int a = reg_text(key, rows[i].maker, maker, 128), b = reg_text(key, rows[i].model, model, 128);
        if (a || b) field(rows[i].label, L"%ls%ls%ls", maker, a && b ? L" " : L"", model);
    }
}

typedef struct {
    ULONG number, max_mhz, current_mhz, limit_mhz, max_idle, current_idle;
} Power;

static void cpu_lines(void) {
    wchar_t name[128];
    if (reg_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", name, 128)) field(L"CPU", L"%ls", name);

    DWORD bytes = 0, cores = 0;
    // Caches by level and kind: L1 data, L1 instruction, L2, L3.
    struct { int count; uint64_t total; DWORD size; int mixed; } cache[4] = {0};
    GetLogicalProcessorInformationEx(RelationAll, NULL, &bytes);
    uint8_t *all = malloc(bytes);
    if (all && GetLogicalProcessorInformationEx(RelationAll, (void *)all, &bytes)) {
        for (DWORD at = 0; at < bytes;) {
            SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *r = (void *)(all + at);
            if (r->Relationship == RelationProcessorCore) cores++;
            if (r->Relationship == RelationCache && r->Cache.Level >= 1 && r->Cache.Level <= 3) {
                int i = r->Cache.Level == 1 ? r->Cache.Type == CacheInstruction : r->Cache.Level;
                if (cache[i].count && cache[i].size != r->Cache.CacheSize) cache[i].mixed = 1;
                cache[i].count++;
                cache[i].size = r->Cache.CacheSize;
                cache[i].total += r->Cache.CacheSize;
            }
            at += r->Size;
        }
    }
    free(all);
    DWORD threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (cores) field(L"Cores", L"%lu cores, %lu threads", cores, threads);

    SYSTEM_INFO system;
    GetSystemInfo(&system);
    Power *power = calloc(system.dwNumberOfProcessors, sizeof *power);
    if (power && CallNtPowerInformation(ProcessorInformation, NULL, 0, power, system.dwNumberOfProcessors * sizeof *power) == 0) {
        ULONG base = 0, now = 0;
        for (DWORD i = 0; i < system.dwNumberOfProcessors; i++) {
            if (power[i].max_mhz > base) base = power[i].max_mhz;
            if (power[i].current_mhz > now) now = power[i].current_mhz;
        }
        if (base) field(L"Base clock", L"%lu MHz", base);
        if (now) field(L"Clock now", L"%lu MHz (as the Windows power API reports it)", now);
    }
    free(power);

    int r[4], seven[4] = {0};
    __cpuid(r, 0);
    int leaves = r[0];
    __cpuid(r, 1);
    if (leaves >= 7) __cpuidex(seven, 7, 0);
    // AVX also needs Windows to save its registers.
    int avx = IsProcessorFeaturePresent(39), avx2 = IsProcessorFeaturePresent(40), avx512 = IsProcessorFeaturePresent(41);
    const struct { const wchar_t *name; int has; } sets[] = {
        {L"SSE", r[3] >> 25 & 1}, {L"SSE2", r[3] >> 26 & 1}, {L"SSE3", r[2] & 1}, {L"SSSE3", r[2] >> 9 & 1},
        {L"SSE4.1", r[2] >> 19 & 1}, {L"SSE4.2", r[2] >> 20 & 1}, {L"AES", r[2] >> 25 & 1}, {L"SHA", seven[1] >> 29 & 1},
        {L"AVX", avx}, {L"FMA3", avx && (r[2] >> 12 & 1)}, {L"AVX2", avx2}, {L"AVX-512F", avx512},
    };
    wchar_t list[160] = L"";
    for (int i = 0; i < 12; i++)
        if (sets[i].has) wcscat(wcscat(list, list[0] ? L" " : L""), sets[i].name);
    if (list[0]) field(L"Instructions", L"%ls", list);

    static const wchar_t *const levels[] = {L"L1 data", L"L1 code", L"L2 cache", L"L3 cache"};
    for (int i = 0; i < 4; i++) {
        if (!cache[i].count) continue;
        if (cache[i].count > 1 && !cache[i].mixed)
            field(levels[i], L"%llu KB (%d x %lu KB)", cache[i].total / 1024, cache[i].count, cache[i].size / 1024);
        else field(levels[i], L"%llu KB", cache[i].total / 1024);
    }
}

// String `index` of the SMBIOS structure whose text starts at `s`.
static const char *smbios_string(const uint8_t *s, const uint8_t *end, int index) {
    if (!index) return "";
    while (--index && s < end && *s) s += strnlen((const char *)s, end - s) + 1;
    return s < end ? (const char *)s : "";
}

static unsigned word(const uint8_t *p) { return p[0] | p[1] << 8; }

static void memory_lines(void) {
    MEMORYSTATUSEX m = {sizeof m};
    ULONGLONG installed;
    if (GetPhysicallyInstalledSystemMemory(&installed)) field(L"RAM", L"%.1f GiB installed", installed / 1048576.0);
    if (GlobalMemoryStatusEx(&m))
        field(L"RAM used", L"%.1f of %.1f GiB usable (%lu%%)", (m.ullTotalPhys - m.ullAvailPhys) / GIB, m.ullTotalPhys / GIB, m.dwMemoryLoad);

    DWORD bytes = GetSystemFirmwareTable('RSMB', 0, NULL, 0);
    uint8_t *table = malloc(bytes);
    if (bytes < 8 || !table || GetSystemFirmwareTable('RSMB', 0, table, bytes) != bytes) {
        free(table);
        return;
    }
    const uint8_t *p = table + 8, *end = table + bytes;
    int slots = 0, filled = 0;
    while (p + 4 <= end && p[0] != 127 && p[1] >= 4 && p + p[1] <= end) {
        const uint8_t *strings = p + p[1], *next = strings;
        while (next + 1 < end && (next[0] || next[1])) next++;
        if (p[0] == 17 && p[1] >= 0x15) {  // memory device
            slots++;
            unsigned size = word(p + 0x0C);
            double mib = size == 0xFFFF ? 0 : size & 0x8000 ? (size & 0x7FFF) / 1024.0 : size;
            if (size == 0x7FFF && p[1] >= 0x20) mib = word(p + 0x1C) | (word(p + 0x1E) & 0x7FFF) << 16;
            if (size) {
                filled++;
                unsigned speed = p[1] >= 0x17 ? word(p + 0x15) : 0, set = p[1] >= 0x22 ? word(p + 0x20) : 0;
                wchar_t rate[64] = L"";
                if (set && set != 0xFFFF) swprintf(rate, 64, L", %u MT/s", set);
                if (speed && speed != 0xFFFF && speed != set) swprintf(rate + wcslen(rate), 32, L" (rated %u)", speed);
                const char *maker = p[1] >= 0x18 ? smbios_string(strings, end, p[0x17]) : "";
                if (!strcmp(maker, "Unknown")) maker = "";
                field(L"Module", L"%hs %hs: %.0f GiB%ls %hs%hs%hs", smbios_string(strings, end, p[0x11]), smbios_string(strings, end, p[0x10]),
                      mib / 1024, rate, maker, *maker ? " " : "", p[1] >= 0x1B ? smbios_string(strings, end, p[0x1A]) : "");
            }
        }
        p = next + 2;
    }
    if (slots) field(L"RAM slots", L"%d of %d filled", filled, slots);
    free(table);
}

// DXGI lists an indirect display (DisplayLink and the like) as a second copy of
// the card that renders for it.
static int indirect_display(LUID luid) {
    D3DKMT_OPENADAPTERFROMLUID open = {luid, 0};
    if (D3DKMTOpenAdapterFromLuid(&open) < 0) return 0;
    D3DKMT_ADAPTERTYPE type = {0};
    D3DKMT_QUERYADAPTERINFO query = {open.hAdapter, KMTQAITYPE_ADAPTERTYPE, &type, sizeof type};
    int indirect = D3DKMTQueryAdapterInfo(&query) >= 0 && type.IndirectDisplayDevice;
    D3DKMT_CLOSEADAPTER shut = {open.hAdapter};
    D3DKMTCloseAdapter(&shut);
    return indirect;
}

// Name, memory and driver of each real adapter; `full` for the GPU page.
static void gpu_lines(int full) {
    IDXGIFactory1 *factory;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) return;
    IDXGIAdapter1 *adapter;
    for (UINT i = 0; IDXGIFactory1_EnumAdapters1(factory, i, &adapter) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !indirect_display(d.AdapterLuid)) {
            field(L"GPU", L"%ls", d.Description);
            field(L"  VRAM", L"%.1f GiB dedicated, %.1f GiB shared", d.DedicatedVideoMemory / GIB, d.SharedSystemMemory / GIB);
            LARGE_INTEGER v;
            if (SUCCEEDED(IDXGIAdapter1_CheckInterfaceSupport(adapter, &IID_IDXGIDevice, &v)))
                field(L"  Driver", L"%u.%u.%u.%u", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
            if (full) field(L"  PCI ID", L"vendor %04X, device %04X, revision %02X", d.VendorId, d.DeviceId, d.Revision);
        }
        IDXGIAdapter1_Release(adapter);
    }
    IDXGIFactory1_Release(factory);
}

static void display_lines(void) {
    DISPLAY_DEVICEW d = {sizeof d};
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &d, 0); i++) {
        DEVMODEW mode = {0};
        mode.dmSize = sizeof mode;
        if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || !EnumDisplaySettingsW(d.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) continue;
        wchar_t rate[32] = L"";
        if (mode.dmDisplayFrequency > 1) swprintf(rate, 32, L" @ %lu Hz", mode.dmDisplayFrequency);
        field(L"Display", L"%lu x %lu%ls%ls", mode.dmPelsWidth, mode.dmPelsHeight, rate,
              d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE ? L" (primary)" : L"");
    }
}

// Local drives only: a lost network share would stall the window.
static void disk_lines(void) {
    wchar_t drives[512];
    DWORD n = GetLogicalDriveStringsW(511, drives);
    if (!n || n > 511) return;
    for (wchar_t *d = drives; *d; d += wcslen(d) + 1) {
        UINT type = GetDriveTypeW(d);
        ULARGE_INTEGER total, avail;
        if ((type != DRIVE_FIXED && type != DRIVE_REMOVABLE) || !GetDiskFreeSpaceExW(d, NULL, &total, &avail)) continue;
        wchar_t label[64] = L"", system[32] = L"";
        GetVolumeInformationW(d, label, 64, NULL, NULL, NULL, system, 32);
        field(L"Disk", L"%.2ls %.1f GiB free of %.1f GiB %ls %ls", d, avail.QuadPart / GIB, total.QuadPart / GIB, system, label);
    }
}

// IPv4 addresses of the adapters that have a gateway.
static void ip_lines(void) {
    ULONG bytes = 32768, flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    IP_ADAPTER_ADDRESSES *all = malloc(bytes);
    ULONG result = ERROR_NOT_ENOUGH_MEMORY;
    for (int tries = 0; all && tries < 3; tries++) {
        result = GetAdaptersAddresses(AF_INET, flags, NULL, all, &bytes);
        if (result != ERROR_BUFFER_OVERFLOW) break;
        free(all);
        all = malloc(bytes);
    }
    for (IP_ADAPTER_ADDRESSES *a = result == NO_ERROR ? all : NULL; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            const uint8_t *b = (const uint8_t *)&((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr;
            field(L"IP", L"%u.%u.%u.%u (%ls)", b[0], b[1], b[2], b[3], a->FriendlyName);
        }
    }
    free(all);
}

static void bench_file(wchar_t out[MAX_PATH], int make) {
    wchar_t home[MAX_PATH - 20];
    out[0] = 0;
    DWORD n = GetEnvironmentVariableW(L"APPDATA", home, MAX_PATH - 20);
    if (!n || n >= MAX_PATH - 20) return;
    swprintf(out, MAX_PATH, L"%ls\\bpx", home);
    if (make) CreateDirectoryW(out, NULL);
    wcscat(out, L"\\bench.txt");
}

static void load_best(void) {
    wchar_t name[MAX_PATH], line[64];
    bench_file(name, 0);
    FILE *file = _wfopen(name, L"r");
    if (!file) return;
    while (fgetws(line, 64, file)) {
        wchar_t *eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < TESTS; i++)
            if (!wcscmp(line, tests[i].key)) best[i] = wcstod(eq + 1, NULL);
    }
    fclose(file);
}

static void save_best(void) {
    wchar_t name[MAX_PATH];
    bench_file(name, 1);
    FILE *file = _wfopen(name, L"w");
    if (!file) return;
    for (int i = 0; i < TESTS; i++)
        if (best[i] > 0) fwprintf(file, L"%ls=%.3f\n", tests[i].key, best[i]);
    fclose(file);
}

static void number(wchar_t out[32], double value, const wchar_t *unit_of) {
    if (value > 0) swprintf(out, 32, value < 1000 ? L"%.1f %ls" : L"%.0f %ls", value, unit_of);
    else wcscpy(out, L"-");
}

static void bench_lines(void) {
    say(L"%-27ls %14ls %14ls", L"Test", L"This run", L"Best");
    for (int i = 0; i < TESTS; i++) {
        wchar_t now[32], top[32];
        number(now, fresh[i], tests[i].unit);
        number(top, best[i], tests[i].unit);
        say(L"%-27ls %14ls %14ls", tests[i].name, now, top);
    }
    say(L"");
    if (stage >= 0) {
        wchar_t bar[TESTS * 3 + 1] = {0};
        for (int i = 0; i < TESTS * 3; i++) bar[i] = i < stage * 3 ? L'\x2588' : L'\x2591';
        say(L"%ls  %d of %d: %ls", bar, stage + 1, TESTS, tests[stage].name);
    } else say(L"Run takes about 12 seconds. Close other programs for steadier numbers.");
    say(L"");
    say(L"MOPS    million integer operations a second (multiply, add, shift, xor).");
    say(L"MFLOPS  million double multiplies and adds a second.");
    say(L"        All threads runs the same loop on every logical processor.");
    say(L"GB/s    billion bytes a second, all threads, through a 256 MiB buffer.");
    say(L"        A copy counts each byte once.");
    say(L"ns      time of one dependent load from a random place in 256 MiB,");
    say(L"        TLB misses included. Lower is better; higher is better elsewhere.");
    say(L"");
    say(L"These are BloodPC's own loops, written in Blood. The numbers compare runs");
    say(L"of this program only, not CPU-Z or any other benchmark.");
}

static void show(void) {
    used = 0;
    text[0] = 0;
    if (page == BENCH) bench_lines();
    else if (page == GPU) {
        gpu_lines(1);
        say(L"");
        say(L"Information only: BloodPC has no GPU benchmark and reads no GPU sensors");
        say(L"(temperature, clocks, fans or load).");
    } else {
        windows_lines();
        board_lines();
        cpu_lines();
        memory_lines();
        gpu_lines(0);
        display_lines();
        disk_lines();
        ip_lines();
    }
    int top = (int)SendMessageW(box, EM_GETFIRSTVISIBLELINE, 0, 0);
    SetWindowTextW(box, text);
    InvalidateRect(box, NULL, TRUE);
    if (page == BENCH) SendMessageW(box, EM_LINESCROLL, 0, top);
}

static void turn(int to) {
    page = to;
    ShowWindow(buttons[RUN - SUMMARY], to == BENCH ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < BUTTONS; i++) InvalidateRect(buttons[i], NULL, TRUE);
    SetWindowTextW(box, L"");
    show();
}

static void copy(void) {
    if (!OpenClipboard(window)) return;
    int n = GetWindowTextLengthW(box) + 1;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t));
    if (memory) {
        GetWindowTextW(box, GlobalLock(memory), n);
        GlobalUnlock(memory);
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

static int px(int v) { return MulDiv(v, unit, 96); }

static void arrange(void) {
    RECT r;
    GetClientRect(window, &r);
    for (int i = 0, x = px(16); i < BUTTONS; i++) {
        int wide = px(i == BENCH - SUMMARY ? 120 : 90);
        if (i == COPY - SUMMARY) x = r.right - px(16) - 2 * wide - px(8);
        MoveWindow(buttons[i], x, px(52), wide, px(30), TRUE);
        x += wide + px(8);
    }
    MoveWindow(box, px(16), px(94), r.right - px(32), r.bottom - px(110), TRUE);
}

static void fill(HDC dc, RECT r, COLORREF colour) {
    SetBkColor(dc, colour);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, NULL, 0, NULL);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static HBRUSH card;
    switch (m) {
    case WM_SIZE:
        arrange();
        InvalidateRect(h, NULL, TRUE);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)l)->ptMinTrackSize.x = px(560);
        ((MINMAXINFO *)l)->ptMinTrackSize.y = px(360);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT p;
        HDC dc = BeginPaint(h, &p);
        // A drop of blood before the name.
        HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH)), pen = SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, ACCENT);
        POINT drop[3] = {{px(27), px(10)}, {px(35), px(28)}, {px(19), px(28)}};
        Polygon(dc, drop, 3);
        Ellipse(dc, px(18), px(22), px(37), px(41));
        HGDIOBJ old = SelectObject(dc, title);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, INK);
        TextOutW(dc, px(46), px(13), L"BloodPC", 7);
        SelectObject(dc, old);
        SelectObject(dc, pen);
        SelectObject(dc, brush);
        EndPaint(h, &p);
        return 0;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)l;
        RECT r = d->rcItem;
        wchar_t label[16];
        GetWindowTextW(d->hwndItem, label, 16);
        fill(d->hDC, r, (int)d->CtlID == page || (d->itemState & ODS_SELECTED) ? ACCENT : CARD);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, d->itemState & ODS_DISABLED ? MUTED : INK);
        HGDIOBJ old = SelectObject(d->hDC, font);
        DrawTextW(d->hDC, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(d->hDC, old);
        if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
            InflateRect(&r, -px(3), -px(3));
            SetTextColor(d->hDC, INK);
            SetBkColor(d->hDC, BACK);
            DrawFocusRect(d->hDC, &r);
        }
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:  // a read-only edit box asks as a static
        if (!card) card = CreateSolidBrush(CARD);
        SetTextColor((HDC)w, INK);
        SetBkColor((HDC)w, CARD);
        return (LRESULT)card;
    case WM_COMMAND:
        if (LOWORD(w) == IDCANCEL) PostMessageW(h, WM_CLOSE, 0, 0);  // Escape
        if (LOWORD(w) == IDOK && GetDlgCtrlID(GetFocus()) >= SUMMARY && GetFocus() != box) SendMessageW(GetFocus(), BM_CLICK, 0, 0);  // Enter
        if (HIWORD(w) != BN_CLICKED || !l) return 0;
        if (LOWORD(w) >= SUMMARY && LOWORD(w) <= GPU) turn(LOWORD(w));
        else if (LOWORD(w) == COPY) copy();
        else if (LOWORD(w) == RUN) {
            memset(fresh, 0, sizeof fresh);
            EnableWindow(buttons[RUN - SUMMARY], FALSE);
            SetFocus(buttons[BENCH - SUMMARY]);
            stage = 0;
            show();
            SetEvent(go);
        }
        return 0;
    case STAGE:
        stage = w < TESTS ? (int)w : -1;
        if (stage < 0) EnableWindow(buttons[RUN - SUMMARY], TRUE);
        if (page == BENCH) show();
        return 0;
    case RESULT: {
        double value = fresh[w];
        if (best[w] <= 0 || (tests[w].less ? value < best[w] : value > best[w])) {
            best[w] = value;
            save_best();
        }
        if (page == BENCH) show();
        return 0;
    }
    case WM_DESTROY:
        ExitProcess(0);  // a benchmark may still be running
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI ui(void *unused) {
    (void)unused;
    SetProcessDPIAware();
    SetErrorMode(SEM_FAILCRITICALERRORS);  // no "insert a disk" box
    HDC screen = GetDC(NULL);
    unit = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(NULL, screen);
    load_best();
    font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    title = CreateFontW(-px(24), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    WNDCLASSW c = {0};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(NULL);
    c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    c.hbrBackground = CreateSolidBrush(BACK);
    c.lpszClassName = L"bloodpc";
    RegisterClassW(&c);
    window = CreateWindowExW(0, L"bloodpc", L"My PC - BloodPC", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                             px(700), px(720), NULL, NULL, c.hInstance, NULL);
    if (!window) ExitProcess(1);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, 20 /* immersive dark title bar */, &dark, sizeof dark);
    static const wchar_t *const labels[BUTTONS] = {L"Summary", L"Benchmarks", L"GPU", L"Copy", L"Run"};
    for (int i = 0; i < BUTTONS; i++)
        buttons[i] = CreateWindowExW(0, L"BUTTON", labels[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                                     window, (HMENU)(INT_PTR)(SUMMARY + i), c.hInstance, NULL);
    box = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                          0, 0, 0, 0, window, (HMENU)(INT_PTR)TEXT, c.hInstance, NULL);
    SetWindowTheme(box, L"DarkMode_Explorer", NULL);  // dark scroll bar
    SendMessageW(box, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(box, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(10), px(10)));
    arrange();
    turn(SUMMARY);
    ShowWindow(window, SW_SHOWDEFAULT);
    SetFocus(buttons[0]);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}

void pc_start(void) {
    go = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 0, ui, NULL, 0, NULL);
    if (!go || !thread) ExitProcess(1);
    CloseHandle(thread);
}

void pc_wait(void) { WaitForSingleObject(go, INFINITE); }

// `window` is set before Run can be pressed, so before either of these.
void pc_stage(uint32_t index) { PostMessageW(window, STAGE, index, 0); }

void pc_result(uint32_t index, double value) {
    if (index >= TESTS) return;
    fresh[index] = value;
    PostMessageW(window, RESULT, index, 0);
}
