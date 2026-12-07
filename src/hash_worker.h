#ifndef HASH_WORKER_H
#define HASH_WORKER_H

#include <windows.h>
#include <stdint.h>

#include "sha256_adapter.h"

#define HASH_BUFFER_SIZE (1024u * 1024u)
#define HASH_BUFFER_SIZE_MAX (64u * 1024u * 1024u)

typedef enum HashRunStatus {
    HASH_RUN_RUNNING = 0,
    HASH_RUN_OK,
    HASH_RUN_CANCELLED,
    HASH_RUN_OPEN_FAILED,
    HASH_RUN_READ_FAILED,
    HASH_RUN_FILE_CHANGED,
    HASH_RUN_TOO_LARGE,
    HASH_RUN_INVALID_ARGUMENT,
    HASH_RUN_OUT_OF_MEMORY,
    HASH_RUN_HASH_FAILED,
    HASH_RUN_INTERNAL_ERROR
} HashRunStatus;

typedef struct HashFileCallbacks {
    BOOL (*should_cancel)(void *user);
    void (*on_progress)(uint64_t processed, uint64_t total,
                        double bytes_per_second, void *user);
    void *user;
} HashFileCallbacks;

typedef struct HashFileOptions {
    /* Zero selects HASH_BUFFER_SIZE. */
    uint32_t buffer_size;
    HashFileCallbacks callbacks;
} HashFileOptions;

typedef struct HashFileResult {
    HashRunStatus status;
    uint8_t digest[HASH_DIGEST_SIZE];
    wchar_t digest_hex[HASH_DIGEST_HEX_SIZE];
    uint64_t bytes_processed;
    uint64_t file_size;
    double average_bytes_per_second;
    BOOL file_changed;
    DWORD win32_error;
} HashFileResult;

/* Streams a file through the SHA-256 submodule. Never loads the file into
 * memory and never reports RUNNING. Safe to call from a worker thread. */
HashRunStatus HashFileW(const wchar_t *path, const HashFileOptions *options,
                        HashFileResult *result);

typedef struct HashJob HashJob;

typedef struct HashJobSnapshot {
    HashRunStatus status;
    uint64_t bytes_processed;
    uint64_t file_size;
    double bytes_per_second;
    wchar_t digest_hex[HASH_DIGEST_HEX_SIZE];
    BOOL file_changed;
    DWORD win32_error;
    BOOL started;
    BOOL finished;
} HashJobSnapshot;

/* Asynchronous job. The page owns one reference and the worker holds another,
 * so the job and its cancellation event stay alive until the thread exits. */
HashJob *HashJobCreate(const wchar_t *path, HWND notify_window, UINT notify_message);
void HashJobAddRef(HashJob *job);
void HashJobRelease(HashJob *job);
BOOL HashJobStart(HashJob *job);
void HashJobCancel(HashJob *job);
void HashJobDetach(HashJob *job);
void HashJobGetSnapshot(HashJob *job, HashJobSnapshot *snapshot);

/* Number of worker threads currently inside the DLL. */
LONG HashWorkerCount(void);

#endif
