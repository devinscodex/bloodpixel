// An iCalendar file as a list of items: a VEVENT with all its lines, or one line
// of anything else. Lines are kept unfolded.
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "events.h"

typedef struct {
    char **line;
    int n, cap;
} Lines;

typedef struct {
    Lines text;
    int is_event;
    // Of an event:
    Event e;
    char *key;
    int *skip;  // yyyymmdd the series leaves out
    int skips;
} Item;

struct Cal {
    Item *item;
    int n, cap;
    int *event;  // the items that are events
    int events;
};

// Days since 1970-01-01 and back.
static int64_t days_of(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int64_t floor_div(int64_t a, int64_t b) { return a / b - (a % b < 0); }

int64_t cal_minutes(int year, int month, int day, int hour, int minute) {
    return days_of(year, month, day) * 1440 + hour * 60 + minute;
}

void cal_date(int64_t minutes, int *year, int *month, int *day) {
    int64_t z = floor_div(minutes, 1440) + 719468;
    int64_t era = floor_div(z, 146097);
    int doe = (int)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = (int)(yoe + era * 400) + (*month <= 2);
}

int cal_days_in(int y, int m) {
    static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return n[m - 1] + (m == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)));
}

static char upper(char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

// Whether `text` begins with the upper-case `word`, in any case.
static int begins(const char *text, const char *word) {
    while (*word)
        if (upper(*text++) != *word++) return 0;
    return 1;
}

// The value of a "NAME;param=x:value" line when it is `name`, else NULL.
static const char *value(const char *line, const char *name) {
    if (!begins(line, name)) return NULL;
    line += strlen(name);
    if (*line != ':' && *line != ';') return NULL;
    for (int quoted = 0; *line; line++) {
        if (*line == '"') quoted = !quoted;
        else if (*line == ':' && !quoted) return line + 1;
    }
    return NULL;
}

static int is(const char *text, const char *word) { return begins(text, word) && !text[strlen(word)]; }

static char *copy(const char *text, size_t n) {
    char *out = malloc(n + 1);
    if (out) memcpy(out, text, n), out[n] = 0;
    return out;
}

// Insert an owned line at `at`; a NULL line reports the failed allocation.
static int insert(Lines *l, int at, char *line) {
    if (!line) return 0;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        char **grown = realloc(l->line, (size_t)cap * sizeof *grown);
        if (!grown) { free(line); return 0; }
        l->line = grown, l->cap = cap;
    }
    memmove(l->line + at + 1, l->line + at, (size_t)(l->n - at) * sizeof *l->line);
    l->line[at] = line;
    l->n++;
    return 1;
}

static int add(Lines *l, const char *line) { return insert(l, l->n, copy(line, strlen(line))); }

static void drop(Lines *l, int at, int count) {
    if (!count) return;
    for (int i = at; i < at + count; i++) free(l->line[i]);
    memmove(l->line + at, l->line + at + count, (size_t)(l->n - at - count) * sizeof *l->line);
    l->n -= count;
}

static void release(Item *it) {
    drop(&it->text, 0, it->text.n);
    free(it->text.line);
    free(it->key);
    free(it->skip);
}

// ---- reading an event ----

static int weekday_of(int64_t day) { return (int)((day % 7 + 11) % 7); }  // 0 is Sunday

// "YYYYMMDD[THHMMSS[Z]]" as local time, a TZID ignored (see zoned). 0 if not
// one, 1 for a date, 2 with a time.
static int when(const char *s, int64_t *out, int raw[3]) {
    int y, m, d, h = 0, min = 0, sec = 0;
    if (sscanf(s, "%4d%2d%2d", &y, &m, &d) != 3 || y < 1 || m < 1 || m > 12 || d < 1 || d > cal_days_in(y, m)) return 0;
    if (raw) raw[0] = y, raw[1] = m, raw[2] = d;
    int timed = strlen(s) > 8 && upper(s[8]) == 'T' && sscanf(s + 9, "%2d%2d%2d", &h, &min, &sec) >= 2;
    *out = cal_minutes(y, m, d, h, min);
    if (timed && upper(s[strlen(s) - 1]) == 'Z') {
        time_t utc = (time_t)(*out * 60);
        struct tm *t = utc >= 0 ? localtime(&utc) : NULL;
        if (t) *out = cal_minutes(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min);
    }
    return 1 + timed;
}

// The first of a VTIMEZONE's offsets, "+hhmm", as minutes east.
static int offset_of(const char *s) {
    int hours = 0, mins = 0, sign = *s == '-' ? -1 : 1;
    if (*s == '+' || *s == '-') s++;
    sscanf(s, "%2d%2d", &hours, &mins);
    return sign * (hours * 60 + mins);
}

// The day a yearly "BYMONTH=3;BYDAY=2SU" rule gives in `year`, from the onset's
// own date where the rule does not say.
static int64_t onset_day(const char *rrule, int year, int month, int day) {
    static const char *const names[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
    const char *p = strstr(rrule, "BYMONTH=");
    if (p) month = atoi(p + 8);
    if (month < 1 || month > 12) month = 1;
    if ((p = strstr(rrule, "BYDAY="))) {
        char *name;
        int nth = (int)strtol(p + 6, &name, 10);
        for (int w = 0; w < 7; w++)
            if (begins(name, names[w])) {
                if (nth < 0) {
                    int64_t last = days_of(year, month, cal_days_in(year, month));
                    return last - (weekday_of(last) - w + 7) % 7 + 7 * (nth + 1);
                }
                int64_t first = days_of(year, month, 1);
                return first + (w - weekday_of(first) + 7) % 7 + 7 * (nth ? nth - 1 : 0);
            }
    }
    return days_of(year, month, day);
}

// Minutes east of UTC at local time `at` in the calendar's VTIMEZONE `id`
// (`n` characters); 0 when the calendar has no such zone.
static int zone_offset(const Cal *c, const char *id, size_t n, int64_t at, int *east) {
    int zone = 0, mine = 0, found = 0, to = 0, from = 0, year, month, day;
    int64_t latest = INT64_MIN, earliest = INT64_MAX, start = 0;
    const char *rrule = NULL;
    cal_date(at, &year, &month, &day);
    for (int i = 0; i < c->n; i++) {
        if (c->item[i].is_event) continue;
        const char *line = c->item[i].text.line[0], *v;
        if (is(line, "BEGIN:VTIMEZONE")) zone = 1;
        else if (is(line, "END:VTIMEZONE")) {
            if (mine) break;
            zone = 0;
        } else if (!zone) continue;
        else if ((v = value(line, "TZID"))) mine = strlen(v) == n && !memcmp(v, id, n);
        else if (!mine) continue;
        else if (is(line, "BEGIN:STANDARD") || is(line, "BEGIN:DAYLIGHT")) start = INT64_MIN, rrule = NULL, to = from = 0;
        else if ((v = value(line, "DTSTART"))) when(v, &start, NULL);
        else if ((v = value(line, "TZOFFSETTO"))) to = offset_of(v);
        else if ((v = value(line, "TZOFFSETFROM"))) from = offset_of(v);
        else if ((v = value(line, "RRULE"))) rrule = v;
        else if ((is(line, "END:STANDARD") || is(line, "END:DAYLIGHT")) && start != INT64_MIN) {
            int64_t onset = start;
            if (rrule) {
                int y, m, d, last_year = year;
                const char *until = strstr(rrule, "UNTIL=");
                int64_t stop = INT64_MAX;
                if (until) when(until + 6, &stop, NULL);
                if (stop < at) cal_date(stop, &last_year, &m, &d);
                cal_date(start, &y, &m, &d);
                int in_day = (int)(start - days_of(y, m, d) * 1440);
                // This year's onset, or last year's when it is still to come.
                for (int back = 0; back < 2; back++) {
                    onset = onset_day(rrule, last_year - back, m, d) * 1440 + in_day;
                    if (onset <= at && onset <= stop) break;
                }
                if (onset < start) onset = start;
            }
            if (onset <= at && onset > latest) latest = onset, *east = to, found = 1;
            if (start < earliest) {
                earliest = start;
                if (!found) *east = from;
            }
        }
    }
    return mine && (found || earliest != INT64_MAX);
}

// `when` for the value `v` of the property `line`, honouring its TZID by the
// calendar's own VTIMEZONE; without one the time is taken as local.
static int zoned(const Cal *c, const char *line, const char *v, int64_t *out, int raw[3]) {
    int kind = when(v, out, raw);
    size_t len = strcspn(v, ",");
    if (kind != 2 || (len && upper(v[len - 1]) == 'Z')) return kind;
    for (const char *p = line; p < v; p++) {
        if (!begins(p, ";TZID=")) continue;
        p += 6;
        int quoted = *p == '"';
        p += quoted;
        size_t n = strcspn(p, quoted ? "\"" : ";:");
        int east;
        if (zone_offset(c, p, n, *out, &east)) {
            char utc[20];
            int y, m, d;
            int64_t at = *out - east;
            cal_date(at, &y, &m, &d);
            int in_day = (int)(at - days_of(y, m, d) * 1440);
            snprintf(utc, sizeof utc, "%04d%02d%02dT%02d%02d00Z", y, m, d, in_day / 60, in_day % 60);
            when(utc, out, NULL);
        }
        break;
    }
    return kind;
}

// "[+-]P[nW][nD][T[nH][nM][nS]]" in minutes; 0 if not a duration.
static int duration(const char *s, int *minutes) {
    int sign = 1, total = 0;
    if (*s == '+' || *s == '-') sign = *s++ == '-' ? -1 : 1;
    if (upper(*s++) != 'P') return 0;
    while (*s) {
        if (upper(*s) == 'T') { s++; continue; }
        char *end;
        long v = strtol(s, &end, 10);
        if (end == s || v < 0 || v > 1000000) return 0;
        switch (upper(*end)) {
        case 'W': total += (int)v * 10080; break;
        case 'D': total += (int)v * 1440; break;
        case 'H': total += (int)v * 60; break;
        case 'M': total += (int)v; break;
        case 'S': break;
        default: return 0;
        }
        s = end + 1;
    }
    *minutes = sign * total;
    return 1;
}

static void unescape(char *out, size_t n, const char *s) {
    size_t at = 0;
    while (*s && at + 1 < n) {
        char c = *s++;
        if (c == '\\' && *s) c = *s == 'n' || *s == 'N' ? '\n' : *s, s++;
        out[at++] = c;
    }
    // Not half a UTF-8 character at the cut.
    if (*s)
        while (at && ((unsigned char)*s & 0xC0) == 0x80) s--, at--;
    out[at] = 0;
}

static const char *const day_name[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};

// Days of a "MO,WE,FR" list as bits, bit 0 Sunday; 0 for anything else.
static int days_named(const char *s) {
    int days = 0;
    while (*s) {
        int d = 0;
        while (d < 7 && !begins(s, day_name[d])) d++;
        if (d == 7 || (s[2] && s[2] != ',')) return 0;
        days |= 1 << d;
        s += s[2] ? 3 : 2;
    }
    return days;
}

// Follow an RRULE, or mark it unsupported. A weekly rule may name its days; the
// other BY parts are accepted when they only restate the start date `raw`.
static void rule(Event *e, const char *s, const int raw[3]) {
    int repeat = 0, interval = 1, count = 0, ok = 1, by_month_day = 0, by_month = 0;
    int weekday = weekday_of(days_of(raw[0], raw[1], raw[2])), days = 0, week_start = 1;
    const char *by_day = NULL;
    char list[64] = "";
    int64_t until = 0;
    while (*s) {
        char part[64];
        size_t n = strcspn(s, ";");
        if (n >= sizeof part) ok = 0, part[0] = 0;
        else memcpy(part, s, n), part[n] = 0;
        s += n + (s[n] == ';');
        char *v = strchr(part, '=');
        if (!v) continue;
        *v++ = 0;
        if (is(part, "FREQ")) repeat = is(v, "WEEKLY") ? REPEAT_WEEKLY : is(v, "MONTHLY") ? REPEAT_MONTHLY : is(v, "YEARLY") ? REPEAT_YEARLY : 0;
        else if (is(part, "INTERVAL")) interval = atoi(v);
        else if (is(part, "COUNT")) count = atoi(v), ok &= count > 0;
        else if (is(part, "UNTIL")) {
            int kind = when(v, &until, NULL);
            if (kind == 1) until += 1439;
            ok &= kind != 0;
        } else if (is(part, "BYDAY")) by_day = strcpy(list, v);
        else if (is(part, "BYMONTHDAY")) by_month_day = 1, ok &= !strchr(v, ',') && atoi(v) == raw[2];
        else if (is(part, "BYMONTH")) by_month = 1, ok &= !strchr(v, ',') && atoi(v) == raw[1];
        else if (is(part, "WKST")) week_start = days_named(v);
        else ok = 0;
    }
    if (repeat == REPEAT_WEEKLY) {
        ok &= !by_month_day && !by_month;
        if (by_day) days = days_named(by_day), ok &= days >> weekday & 1;
    }
    if (repeat == REPEAT_MONTHLY) ok &= !by_day && !by_month;
    // BYMONTHDAY alone would repeat a yearly rule every month.
    if (repeat == REPEAT_YEARLY) ok &= !by_day && (!by_month_day || by_month);
    if (!ok || !repeat || interval < 1 || interval > 1000) { e->unsupported = 1; return; }
    e->repeat = repeat, e->interval = interval, e->count = count, e->until = until;
    if (!days) return;
    // The rule's days are the start zone's; the local date may be a day off.
    int shift = (weekday_of(days_of(e->year, e->month, e->day)) - weekday + 7) % 7;
    e->weekdays = (days << shift | days >> (7 - shift)) & 127;
    int first = 0;
    while (first < 6 && !(week_start >> first & 1)) first++;
    e->week_start = (first + shift) % 7;
}

// Where the VALARM starting at line i ends.
static int alarm_end(const Lines *l, int i) {
    while (i < l->n - 1 && !is(l->line[i], "END:VALARM")) i++;
    return i;
}

// The minutes before `start` of the alarm in lines [i, end], or NO_REMINDER.
static int alarm_offset(const Lines *l, int i, int end, int64_t start, int *trigger) {
    int offset = NO_REMINDER;
    for (; i < end; i++) {
        const char *v;
        if ((v = value(l->line[i], "ACTION")) && is(v, "EMAIL")) return NO_REMINDER;
        if (!(v = value(l->line[i], "TRIGGER"))) continue;
        int64_t at;
        int minutes;
        if (trigger) *trigger = i;
        if (duration(v, &minutes)) {
            const char *related = strstr(l->line[i], "RELATED=END");
            if (!related || related > v) offset = -minutes;
        } else if (when(v, &at, NULL) == 2 && start - at > INT_MIN && start - at < INT_MAX)
            offset = (int)(start - at);
    }
    return offset;
}

static uint64_t hash(uint64_t h, const char *s) {
    while (*s) h = (h ^ (unsigned char)*s++) * 1099511628211u;
    return h;
}

static const char *find(const Lines *l, const char *name, int *at) {
    for (int i = 1, depth = 0; i < l->n - 1; i++) {
        if (begins(l->line[i], "BEGIN:")) depth++;
        else if (begins(l->line[i], "END:")) depth--;
        else if (!depth) {
            const char *v = value(l->line[i], name);
            if (v) {
                if (at) *at = i;
                return v;
            }
        }
    }
    return NULL;
}

// UID (or one made from the start and title) and RECURRENCE-ID.
static char *key_of(const Lines *l) {
    const char *uid = find(l, "UID", NULL), *instance = find(l, "RECURRENCE-ID", NULL);
    char made[48];
    if (!uid) {
        const char *start = find(l, "DTSTART", NULL), *title = find(l, "SUMMARY", NULL);
        snprintf(made, sizeof made, "bpx-%016llx@bloodclock", (unsigned long long)hash(hash(14695981039346656037u, start ? start : ""), title ? title : ""));
        uid = made;
    }
    size_t a = strlen(uid), b = instance ? strlen(instance) : 0;
    char *key = malloc(a + b + 2);
    if (key) memcpy(key, uid, a), key[a] = '\n', memcpy(key + a + 1, instance ? instance : "", b), key[a + b + 1] = 0;
    return key;
}

static int read_event(const Cal *c, Item *it) {
    Lines *l = &it->text;
    Event *e = &it->e;
    memset(e, 0, sizeof *e);
    e->interval = 1;
    e->reminder = NO_REMINDER;
    free(it->key);
    it->key = key_of(l);
    const char *v = find(l, "SUMMARY", NULL);
    if (v) unescape(e->summary, sizeof e->summary, v);
    v = find(l, "STATUS", NULL);
    e->cancelled = v && is(v, "CANCELLED");
    int64_t start = 0;
    int raw[3];
    v = find(l, "DTSTART", NULL);
    int at = 0;
    find(l, "DTSTART", &at);
    int kind = v ? zoned(c, l->line[at], v, &start, raw) : 0;
    if (kind) {
        cal_date(start, &e->year, &e->month, &e->day);
        e->all_day = kind == 1;
        int in_day = (int)(start - cal_minutes(e->year, e->month, e->day, 0, 0));
        e->hour = in_day / 60, e->minute = in_day % 60;
        if ((v = find(l, "RRULE", NULL))) rule(e, v, raw);
        if (find(l, "RDATE", NULL)) e->unsupported = 1, e->repeat = 0;
        for (int i = 1; i < l->n && e->reminder == NO_REMINDER; i++)
            if (is(l->line[i], "BEGIN:VALARM")) {
                int end = alarm_end(l, i);
                e->reminder = alarm_offset(l, i, end, start, NULL);
                i = end;
            }
    }
    return it->key != NULL;
}

static int leave_out(const Cal *c, Item *it, const char *line, const char *date) {
    int64_t at;
    if (!zoned(c, line, date, &at, NULL)) return 1;
    int y, m, d, *grown = realloc(it->skip, (size_t)(it->skips + 1) * sizeof *grown);
    if (!grown) return 0;
    cal_date(at, &y, &m, &d);
    it->skip = grown;
    it->skip[it->skips++] = y * 10000 + m * 100 + d;
    return 1;
}

// Number the events and gather what each series leaves out: its EXDATEs and the
// instances that have an event of their own.
static int relink(Cal *c) {
    int *grown = realloc(c->event, (size_t)(c->n + 1) * sizeof *grown);
    if (!grown) return 0;
    c->event = grown;
    c->events = 0;
    for (int i = 0; i < c->n; i++) {
        Item *it = &c->item[i];
        if (!it->is_event) continue;
        c->event[c->events++] = i;
        it->skips = 0;
        for (int j = 1, depth = 0; j < it->text.n - 1; j++) {
            const char *line = it->text.line[j], *v;
            if (begins(line, "BEGIN:")) depth++;
            else if (begins(line, "END:")) depth--;
            else if (!depth && (v = value(line, "EXDATE")))
                for (; v; v = strchr(v, ',') ? strchr(v, ',') + 1 : NULL)
                    if (!leave_out(c, it, line, v)) return 0;
        }
    }
    for (int i = 0; i < c->events; i++) {
        Item *one = &c->item[c->event[i]];
        const char *instance = strchr(one->key, '\n') + 1;
        if (!*instance) continue;
        size_t n = (size_t)(instance - one->key);
        int at = 0;
        const char *v = find(&one->text, "RECURRENCE-ID", &at);
        for (int j = 0; v && j < c->events; j++) {
            Item *series = &c->item[c->event[j]];
            if (!strncmp(series->key, one->key, n) && !series->key[n] && !leave_out(c, series, one->text.line[at], v)) return 0;
        }
    }
    return 1;
}

// ---- the calendar ----

static Item *grow(Cal *c, int at) {
    if (c->n == c->cap) {
        int cap = c->cap ? c->cap * 2 : 32;
        Item *grown = realloc(c->item, (size_t)cap * sizeof *grown);
        if (!grown) return NULL;
        c->item = grown, c->cap = cap;
    }
    memmove(c->item + at + 1, c->item + at, (size_t)(c->n - at) * sizeof *c->item);
    c->n++;
    memset(&c->item[at], 0, sizeof *c->item);
    return &c->item[at];
}

void cal_free(Cal *c) {
    if (!c) return;
    for (int i = 0; i < c->n; i++) release(&c->item[i]);
    free(c->item);
    free(c->event);
    free(c);
}

// The next unfolded line, or NULL at the end (or without memory, `*at` short of n).
static char *next_line(const char *text, size_t n, size_t *at) {
    char *line = NULL;
    size_t len = 0;
    while (*at < n) {
        size_t end = *at;
        while (end < n && text[end] != '\n') end++;
        size_t stop = end > *at && text[end - 1] == '\r' ? end - 1 : end;
        char *grown = realloc(line, len + stop - *at + 1);
        if (!grown) { free(line); return NULL; }
        line = grown;
        memcpy(line + len, text + *at, stop - *at);
        len += stop - *at;
        line[len] = 0;
        *at = end < n ? end + 1 : n;
        if (*at < n && (text[*at] == ' ' || text[*at] == '\t')) { ++*at; continue; }  // folded
        if (len) return line;
    }
    free(line);
    return NULL;
}

// Lines [from, l->n) of an unfinished event become items of their own.
static int loose(Cal *c, Lines *l) {
    for (int i = 0; i < l->n; i++) {
        Item *it = grow(c, c->n);
        if (!it || !add(&it->text, l->line[i])) return 0;
    }
    return 1;
}

Cal *cal_parse(const char *text, size_t n) {
    Cal *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    size_t at = n >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3) ? 3 : 0;
    Lines open = {0};
    char *line;
    int ok = 1;
    while (ok && (line = next_line(text, n, &at))) {
        if (open.n || is(line, "BEGIN:VEVENT")) {
            int end = open.n && is(line, "END:VEVENT");
            ok = insert(&open, open.n, line);
            if (ok && end) {
                Item *it = grow(c, c->n);
                if (it) {
                    it->text = open, it->is_event = 1;
                    memset(&open, 0, sizeof open);
                } else ok = 0;
            }
        } else {
            Item *it = grow(c, c->n);
            if (it) ok = insert(&it->text, 0, line);
            else free(line), ok = 0;
        }
    }
    ok = ok && at >= n && loose(c, &open);
    drop(&open, 0, open.n);
    free(open.line);
    if (ok && !c->n) {
        static const char *const empty[] = {"BEGIN:VCALENDAR", "VERSION:2.0", "PRODID:-//BloodClock//EN", "END:VCALENDAR"};
        for (int i = 0; ok && i < 4; i++) {
            Item *it = grow(c, c->n);
            ok = it && add(&it->text, empty[i]);
        }
    }
    // Read once all is in: a time zone may follow the events that use it.
    for (int i = 0; ok && i < c->n; i++)
        if (c->item[i].is_event) ok = read_event(c, &c->item[i]);
    if (!ok || !relink(c)) cal_free(c), c = NULL;
    return c;
}

// Lines folded at 75 octets, never inside a UTF-8 character.
char *cal_write(const Cal *c, size_t *n) {
    size_t room = 1;
    for (int i = 0; i < c->n; i++)
        for (int j = 0; j < c->item[i].text.n; j++) {
            size_t len = strlen(c->item[i].text.line[j]);
            room += len + len / 71 * 3 + 8;  // a fold may come every 71 bytes
        }
    char *out = malloc(room), *to = out;
    if (!out) return NULL;
    for (int i = 0; i < c->n; i++)
        for (int j = 0; j < c->item[i].text.n; j++) {
            const char *s = c->item[i].text.line[j];
            size_t left = strlen(s), most = 75;
            while (left > most) {
                size_t cut = most;
                while (cut > most - 3 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
                memcpy(to, s, cut);
                memcpy(to + cut, "\r\n ", 3);
                to += cut + 3, s += cut, left -= cut;
                most = 74;
            }
            memcpy(to, s, left);
            memcpy(to + left, "\r\n", 2);
            to += left + 2;
        }
    *n = (size_t)(to - out);
    return out;
}

int cal_count(const Cal *c) { return c->events; }
const Event *cal_event(const Cal *c, int i) { return &c->item[c->event[i]].e; }
const char *cal_key(const Cal *c, int i) { return c->item[c->event[i]].key; }

int cal_find(const Cal *c, const char *key) {
    for (int i = 0; i < c->events; i++)
        if (!strcmp(cal_key(c, i), key)) return i;
    return -1;
}

// ---- occurrences ----

int cal_occurs(const Cal *c, int i, int y, int m, int d) {
    const Item *it = &c->item[c->event[i]];
    const Event *e = &it->e;
    if (!e->year || e->cancelled) return 0;
    int64_t day = days_of(y, m, d), first = days_of(e->year, e->month, e->day);
    if (day < first) return 0;
    if (e->repeat == REPEAT_NONE) {
        if (day != first) return 0;
    } else {
        int nth = 0;  // how many came before
        if (e->repeat == REPEAT_WEEKLY) {
            int days = e->weekdays ? e->weekdays : 1 << weekday_of(first);
            int week_start = e->weekdays ? e->week_start : weekday_of(first);
            if (!(days >> weekday_of(day) & 1)) return 0;
            // Days of the first week that lie before the start, and of this one before the day.
            int lead = (weekday_of(first) - week_start + 7) % 7, into = (weekday_of(day) - week_start + 7) % 7;
            int64_t week = (day - first + lead) / 7;
            if (week % e->interval) return 0;
            int per = 0;
            for (int k = 0; k < 7; k++) {
                int set = days >> (week_start + k) % 7 & 1;
                per += set;
                nth += set * ((k < into) - (k < lead));
            }
            nth += (int)(week / e->interval) * per;
        } else {
            // Months or years without the start's day are passed over.
            int step = e->interval * (e->repeat == REPEAT_YEARLY ? 12 : 1);
            int apart = (y - e->year) * 12 + m - e->month;
            if (d != e->day || apart % step) return 0;
            for (int k = 0; e->count && k < apart; k += step) {
                int month = e->month - 1 + k;
                nth += e->day <= cal_days_in(e->year + month / 12, month % 12 + 1);
            }
        }
        if (e->count && nth >= e->count) return 0;
        if (e->until && day * 1440 + e->hour * 60 + e->minute > e->until) return 0;
        for (int k = 0; k < it->skips; k++)
            if (it->skip[k] == y * 10000 + m * 100 + d) return 0;
    }
    return 1;
}

uint32_t cal_marks(const Cal *c, int year, int month) {
    uint32_t marks = 0;
    int length = cal_days_in(year, month);
    for (int i = 0; i < c->events; i++) {
        const Event *e = cal_event(c, i);
        if (!e->year || e->year > year || (e->year == year && e->month > month)) continue;
        if (e->repeat == REPEAT_NONE) {
            if (e->year == year && e->month == month && !e->cancelled) marks |= 1u << e->day;
            continue;
        }
        for (int d = 1; d <= length; d++)
            if (!(marks >> d & 1) && cal_occurs(c, i, year, month, d)) marks |= 1u << d;
    }
    return marks;
}

int cal_due(const Cal *c, int i, int64_t once_after, int64_t repeat_after, int64_t now, int64_t *start) {
    const Event *e = cal_event(c, i);
    if (!e->year || e->reminder == NO_REMINDER) return 0;
    int in_day = e->hour * 60 + e->minute;
    if (e->repeat == REPEAT_NONE) {
        *start = cal_minutes(e->year, e->month, e->day, e->hour, e->minute);
        int64_t due = *start - e->reminder;
        return due > once_after && due <= now && !e->cancelled;
    }
    // The latest repeat that is due.
    int64_t day = floor_div(now + e->reminder - in_day, 1440);
    for (int k = 0; k < 800; k++, day--) {
        *start = day * 1440 + in_day;
        if (*start - e->reminder <= repeat_after) break;
        int y, m, d;
        cal_date(*start, &y, &m, &d);
        if (cal_occurs(c, i, y, m, d)) return 1;
    }
    return 0;
}

// ---- changing ----

// Put "head" + value in place of property `name`, or add it; NULL removes.
static int set(Lines *l, const char *name, const char *head, const char *v) {
    int at = -1;
    find(l, name, &at);
    if (at >= 0) drop(l, at, 1);
    if (!head) return 1;
    size_t a = strlen(head), b = strlen(v);
    char *line = malloc(a + b + 1);
    if (line) memcpy(line, head, a), memcpy(line + a, v, b + 1);
    if (at < 0) {  // before the alarms
        at = 1;
        while (at < l->n - 1 && !begins(l->line[at], "BEGIN:")) at++;
    }
    return insert(l, at, line);
}

static void stamp(char out[24], const Event *e) {
    if (e->all_day) snprintf(out, 24, "%04d%02d%02d", e->year, e->month, e->day);
    else snprintf(out, 24, "%04d%02d%02dT%02d%02d00", e->year, e->month, e->day, e->hour, e->minute);
}

static int set_start(const Cal *c, Lines *l, const Event *old, const Event *e) {
    char text[24];
    stamp(text, e);
    // DTEND would be left behind: keep the length as a DURATION instead.
    int end_at = 0;
    const char *end = find(l, "DTEND", &end_at);
    int64_t until;
    if (old && old->all_day != e->all_day) {
        set(l, "DURATION", NULL, NULL);
        set(l, "DTEND", NULL, NULL);
    } else if (end && zoned(c, l->line[end_at], end, &until, NULL)) {
        int64_t length = until - cal_minutes(old->year, old->month, old->day, old->hour, old->minute);
        char span[32];
        if (e->all_day) snprintf(span, sizeof span, "P%lldD", (long long)(length / 1440));
        else snprintf(span, sizeof span, "PT%lldM", (long long)length);
        set(l, "DTEND", NULL, NULL);
        if (length > 0 && !set(l, "DURATION", "DURATION:", span)) return 0;
    }
    return set(l, "DTSTART", e->all_day ? "DTSTART;VALUE=DATE:" : "DTSTART:", text);
}

static int set_rule(Lines *l, const Event *old, const Event *e) {
    static const char *const freq[] = {"", "WEEKLY", "MONTHLY", "YEARLY"};
    char text[256];
    size_t at = 0;
    const char *was = old && old->repeat == e->repeat ? find(l, "RRULE", NULL) : NULL;
    if (was) {  // the same kind on another date: drop what named the old one
        while (*was) {
            size_t n = strcspn(was, ";");
            if (!begins(was, "BY") && at + n + 2 < sizeof text) {
                if (at) text[at++] = ';';
                memcpy(text + at, was, n), at += n;
            }
            was += n + (was[n] == ';');
        }
        text[at] = 0;
    } else if (e->repeat) snprintf(text, sizeof text, "FREQ=%s", freq[e->repeat]);
    set(l, "RDATE", NULL, NULL);
    return set(l, "RRULE", e->repeat ? "RRULE:" : NULL, text);
}

static int set_reminder(Lines *l, int64_t start, int reminder) {
    char text[32];
    if (reminder == 1440) strcpy(text, "-P1D");
    else if (reminder == 60) strcpy(text, "-PT1H");
    else if (reminder != NO_REMINDER) snprintf(text, sizeof text, reminder < 0 ? "PT%dM" : "-PT%dM", abs(reminder));
    for (int i = 1; i < l->n; i++) {
        if (!is(l->line[i], "BEGIN:VALARM")) continue;
        int end = alarm_end(l, i), trigger = -1;
        if (alarm_offset(l, i, end, start, &trigger) == NO_REMINDER) {
            i = end;
        } else if (reminder == NO_REMINDER) {
            drop(l, i, end - i + 1);
            i--;
        } else {  // keep the rest of the alarm
            char *line = malloc(strlen(text) + 9);
            if (!line) return 0;
            strcat(strcpy(line, "TRIGGER:"), text);
            free(l->line[trigger]);
            l->line[trigger] = line;
            return 1;
        }
    }
    if (reminder == NO_REMINDER) return 1;
    char line[48];
    snprintf(line, sizeof line, "TRIGGER:%s", text);
    const char *const alarm[] = {"BEGIN:VALARM", "ACTION:DISPLAY", "DESCRIPTION:Reminder", line, "END:VALARM"};
    for (int i = 0; i < 5; i++)
        if (!insert(l, l->n - 1, copy(alarm[i], strlen(alarm[i])))) return 0;
    return 1;
}

static int set_summary(Lines *l, const char *s) {
    char *out = malloc(strlen(s) * 2 + 1), *to = out;
    if (!out) return 0;
    for (; *s; s++) {
        if (*s == '\r') continue;
        if (*s == '\n') *to++ = '\\', *to++ = 'n';
        else {
            if (*s == '\\' || *s == ';' || *s == ',') *to++ = '\\';
            *to++ = *s;
        }
    }
    *to = 0;
    int ok = set(l, "SUMMARY", "SUMMARY:", out);
    free(out);
    return ok;
}

// Where a new event goes: before the calendar's end.
static int tail(const Cal *c) {
    for (int i = c->n - 1; i >= 0; i--)
        if (!c->item[i].is_event && is(c->item[i].text.line[0], "END:VCALENDAR")) return i;
    return c->n;
}

int cal_put(Cal *c, int i, const Event *e) {
    int at = i < 0 ? tail(c) : c->event[i];
    Event old;
    if (i >= 0) old = c->item[at].e;
    const Event *was = i < 0 ? NULL : &old;
    if (!was) {
        Item *it = grow(c, at);
        if (!it) return -1;
        it->is_event = 1;
        char line[96], now[24];
        time_t t = time(NULL);
        struct tm *u = gmtime(&t);
        strftime(now, sizeof now, "%Y%m%dT%H%M%SZ", u);
        static unsigned made;
        snprintf(line, sizeof line, "UID:%s-%lx-%u@bloodclock", now, (unsigned long)clock(), ++made);
        if (!add(&it->text, "BEGIN:VEVENT") || !add(&it->text, line)) return -1;
        snprintf(line, sizeof line, "DTSTAMP:%s", now);
        if (!add(&it->text, line) || !add(&it->text, "END:VEVENT")) return -1;
    }
    Lines *l = &c->item[at].text;
    int moved = !was || was->year != e->year || was->month != e->month || was->day != e->day;
    int retimed = moved || was->all_day != e->all_day || (!e->all_day && (was->hour != e->hour || was->minute != e->minute));
    int64_t start = cal_minutes(e->year, e->month, e->day, e->all_day ? 0 : e->hour, e->all_day ? 0 : e->minute);
    if ((!was || strcmp(was->summary, e->summary)) && !set_summary(l, e->summary)) return -1;
    if (retimed && !set_start(c, l, was, e)) return -1;
    if (was ? was->repeat != e->repeat || (moved && e->repeat) : e->repeat != REPEAT_NONE)
        if (!set_rule(l, was, e)) return -1;
    if ((was ? was->reminder != e->reminder : e->reminder != NO_REMINDER) && !set_reminder(l, start, e->reminder)) return -1;
    if (!read_event(c, &c->item[at]) || !relink(c)) return -1;
    for (int k = 0; k < c->events; k++)
        if (c->event[k] == at) return k;
    return -1;
}

void cal_remove(Cal *c, int i) {
    int at = c->event[i];
    Item *it = &c->item[at];
    char *key = it->key;
    size_t n = (size_t)(strchr(key, '\n') - key) + 1;
    if (key[n]) {  // one instance of a series: cancelled, so the series skips it
        set(&it->text, "STATUS", "STATUS:", "CANCELLED");
        read_event(c, it);
    } else {  // and the instances changed on their own
        for (int k = c->n - 1; k >= 0; k--) {
            Item *other = &c->item[k];
            if (k == at || !other->is_event || strncmp(other->key, key, n)) continue;
            release(other);
            memmove(other, other + 1, (size_t)(--c->n - k) * sizeof *other);
            if (k < at) at--;
        }
        release(&c->item[at]);
        memmove(c->item + at, c->item + at + 1, (size_t)(--c->n - at) * sizeof *c->item);
    }
    relink(c);
}

// The line of the VTIMEZONE that starts at item `i` naming it, or NULL.
static const char *zone_name(const Cal *c, int i) {
    for (; i < c->n && !c->item[i].is_event; i++) {
        const char *v = value(c->item[i].text.line[0], "TZID");
        if (v) return v;
        if (is(c->item[i].text.line[0], "END:VTIMEZONE")) break;
    }
    return NULL;
}

// Take over the time zones the calendar does not yet have, ahead of its events.
static int import_zones(Cal *c, const Cal *from) {
    for (int i = 0; i < from->n; i++) {
        if (from->item[i].is_event || !is(from->item[i].text.line[0], "BEGIN:VTIMEZONE")) continue;
        const char *name = zone_name(from, i);
        if (!name) continue;
        int have = 0;
        for (int k = 0; !have && k < c->n; k++)
            if (!c->item[k].is_event && is(c->item[k].text.line[0], "BEGIN:VTIMEZONE")) {
                const char *other = zone_name(c, k);
                have = other && !strcmp(other, name);
            }
        if (have) continue;
        int at = 0, end = tail(c);
        while (at < end && !c->item[at].is_event) at++;
        for (int j = i; j < from->n && !from->item[j].is_event; j++) {
            Item *it = grow(c, at++);
            if (!it || !add(&it->text, from->item[j].text.line[0])) return 0;
            if (is(it->text.line[0], "END:VTIMEZONE")) break;
        }
    }
    return 1;
}

int cal_import(Cal *c, const Cal *from, Imported *done) {
    memset(done, 0, sizeof *done);
    if (!import_zones(c, from)) return 0;
    for (int i = 0; i < from->events; i++) {
        const Item *source = &from->item[from->event[i]];
        Lines lines = {0};
        for (int j = 0; j < source->text.n; j++)
            if (!add(&lines, source->text.line[j])) return 0;
        if (!find(&lines, "UID", NULL)) {
            const char *key = source->key;
            char line[64];
            snprintf(line, sizeof line, "UID:%.*s", (int)strcspn(key, "\n"), key);
            if (!insert(&lines, 1, copy(line, strlen(line)))) return 0;
        }
        // Among the events there before, or added by this import.
        Item *it = NULL;
        for (int k = 0; k < c->n && !it; k++)
            if (c->item[k].is_event && !strcmp(c->item[k].key, source->key)) it = &c->item[k];
        if (it) {
            drop(&it->text, 0, it->text.n);
            free(it->text.line);
            done->updated++;
        } else {
            it = grow(c, tail(c));
            if (!it) return 0;
            it->is_event = 1;
            done->added++;
        }
        it->text = lines;
        if (!read_event(c, it)) return 0;
        done->single += it->e.unsupported;
    }
    return relink(c);
}
