// A face as one file to pass around: `.bloodface`. "BLOODFACE1\n", then for each
// part "<tag> <bytes>\n" and the bytes. The tags name fixed files beside one
// another in the styles folder, so a stranger's file cannot choose a path.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "pack.h"

enum { PARTS = 7, INI = 0, PNG, BMP, BLANK, HANDS, PATH = MAX_PATH * 2 };
enum { LARGEST = 8000000 };
static const char *const tags[PARTS] = {"ini", "png", "bmp", "blank", "hpng", "mpng", "spng"};
// What each part is called beside the face's name.
static const wchar_t *const endings[PARTS] = {L".ini", L".png", L".bmp", L".blank", L"-hour.hpng", L"-minute.hpng", L"-second.hpng"};
static const wchar_t *const hand_keys[3] = {L"HourPNG", L"MinutePNG", L"SecondPNG"};
static const char magic[] = "BLOODFACE1\n";

static unsigned char *slurp(const wchar_t *file, DWORD *size) {
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER n = {0};
    unsigned char *data = NULL;
    DWORD got = 0;
    if (GetFileSizeEx(f, &n) && n.QuadPart <= (long long)LARGEST * PARTS && (data = malloc((size_t)n.QuadPart + 1)) &&
        ReadFile(f, data, (DWORD)n.QuadPart, &got, NULL) && got == (DWORD)n.QuadPart)
        data[got] = 0, *size = got;
    else
        free(data), data = NULL;
    CloseHandle(f);
    return data;
}

// A new file only: nothing already there is written over.
static int create(const wchar_t *file, const void *data, DWORD size) {
    HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD put = 0;
    int ok = WriteFile(f, data, size, &put, NULL) && put == size;
    CloseHandle(f);
    if (!ok) DeleteFileW(file);
    return ok;
}

// The file a hand key of `ini` names, when it names one in the same folder.
static int hand_file(const wchar_t *ini, int hand, wchar_t out[MAX_PATH]) {
    GetPrivateProfileStringW(L"Settings", hand_keys[hand], L"", out, MAX_PATH, ini);
    wchar_t *comment = wcschr(out, L';');
    if (comment) *comment = 0;
    for (size_t n = wcslen(out); n && iswspace(out[n - 1]); n--) out[n - 1] = 0;
    return out[0] && !wcschr(out, L'/') && !wcschr(out, L'\\') && !wcschr(out, L':');
}

int face_export(const wchar_t *folder, const wchar_t *name, const wchar_t *to) {
    wchar_t files[PARTS][PATH], hand[MAX_PATH];
    for (int i = 0; i < PARTS; i++) {
        files[i][0] = 0;
        if (i < HANDS) swprintf(files[i], PATH, L"%ls\\%ls%ls", folder, name, endings[i]);
    }
    // A face without settings of its own uses the folder's default.
    int borrowed = GetFileAttributesW(files[INI]) == INVALID_FILE_ATTRIBUTES;
    if (borrowed) swprintf(files[INI], PATH, L"%ls\\default.ini", folder);
    for (int i = 0; i < 3; i++)
        if (hand_file(files[INI], i, hand)) swprintf(files[HANDS + i], PATH, L"%ls\\%ls", folder, hand);
    FILE *out = _wfopen(to, L"wb");
    if (!out) return 0;
    int ok = fputs(magic, out) >= 0, art = 0;
    for (int i = 0; ok && i < PARTS; i++) {
        DWORD size = 0;
        unsigned char *data = files[i][0] ? slurp(files[i], &size) : NULL;
        if (!data) continue;
        if (size <= LARGEST) {
            // The default's cut colour belongs to the default's picture only.
            char *cut = i == INI && borrowed ? strstr((char *)data, "CutColor") : NULL;
            if (cut) *cut = ';';
            ok = fprintf(out, "%s %lu\n", tags[i], size) > 0 && fwrite(data, 1, size, out) == size;
            art |= i == PNG || i == BMP;
        } else
            ok = 0;
        free(data);
    }
    if (fclose(out)) ok = 0;
    if (!ok || !art) DeleteFileW(to);
    return ok && art;
}

static int is_art(int part, const unsigned char *data, DWORD size) {
    if (part == INI) return !memchr(data, 0, size);
    if (part == BMP) return size > 2 && !memcmp(data, "BM", 2);
    // The second face picture a ClocX style may bring is a BMP; ours are PNG.
    return size > 4 && !memcmp(data, "\x89PNG", 4);
}

// The face's name from the file's, made safe to be a file name and unused.
static int free_name(const wchar_t *folder, const wchar_t *from, wchar_t name[64]) {
    const wchar_t *start = from;
    for (const wchar_t *c = from; *c; c++)
        if (*c == L'\\' || *c == L'/') start = c + 1;
    wchar_t base[56];
    lstrcpynW(base, start, 56);
    wchar_t *dot = wcsrchr(base, L'.');
    if (dot) *dot = 0;
    for (wchar_t *c = base; *c; c++)
        if (*c < 32 || wcschr(L"<>:\"|?*;", *c)) *c = L'_';
    for (size_t n = wcslen(base); n && (base[n - 1] == L' ' || base[n - 1] == L'.'); n--) base[n - 1] = 0;
    if (!base[0] || base[0] == L'.' || !_wcsicmp(base, L"default")) lstrcpyW(base, L"Face");
    for (int n = 1; n < 100; n++) {
        if (n == 1) lstrcpyW(name, base);
        else swprintf(name, 64, L"%ls %d", base, n);
        int taken = 0;
        for (int i = 0; i < PARTS && !taken; i++) {
            wchar_t file[PATH];
            swprintf(file, PATH, L"%ls\\%ls%ls", folder, name, endings[i]);
            taken = GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES;
        }
        if (!taken) return 1;
    }
    return 0;
}

int face_import(const wchar_t *folder, const wchar_t *from, wchar_t name[64]) {
    DWORD size = 0;
    unsigned char *data = slurp(from, &size);
    if (!data) return FACE_UNREADABLE;
    const unsigned char *part[PARTS] = {0};
    DWORD length[PARTS] = {0};
    size_t at = sizeof magic - 1;
    int result = size > at && !memcmp(data, magic, at) ? 1 : FACE_UNREADABLE;
    while (result == 1 && at < size) {
        const unsigned char *end = memchr(data + at, '\n', size - at);
        char line[32], tag[8];
        unsigned long n = 0;
        int which = -1;
        if (end && end - (data + at) < (long long)sizeof line) {
            memcpy(line, data + at, end - (data + at));
            line[end - (data + at)] = 0;
            if (sscanf(line, "%7s %lu", tag, &n) == 2)
                for (int i = 0; i < PARTS; i++)
                    if (!strcmp(tag, tags[i])) which = i;
        }
        if (which < 0 || part[which] || n > LARGEST || n > size - (size_t)(end + 1 - data) || !is_art(which, end + 1, n)) {
            result = FACE_UNREADABLE;
            break;
        }
        part[which] = end + 1, length[which] = n;
        at = (size_t)(end + 1 - data) + n;
    }
    if (result == 1 && !part[PNG] && !part[BMP]) result = FACE_UNREADABLE;
    if (result == 1 && !free_name(folder, from, name)) result = FACE_NOT_SAVED;
    if (result == 1) {
        wchar_t files[PARTS][PATH];
        int made = 0;
        for (int i = 0; i < PARTS; i++) swprintf(files[i], PATH, L"%ls\\%ls%ls", folder, name, endings[i]);
        // Settings are always written, so the folder's default never applies.
        static const char bare[] = "[Settings]\r\n";
        if (!part[INI]) part[INI] = (const unsigned char *)bare, length[INI] = sizeof bare - 1;
        for (; made < PARTS; made++)
            if (part[made] && !create(files[made], part[made], length[made])) break;
        if (made < PARTS) result = FACE_NOT_SAVED;
        // The hand keys name the files just written, or nothing.
        for (int i = 0; result == 1 && i < 3; i++) {
            wchar_t hand[80];
            swprintf(hand, 80, L"%ls%ls", name, endings[HANDS + i]);
            if (!WritePrivateProfileStringW(L"Settings", hand_keys[i], part[HANDS + i] ? hand : NULL, files[INI])) result = FACE_NOT_SAVED;
        }
        if (result != 1)
            for (int i = 0; i < made; i++)
                if (part[i]) DeleteFileW(files[i]);
    }
    free(data);
    return result;
}
