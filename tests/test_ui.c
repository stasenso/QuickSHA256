#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <prsht.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <strsafe.h>

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "guids.h"
#include "sha-256.h"
#include "resource.h"
#include "test_util.h"

#define TEST_DIGEST_HEX_SIZE 65

typedef HRESULT(WINAPI *DllGetClassObjectProc)(REFCLSID rclsid, REFIID riid,
                                                void **ppv);
typedef HRESULT(WINAPI *DllCanUnloadNowProc)(void);

typedef struct PageInstance {
    IClassFactory *factory;
    IUnknown *unknown;
    IShellExtInit *extension;
    IShellPropSheetExt *prop_sheet;
    IShellItem *item;
    IDataObject *data_object;
    HPROPSHEETPAGE page;
    PROPSHEETHEADERW header;
    HWND sheet;
    HWND page_window;
    wchar_t digest[TEST_DIGEST_HEX_SIZE];
} PageInstance;

static HMODULE g_module;
static DllGetClassObjectProc g_get_class_object;
static DllCanUnloadNowProc g_can_unload_now;
static int g_checks;
static BOOL g_no_desktop;

static BOOL CALLBACK AddPageCallback(HPROPSHEETPAGE page, LPARAM lparam)
{
    *(HPROPSHEETPAGE *)lparam = page;
    return TRUE;
}

static BOOL CALLBACK FindPageWindow(HWND window, LPARAM lparam)
{
    if (GetDlgItem(window, IDC_DIGEST_EDIT) != 0) {
        *(HWND *)lparam = window;
        return FALSE;
    }
    return TRUE;
}

static void PumpMessages(DWORD milliseconds)
{
    ULONGLONG deadline = GetTickCount64() + milliseconds;

    while (GetTickCount64() < deadline) {
        MSG message;
        while (PeekMessageW(&message, 0, 0, 0, PM_REMOVE)) {
            (void)TranslateMessage(&message);
            (void)DispatchMessageW(&message);
        }
        Sleep(5);
    }
}

static BOOL WaitForDigest(HWND page, wchar_t *digest, UINT capacity,
                          DWORD timeout_ms)
{
    ULONGLONG deadline = GetTickCount64() + timeout_ms;

    while (GetTickCount64() < deadline) {
        PumpMessages(10);
        if (GetDlgItemTextW(page, IDC_DIGEST_EDIT, digest, (int)capacity) == 64)
            return TRUE;
    }
    return FALSE;
}

static BOOL WriteFileBytes(const wchar_t *path, const void *data, DWORD size)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, 0);
    DWORD written = 0;
    BOOL success;

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    success = WriteFile(file, data, size, &written, 0) && written == size;
    (void)CloseHandle(file);
    return success;
}

static BOOL TextContains(const wchar_t *text, const wchar_t *first,
                         const wchar_t *second)
{
    return wcsstr(text, first) != 0 || wcsstr(text, second) != 0;
}

static void ReleaseInstance(PageInstance *instance)
{
    if (instance->data_object != 0)
        (void)instance->data_object->lpVtbl->Release(instance->data_object);
    if (instance->item != 0)
        (void)instance->item->lpVtbl->Release(instance->item);
    if (instance->prop_sheet != 0)
        (void)instance->prop_sheet->lpVtbl->Release(instance->prop_sheet);
    if (instance->extension != 0)
        (void)instance->extension->lpVtbl->Release(instance->extension);
    if (instance->unknown != 0)
        (void)instance->unknown->lpVtbl->Release(instance->unknown);
    if (instance->factory != 0)
        (void)instance->factory->lpVtbl->Release(instance->factory);
    memset(instance, 0, sizeof(*instance));
}

static BOOL CreateInstance(PageInstance *instance, const wchar_t *path)
{
    HRESULT result;

    memset(instance, 0, sizeof(*instance));

    result = g_get_class_object(&CLSID_Sha256ShellExtension,
                                &IID_IClassFactory,
                                (void **)&instance->factory);
    if (result != S_OK || instance->factory == 0)
        goto failed;

    result = instance->factory->lpVtbl->CreateInstance(
        instance->factory, 0, &IID_IUnknown, (void **)&instance->unknown);
    if (result != S_OK || instance->unknown == 0)
        goto failed;

    (void)instance->unknown->lpVtbl->QueryInterface(
        instance->unknown, &IID_IShellExtInit, (void **)&instance->extension);
    (void)instance->unknown->lpVtbl->QueryInterface(
        instance->unknown, &IID_IShellPropSheetExt,
        (void **)&instance->prop_sheet);
    if (instance->extension == 0 || instance->prop_sheet == 0)
        goto failed;

    if (FAILED(SHCreateItemFromParsingName(path, 0, &IID_IShellItem,
                                           (void **)&instance->item)) ||
        instance->item == 0) {
        goto failed;
    }
    (void)instance->item->lpVtbl->BindToHandler(
        instance->item, 0, &BHID_DataObject, &IID_IDataObject,
        (void **)&instance->data_object);
    if (instance->data_object == 0)
        goto failed;

    result = instance->extension->lpVtbl->Initialize(
        instance->extension, 0, instance->data_object, 0);
    if (result != S_OK)
        goto failed;

    result = instance->prop_sheet->lpVtbl->AddPages(
        instance->prop_sheet, AddPageCallback, (LPARAM)&instance->page);
    if (result != S_OK || instance->page == 0)
        goto failed;

    memset(&instance->header, 0, sizeof(instance->header));
    instance->header.dwSize = sizeof(instance->header);
    instance->header.dwFlags = PSH_MODELESS | PSH_NOAPPLYNOW;
    instance->header.hInstance = g_module;
    instance->header.pszCaption = L"SHA-256 Test";
    instance->header.nPages = 1;
    instance->header.nStartPage = 0;
    instance->header.phpage = &instance->page;

    instance->sheet = (HWND)PropertySheetW(&instance->header);
    if (instance->sheet == (HWND)-1 || instance->sheet == 0) {
        g_no_desktop = TRUE;
        goto failed;
    }

    (void)ShowWindow(instance->sheet, SW_SHOW);
    (void)UpdateWindow(instance->sheet);
    PumpMessages(300);

    instance->page_window = 0;
    EnumChildWindows(instance->sheet, FindPageWindow,
                     (LPARAM)&instance->page_window);
    if (instance->page_window == 0)
        instance->page_window =
            (HWND)SendMessageW(instance->sheet, PSM_GETCURRENTPAGEHWND, 0, 0);
    if (instance->page_window == 0)
        goto failed;

    return TRUE;

failed:
    if (instance->sheet != 0) {
        (void)DestroyWindow(instance->sheet);
        PumpMessages(200);
    } else if (instance->page != 0) {
        (void)DestroyPropertySheetPage(instance->page);
    }
    ReleaseInstance(instance);
    return FALSE;
}

static void CloseInstance(PageInstance *instance)
{
    if (instance->sheet != 0) {
        (void)DestroyWindow(instance->sheet);
        PumpMessages(300);
    }
    ReleaseInstance(instance);
}

static void CheckControls(HWND page)
{
    wchar_t backend[32];
    (void)GetDlgItemTextW(page, IDC_BACKEND_TEXT, backend, ARRAYSIZE(backend));
    ++g_checks;
    TEST_CHECK(wcscmp(backend, Sha256GetBackend() == SHA256_BACKEND_SHA_NI
                                  ? L"SHA-NI" : L"Software") == 0,
               "backend label does not match the loaded DLL");
    ++g_checks;
    TEST_CHECK(GetDlgItem(page, IDC_PROGRESS) != 0,
               "progress control is missing");
    ++g_checks;
    TEST_CHECK(GetDlgItem(page, IDC_STATUS_TEXT) != 0,
               "status control is missing");
    ++g_checks;
    TEST_CHECK(GetDlgItem(page, IDC_COPY_BUTTON) != 0 &&
                   GetDlgItem(page, IDC_RECALC_BUTTON) != 0 &&
                   GetDlgItem(page, IDC_CANCEL_BUTTON) != 0,
               "action buttons are missing");
    ++g_checks;
    TEST_CHECK(GetDlgItem(page, IDC_REFERENCE_EDIT) != 0,
               "reference edit control is missing");
}

static void CheckTab(HWND sheet)
{
    HWND tab = (HWND)SendMessageW(sheet, PSM_GETTABCONTROL, 0, 0);
    wchar_t title[128];
    TCITEMW item;

    ++g_checks;
    TEST_CHECK(tab != 0, "tab control is missing");
    if (tab == 0)
        return;

    memset(&item, 0, sizeof(item));
    item.mask = TCIF_TEXT;
    item.pszText = title;
    item.cchTextMax = (int)ARRAYSIZE(title);
    memset(title, 0, sizeof(title));

    ++g_checks;
    TEST_CHECK(SendMessageW(tab, TCM_GETITEMCOUNT, 0, 0) >= 1,
               "tab has no items");
    ++g_checks;
    TEST_CHECK(SendMessageW(tab, TCM_GETITEMW, 0, (LPARAM)&item) != 0 &&
                   wcscmp(title, L"SHA-256") == 0,
               "tab title is not SHA-256");
}

static void CheckComparisonAndCopy(PageInstance *instance)
{
    wchar_t result_text[256];
    wchar_t upper[TEST_DIGEST_HEX_SIZE];
    wchar_t zeros[TEST_DIGEST_HEX_SIZE];
    wchar_t invalid[TEST_DIGEST_HEX_SIZE];
    wchar_t second_digest[TEST_DIGEST_HEX_SIZE];
    size_t index;
    BOOL copied = FALSE;

    for (index = 0; index < TEST_DIGEST_HEX_SIZE - 1; ++index) {
        wchar_t value = instance->digest[index];
        upper[index] = (value >= L'a' && value <= L'f')
                           ? (wchar_t)(value - L'a' + L'A')
                           : value;
    }
    upper[TEST_DIGEST_HEX_SIZE - 1] = L'\0';
    memset(zeros, 0, sizeof(zeros));
    memset(invalid, 0, sizeof(invalid));
    wmemset(zeros, L'0', TEST_DIGEST_HEX_SIZE - 1);
    wmemset(invalid, L'z', TEST_DIGEST_HEX_SIZE - 1);
    zeros[TEST_DIGEST_HEX_SIZE - 1] = L'\0';
    invalid[TEST_DIGEST_HEX_SIZE - 1] = L'\0';

    (void)SetDlgItemTextW(instance->page_window, IDC_REFERENCE_EDIT, upper);
    PumpMessages(100);
    (void)GetDlgItemTextW(instance->page_window, IDC_RESULT_TEXT, result_text,
                          ARRAYSIZE(result_text));
    ++g_checks;
    TEST_CHECK(TextContains(result_text, L"Match", L"Совпадает"),
               "uppercase reference did not match");

    (void)SetDlgItemTextW(instance->page_window, IDC_REFERENCE_EDIT, zeros);
    PumpMessages(100);
    (void)GetDlgItemTextW(instance->page_window, IDC_RESULT_TEXT, result_text,
                          ARRAYSIZE(result_text));
    ++g_checks;
    TEST_CHECK(TextContains(result_text, L"Mismatch", L"Не совпадает"),
               "different reference did not report a mismatch");

    (void)SetDlgItemTextW(instance->page_window, IDC_REFERENCE_EDIT, invalid);
    PumpMessages(100);
    (void)GetDlgItemTextW(instance->page_window, IDC_RESULT_TEXT, result_text,
                          ARRAYSIZE(result_text));
    ++g_checks;
    TEST_CHECK(TextContains(result_text, L"Invalid", L"Неверный"),
               "invalid reference was not reported");

    (void)SetDlgItemTextW(instance->page_window, IDC_REFERENCE_EDIT,
                          instance->digest);
    PumpMessages(100);

    (void)SendMessageW(instance->page_window, WM_COMMAND,
                       MAKEWPARAM(IDC_COPY_BUTTON, BN_CLICKED),
                       (LPARAM)GetDlgItem(instance->page_window,
                                          IDC_COPY_BUTTON));
    for (index = 0; index < 20 && !copied; ++index) {
        if (OpenClipboard(instance->page_window)) {
            HANDLE data = GetClipboardData(CF_UNICODETEXT);
            if (data != 0) {
                const wchar_t *text = (const wchar_t *)GlobalLock(data);
                if (text != 0) {
                    copied = wcscmp(text, instance->digest) == 0;
                    (void)GlobalUnlock(data);
                }
            }
            (void)CloseClipboard();
        }
        if (!copied)
            Sleep(20);
    }
    ++g_checks;
    TEST_CHECK(copied, "copy button did not place the digest on the clipboard");

    (void)SendMessageW(instance->page_window, WM_COMMAND,
                       MAKEWPARAM(IDC_RECALC_BUTTON, BN_CLICKED),
                       (LPARAM)GetDlgItem(instance->page_window,
                                          IDC_RECALC_BUTTON));
    PumpMessages(100);
    ++g_checks;
    TEST_CHECK(WaitForDigest(instance->page_window, second_digest,
                             ARRAYSIZE(second_digest), 10000) &&
                   wcscmp(second_digest, instance->digest) == 0,
               "recalculate did not produce the same digest");

    (void)GetDlgItemTextW(instance->page_window, IDC_PERCENT_TEXT, result_text,
                          ARRAYSIZE(result_text));
    ++g_checks;
    TEST_CHECK(wcscmp(result_text, L"100%") == 0,
               "progress did not reach 100%");
    (void)GetDlgItemTextW(instance->page_window, IDC_STATUS_TEXT, result_text,
                          ARRAYSIZE(result_text));
    ++g_checks;
    TEST_CHECK(result_text[0] != L'\0', "status text is empty");
}

int wmain(int argc, wchar_t **argv)
{
    wchar_t directory[MAX_PATH];
    wchar_t first_path[1024];
    wchar_t second_path[1024];
    char full_block[64];
    PageInstance first;
    PageInstance second;

    if (argc != 2) {
        fwprintf(stderr, L"Usage: test_ui <path-to-sha256shell.dll>\n");
        return 1;
    }

    g_module = LoadLibraryW(argv[1]);
    if (g_module == 0) {
        fprintf(stderr, "FAIL: could not load the DLL\n");
        return 1;
    }

    g_get_class_object = (DllGetClassObjectProc)(void *)GetProcAddress(
        g_module, "DllGetClassObject");
    g_can_unload_now = (DllCanUnloadNowProc)(void *)GetProcAddress(
        g_module, "DllCanUnloadNow");
    if (g_get_class_object == 0 || g_can_unload_now == 0) {
        fprintf(stderr, "FAIL: required exports are missing\n");
        return 1;
    }

    if (!TestCreateTempDirectory(directory, ARRAYSIZE(directory))) {
        fprintf(stderr, "FAIL: could not create a temporary directory\n");
        return 1;
    }

    (void)StringCchPrintfW(first_path, ARRAYSIZE(first_path),
                           L"%s\\ui-abc.bin", directory);
    (void)StringCchPrintfW(second_path, ARRAYSIZE(second_path),
                           L"%s\\ui-full.bin", directory);
    memset(full_block, 'a', sizeof(full_block));

    ++g_checks;
    TEST_CHECK(WriteFileBytes(first_path, "abc", 3),
               "could not create the abc file");
    ++g_checks;
    TEST_CHECK(WriteFileBytes(second_path, full_block,
                              (DWORD)sizeof(full_block)),
               "could not create the full-block file");

    (void)CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    {
        INITCOMMONCONTROLSEX common_controls;
        common_controls.dwSize = sizeof(common_controls);
        common_controls.dwICC = ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS |
                                ICC_TAB_CLASSES;
        (void)InitCommonControlsEx(&common_controls);
    }

    if (!CreateInstance(&first, first_path) ||
        !CreateInstance(&second, second_path)) {
        CloseInstance(&first);
        CloseInstance(&second);
        if (g_no_desktop) {
            (void)CoUninitialize();
            (void)FreeLibrary(g_module);
            TestDeleteTree(directory);
            return 77;
        }
        fprintf(stderr, "FAIL: could not create a property sheet\n");
        (void)CoUninitialize();
        (void)FreeLibrary(g_module);

        TestDeleteTree(directory);
        return 1;
    }

    ++g_checks;
    TEST_CHECK(first.page_window != 0 && second.page_window != 0,
               "both property sheet pages must exist simultaneously");

    ++g_checks;
    TEST_CHECK(WaitForDigest(first.page_window, first.digest,
                             ARRAYSIZE(first.digest), 10000),
               "the first page did not display a digest");
    ++g_checks;
    TEST_CHECK(WaitForDigest(second.page_window, second.digest,
                             ARRAYSIZE(second.digest), 10000),
               "the second page did not display a digest");

    ++g_checks;
    TEST_CHECK(wcscmp(first.digest,
                      L"ba7816bf8f01cfea414140de5dae2223"
                      L"b00361a396177a9cb410ff61f20015ad") == 0,
               "the first page displayed a wrong digest");
    ++g_checks;
    TEST_CHECK(wcscmp(second.digest,
                      L"ffe054fe7ae0cb6dc65c3af9b61d5209"
                      L"f439851db43d0ba5997337df154668eb") == 0,
               "the second page displayed a wrong digest");

    CheckControls(first.page_window);
    CheckControls(second.page_window);
    CheckTab(first.sheet);
    CheckTab(second.sheet);
    CheckComparisonAndCopy(&first);

    CloseInstance(&first);
    CloseInstance(&second);

    {
        ULONGLONG deadline = GetTickCount64() + 5000;
        while (GetTickCount64() < deadline) {
            if (g_can_unload_now() == S_OK)
                break;
            PumpMessages(50);
        }
    }
    ++g_checks;
    TEST_CHECK(g_can_unload_now() == S_OK,
               "DLL remained busy after closing the pages");

    (void)CoUninitialize();
    (void)FreeLibrary(g_module);
    TestDeleteTree(directory);

    TestPrintSummary("property page", g_checks);
    return g_test_failures == 0 ? 0 : 1;
}
