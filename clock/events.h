// The calendar's store: iCalendar text in UTF-8, portable C. Lines it does not
// understand are kept and written back.
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

enum { REPEAT_NONE, REPEAT_WEEKLY, REPEAT_MONTHLY, REPEAT_YEARLY };
#define NO_REMINDER INT_MIN

typedef struct {
    char summary[1024];
    int year, month, day;  // year 0: no usable start
    int all_day, hour, minute;
    int repeat, interval, count;  // count 0: no limit
    int weekdays, week_start;     // weekly: bit 0 Sunday (0: the start's day); first day of the week
    int64_t until;                // local minutes, 0: none
    int reminder;                 // minutes before the start, or NO_REMINDER
    int unsupported;              // has a repeat rule that is not followed
    int cancelled;
} Event;

typedef struct Cal Cal;
typedef struct { int added, updated, single; } Imported;

// Minutes since 1970 of a local date and time, and back.
int64_t cal_minutes(int year, int month, int day, int hour, int minute);
void cal_date(int64_t minutes, int *year, int *month, int *day);
int cal_days_in(int year, int month);

Cal *cal_parse(const char *text, size_t n);  // NULL only without memory
char *cal_write(const Cal *c, size_t *n);    // free() it
void cal_free(Cal *c);

// Events are numbered 0 to cal_count - 1; a change may renumber them, their
// keys (UID and RECURRENCE-ID) stay.
int cal_count(const Cal *c);
const Event *cal_event(const Cal *c, int i);
const char *cal_key(const Cal *c, int i);
int cal_find(const Cal *c, const char *key);  // -1 when gone

int cal_occurs(const Cal *c, int i, int year, int month, int day);
uint32_t cal_marks(const Cal *c, int year, int month);  // bit d: events on day d

// Add (i < 0) or change an event; only the properties that differ are
// rewritten. Returns its number, -1 without memory.
int cal_put(Cal *c, int i, const Event *e);
void cal_remove(Cal *c, int i);
int cal_import(Cal *c, const Cal *from, Imported *done);  // 0 without memory

// Whether a reminder of event i fell due by `now`: after `once_after` for a
// single event, after `repeat_after` for a repeating one. Sets its start.
int cal_due(const Cal *c, int i, int64_t once_after, int64_t repeat_after, int64_t now, int64_t *start);
