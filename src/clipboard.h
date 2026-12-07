#ifndef CLIPBOARD_H
#define CLIPBOARD_H

#include <windows.h>

BOOL ClipboardCopyTextW(HWND owner, const wchar_t *text, DWORD *error);

#endif
