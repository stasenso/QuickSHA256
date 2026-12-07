#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <windows.h>
#include <strsafe.h>
#include <winioctl.h>

#include "hash_worker.h"
#include "path_util.h"
#include "sha256_adapter.h"
#include "test_util.h"

typedef struct PatternCase {
    uint64_t size;
    const char *digest;
} PatternCase;

typedef struct CancelState {
    volatile LONG cancel;
} CancelState;

typedef struct ChangeState {
    const wchar_t *path;
    BOOL changed;
} ChangeState;

static const PatternCase kPatternCases[] = {
    {1, "4a64a107f0cb32536e5bce6c98c393db21cca7f4ea187ba8c4dca8b51d4ea80a"},
    {3, "abf0f7ab4223b86bbafb06e42d0caf0e889d27619b946d440a128bb405b7c5a3"},
    {55, "59aaae80b8e7958f5757b4ac9274f1fd57ec0dc7aa8349319102316781b92006"},
    {56, "dca902d31487ffab357ce36cc5abc6947fbb69127ec04c468ba5687268c4bf7c"},
    {63, "b8e655e9e7ad413b96f0a371eb1d6db71dcca27f4eee35892517cbe4bfaa6f9a"},
    {64, "e5146be62accc56709594cb45c651b361df94f622cbb09b91ea3ca7a2060bd53"},
    {65, "4b6c6774f0cbcd776a90e187b9494e04ca880c0afe3ea1c5cad51c8bbcb41f74"},
    {1024, "575383deff0775797e1ff4c82da069141937c843a81cbe50959a96bcfa88140e"},
    {1048575, "eb46cd74982aecc8a2bd93812b37fc701d2c8f7304e8df69a9ba10b516b9e737"},
    {1048576, "ea53eb498f9b7dc054aae73924bf25c569604d2c20aa9016f0b8714a1c180c7b"},
    {1048699, "6ea47eaa612ac60605839f50cdaa80fed617ba206e2c555a04e1b967e7683182"},
    {3145735, "b5d213b866ed7bfe3fbbdd99df81483bd7e3fe993a42af9717f0b22a04731b79"}};

static int g_checks;

static void JoinPath(wchar_t *buffer, size_t capacity, const wchar_t *directory,
                     const wchar_t *name)
{
    if (FAILED(StringCchPrintfW(buffer, capacity, L"%s\\%s", directory, name)))
        buffer[0] = L'\0';
}

static void CheckResult(const HashFileResult *result, const char *expected,
                        uint64_t expected_size, uint32_t buffer_size)
{
    wchar_t wanted[HASH_DIGEST_HEX_SIZE];
    size_t index;

    for (index = 0; expected[index] != '\0' &&
                    index < HASH_DIGEST_HEX_SIZE - 1;
         ++index) {
        wanted[index] = (wchar_t)(unsigned char)expected[index];
    }
    wanted[index] = L'\0';

    ++g_checks;
    TEST_CHECK(result->status == HASH_RUN_OK, "unexpected hash status");
    ++g_checks;
    TEST_CHECK(wcscmp(result->digest_hex, wanted) == 0, "digest mismatch");
    ++g_checks;
    TEST_CHECK(result->file_size == expected_size, "reported file size differs");
    ++g_checks;
    TEST_CHECK(result->bytes_processed == expected_size,
               "reported processed size differs");
    ++g_checks;
    TEST_CHECK(result->file_changed == FALSE, "file reported as changed");
    ++g_checks;
    TEST_CHECK(result->average_bytes_per_second >= 0.0,
               "invalid average speed");
    (void)buffer_size;
}

static CancelState *g_cancel_state;
static ChangeState *g_change_state;

static void CancelOnProgress(uint64_t processed, uint64_t total,
                             double speed, void *user)
{
    (void)total;
    (void)speed;
    (void)user;
    if (processed > 0)
        (void)InterlockedExchange(&g_cancel_state->cancel, 1);
}

static BOOL CALLBACK ShouldCancel(void *user)
{
    (void)user;
    return InterlockedCompareExchange(&g_cancel_state->cancel, 0, 0) != 0;
}

static void ChangeOnProgress(uint64_t processed, uint64_t total,
                             double speed, void *user)
{
    (void)total;
    (void)speed;
    (void)user;
    if (processed > 0 && !g_change_state->changed) {
        g_change_state->changed = TRUE;
        (void)TestAppendByte(g_change_state->path, 0xA5);
    }
}

static void CheckPatternFiles(const wchar_t *directory)
{
    wchar_t path[1024];
    wchar_t name[128];
    size_t index;

    for (index = 0; index < ARRAYSIZE(kPatternCases); ++index) {
        HashFileResult result;
        HashFileOptions options;
        uint32_t buffer_sizes[4];
        size_t buffer_count = 0;
        size_t buffer_index;

        (void)StringCchPrintfW(name, ARRAYSIZE(name), L"pattern-%llu.bin",
                               (unsigned long long)kPatternCases[index].size);
        JoinPath(path, ARRAYSIZE(path), directory, name);
        ++g_checks;
        TEST_CHECK(TestCreatePatternFile(path, kPatternCases[index].size),
                   "could not create a pattern file");

        buffer_sizes[buffer_count++] = 0;
        buffer_sizes[buffer_count++] = 65536;
        if (kPatternCases[index].size <= 1024) {
            buffer_sizes[buffer_count++] = 7;
            buffer_sizes[buffer_count++] = 64;
        }

        for (buffer_index = 0; buffer_index < buffer_count; ++buffer_index) {
            memset(&options, 0, sizeof(options));
            options.buffer_size = buffer_sizes[buffer_index];
            memset(&result, 0, sizeof(result));
            ++g_checks;
            TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OK,
                       "HashFileW failed for a pattern file");
            CheckResult(&result, kPatternCases[index].digest,
                        kPatternCases[index].size, buffer_sizes[buffer_index]);
        }
    }
}

static void CheckSpecialFiles(const wchar_t *directory)
{
    wchar_t path[1024];
    wchar_t unicode_path[1024];
    wchar_t long_path[1024];
    wchar_t long_directory[1024];
    HashFileResult result;
    HashFileOptions options;
    size_t index;

    JoinPath(path, ARRAYSIZE(path), directory, L"empty.bin");
    ++g_checks;
    TEST_CHECK(TestCreatePatternFile(path, 0), "could not create empty file");
    memset(&options, 0, sizeof(options));
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OK,
               "empty file hash failed");
    CheckResult(&result,
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                0, 0);

    JoinPath(path, ARRAYSIZE(path), directory, L"abc.bin");
    ++g_checks;
    TEST_CHECK(TestCreateByteFile(path, 3, 'a'), "could not create a file");
    {
        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        DWORD written = 0;
        ++g_checks;
        TEST_CHECK(file != INVALID_HANDLE_VALUE, "could not open abc file");
        if (file != INVALID_HANDLE_VALUE) {
            ++g_checks;
            TEST_CHECK(WriteFile(file, "abc", 3, &written, 0) && written == 3,
                       "could not write abc file");
            (void)CloseHandle(file);
        }
        memset(&result, 0, sizeof(result));
        ++g_checks;
        TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OK,
                   "abc file hash failed");
        CheckResult(&result,
                    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                    3, 0);
    }

    JoinPath(path, ARRAYSIZE(path), directory, L"million-a.bin");
    ++g_checks;
    TEST_CHECK(TestCreateByteFile(path, 1000000, 'a'),
               "could not create million-a file");
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OK,
               "million-a hash failed");
    CheckResult(&result,
                "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
                1000000, 0);
    ++g_checks;
    TEST_CHECK(result.average_bytes_per_second > 0.0,
               "million-a average speed is zero");

    JoinPath(unicode_path, ARRAYSIZE(unicode_path), directory,
             L"тест файл.bin");
    ++g_checks;
    TEST_CHECK(TestCreateByteFile(unicode_path, 3, 'a'),
               "could not create Unicode file");
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(unicode_path, &options, &result) == HASH_RUN_OK,
               "Unicode path hash failed");
    ++g_checks;
    TEST_CHECK(result.bytes_processed == 3, "Unicode path size differs");

    (void)StringCchCopyW(long_directory, ARRAYSIZE(long_directory), directory);
    for (index = 0; index < 12; ++index) {
        wchar_t *extended;
        (void)StringCchCatW(long_directory, ARRAYSIZE(long_directory),
                            L"\\abcdefghijklmnopqrst");
        extended = PathDuplicateExtendedW(long_directory);
        ++g_checks;
        TEST_CHECK(extended != 0, "could not extend long path");
        if (extended != 0) {
            ++g_checks;
            TEST_CHECK(CreateDirectoryW(extended, 0) != 0,
                       "could not create a long-path directory");
            (void)HeapFree(GetProcessHeap(), 0, extended);
        }
    }
    (void)StringCchCopyW(long_path, ARRAYSIZE(long_path), long_directory);
    (void)StringCchCatW(long_path, ARRAYSIZE(long_path), L"\\longfile.bin");
    ++g_checks;
    TEST_CHECK(wcslen(long_path) > MAX_PATH, "long path is not long enough");
    ++g_checks;
    TEST_CHECK(TestCreateByteFile(long_path, 3, 'a'),
               "could not create a long-path file");
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(long_path, &options, &result) == HASH_RUN_OK,
               "long path hash failed");
    ++g_checks;
    TEST_CHECK(result.bytes_processed == 3, "long path size differs");
}

static void CheckCancellation(const wchar_t *directory)
{
    wchar_t path[1024];
    HashFileResult result;
    HashFileOptions options;
    CancelState state;

    JoinPath(path, ARRAYSIZE(path), directory, L"cancel.bin");
    ++g_checks;
    TEST_CHECK(TestCreatePatternFile(path, 2 * 1024 * 1024),
               "could not create cancellation file");

    memset(&state, 0, sizeof(state));
    memset(&options, 0, sizeof(options));
    options.callbacks.should_cancel = ShouldCancel;
    options.callbacks.on_progress = CancelOnProgress;
    options.callbacks.user = &state;
    g_cancel_state = &state;

    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_CANCELLED,
               "cooperative cancellation did not stop hashing");
    ++g_checks;
    TEST_CHECK(result.bytes_processed >= HASH_BUFFER_SIZE,
               "cancellation did not process the first chunk");
    ++g_checks;
    TEST_CHECK(result.digest_hex[0] == L'\0',
               "cancelled result exposed a digest");

    (void)InterlockedExchange(&state.cancel, 1);
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_CANCELLED,
               "pre-cancelled hash did not stop");
    ++g_checks;
    TEST_CHECK(result.bytes_processed == 0,
               "pre-cancelled hash processed data");
    g_cancel_state = 0;
}

static void CheckFileChange(const wchar_t *directory)
{
    wchar_t path[1024];
    HashFileResult result;
    HashFileOptions options;
    ChangeState state;

    JoinPath(path, ARRAYSIZE(path), directory, L"changed.bin");
    ++g_checks;
    TEST_CHECK(TestCreatePatternFile(path, 2 * 1024 * 1024),
               "could not create change-detection file");

    memset(&state, 0, sizeof(state));
    state.path = path;
    memset(&options, 0, sizeof(options));
    options.callbacks.on_progress = ChangeOnProgress;
    options.callbacks.user = &state;
    g_change_state = &state;

    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_FILE_CHANGED,
               "file change was not detected");
    ++g_checks;
    TEST_CHECK(result.file_changed == TRUE, "file_changed flag is not set");
    ++g_checks;
    TEST_CHECK(result.digest_hex[0] != L'\0',
               "complete read lost its digest");
    g_change_state = 0;
}

static void CheckErrors(const wchar_t *directory)
{
    wchar_t path[1024];
    HashFileResult result;
    HashFileOptions options;

    JoinPath(path, ARRAYSIZE(path), directory, L"missing.bin");
    memset(&options, 0, sizeof(options));
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OPEN_FAILED,
               "missing file was not rejected");
    ++g_checks;
    TEST_CHECK(result.win32_error != 0, "missing file has no error code");

    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(directory, &options, &result) == HASH_RUN_OPEN_FAILED,
               "directory was accepted as a file");

    ++g_checks;
    TEST_CHECK(HashFileW(0, &options, &result) == HASH_RUN_INVALID_ARGUMENT,
               "NULL path was accepted");
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, 0) == HASH_RUN_INVALID_ARGUMENT,
               "NULL result was accepted");

    options.buffer_size = HASH_BUFFER_SIZE_MAX + 1;
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_INVALID_ARGUMENT,
               "oversized buffer was accepted");
}

static void CheckLargeSparseFile(const wchar_t *directory)
{
    wchar_t path[1024];
    wchar_t enabled[16];
    HANDLE file;
    LARGE_INTEGER position;
    DWORD returned = 0;
    HashFileResult result;
    HashFileOptions options;
    const uint64_t size = UINT64_C(5) * 1024 * 1024 * 1024;

    if (GetEnvironmentVariableW(L"SHA256_TEST_LARGE_FILE", enabled,
                                ARRAYSIZE(enabled)) == 0) {
        return;
    }

    JoinPath(path, ARRAYSIZE(path), directory, L"sparse-5g.bin");
    file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return;

    if (!DeviceIoControl(file, FSCTL_SET_SPARSE, 0, 0, 0, 0, &returned, 0)) {
        (void)CloseHandle(file);
        (void)DeleteFileW(path);
        printf("Large-file test skipped: the volume does not support sparse files.\n");
        return;
    }

    position.QuadPart = (LONGLONG)size;
    if (!SetFilePointerEx(file, position, 0, FILE_BEGIN) ||
        !SetEndOfFile(file)) {
        (void)CloseHandle(file);
        (void)DeleteFileW(path);
        printf("Large-file test skipped: could not extend the sparse file.\n");
        return;
    }
    (void)CloseHandle(file);

    memset(&options, 0, sizeof(options));
    memset(&result, 0, sizeof(result));
    ++g_checks;
    TEST_CHECK(HashFileW(path, &options, &result) == HASH_RUN_OK,
               "5 GiB sparse file hash failed");
    ++g_checks;
    TEST_CHECK(result.bytes_processed == size,
               "5 GiB sparse file byte count differs");
    ++g_checks;
    TEST_CHECK(result.file_size == size,
               "5 GiB sparse file size differs");
    ++g_checks;
    TEST_CHECK(wcscmp(result.digest_hex,
                      L"7f06c62352aebd8125b2a1841e2b9e1f"
                      L"fcbed602f381c3dcb3200200e383d1d5") == 0,
               "5 GiB sparse file digest differs");

    (void)DeleteFileW(path);
}

int main(void)
{
    wchar_t directory[MAX_PATH];

    if (!TestCreateTempDirectory(directory, ARRAYSIZE(directory))) {
        fprintf(stderr, "FAIL: could not create a temporary directory\n");
        return 1;
    }

    CheckPatternFiles(directory);
    CheckSpecialFiles(directory);
    CheckCancellation(directory);
    CheckFileChange(directory);
    CheckErrors(directory);
    CheckLargeSparseFile(directory);

    TestDeleteTree(directory);
    TestPrintSummary("file hashing", g_checks);
    return g_test_failures == 0 ? 0 : 1;
}
