// Faces passed around as one `.bloodface` file; see pack.c.
#include <wchar.h>

enum { FACE_UNREADABLE = -1, FACE_NOT_SAVED = -2 };

// Write the face `name` of `folder` to `to`; 0 when that could not be done.
int face_export(const wchar_t *folder, const wchar_t *name, const wchar_t *to);
// Add the face in `from` to `folder`: 1, with the name it was given, else FACE_*.
int face_import(const wchar_t *folder, const wchar_t *from, wchar_t name[64]);
