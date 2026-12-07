#include "hash_worker.h"
#include "path_util.h"

#include <stddef.h>
#include <string.h>

#define SHA256_MAX_MESSAGE_BYTES (UINT64_C(1) << 61)

typedef struct FileStamp {
    BOOL has_basic;
    FILE_BASIC_INFO basic;
    BOOL has_standard;
    FILE_STANDARD_INFO standard;
    BOOL has_id;
    FILE_ID_INFO id;
} FileStamp;

struct HashJob {
    volatile LONG refs;
    volatile LONG started;
    volatile LONG cancel_requested;
    CRITICAL_SECTION lock;
    HWND notify_window;
    UINT notify_message;
    wchar_t *path;
    HANDLE cancel_event;
    HANDLE thread_handle;
    ULONGLONG last_post_tick;
    HashJobSnapshot snapshot;
};

static volatile LONG g_worker_count = 0;

static BOOL ShouldCancel(const HashFileOptions *options)
{
    if (options->callbacks.should_cancel == 0)
        return FALSE;
    return options->callbacks.should_cancel(options->callbacks.user);
}

static void ReportProgress(const HashFileOptions *options, uint64_t processed,
                           uint64_t total, double bytes_per_second)
{
    if (options->callbacks.on_progress != 0) {
        options->callbacks.on_progress(processed, total, bytes_per_second,
                                       options->callbacks.user);
    }
}

static double ElapsedSpeed(uint64_t bytes, const LARGE_INTEGER *frequency,
                           const LARGE_INTEGER *start, const LARGE_INTEGER *end)
{
    double elapsed;

    if (frequency->QuadPart <= 0)
        return 0.0;

    elapsed = (double)(end->QuadPart - start->QuadPart) /
              (double)frequency->QuadPart;
    return elapsed > 0.0 ? (double)bytes / elapsed : 0.0;
}

static void CaptureFileStamp(HANDLE file, FileStamp *stamp)
{
    memset(stamp, 0, sizeof(*stamp));
    stamp->has_basic = GetFileInformationByHandleEx(
        file, FileBasicInfo, &stamp->basic, sizeof(stamp->basic));
    stamp->has_standard = GetFileInformationByHandleEx(
        file, FileStandardInfo, &stamp->standard, sizeof(stamp->standard));
    stamp->has_id = GetFileInformationByHandleEx(
        file, FileIdInfo, &stamp->id, sizeof(stamp->id));
}

static BOOL FileStampChanged(const FileStamp *start, const FileStamp *end)
{
    if (start->has_basic) {
        if (!end->has_basic ||
            start->basic.LastWriteTime.QuadPart !=
                end->basic.LastWriteTime.QuadPart) {
            return TRUE;
        }
    }

    if (start->has_standard) {
        if (!end->has_standard ||
            start->standard.EndOfFile.QuadPart !=
                end->standard.EndOfFile.QuadPart ||
            start->standard.DeletePending != end->standard.DeletePending) {
            return TRUE;
        }
    }

    if (start->has_id) {
        if (!end->has_id ||
            start->id.VolumeSerialNumber != end->id.VolumeSerialNumber ||
            memcmp(start->id.FileId.Identifier, end->id.FileId.Identifier,
                   sizeof(start->id.FileId.Identifier)) != 0) {
            return TRUE;
        }
    }

    return FALSE;
}

static wchar_t *DuplicateStringW(const wchar_t *text)
{
    size_t length;
    wchar_t *copy;

    if (text == 0)
        return 0;

    length = wcslen(text);
    if (length > (SIZE_MAX / sizeof(wchar_t)) - 1)
        return 0;

    copy = (wchar_t *)HeapAlloc(GetProcessHeap(), 0,
                                (length + 1) * sizeof(wchar_t));
    if (copy == 0)
        return 0;

    memcpy(copy, text, (length + 1) * sizeof(wchar_t));
    return copy;
}

HashRunStatus HashFileW(const wchar_t *path, const HashFileOptions *options,
                        HashFileResult *result)
{
    HashFileOptions local_options;
    HashRunStatus status = HASH_RUN_INTERNAL_ERROR;
    wchar_t *extended_path = 0;
    HANDLE file = INVALID_HANDLE_VALUE;
    BYTE *buffer = 0;
    uint32_t buffer_size;
    uint64_t total = 0;
    uint64_t processed = 0;
    double speed = 0.0;
    BOOL digest_ready = FALSE;
    Sha256Adapter adapter;
    FileStamp start_stamp;
    FileStamp end_stamp;
    LARGE_INTEGER frequency;
    LARGE_INTEGER started_at;
    LARGE_INTEGER current_at;

    if (result == 0)
        return HASH_RUN_INVALID_ARGUMENT;

    memset(result, 0, sizeof(*result));
    result->status = HASH_RUN_INVALID_ARGUMENT;

    if (path == 0 || path[0] == L'\0')
        return HASH_RUN_INVALID_ARGUMENT;

    memset(&local_options, 0, sizeof(local_options));
    if (options != 0)
        local_options = *options;

    buffer_size = local_options.buffer_size;
    if (buffer_size == 0)
        buffer_size = HASH_BUFFER_SIZE;
    if (buffer_size == 0 || buffer_size > HASH_BUFFER_SIZE_MAX)
        return HASH_RUN_INVALID_ARGUMENT;

    if (ShouldCancel(&local_options)) {
        result->status = HASH_RUN_CANCELLED;
        return HASH_RUN_CANCELLED;
    }

    extended_path = PathDuplicateExtendedW(path);
    if (extended_path == 0) {
        result->status = HASH_RUN_OUT_OF_MEMORY;
        return HASH_RUN_OUT_OF_MEMORY;
    }

    file = CreateFileW(extended_path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       0, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, 0);
    if (file == INVALID_HANDLE_VALUE) {
        result->win32_error = GetLastError();
        status = HASH_RUN_OPEN_FAILED;
        goto cleanup;
    }

    {
        LARGE_INTEGER size;

        if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
            result->win32_error = GetLastError();
            status = HASH_RUN_READ_FAILED;
            goto cleanup;
        }
        total = (uint64_t)size.QuadPart;
    }

    result->file_size = total;
    if (total >= SHA256_MAX_MESSAGE_BYTES) {
        status = HASH_RUN_TOO_LARGE;
        goto cleanup;
    }

    CaptureFileStamp(file, &start_stamp);

    buffer = (BYTE *)HeapAlloc(GetProcessHeap(), 0, buffer_size);
    if (buffer == 0) {
        status = HASH_RUN_OUT_OF_MEMORY;
        goto cleanup;
    }

    if (Sha256AdapterInit(&adapter) != 0) {
        status = HASH_RUN_HASH_FAILED;
        goto cleanup;
    }

    (void)QueryPerformanceFrequency(&frequency);
    (void)QueryPerformanceCounter(&started_at);
    ReportProgress(&local_options, 0, total, 0.0);

    while (processed < total) {
        uint64_t remaining = total - processed;
        DWORD to_read;
        DWORD got = 0;

        if (ShouldCancel(&local_options)) {
            status = HASH_RUN_CANCELLED;
            goto cleanup;
        }

        to_read = (DWORD)(remaining < (uint64_t)buffer_size
                              ? remaining
                              : (uint64_t)buffer_size);

        if (!ReadFile(file, buffer, to_read, &got, 0)) {
            DWORD error = GetLastError();
            if (ShouldCancel(&local_options)) {
                status = HASH_RUN_CANCELLED;
            } else {
                result->win32_error = error;
                status = HASH_RUN_READ_FAILED;
            }
            goto cleanup;
        }

        if (got == 0) {
            BOOL changed;

            result->bytes_processed = processed;
            CaptureFileStamp(file, &end_stamp);
            changed = FileStampChanged(&start_stamp, &end_stamp) ||
                      processed != total;
            result->file_changed = changed;
            if (changed) {
                status = HASH_RUN_FILE_CHANGED;
            } else {
                result->win32_error = ERROR_HANDLE_EOF;
                status = HASH_RUN_READ_FAILED;
            }
            goto cleanup;
        }

        if (Sha256AdapterUpdate(&adapter, buffer, (uint64_t)got) != 0) {
            status = HASH_RUN_HASH_FAILED;
            goto cleanup;
        }

        processed += got;
        (void)QueryPerformanceCounter(&current_at);
        speed = ElapsedSpeed(processed, &frequency, &started_at, &current_at);
        ReportProgress(&local_options, processed, total, speed);
    }

    if (Sha256AdapterFinal(&adapter, result->digest, result->digest_hex) != 0) {
        status = HASH_RUN_HASH_FAILED;
        goto cleanup;
    }
    digest_ready = TRUE;

    (void)QueryPerformanceCounter(&current_at);
    speed = ElapsedSpeed(processed, &frequency, &started_at, &current_at);
    CaptureFileStamp(file, &end_stamp);

    result->bytes_processed = processed;
    result->average_bytes_per_second = speed;
    if (FileStampChanged(&start_stamp, &end_stamp) || processed != total) {
        result->file_changed = TRUE;
        status = HASH_RUN_FILE_CHANGED;
    } else {
        status = HASH_RUN_OK;
    }

cleanup:
    if (file != INVALID_HANDLE_VALUE)
        (void)CloseHandle(file);
    if (buffer != 0)
        (void)HeapFree(GetProcessHeap(), 0, buffer);
    if (extended_path != 0)
        (void)HeapFree(GetProcessHeap(), 0, extended_path);

    result->bytes_processed = processed;
    result->status = status;
    if (!digest_ready) {
        memset(result->digest, 0, sizeof(result->digest));
        result->digest_hex[0] = L'\0';
    }
    return status;
}

static BOOL JobShouldCancel(void *user)
{
    HashJob *job = (HashJob *)user;

    return WaitForSingleObject(job->cancel_event, 0) == WAIT_OBJECT_0 ||
           InterlockedCompareExchange(&job->cancel_requested, 0, 0) != 0;
}

static void JobProgress(uint64_t processed, uint64_t total,
                        double bytes_per_second, void *user)
{
    HashJob *job = (HashJob *)user;
    HWND window;
    UINT message;
    BOOL post = FALSE;
    ULONGLONG now;

    EnterCriticalSection(&job->lock);
    job->snapshot.status = HASH_RUN_RUNNING;
    job->snapshot.bytes_processed = processed;
    job->snapshot.file_size = total;
    job->snapshot.bytes_per_second = bytes_per_second;

    window = job->notify_window;
    message = job->notify_message;
    now = GetTickCount64();
    if (now - job->last_post_tick >= 100 || processed == total) {
        job->last_post_tick = now;
        post = TRUE;
    }
    LeaveCriticalSection(&job->lock);

    if (post && window != 0 && message != 0)
        (void)PostMessageW(window, message, 0, 0);
}

static DWORD WINAPI WorkerProc(LPVOID parameter)
{
    HashJob *job = (HashJob *)parameter;
    HashFileOptions options;
    HashFileResult result;
    HashRunStatus status;
    HANDLE thread_handle = 0;
    HWND window;
    UINT message;

    if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                        GetCurrentProcess(), &thread_handle,
                        THREAD_TERMINATE | SYNCHRONIZE, FALSE, 0)) {
        EnterCriticalSection(&job->lock);
        job->thread_handle = thread_handle;
        LeaveCriticalSection(&job->lock);
    }

    memset(&options, 0, sizeof(options));
    options.callbacks.should_cancel = JobShouldCancel;
    options.callbacks.on_progress = JobProgress;
    options.callbacks.user = job;

    status = HashFileW(job->path, &options, &result);

    EnterCriticalSection(&job->lock);
    job->snapshot.status = status;
    job->snapshot.bytes_processed = result.bytes_processed;
    job->snapshot.file_size = result.file_size;
    job->snapshot.bytes_per_second = result.average_bytes_per_second;
    job->snapshot.file_changed = result.file_changed;
    job->snapshot.win32_error = result.win32_error;
    memcpy(job->snapshot.digest_hex, result.digest_hex,
           sizeof(result.digest_hex));
    job->snapshot.finished = TRUE;
    window = job->notify_window;
    message = job->notify_message;
    LeaveCriticalSection(&job->lock);

    if (window != 0 && message != 0)
        (void)PostMessageW(window, message, 0, 0);

    HashJobRelease(job);
    (void)InterlockedDecrement(&g_worker_count);
    return 0;
}

HashJob *HashJobCreate(const wchar_t *path, HWND notify_window,
                       UINT notify_message)
{
    HashJob *job;

    if (path == 0 || path[0] == L'\0')
        return 0;

    job = (HashJob *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                               sizeof(*job));
    if (job == 0)
        return 0;

    job->refs = 1;
    job->notify_window = notify_window;
    job->notify_message = notify_message;
    job->snapshot.status = HASH_RUN_RUNNING;
    InitializeCriticalSection(&job->lock);

    job->path = DuplicateStringW(path);
    job->cancel_event = CreateEventW(0, TRUE, FALSE, 0);
    if (job->path == 0 || job->cancel_event == 0) {
        if (job->path != 0)
            (void)HeapFree(GetProcessHeap(), 0, job->path);
        if (job->cancel_event != 0)
            (void)CloseHandle(job->cancel_event);
        DeleteCriticalSection(&job->lock);
        (void)HeapFree(GetProcessHeap(), 0, job);
        return 0;
    }

    return job;
}

void HashJobAddRef(HashJob *job)
{
    if (job != 0)
        (void)InterlockedIncrement(&job->refs);
}

void HashJobRelease(HashJob *job)
{
    if (job == 0)
        return;

    if (InterlockedDecrement(&job->refs) != 0)
        return;

    if (job->thread_handle != 0)
        (void)CloseHandle(job->thread_handle);
    if (job->cancel_event != 0)
        (void)CloseHandle(job->cancel_event);
    if (job->path != 0)
        (void)HeapFree(GetProcessHeap(), 0, job->path);
    DeleteCriticalSection(&job->lock);
    (void)HeapFree(GetProcessHeap(), 0, job);
}

BOOL HashJobStart(HashJob *job)
{
    HANDLE thread;

    if (job == 0)
        return FALSE;

    if (InterlockedExchange(&job->started, TRUE) != FALSE)
        return FALSE;

    EnterCriticalSection(&job->lock);
    job->snapshot.status = HASH_RUN_RUNNING;
    job->snapshot.started = TRUE;
    LeaveCriticalSection(&job->lock);

    (void)InterlockedIncrement(&g_worker_count);
    HashJobAddRef(job);
    thread = CreateThread(0, 0, WorkerProc, job, 0, 0);
    if (thread == 0) {
        HashJobRelease(job);
        (void)InterlockedDecrement(&g_worker_count);
        EnterCriticalSection(&job->lock);
        job->snapshot.status = HASH_RUN_INTERNAL_ERROR;
        job->snapshot.finished = TRUE;
        LeaveCriticalSection(&job->lock);
        return FALSE;
    }

    (void)CloseHandle(thread);
    return TRUE;
}

void HashJobCancel(HashJob *job)
{
    HANDLE thread_handle = 0;

    if (job == 0)
        return;

    (void)InterlockedExchange(&job->cancel_requested, TRUE);
    (void)SetEvent(job->cancel_event);

    EnterCriticalSection(&job->lock);
    thread_handle = job->thread_handle;
    LeaveCriticalSection(&job->lock);

    if (thread_handle != 0)
        (void)CancelSynchronousIo(thread_handle);
}

void HashJobDetach(HashJob *job)
{
    if (job == 0)
        return;

    EnterCriticalSection(&job->lock);
    job->notify_window = 0;
    LeaveCriticalSection(&job->lock);
}

void HashJobGetSnapshot(HashJob *job, HashJobSnapshot *snapshot)
{
    if (job == 0 || snapshot == 0)
        return;

    EnterCriticalSection(&job->lock);
    *snapshot = job->snapshot;
    LeaveCriticalSection(&job->lock);
}

LONG HashWorkerCount(void)
{
    return InterlockedCompareExchange(&g_worker_count, 0, 0);
}
