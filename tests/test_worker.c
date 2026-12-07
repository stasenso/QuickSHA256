#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <strsafe.h>

#include "hash_worker.h"
#include "test_util.h"

static int g_checks;

static void JoinPath(wchar_t *buffer, size_t capacity, const wchar_t *directory,
                     const wchar_t *name)
{
    if (FAILED(StringCchPrintfW(buffer, capacity, L"%s\\%s", directory, name)))
        buffer[0] = L'\0';
}

static void PumpMessages(void)
{
    MSG message;

    while (PeekMessageW(&message, 0, 0, 0, PM_REMOVE)) {
        (void)TranslateMessage(&message);
        (void)DispatchMessageW(&message);
    }
}

static BOOL WaitForFinish(HashJob *job, DWORD timeout_ms)
{
    ULONGLONG started = GetTickCount64();

    for (;;) {
        HashJobSnapshot snapshot;

        HashJobGetSnapshot(job, &snapshot);
        if (snapshot.finished)
            return TRUE;
        if (GetTickCount64() - started >= timeout_ms)
            return FALSE;

        if (MsgWaitForMultipleObjectsEx(0, 0, 20, QS_ALLINPUT, 0) ==
            WAIT_OBJECT_0) {
            PumpMessages();
        }
    }
}

static BOOL WaitWorkerCountZero(DWORD timeout_ms)
{
    ULONGLONG started = GetTickCount64();

    while (HashWorkerCount() != 0) {
        if (GetTickCount64() - started >= timeout_ms)
            return FALSE;
        Sleep(10);
        PumpMessages();
    }
    return TRUE;
}

static void CheckCompletedJob(HWND window, const wchar_t *path)
{
    HashJob *job;
    HashJobSnapshot snapshot;

    job = HashJobCreate(path, window, WM_APP + 1);
    ++g_checks;
    TEST_CHECK(job != 0, "HashJobCreate failed");
    if (job == 0)
        return;

    ++g_checks;
    TEST_CHECK(HashJobStart(job) == TRUE, "HashJobStart failed");
    ++g_checks;
    TEST_CHECK(HashJobStart(job) == FALSE, "second HashJobStart succeeded");
    ++g_checks;
    TEST_CHECK(WaitForFinish(job, 30000), "worker did not finish in time");

    HashJobGetSnapshot(job, &snapshot);
    ++g_checks;
    TEST_CHECK(snapshot.status == HASH_RUN_OK, "worker status is not OK");
    ++g_checks;
    TEST_CHECK(wcscmp(snapshot.digest_hex,
                      L"b5d213b866ed7bfe3fbbdd99df81483b"
                      L"d7e3fe993a42af9717f0b22a04731b79") == 0,
               "worker digest mismatch");
    ++g_checks;
    TEST_CHECK(snapshot.bytes_processed == 3145735,
               "worker byte count mismatch");
    ++g_checks;
    TEST_CHECK(snapshot.file_size == 3145735, "worker file size mismatch");
    ++g_checks;
    TEST_CHECK(snapshot.started == TRUE, "worker started flag is not set");
    ++g_checks;
    TEST_CHECK(snapshot.finished == TRUE, "worker finished flag is not set");

    HashJobDetach(job);
    HashJobRelease(job);
    ++g_checks;
    TEST_CHECK(WaitWorkerCountZero(5000), "worker count did not return to zero");
}

static void CheckCancelledJob(HWND window, const wchar_t *path)
{
    HashJob *job;
    HashJobSnapshot snapshot;

    job = HashJobCreate(path, window, WM_APP + 1);
    ++g_checks;
    TEST_CHECK(job != 0, "HashJobCreate failed for cancellation");
    if (job == 0)
        return;

    HashJobCancel(job);
    ++g_checks;
    TEST_CHECK(HashJobStart(job) == TRUE, "cancelled job did not start");
    ++g_checks;
    TEST_CHECK(WaitForFinish(job, 30000), "cancelled worker did not finish");

    HashJobGetSnapshot(job, &snapshot);
    ++g_checks;
    TEST_CHECK(snapshot.status == HASH_RUN_CANCELLED,
               "worker did not report cancellation");
    ++g_checks;
    TEST_CHECK(snapshot.digest_hex[0] == L'\0',
               "cancelled worker exposed a digest");

    HashJobDetach(job);
    HashJobRelease(job);
    ++g_checks;
    TEST_CHECK(WaitWorkerCountZero(5000),
               "cancelled worker count did not return to zero");
}

static void CheckFailedJob(HWND window, const wchar_t *path)
{
    HashJob *job;
    HashJobSnapshot snapshot;

    job = HashJobCreate(path, window, WM_APP + 1);
    ++g_checks;
    TEST_CHECK(job != 0, "HashJobCreate failed for missing file");
    if (job == 0)
        return;

    ++g_checks;
    TEST_CHECK(HashJobStart(job) == TRUE, "missing-file job did not start");
    ++g_checks;
    TEST_CHECK(WaitForFinish(job, 30000),
               "missing-file worker did not finish");

    HashJobGetSnapshot(job, &snapshot);
    ++g_checks;
    TEST_CHECK(snapshot.status == HASH_RUN_OPEN_FAILED,
               "missing-file status differs");
    ++g_checks;
    TEST_CHECK(snapshot.win32_error != 0, "missing-file error code is zero");

    HashJobDetach(job);
    HashJobRelease(job);
    ++g_checks;
    TEST_CHECK(WaitWorkerCountZero(5000),
               "failed worker count did not return to zero");
}

int main(void)
{
    wchar_t directory[MAX_PATH];
    wchar_t path[1024];
    HWND window;

    ++g_checks;
    TEST_CHECK(TestCreateTempDirectory(directory, ARRAYSIZE(directory)),
               "could not create a temporary directory");

    window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
                             HWND_MESSAGE, 0, 0, 0);
    ++g_checks;
    TEST_CHECK(window != 0, "could not create a message-only window");

    JoinPath(path, ARRAYSIZE(path), directory, L"worker.bin");
    ++g_checks;
    TEST_CHECK(TestCreatePatternFile(path, 3145735),
               "could not create the worker input file");

    if (window != 0) {
        CheckCompletedJob(window, path);
        CheckCancelledJob(window, path);

        JoinPath(path, ARRAYSIZE(path), directory, L"missing.bin");
        CheckFailedJob(window, path);
    }

    ++g_checks;
    TEST_CHECK(HashJobCreate(0, window, WM_APP + 1) == 0,
               "HashJobCreate accepted a NULL path");

    HashJobRelease(0);
    HashJobCancel(0);
    HashJobDetach(0);

    if (window != 0)
        (void)DestroyWindow(window);

    TestDeleteTree(directory);
    TestPrintSummary("asynchronous worker", g_checks);
    return g_test_failures == 0 ? 0 : 1;
}
