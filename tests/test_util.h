#ifndef TEST_UTIL_H
#define TEST_UTIL_H

#include <windows.h>
#include <stdint.h>

extern int g_test_failures;

void TestReportFailure(const char *message, const char *file, int line);
void TestPrintSummary(const char *name, int checks);

#define TEST_CHECK(condition, message) \
    do { \
        if (!(condition)) \
            TestReportFailure((message), __FILE__, __LINE__); \
    } while (0)

BOOL TestCreateTempDirectory(wchar_t *buffer, size_t capacity);
BOOL TestCreatePatternFile(const wchar_t *path, uint64_t size);
BOOL TestCreateByteFile(const wchar_t *path, uint64_t size, uint8_t value);
BOOL TestAppendByte(const wchar_t *path, uint8_t value);
void TestDeleteTree(const wchar_t *path);

#endif
