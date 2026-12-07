#include "path_util.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static wchar_t *DuplicateWithPrefix(const wchar_t *prefix, const wchar_t *tail)
{
    size_t prefix_length = prefix != 0 ? wcslen(prefix) : 0;
    size_t tail_length = tail != 0 ? wcslen(tail) : 0;
    size_t total;
    wchar_t *result;

    if (prefix_length > (SIZE_MAX / sizeof(wchar_t)) - tail_length - 1)
        return 0;

    total = prefix_length + tail_length + 1;
    result = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, total * sizeof(wchar_t));
    if (result == 0)
        return 0;

    if (prefix_length != 0)
        memcpy(result, prefix, prefix_length * sizeof(wchar_t));
    if (tail_length != 0)
        memcpy(result + prefix_length, tail, tail_length * sizeof(wchar_t));
    result[prefix_length + tail_length] = L'\0';
    return result;
}

wchar_t *PathDuplicateExtendedW(const wchar_t *path)
{
    if (path == 0 || path[0] == L'\0')
        return 0;

    if (wcsncmp(path, L"\\\\?\\", 4) == 0)
        return DuplicateWithPrefix(L"", path);

    if (path[0] == L'\\' && path[1] == L'\\')
        return DuplicateWithPrefix(L"\\\\?\\UNC\\", path + 2);

    if (((path[0] >= L'A' && path[0] <= L'Z') ||
         (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        return DuplicateWithPrefix(L"\\\\?\\", path);
    }

    return DuplicateWithPrefix(L"", path);
}

BOOL PathIsRegularFileW(const wchar_t *path)
{
    wchar_t *extended;
    DWORD attributes;

    extended = PathDuplicateExtendedW(path);
    if (extended == 0)
        return FALSE;

    attributes = GetFileAttributesW(extended);
    (void)HeapFree(GetProcessHeap(), 0, extended);

    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return FALSE;
    if ((attributes & FILE_ATTRIBUTE_DEVICE) != 0)
        return FALSE;
    return TRUE;
}
