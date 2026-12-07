#include <windows.h>
#include <msi.h>
#include <strsafe.h>

/* Must stay in sync with CLSID_Sha256ShellExtensionString in guids.c and the
 * registry values declared in installer/product.wxs. */
#define SHELL_EXTENSION_CLSID L"{8D3C8759-014A-44A3-AC2B-CF1ECB71599B}"
#define APPROVED_KEY \
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved"

static LSTATUS DeleteTree(const wchar_t *subkey)
{
    LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, subkey);

    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND ||
        status == ERROR_PATH_NOT_FOUND) {
        return ERROR_SUCCESS;
    }
    return status;
}

/* Deferred, non-impersonated MSI custom action. It deletes the same shell
 * registration entries that DllUnregisterServer removes, so an uninstall
 * leaves no "SHA-256" property page behind even when the keys were created
 * by an earlier revision or by regsvr32. */
UINT __stdcall CleanupShellRegistration(MSIHANDLE hInstall)
{
    wchar_t clsid_key[96];
    wchar_t handler_key[128];
    HKEY approved = 0;
    LSTATUS status;

    (void)hInstall;

    if (FAILED(StringCchPrintfW(clsid_key, ARRAYSIZE(clsid_key),
                                L"Software\\Classes\\CLSID\\%s",
                                SHELL_EXTENSION_CLSID))) {
        return ERROR_INSTALL_FAILURE;
    }
    if (FAILED(StringCchPrintfW(
            handler_key, ARRAYSIZE(handler_key),
            L"Software\\Classes\\*\\shellex\\PropertySheetHandlers\\%s",
            SHELL_EXTENSION_CLSID))) {
        return ERROR_INSTALL_FAILURE;
    }

    if (DeleteTree(clsid_key) != ERROR_SUCCESS)
        return ERROR_INSTALL_FAILURE;
    if (DeleteTree(handler_key) != ERROR_SUCCESS)
        return ERROR_INSTALL_FAILURE;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPROVED_KEY, 0,
                           KEY_SET_VALUE | KEY_WOW64_64KEY, &approved);
    if (status == ERROR_SUCCESS) {
        status = RegDeleteValueW(approved, SHELL_EXTENSION_CLSID);
        (void)RegCloseKey(approved);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
            return ERROR_INSTALL_FAILURE;
    } else if (status != ERROR_FILE_NOT_FOUND &&
               status != ERROR_PATH_NOT_FOUND) {
        return ERROR_INSTALL_FAILURE;
    }

    return ERROR_SUCCESS;
}
