#include "sha256_adapter.h"

static int IsHexDigit(wchar_t value)
{
    return (value >= L'0' && value <= L'9') ||
           (value >= L'a' && value <= L'f') ||
           (value >= L'A' && value <= L'F');
}

static unsigned HexValue(wchar_t value)
{
    if (value >= L'0' && value <= L'9')
        return (unsigned)(value - L'0');
    if (value >= L'a' && value <= L'f')
        return (unsigned)(value - L'a') + 10u;
    return (unsigned)(value - L'A') + 10u;
}

const wchar_t *Sha256AdapterBackendName(void)
{
    switch (Sha256GetBackend()) {
    case SHA256_BACKEND_SOFTWARE:
        return L"Software";
    case SHA256_BACKEND_SHA_NI:
        return L"SHA-NI";
    default:
        return L"—";
    }
}

int Sha256AdapterInit(Sha256Adapter *adapter)
{
    if (adapter == 0)
        return 1;

    adapter->active = 0;
    if (Sha256Init(&adapter->context) != 0)
        return 1;

    adapter->active = 1;
    return 0;
}

int Sha256AdapterUpdate(Sha256Adapter *adapter, const void *data, uint64_t size)
{
    if (adapter == 0 || adapter->active == 0)
        return 1;
    if (data == 0 && size != 0)
        return 1;

    return Sha256Update(&adapter->context, data, size) == 0 ? 0 : 1;
}

int Sha256AdapterFinal(Sha256Adapter *adapter,
                       uint8_t digest[HASH_DIGEST_SIZE],
                       wchar_t hex[HASH_DIGEST_HEX_SIZE])
{
    if (adapter == 0 || adapter->active == 0 || digest == 0)
        return 1;

    if (Sha256Final(&adapter->context, digest) != 0)
        return 1;

    adapter->active = 0;
    if (hex != 0)
        Sha256AdapterDigestToHex(digest, hex);
    return 0;
}

void Sha256AdapterDigestToHex(const uint8_t digest[HASH_DIGEST_SIZE],
                              wchar_t hex[HASH_DIGEST_HEX_SIZE])
{
    static const wchar_t digits[] = L"0123456789abcdef";
    unsigned index;

    if (digest == 0 || hex == 0)
        return;

    for (index = 0; index < HASH_DIGEST_SIZE; ++index) {
        hex[index * 2u] = digits[digest[index] >> 4];
        hex[index * 2u + 1u] = digits[digest[index] & 0x0fu];
    }
    hex[HASH_DIGEST_SIZE * 2u] = L'\0';
}

int Sha256AdapterIsValidHex(const wchar_t *hex)
{
    unsigned index;

    if (hex == 0)
        return 0;

    for (index = 0; index < HASH_DIGEST_SIZE * 2u; ++index) {
        if (!IsHexDigit(hex[index]))
            return 0;
    }
    return hex[HASH_DIGEST_SIZE * 2u] == L'\0';
}

int Sha256AdapterParseHex(const wchar_t *hex, uint8_t digest[HASH_DIGEST_SIZE])
{
    unsigned index;

    if (digest == 0 || !Sha256AdapterIsValidHex(hex))
        return 1;

    for (index = 0; index < HASH_DIGEST_SIZE; ++index) {
        digest[index] = (uint8_t)((HexValue(hex[index * 2u]) << 4) |
                                  HexValue(hex[index * 2u + 1u]));
    }
    return 0;
}

int Sha256AdapterHexEquals(const wchar_t *left, const wchar_t *right)
{
    unsigned index;

    if (!Sha256AdapterIsValidHex(left) || !Sha256AdapterIsValidHex(right))
        return 0;

    for (index = 0; index < HASH_DIGEST_SIZE * 2u; ++index) {
        wchar_t a = left[index];
        wchar_t b = right[index];
        if (a >= L'A' && a <= L'F')
            a = (wchar_t)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'F')
            b = (wchar_t)(b - L'A' + L'a');
        if (a != b)
            return 0;
    }
    return 1;
}
