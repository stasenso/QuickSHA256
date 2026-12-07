#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <ole2.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shellapi.h>
#include <strsafe.h>

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "guids.h"
#include "resource.h"
#include "test_util.h"

typedef HRESULT(WINAPI *DllGetClassObjectProc)(REFCLSID rclsid, REFIID riid,
                                                void **ppv);
typedef HRESULT(WINAPI *DllCanUnloadNowProc)(void);

static HMODULE g_module;
static DllGetClassObjectProc g_get_class_object;
static DllCanUnloadNowProc g_can_unload_now;

typedef struct FakeDataObject {
    IDataObjectVtbl *lpVtbl;
    volatile LONG refs;
    wchar_t **paths;
    UINT count;
} FakeDataObject;

static int g_checks;

static HRESULT STDMETHODCALLTYPE Fake_QueryInterface(IDataObject *This,
                                                     REFIID riid, void **ppv);
static ULONG STDMETHODCALLTYPE Fake_AddRef(IDataObject *This);
static ULONG STDMETHODCALLTYPE Fake_Release(IDataObject *This);
static HRESULT STDMETHODCALLTYPE Fake_GetData(IDataObject *This,
                                              FORMATETC *format,
                                              STGMEDIUM *medium);
static HRESULT STDMETHODCALLTYPE Fake_GetDataHere(IDataObject *This,
                                                   FORMATETC *format,
                                                   STGMEDIUM *medium);
static HRESULT STDMETHODCALLTYPE Fake_QueryGetData(IDataObject *This,
                                                    FORMATETC *format);
static HRESULT STDMETHODCALLTYPE Fake_GetCanonicalFormatEtc(
    IDataObject *This, FORMATETC *format_in, FORMATETC *format_out);
static HRESULT STDMETHODCALLTYPE Fake_SetData(IDataObject *This,
                                              FORMATETC *format,
                                              STGMEDIUM *medium,
                                              BOOL release);
static HRESULT STDMETHODCALLTYPE Fake_EnumFormatEtc(IDataObject *This,
                                                     DWORD direction,
                                                     IEnumFORMATETC **enumeration);
static HRESULT STDMETHODCALLTYPE Fake_DAdvise(IDataObject *This,
                                               FORMATETC *format, DWORD flags,
                                               IAdviseSink *sink,
                                               DWORD *connection);
static HRESULT STDMETHODCALLTYPE Fake_DUnadvise(IDataObject *This,
                                                 DWORD connection);
static HRESULT STDMETHODCALLTYPE Fake_EnumDAdvise(IDataObject *This,
                                                   IEnumSTATDATA **enumeration);

static const IDataObjectVtbl g_fake_vtbl = {
    Fake_QueryInterface,
    Fake_AddRef,
    Fake_Release,
    Fake_GetData,
    Fake_GetDataHere,
    Fake_QueryGetData,
    Fake_GetCanonicalFormatEtc,
    Fake_SetData,
    Fake_EnumFormatEtc,
    Fake_DAdvise,
    Fake_DUnadvise,
    Fake_EnumDAdvise
};

static HRESULT STDMETHODCALLTYPE Fake_QueryInterface(IDataObject *This,
                                                     REFIID riid, void **ppv)
{
    FakeDataObject *self = (FakeDataObject *)This;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IDataObject)) {
        *ppv = self;
        (void)InterlockedIncrement(&self->refs);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Fake_AddRef(IDataObject *This)
{
    FakeDataObject *self = (FakeDataObject *)This;

    return (ULONG)InterlockedIncrement(&self->refs);
}

static ULONG STDMETHODCALLTYPE Fake_Release(IDataObject *This)
{
    FakeDataObject *self = (FakeDataObject *)This;
    LONG refs = InterlockedDecrement(&self->refs);

    if (refs == 0) {
        UINT index;
        for (index = 0; index < self->count; ++index)
            (void)HeapFree(GetProcessHeap(), 0, self->paths[index]);
        if (self->paths != 0)
            (void)HeapFree(GetProcessHeap(), 0, self->paths);
        (void)HeapFree(GetProcessHeap(), 0, self);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE Fake_GetData(IDataObject *This,
                                              FORMATETC *format,
                                              STGMEDIUM *medium)
{
    FakeDataObject *self = (FakeDataObject *)This;
    SIZE_T characters = 1;
    SIZE_T bytes;
    HGLOBAL memory;
    DROPFILES *drop;
    wchar_t *cursor;
    UINT index;

    if (format == 0 || medium == 0)
        return E_INVALIDARG;
    if (format->cfFormat != CF_HDROP ||
        (format->tymed & TYMED_HGLOBAL) == 0) {
        return DV_E_FORMATETC;
    }

    for (index = 0; index < self->count; ++index)
        characters += wcslen(self->paths[index]) + 1;
    if (characters > (SIZE_MAX - sizeof(DROPFILES)) / sizeof(wchar_t))
        return E_OUTOFMEMORY;

    bytes = sizeof(DROPFILES) + characters * sizeof(wchar_t);
    memory = GlobalAlloc(GHND, bytes);
    if (memory == 0)
        return E_OUTOFMEMORY;

    drop = (DROPFILES *)GlobalLock(memory);
    if (drop == 0) {
        (void)GlobalFree(memory);
        return E_OUTOFMEMORY;
    }

    memset(drop, 0, sizeof(*drop));
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    cursor = (wchar_t *)((BYTE *)drop + sizeof(DROPFILES));
    for (index = 0; index < self->count; ++index) {
        size_t length = wcslen(self->paths[index]);
        memcpy(cursor, self->paths[index],
               (length + 1) * sizeof(wchar_t));
        cursor += length + 1;
    }
    *cursor = L'\0';
    (void)GlobalUnlock(memory);

    memset(medium, 0, sizeof(*medium));
    medium->tymed = TYMED_HGLOBAL;
    medium->hGlobal = memory;
    medium->pUnkForRelease = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Fake_GetDataHere(IDataObject *This,
                                                   FORMATETC *format,
                                                   STGMEDIUM *medium)
{
    (void)This;
    (void)format;
    (void)medium;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_QueryGetData(IDataObject *This,
                                                    FORMATETC *format)
{
    (void)This;

    if (format != 0 && format->cfFormat == CF_HDROP &&
        (format->tymed & TYMED_HGLOBAL) != 0) {
        return S_OK;
    }
    return DV_E_FORMATETC;
}

static HRESULT STDMETHODCALLTYPE Fake_GetCanonicalFormatEtc(
    IDataObject *This, FORMATETC *format_in, FORMATETC *format_out)
{
    (void)This;
    (void)format_in;
    (void)format_out;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_SetData(IDataObject *This,
                                              FORMATETC *format,
                                              STGMEDIUM *medium,
                                              BOOL release)
{
    (void)This;
    (void)format;
    (void)medium;
    (void)release;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_EnumFormatEtc(IDataObject *This,
                                                     DWORD direction,
                                                     IEnumFORMATETC **enumeration)
{
    (void)This;
    (void)direction;
    (void)enumeration;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_DAdvise(IDataObject *This,
                                               FORMATETC *format, DWORD flags,
                                               IAdviseSink *sink,
                                               DWORD *connection)
{
    (void)This;
    (void)format;
    (void)flags;
    (void)sink;
    (void)connection;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_DUnadvise(IDataObject *This,
                                                 DWORD connection)
{
    (void)This;
    (void)connection;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Fake_EnumDAdvise(IDataObject *This,
                                                   IEnumSTATDATA **enumeration)
{
    (void)This;
    (void)enumeration;
    return E_NOTIMPL;
}

static wchar_t *DuplicateStringW(const wchar_t *text)
{
    size_t length = wcslen(text);
    wchar_t *copy;

    if (length > (SIZE_MAX / sizeof(wchar_t)) - 1)
        return 0;
    copy = (wchar_t *)HeapAlloc(GetProcessHeap(), 0,
                                (length + 1) * sizeof(wchar_t));
    if (copy == 0)
        return 0;
    memcpy(copy, text, (length + 1) * sizeof(wchar_t));
    return copy;
}

static IDataObject *FakeCreate(const wchar_t *const *paths, UINT count)
{
    FakeDataObject *fake;
    UINT index;

    fake = (FakeDataObject *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                       sizeof(*fake));
    if (fake == 0)
        return 0;

    fake->lpVtbl = (IDataObjectVtbl *)&g_fake_vtbl;
    fake->refs = 1;
    fake->count = count;
    fake->paths = (wchar_t **)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                        count * sizeof(wchar_t *));
    if (fake->paths == 0) {
        (void)HeapFree(GetProcessHeap(), 0, fake);
        return 0;
    }

    for (index = 0; index < count; ++index) {
        fake->paths[index] = DuplicateStringW(paths[index]);
        if (fake->paths[index] == 0) {
            (void)Fake_Release((IDataObject *)fake);
            return 0;
        }
    }
    return (IDataObject *)fake;
}

static BOOL CALLBACK RejectPage(HPROPSHEETPAGE page, LPARAM lparam)
{
    (void)page;
    (void)lparam;
    return FALSE;
}

static void JoinPath(wchar_t *buffer, size_t capacity, const wchar_t *directory,
                     const wchar_t *name)
{
    if (FAILED(StringCchPrintfW(buffer, capacity, L"%s\\%s", directory, name)))
        buffer[0] = L'\0';
}

static void CheckResources(void)
{
    HMODULE module = g_module;

    ++g_checks;
    TEST_CHECK(module != 0, "could not locate the built DLL");
    if (module == 0)
        return;

    ++g_checks;
    TEST_CHECK(FindResourceW(module, MAKEINTRESOURCEW(IDD_SHA256_PAGE_EN),
                             RT_DIALOG) != 0,
               "English dialog resource is missing");
    ++g_checks;
    TEST_CHECK(FindResourceW(module, MAKEINTRESOURCEW(IDD_SHA256_PAGE_RU),
                             RT_DIALOG) != 0,
               "Russian dialog resource is missing");
    ++g_checks;
    TEST_CHECK(FindResourceExW(
                   module, RT_STRING,
                   MAKEINTRESOURCEW(IDS_STATUS_READY / 16 + 1),
                   MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US)) != 0,
               "English string table is missing");
    ++g_checks;
    TEST_CHECK(FindResourceExW(
                   module, RT_STRING,
                   MAKEINTRESOURCEW(IDS_STATUS_READY / 16 + 1),
                   MAKELANGID(LANG_RUSSIAN, SUBLANG_RUSSIAN_RUSSIA)) != 0,
               "Russian string table is missing");

    ++g_checks;
    TEST_CHECK(GetProcAddress(module, "DllGetClassObject") != 0,
               "DllGetClassObject export is missing");
    ++g_checks;
    TEST_CHECK(GetProcAddress(module, "DllCanUnloadNow") != 0,
               "DllCanUnloadNow export is missing");
    ++g_checks;
    TEST_CHECK(GetProcAddress(module, "DllRegisterServer") != 0,
               "DllRegisterServer export is missing");
    ++g_checks;
    TEST_CHECK(GetProcAddress(module, "DllUnregisterServer") != 0,
               "DllUnregisterServer export is missing");
}

int wmain(int argc, wchar_t **argv)
{
    wchar_t directory[MAX_PATH];
    wchar_t file1[1024];
    wchar_t file2[1024];
    wchar_t missing_path[1024];
    const wchar_t *single_path[1];
    const wchar_t *double_path[2];
    const wchar_t *folder_path[1];
    const wchar_t *missing_file[1];
    CLSID other_clsid = {
        0x11111111, 0x2222, 0x3333,
        {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    INITCOMMONCONTROLSEX common_controls;
    IClassFactory *factory = 0;
    IUnknown *unknown = 0;
    IUnknown *same = 0;
    IShellExtInit *extension = 0;
    IShellPropSheetExt *prop_sheet = 0;
    IDataObject *one_file = 0;
    IDataObject *two_files = 0;
    IDataObject *folder = 0;
    IDataObject *missing = 0;

    if (argc != 2) {
        fwprintf(stderr, L"Usage: test_com <path-to-sha256shell.dll>\n");
        return 1;
    }

    g_module = LoadLibraryW(argv[1]);
    ++g_checks;
    TEST_CHECK(g_module != 0, "could not load the built DLL");
    if (g_module == 0)
        return 1;

    g_get_class_object = (DllGetClassObjectProc)(void *)GetProcAddress(
        g_module, "DllGetClassObject");
    g_can_unload_now = (DllCanUnloadNowProc)(void *)GetProcAddress(
        g_module, "DllCanUnloadNow");
    ++g_checks;
    TEST_CHECK(g_get_class_object != 0 && g_can_unload_now != 0,
               "required exports are missing");
    if (g_get_class_object == 0 || g_can_unload_now == 0) {
        (void)FreeLibrary(g_module);
        return 1;
    }

    if (!TestCreateTempDirectory(directory, ARRAYSIZE(directory))) {
        fprintf(stderr, "FAIL: could not create a temporary directory\n");
        return 1;
    }

    JoinPath(file1, ARRAYSIZE(file1), directory, L"one.bin");
    JoinPath(file2, ARRAYSIZE(file2), directory, L"two.bin");
    JoinPath(missing_path, ARRAYSIZE(missing_path), directory, L"missing.bin");
    single_path[0] = file1;
    double_path[0] = file1;
    double_path[1] = file2;
    folder_path[0] = directory;
    missing_file[0] = missing_path;

    ++g_checks;
    TEST_CHECK(TestCreateByteFile(file1, 3, 'a'), "could not create test file");
    ++g_checks;
    TEST_CHECK(TestCreateByteFile(file2, 3, 'b'), "could not create test file");

    (void)CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    common_controls.dwSize = sizeof(common_controls);
    common_controls.dwICC = ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS;
    (void)InitCommonControlsEx(&common_controls);

    CheckResources();

    ++g_checks;
    TEST_CHECK(g_can_unload_now() == S_OK, "DLL is initially busy");
    ++g_checks;
    TEST_CHECK(g_get_class_object(0, &IID_IClassFactory, (void **)&factory) ==
                   E_INVALIDARG,
               "NULL CLSID was accepted");
    ++g_checks;
    TEST_CHECK(g_get_class_object(&other_clsid, &IID_IClassFactory,
                                 (void **)&factory) ==
                   CLASS_E_CLASSNOTAVAILABLE,
               "unknown CLSID was accepted");
    ++g_checks;
    TEST_CHECK(g_get_class_object(&CLSID_Sha256ShellExtension,
                                 &IID_IClassFactory,
                                 (void **)&factory) == S_OK,
               "DllGetClassObject failed");
    ++g_checks;
    TEST_CHECK(g_can_unload_now() == S_FALSE,
               "DLL unload was allowed while a factory exists");

    ++g_checks;
    TEST_CHECK(factory->lpVtbl->LockServer(factory, TRUE) == S_OK,
               "LockServer(TRUE) failed");
    ++g_checks;
    TEST_CHECK(g_can_unload_now() == S_FALSE,
               "DLL unload was allowed while locked");
    ++g_checks;
    TEST_CHECK(factory->lpVtbl->LockServer(factory, FALSE) == S_OK,
               "LockServer(FALSE) failed");

    ++g_checks;
    TEST_CHECK(factory->lpVtbl->CreateInstance(
                   factory, 0, &IID_IUnknown, (void **)&unknown) == S_OK,
               "CreateInstance failed");
    ++g_checks;
    TEST_CHECK(unknown != 0, "CreateInstance returned a NULL object");

    if (unknown != 0) {
        ++g_checks;
        TEST_CHECK(unknown->lpVtbl->QueryInterface(
                       unknown, &IID_IUnknown, (void **)&same) == S_OK &&
                       same == unknown,
                   "IUnknown identity differs");
        if (same != 0) {
            (void)same->lpVtbl->Release(same);
            same = 0;
        }

        ++g_checks;
        TEST_CHECK(unknown->lpVtbl->QueryInterface(
                       unknown, &IID_IShellExtInit,
                       (void **)&extension) == S_OK,
                   "IShellExtInit is not exposed");
        ++g_checks;
        TEST_CHECK(unknown->lpVtbl->QueryInterface(
                       unknown, &IID_IShellPropSheetExt,
                       (void **)&prop_sheet) == S_OK,
                   "IShellPropSheetExt is not exposed");
        ++g_checks;
        TEST_CHECK(unknown->lpVtbl->QueryInterface(
                       unknown, &other_clsid, (void **)&same) == E_NOINTERFACE,
                   "unknown interface was accepted");
    }

    one_file = FakeCreate(single_path, 1);
    two_files = FakeCreate(double_path, 2);
    folder = FakeCreate(folder_path, 1);
    missing = FakeCreate(missing_file, 1);
    ++g_checks;
    TEST_CHECK(one_file != 0 && two_files != 0 && folder != 0 &&
                   missing != 0,
               "could not create fake data objects");

    if (extension != 0) {
        ++g_checks;
        TEST_CHECK(extension->lpVtbl->Initialize(extension, 0, 0, 0) ==
                       E_INVALIDARG,
                   "NULL data object was accepted");
        if (one_file != 0) {
            ++g_checks;
            TEST_CHECK(extension->lpVtbl->Initialize(
                           extension, 0, one_file, 0) == S_OK,
                       "single regular file was rejected");
        }
        if (two_files != 0) {
            ++g_checks;
            TEST_CHECK(extension->lpVtbl->Initialize(
                           extension, 0, two_files, 0) == E_FAIL,
                       "multiple files were accepted");
        }
        if (folder != 0) {
            ++g_checks;
            TEST_CHECK(extension->lpVtbl->Initialize(
                           extension, 0, folder, 0) == E_FAIL,
                       "directory was accepted");
        }
        if (missing != 0) {
            ++g_checks;
            TEST_CHECK(extension->lpVtbl->Initialize(
                           extension, 0, missing, 0) == E_FAIL,
                       "missing file was accepted");
        }
    }

    if (prop_sheet != 0 && one_file != 0 && extension != 0) {
        ++g_checks;
        TEST_CHECK(extension->lpVtbl->Initialize(extension, 0, one_file, 0) ==
                       S_OK,
                   "could not restore the accepted file");
        ++g_checks;
        TEST_CHECK(prop_sheet->lpVtbl->AddPages(prop_sheet, RejectPage, 0) ==
                       E_FAIL,
                   "AddPages did not honor the rejection callback");
    }

    if (prop_sheet != 0)
        (void)prop_sheet->lpVtbl->Release(prop_sheet);
    if (extension != 0)
        (void)extension->lpVtbl->Release(extension);
    if (unknown != 0)
        (void)unknown->lpVtbl->Release(unknown);
    if (one_file != 0)
        (void)one_file->lpVtbl->Release(one_file);
    if (two_files != 0)
        (void)two_files->lpVtbl->Release(two_files);
    if (folder != 0)
        (void)folder->lpVtbl->Release(folder);
    if (missing != 0)
        (void)missing->lpVtbl->Release(missing);

    if (factory != 0) {
        ++g_checks;
        TEST_CHECK(factory->lpVtbl->Release(factory) == 0,
                   "factory reference count did not reach zero");
    }

    ++g_checks;
    TEST_CHECK(g_can_unload_now() == S_OK,
               "DLL is still busy after releasing all objects");

    (void)FreeLibrary(g_module);
    (void)CoUninitialize();
    TestDeleteTree(directory);

    TestPrintSummary("COM server", g_checks);
    return g_test_failures == 0 ? 0 : 1;
}
