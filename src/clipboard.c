#include "clipboard.h"

#include <stdint.h>
#include <string.h>

BOOL ClipboardCopyTextW(HWND owner, const wchar_t *text, DWORD *error)
{
    SIZE_T bytes;
    HGLOBAL memory;
    void *destination;
    BOOL copied = FALSE;

    if (error != 0)
        *error = 0;
    if (text == 0) {
        if (error != 0)
            *error = ERROR_INVALID_PARAMETER;
        return FALSE;
    }

    if (!OpenClipboard(owner)) {
        if (error != 0)
            *error = GetLastError();
        return FALSE;
    }

    if (!EmptyClipboard()) {
        if (error != 0)
            *error = GetLastError();
        (void)CloseClipboard();
        return FALSE;
    }

    if (wcslen(text) > (SIZE_MAX / sizeof(wchar_t)) - 1) {
        if (error != 0)
            *error = ERROR_NOT_ENOUGH_MEMORY;
        (void)CloseClipboard();
        return FALSE;
    }
    bytes = (wcslen(text) + 1) * sizeof(wchar_t);

    memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory == 0) {
        if (error != 0)
            *error = GetLastError();
        (void)CloseClipboard();
        return FALSE;
    }

    destination = GlobalLock(memory);
    if (destination == 0) {
        if (error != 0)
            *error = GetLastError();
        (void)GlobalFree(memory);
        (void)CloseClipboard();
        return FALSE;
    }

    memcpy(destination, text, bytes);
    (void)GlobalUnlock(memory);

    if (SetClipboardData(CF_UNICODETEXT, memory) != 0) {
        copied = TRUE;
    } else {
        if (error != 0)
            *error = GetLastError();
        (void)GlobalFree(memory);
    }

    if (!CloseClipboard() && copied) {
        if (error != 0)
            *error = GetLastError();
        copied = FALSE;
    }

    return copied;
}
