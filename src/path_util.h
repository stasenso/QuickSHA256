#ifndef PATH_UTIL_H
#define PATH_UTIL_H

#include <windows.h>

/* Returns a heap-allocated path suitable for CreateFileW. Long paths get the
 * \\?\ or \\?\UNC\ prefix. Free the result with HeapFree(GetProcessHeap(), 0, p). */
wchar_t *PathDuplicateExtendedW(const wchar_t *path);

/* Rejects directories, devices and missing paths. */
BOOL PathIsRegularFileW(const wchar_t *path);

#endif
