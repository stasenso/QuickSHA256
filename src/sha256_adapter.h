#ifndef SHA256_ADAPTER_H
#define SHA256_ADAPTER_H

#include <stdint.h>
#include <wchar.h>

#include "sha-256.h"

#define HASH_DIGEST_SIZE SHA256_DIGEST_SIZE
#define HASH_DIGEST_HEX_SIZE 65

/* Thin adapter around the streaming SHA-256 API from the SHA256 submodule.
 * It keeps the submodule contract in one place and adds hex helpers. */
typedef struct Sha256Adapter {
    Sha256Context context;
    int active;
} Sha256Adapter;

const wchar_t *Sha256AdapterBackendName(void);
int Sha256AdapterInit(Sha256Adapter *adapter);
int Sha256AdapterUpdate(Sha256Adapter *adapter, const void *data, uint64_t size);
int Sha256AdapterFinal(Sha256Adapter *adapter,
                       uint8_t digest[HASH_DIGEST_SIZE],
                       wchar_t hex[HASH_DIGEST_HEX_SIZE]);

void Sha256AdapterDigestToHex(const uint8_t digest[HASH_DIGEST_SIZE],
                              wchar_t hex[HASH_DIGEST_HEX_SIZE]);
int Sha256AdapterIsValidHex(const wchar_t *hex);
int Sha256AdapterParseHex(const wchar_t *hex, uint8_t digest[HASH_DIGEST_SIZE]);
int Sha256AdapterHexEquals(const wchar_t *left, const wchar_t *right);

#endif
