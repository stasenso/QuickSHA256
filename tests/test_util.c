#include "test_util.h"

#include <strsafe.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "path_util.h"

int g_test_failures = 0;

void TestReportFailure(const char *message, const char *file, int line)
{
    ++g_test_failures;
    fprintf(stderr, "FAIL: %s (%s:%d)\n", message, file, line);
}

void TestPrintSummary(const char *name, int checks)
{
    if (g_test_failures == 0)
        printf("Passed %d checks (%s).\n", checks, name);
}

BOOL TestCreateTempDirectory(wchar_t *buffer, size_t capacity)
{
    wchar_t temp_path[MAX_PATH];
    wchar_t unique_path[MAX_PATH];
    DWORD length;

    if (buffer == 0 || capacity == 0)
        return FALSE;

    length = GetTempPathW((DWORD)ARRAYSIZE(temp_path), temp_path);
    if (length == 0 || length >= ARRAYSIZE(temp_path))
        return FALSE;

    if (GetTempFileNameW(temp_path, L"sha", 0, unique_path) == 0)
        return FALSE;

    if (!DeleteFileW(unique_path))
        return FALSE;

    if (!CreateDirectoryW(unique_path, 0))
        return FALSE;

    if (FAILED(StringCchCopyW(buffer, capacity, unique_path))) {
        (void)RemoveDirectoryW(unique_path);
        return FALSE;
    }
    return TRUE;
}

static HANDLE CreateExtendedFile(const wchar_t *path, DWORD access,
                                 DWORD creation)
{
    wchar_t *extended = PathDuplicateExtendedW(path);
    HANDLE file;

    if (extended == 0)
        return INVALID_HANDLE_VALUE;

    file = CreateFileW(extended, access,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       0, creation, FILE_ATTRIBUTE_NORMAL, 0);
    (void)HeapFree(GetProcessHeap(), 0, extended);
    return file;
}

BOOL TestCreatePatternFile(const wchar_t *path, uint64_t size)
{
    HANDLE file;
    BYTE buffer[64 * 1024];
    uint64_t offset = 0;
    BOOL success = TRUE;

    file = CreateExtendedFile(path, GENERIC_WRITE, CREATE_ALWAYS);
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;

    while (offset < size) {
        uint64_t remaining = size - offset;
        DWORD chunk = (DWORD)(remaining < sizeof(buffer)
                                  ? remaining
                                  : (uint64_t)sizeof(buffer));
        DWORD written = 0;
        DWORD index;

        for (index = 0; index < chunk; ++index) {
            buffer[index] =
                (BYTE)((((offset + index) * 131u) + 17u) & 0xFFu);
        }

        if (!WriteFile(file, buffer, chunk, &written, 0) ||
            written != chunk) {
            success = FALSE;
            break;
        }
        offset += chunk;
    }

    if (!CloseHandle(file))
        success = FALSE;
    if (!success)
        (void)DeleteFileW(path);
    return success;
}

BOOL TestCreateByteFile(const wchar_t *path, uint64_t size, uint8_t value)
{
    HANDLE file;
    BYTE buffer[64 * 1024];
    uint64_t offset = 0;
    BOOL success = TRUE;

    memset(buffer, value, sizeof(buffer));
    file = CreateExtendedFile(path, GENERIC_WRITE, CREATE_ALWAYS);
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;

    while (offset < size) {
        uint64_t remaining = size - offset;
        DWORD chunk = (DWORD)(remaining < sizeof(buffer)
                                  ? remaining
                                  : (uint64_t)sizeof(buffer));
        DWORD written = 0;

        if (!WriteFile(file, buffer, chunk, &written, 0) ||
            written != chunk) {
            success = FALSE;
            break;
        }
        offset += chunk;
    }

    if (!CloseHandle(file))
        success = FALSE;
    if (!success)
        (void)DeleteFileW(path);
    return success;
}

BOOL TestAppendByte(const wchar_t *path, uint8_t value)
{
    HANDLE file;
    DWORD written = 0;
    BOOL success;

    file = CreateExtendedFile(path, FILE_APPEND_DATA, OPEN_EXISTING);
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;

    success = WriteFile(file, &value, 1, &written, 0) && written == 1;
    if (success)
        success = FlushFileBuffers(file);
    (void)CloseHandle(file);
    return success;
}

void TestDeleteTree(const wchar_t *path)
{
    wchar_t *extended;
    wchar_t *pattern;
    size_t length;
    WIN32_FIND_DATAW data;
    HANDLE find;

    extended = PathDuplicateExtendedW(path);
    if (extended == 0)
        return;

    length = wcslen(extended);
    pattern = (wchar_t *)HeapAlloc(GetProcessHeap(), 0,
                                   (length + 3) * sizeof(wchar_t));
    if (pattern == 0) {
        (void)HeapFree(GetProcessHeap(), 0, extended);
        return;
    }

    memcpy(pattern, extended, (length + 1) * sizeof(wchar_t));
    pattern[length] = L'\\';
    pattern[length + 1] = L'*';
    pattern[length + 2] = L'\0';

    find = FindFirstFileW(pattern, &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            wchar_t *child;
            size_t child_length;

            if (wcscmp(data.cFileName, L".") == 0 ||
                wcscmp(data.cFileName, L"..") == 0) {
                continue;
            }

            child_length = length + 1 + wcslen(data.cFileName) + 1;
            child = (wchar_t *)HeapAlloc(GetProcessHeap(), 0,
                                         child_length * sizeof(wchar_t));
            if (child == 0)
                continue;

            if (SUCCEEDED(StringCchPrintfW(child, child_length, L"%s\\%s",
                                           extended, data.cFileName))) {
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    TestDeleteTree(child);
                else
                    (void)DeleteFileW(child);
            }
            (void)HeapFree(GetProcessHeap(), 0, child);
        } while (FindNextFileW(find, &data));
        (void)FindClose(find);
    }

    (void)RemoveDirectoryW(extended);
    (void)HeapFree(GetProcessHeap(), 0, pattern);
    (void)HeapFree(GetProcessHeap(), 0, extended);
}
