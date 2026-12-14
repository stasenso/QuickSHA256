#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "sha256_adapter.h"
#include "test_util.h"

static const char kEmptyDigest[] =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
static const char kAbcDigest[] =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static const char kPadding56Digest[] =
    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
static const char kFullBlockDigest[] =
    "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb";
static const char kMillionADigest[] =
    "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
static const char kPadding56Hex[] =
    "6162636462636465636465666465666765666768666768696768696a68696a6b"
    "696a6b6c6a6b6c6d6b6c6d6e6c6d6e6f6d6e6f706e6f7071";

static int g_checks;

static void NarrowToWide(const char *source, wchar_t *destination,
                         size_t capacity)
{
    size_t index = 0;

    while (source[index] != '\0' && index + 1 < capacity) {
        destination[index] = (wchar_t)(unsigned char)source[index];
        ++index;
    }
    destination[index] = L'\0';
}

static int HexToBytes(const char *hex, uint8_t *output, size_t output_size)
{
    size_t length = strlen(hex);
    size_t index;

    if (length != output_size * 2)
        return 0;

    for (index = 0; index < output_size; ++index) {
        int high;
        int low;
        char a = hex[index * 2];
        char b = hex[index * 2 + 1];

        if (a >= '0' && a <= '9')
            high = a - '0';
        else if (a >= 'a' && a <= 'f')
            high = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F')
            high = a - 'A' + 10;
        else
            return 0;

        if (b >= '0' && b <= '9')
            low = b - '0';
        else if (b >= 'a' && b <= 'f')
            low = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F')
            low = b - 'A' + 10;
        else
            return 0;

        output[index] = (uint8_t)((high << 4) | low);
    }
    return 1;
}

static int HashChunks(const uint8_t *data, size_t length, size_t chunk_size,
                      wchar_t hex[HASH_DIGEST_HEX_SIZE])
{
    Sha256Adapter adapter;
    uint8_t digest[HASH_DIGEST_SIZE];
    size_t offset = 0;

    if (Sha256AdapterInit(&adapter) != 0)
        return 0;

    while (offset < length) {
        size_t remaining = length - offset;
        size_t current = remaining < chunk_size ? remaining : chunk_size;

        if (Sha256AdapterUpdate(&adapter, data + offset, (uint64_t)current) != 0)
            return 0;
        offset += current;
    }

    if (length == 0) {
        if (Sha256AdapterUpdate(&adapter, 0, 0) != 0)
            return 0;
    }

    if (Sha256AdapterFinal(&adapter, digest, hex) != 0)
        return 0;
    return 1;
}

static void CheckHash(const uint8_t *data, size_t length, const char *expected,
                      size_t chunk_size)
{
    wchar_t actual[HASH_DIGEST_HEX_SIZE];
    wchar_t wanted[HASH_DIGEST_HEX_SIZE];

    NarrowToWide(expected, wanted, ARRAYSIZE(wanted));
    if (!HashChunks(data, length, chunk_size, actual)) {
        TEST_CHECK(0, "hash calculation failed");
        return;
    }
    ++g_checks;
    TEST_CHECK(wcscmp(actual, wanted) == 0, "digest mismatch");
}

static void CheckVectors(void)
{
    static const size_t chunks[] = {1, 2, 3, 7, 64, 65, 1000, (size_t)-1};
    uint8_t padding[HASH_DIGEST_SIZE + 24];
    uint8_t full_block[64];
    uint8_t *million;
    size_t index;

    memset(padding, 0, sizeof(padding));
    memset(full_block, 'a', sizeof(full_block));
    TEST_CHECK(HexToBytes(kPadding56Hex, padding, 56) != 0,
               "padding56 fixture is invalid");

    for (index = 0; index < ARRAYSIZE(chunks); ++index) {
        CheckHash(0, 0, kEmptyDigest, chunks[index]);
        CheckHash((const uint8_t *)"abc", 3, kAbcDigest, chunks[index]);
        CheckHash(padding, 56, kPadding56Digest, chunks[index]);
        CheckHash(full_block, sizeof(full_block), kFullBlockDigest,
                  chunks[index]);
    }

    million = (uint8_t *)malloc(1000000);
    TEST_CHECK(million != 0, "million-a allocation failed");
    if (million != 0) {
        memset(million, 'a', 1000000);
        CheckHash(million, 1000000, kMillionADigest, 4096);
        CheckHash(million, 1000000, kMillionADigest, 65536);
        free(million);
    }
}

static void CheckErrorContract(void)
{
    Sha256Adapter adapter;
    uint8_t digest[HASH_DIGEST_SIZE];
    wchar_t hex[HASH_DIGEST_HEX_SIZE];
    uint8_t byte = 0x5a;

    ++g_checks;
    TEST_CHECK(Sha256AdapterInit(0) == 1, "Init(NULL) accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterUpdate(0, 0, 0) == 1,
               "Update(NULL context) accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterFinal(0, digest, hex) == 1,
               "Final(NULL context) accepted");

    ++g_checks;
    TEST_CHECK(Sha256AdapterInit(&adapter) == 0, "Init failed");
    ++g_checks;
    TEST_CHECK(Sha256AdapterUpdate(&adapter, 0, 0) == 0,
               "NULL data with zero size rejected");
    ++g_checks;
    TEST_CHECK(Sha256AdapterUpdate(&adapter, 0, 1) == 1,
               "NULL data with nonzero size accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterUpdate(&adapter, &byte, UINT64_C(1) << 61) == 1,
               "oversized update accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterFinal(&adapter, 0, hex) == 1,
               "Final(NULL digest) accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterFinal(&adapter, digest, hex) == 0,
               "Final failed after rejected calls");
    ++g_checks;
    TEST_CHECK(wcscmp(hex, L"e3b0c44298fc1c149afbf4c8996fb924"
                           L"27ae41e4649b934ca495991b7852b855") == 0,
               "rejected calls changed the hash");
    ++g_checks;
    TEST_CHECK(Sha256AdapterUpdate(&adapter, 0, 0) == 1,
               "Update accepted a finalized context");
    ++g_checks;
    TEST_CHECK(Sha256AdapterFinal(&adapter, digest, hex) == 1,
               "Final accepted a finalized context");
    ++g_checks;
    TEST_CHECK(Sha256AdapterInit(&adapter) == 0,
               "Init failed on a finalized context");
    ++g_checks;
    TEST_CHECK(Sha256AdapterFinal(&adapter, digest, hex) == 0,
               "reinitialized Final failed");
}

static void CheckHexHelpers(void)
{
    uint8_t digest[HASH_DIGEST_SIZE];
    uint8_t parsed[HASH_DIGEST_SIZE];
    wchar_t hex[HASH_DIGEST_HEX_SIZE];
    wchar_t upper[HASH_DIGEST_HEX_SIZE];
    size_t index;

    ++g_checks;
    TEST_CHECK(HexToBytes(kAbcDigest, digest, sizeof(digest)) != 0,
               "abc digest fixture is invalid");

    Sha256AdapterDigestToHex(digest, hex);
    ++g_checks;
    TEST_CHECK(wcscmp(hex, L"ba7816bf8f01cfea414140de5dae2223"
                           L"b00361a396177a9cb410ff61f20015ad") == 0,
               "DigestToHex produced an unexpected string");

    for (index = 0; index < HASH_DIGEST_HEX_SIZE - 1; ++index) {
        wchar_t value = hex[index];
        upper[index] = (value >= L'a' && value <= L'f')
                           ? (wchar_t)(value - L'a' + L'A')
                           : value;
    }
    upper[HASH_DIGEST_HEX_SIZE - 1] = L'\0';

    ++g_checks;
    TEST_CHECK(Sha256AdapterIsValidHex(hex) == 1, "lowercase hex rejected");
    ++g_checks;
    TEST_CHECK(Sha256AdapterIsValidHex(upper) == 1, "uppercase hex rejected");
    ++g_checks;
    TEST_CHECK(Sha256AdapterHexEquals(hex, upper) == 1,
               "case-insensitive comparison failed");
    ++g_checks;
    TEST_CHECK(Sha256AdapterParseHex(upper, parsed) == 0,
               "uppercase hex parse failed");
    ++g_checks;
    TEST_CHECK(memcmp(parsed, digest, sizeof(digest)) == 0,
               "parsed digest differs");

    ++g_checks;
    TEST_CHECK(Sha256AdapterIsValidHex(0) == 0, "NULL hex accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterIsValidHex(L"abc") == 0, "short hex accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterIsValidHex(
                   L"000000000000000000000000000000000000000000000000000000000000000g") == 0,
               "non-hex character accepted");
    ++g_checks;
    TEST_CHECK(Sha256AdapterHexEquals(hex, L"abc") == 0,
               "comparison accepted invalid input");
    ++g_checks;
    TEST_CHECK(Sha256AdapterHexEquals(hex,
                                      L"0000000000000000000000000000000000000000000000000000000000000000") == 0,
               "different digests compared equal");
}

int main(void)
{
    int backend = Sha256GetBackend();
    printf("Native backend: %s\n", backend == SHA256_BACKEND_SHA_NI
                                      ? "SHA-NI" : "Software");
    ++g_checks;
    TEST_CHECK(backend == SHA256_BACKEND_SOFTWARE || backend == SHA256_BACKEND_SHA_NI,
               "unexpected native backend");
    ++g_checks;
    TEST_CHECK(wcscmp(Sha256AdapterBackendName(),
                      backend == SHA256_BACKEND_SHA_NI ? L"SHA-NI" : L"Software") == 0,
               "backend name does not match the loaded DLL");

    CheckVectors();
    ++g_checks;
    TEST_CHECK(Sha256GetBackend() == backend, "backend changed after hashing");
    CheckErrorContract();
    CheckHexHelpers();

    TestPrintSummary("sha256 adapter", g_checks);
    return g_test_failures == 0 ? 0 : 1;
}
