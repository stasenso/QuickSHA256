#include "module_state.h"

#include <strsafe.h>

#include "class_factory.h"
#include "guids.h"
#include "hash_worker.h"

#define SHELL_EXTENSION_NAME L"SHA-256 Shell Extension"
#define APPROVED_KEY \
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved"

HINSTANCE g_hInstance = 0;
volatile LONG g_object_count = 0;

static HRESULT WriteRegistryString(HKEY root, const wchar_t *subkey,
                                   const wchar_t *name, const wchar_t *value)
{
    HKEY key = 0;
    LSTATUS status;
    size_t length;
    DWORD bytes;

    length = wcslen(value);
    if (length > (0xFFFFFFFFu / sizeof(wchar_t)) - 1u)
        return E_INVALIDARG;
    bytes = (DWORD)((length + 1) * sizeof(wchar_t));

    status = RegCreateKeyExW(root, subkey, 0, 0, 0,
                             KEY_WRITE | KEY_WOW64_64KEY, 0, &key, 0);
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(status);

    status = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, bytes);
    (void)RegCloseKey(key);
    return HRESULT_FROM_WIN32(status);
}

static HRESULT DeleteRegistryTree(HKEY root, const wchar_t *subkey)
{
    LSTATUS status = RegDeleteTreeW(root, subkey);

    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND ||
        status == ERROR_PATH_NOT_FOUND) {
        return S_OK;
    }
    return HRESULT_FROM_WIN32(status);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;

    if (reason == DLL_PROCESS_ATTACH) {
        g_hInstance = instance;
        (void)DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **ppv)
{
    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (clsid == 0 || riid == 0)
        return E_INVALIDARG;

    if (!IsEqualCLSID(clsid, &CLSID_Sha256ShellExtension))
        return CLASS_E_CLASSNOTAVAILABLE;

    return ClassFactoryCreate(clsid, riid, ppv);
}

STDAPI DllCanUnloadNow(void)
{
    LONG objects = InterlockedCompareExchange(&g_object_count, 0, 0);

    if (objects == 0 && HashWorkerCount() == 0)
        return S_OK;
    return S_FALSE;
}

STDAPI DllRegisterServer(void)
{
    wchar_t module_path[32768];
    wchar_t clsid_key[256];
    wchar_t inproc_key[256];
    wchar_t handler_key[512];
    DWORD length;
    HRESULT result;

    length = GetModuleFileNameW(g_hInstance, module_path,
                                (DWORD)ARRAYSIZE(module_path));
    if (length == 0)
        return HRESULT_FROM_WIN32(GetLastError());
    if (length >= ARRAYSIZE(module_path))
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    if (FAILED(StringCchPrintfW(clsid_key, ARRAYSIZE(clsid_key),
                                L"Software\\Classes\\CLSID\\%s",
                                CLSID_Sha256ShellExtensionString))) {
        return E_FAIL;
    }
    if (FAILED(StringCchPrintfW(inproc_key, ARRAYSIZE(inproc_key),
                                L"%s\\InprocServer32", clsid_key))) {
        return E_FAIL;
    }
    if (FAILED(StringCchPrintfW(
            handler_key, ARRAYSIZE(handler_key),
            L"Software\\Classes\\*\\shellex\\PropertySheetHandlers\\%s",
            CLSID_Sha256ShellExtensionString))) {
        return E_FAIL;
    }

    result = WriteRegistryString(HKEY_LOCAL_MACHINE, clsid_key, 0,
                                 SHELL_EXTENSION_NAME);
    if (FAILED(result))
        return result;

    result = WriteRegistryString(HKEY_LOCAL_MACHINE, inproc_key, 0,
                                 module_path);
    if (FAILED(result))
        return result;

    result = WriteRegistryString(HKEY_LOCAL_MACHINE, inproc_key,
                                 L"ThreadingModel", L"Apartment");
    if (FAILED(result))
        return result;

    result = WriteRegistryString(HKEY_LOCAL_MACHINE, handler_key, 0,
                                 CLSID_Sha256ShellExtensionString);
    if (FAILED(result))
        return result;

    return WriteRegistryString(HKEY_LOCAL_MACHINE, APPROVED_KEY,
                               CLSID_Sha256ShellExtensionString,
                               SHELL_EXTENSION_NAME);
}

STDAPI DllUnregisterServer(void)
{
    wchar_t clsid_key[256];
    wchar_t handler_key[512];
    HKEY approved = 0;
    LSTATUS status;
    HRESULT result;

    if (FAILED(StringCchPrintfW(clsid_key, ARRAYSIZE(clsid_key),
                                L"Software\\Classes\\CLSID\\%s",
                                CLSID_Sha256ShellExtensionString))) {
        return E_FAIL;
    }
    if (FAILED(StringCchPrintfW(
            handler_key, ARRAYSIZE(handler_key),
            L"Software\\Classes\\*\\shellex\\PropertySheetHandlers\\%s",
            CLSID_Sha256ShellExtensionString))) {
        return E_FAIL;
    }

    result = DeleteRegistryTree(HKEY_LOCAL_MACHINE, clsid_key);
    if (FAILED(result))
        return result;

    result = DeleteRegistryTree(HKEY_LOCAL_MACHINE, handler_key);
    if (FAILED(result))
        return result;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPROVED_KEY, 0,
                           KEY_SET_VALUE | KEY_WOW64_64KEY, &approved);
    if (status == ERROR_SUCCESS) {
        status = RegDeleteValueW(approved,
                                 CLSID_Sha256ShellExtensionString);
        (void)RegCloseKey(approved);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(status);
    } else if (status != ERROR_FILE_NOT_FOUND &&
               status != ERROR_PATH_NOT_FOUND) {
        return HRESULT_FROM_WIN32(status);
    }

    return S_OK;
}
