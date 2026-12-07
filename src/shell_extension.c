#include "shell_extension.h"

#include <commctrl.h>
#include <shellapi.h>

#include <string.h>
#include <stddef.h>

#include "module_state.h"
#include "path_util.h"
#include "property_page.h"
#include "resource.h"

struct ShellExtension {
    IShellExtInitVtbl *lpVtbl;
    volatile LONG refs;
    IShellPropSheetExt prop_sheet;
    wchar_t *file_path;
    BOOL page_initialized;
};

static HRESULT STDMETHODCALLTYPE ShellExtInit_QueryInterface(
    IShellExtInit *This, REFIID riid, void **ppv);
static ULONG STDMETHODCALLTYPE ShellExtInit_AddRef(IShellExtInit *This);
static ULONG STDMETHODCALLTYPE ShellExtInit_Release(IShellExtInit *This);
static HRESULT STDMETHODCALLTYPE ShellExtInit_Initialize(
    IShellExtInit *This, PCIDLIST_ABSOLUTE folder, IDataObject *data_object,
    HKEY prog_id);

static HRESULT STDMETHODCALLTYPE ShellPropSheet_QueryInterface(
    IShellPropSheetExt *This, REFIID riid, void **ppv);
static ULONG STDMETHODCALLTYPE ShellPropSheet_AddRef(IShellPropSheetExt *This);
static ULONG STDMETHODCALLTYPE ShellPropSheet_Release(IShellPropSheetExt *This);
static HRESULT STDMETHODCALLTYPE ShellPropSheet_AddPages(
    IShellPropSheetExt *This, LPFNADDPROPSHEETPAGE add_page, LPARAM lparam);
static HRESULT STDMETHODCALLTYPE ShellPropSheet_ReplacePage(
    IShellPropSheetExt *This, UINT page_id, LPFNADDPROPSHEETPAGE replace_with,
    LPARAM lparam);

static const IShellExtInitVtbl g_shell_ext_init_vtbl = {
    ShellExtInit_QueryInterface,
    ShellExtInit_AddRef,
    ShellExtInit_Release,
    ShellExtInit_Initialize
};

static const IShellPropSheetExtVtbl g_shell_prop_sheet_vtbl = {
    ShellPropSheet_QueryInterface,
    ShellPropSheet_AddRef,
    ShellPropSheet_Release,
    ShellPropSheet_AddPages,
    ShellPropSheet_ReplacePage
};

static IShellPropSheetExt *ToPropSheet(ShellExtension *extension)
{
    return &extension->prop_sheet;
}

static ShellExtension *FromPropSheet(IShellPropSheetExt *This)
{
    return CONTAINING_RECORD(This, ShellExtension, prop_sheet);
}

static int PageDialogId(void)
{
    LANGID language = GetUserDefaultUILanguage();

    if (PRIMARYLANGID(language) == LANG_RUSSIAN)
        return IDD_SHA256_PAGE_RU;
    return IDD_SHA256_PAGE_EN;
}

static HRESULT STDMETHODCALLTYPE ShellExtInit_QueryInterface(
    IShellExtInit *This, REFIID riid, void **ppv)
{
    ShellExtension *self = (ShellExtension *)This;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IShellExtInit)) {
        *ppv = self;
    } else if (IsEqualIID(riid, &IID_IShellPropSheetExt)) {
        *ppv = ToPropSheet(self);
    } else {
        return E_NOINTERFACE;
    }

    (void)InterlockedIncrement(&self->refs);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE ShellExtInit_AddRef(IShellExtInit *This)
{
    ShellExtension *self = (ShellExtension *)This;

    return (ULONG)InterlockedIncrement(&self->refs);
}

static ULONG STDMETHODCALLTYPE ShellExtInit_Release(IShellExtInit *This)
{
    ShellExtension *self = (ShellExtension *)This;
    LONG refs = InterlockedDecrement(&self->refs);

    if (refs == 0) {
        if (self->file_path != 0)
            (void)HeapFree(GetProcessHeap(), 0, self->file_path);
        (void)InterlockedDecrement(&g_object_count);
        (void)HeapFree(GetProcessHeap(), 0, self);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE ShellExtInit_Initialize(
    IShellExtInit *This, PCIDLIST_ABSOLUTE folder, IDataObject *data_object,
    HKEY prog_id)
{
    ShellExtension *self = (ShellExtension *)This;
    FORMATETC format;
    STGMEDIUM medium;
    HDROP drop;
    UINT count;
    UINT length;
    wchar_t *path;
    HRESULT result;

    (void)folder;
    (void)prog_id;

    if (data_object == 0)
        return E_INVALIDARG;

    memset(&format, 0, sizeof(format));
    format.cfFormat = (CLIPFORMAT)CF_HDROP;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;

    memset(&medium, 0, sizeof(medium));
    result = data_object->lpVtbl->GetData(data_object, &format, &medium);
    if (FAILED(result))
        return E_FAIL;
    if (medium.tymed != TYMED_HGLOBAL || medium.hGlobal == 0) {
        ReleaseStgMedium(&medium);
        return E_FAIL;
    }

    drop = (HDROP)GlobalLock(medium.hGlobal);
    if (drop == 0) {
        ReleaseStgMedium(&medium);
        return E_OUTOFMEMORY;
    }

    count = DragQueryFileW(drop, 0xFFFFFFFFu, 0, 0);
    if (count != 1) {
        (void)GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        return E_FAIL;
    }

    length = DragQueryFileW(drop, 0, 0, 0);
    if (length == 0) {
        (void)GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        return E_FAIL;
    }

    path = (wchar_t *)HeapAlloc(GetProcessHeap(), 0,
                                ((size_t)length + 1) * sizeof(wchar_t));
    if (path == 0) {
        (void)GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        return E_OUTOFMEMORY;
    }

    if (DragQueryFileW(drop, 0, path, length + 1) != length) {
        (void)GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        (void)HeapFree(GetProcessHeap(), 0, path);
        return E_FAIL;
    }

    (void)GlobalUnlock(medium.hGlobal);
    ReleaseStgMedium(&medium);

    /* Directories, drives and virtual objects must not expose the page. */
    if (!PathIsRegularFileW(path)) {
        (void)HeapFree(GetProcessHeap(), 0, path);
        return E_FAIL;
    }

    if (self->file_path != 0)
        (void)HeapFree(GetProcessHeap(), 0, self->file_path);
    self->file_path = path;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ShellPropSheet_QueryInterface(
    IShellPropSheetExt *This, REFIID riid, void **ppv)
{
    return ShellExtInit_QueryInterface((IShellExtInit *)FromPropSheet(This),
                                       riid, ppv);
}

static ULONG STDMETHODCALLTYPE ShellPropSheet_AddRef(IShellPropSheetExt *This)
{
    return ShellExtInit_AddRef((IShellExtInit *)FromPropSheet(This));
}

static ULONG STDMETHODCALLTYPE ShellPropSheet_Release(IShellPropSheetExt *This)
{
    return ShellExtInit_Release((IShellExtInit *)FromPropSheet(This));
}

static HRESULT STDMETHODCALLTYPE ShellPropSheet_AddPages(
    IShellPropSheetExt *This, LPFNADDPROPSHEETPAGE add_page, LPARAM lparam)
{
    ShellExtension *self = FromPropSheet(This);
    PROPSHEETPAGEW page_info;
    HPROPSHEETPAGE page;

    if (self->file_path == 0 || add_page == 0)
        return E_INVALIDARG;

    memset(&page_info, 0, sizeof(page_info));
    page_info.dwSize = sizeof(page_info);
    page_info.dwFlags = PSP_USETITLE;
    page_info.hInstance = g_hInstance;
    page_info.pszTemplate = MAKEINTRESOURCEW(PageDialogId());
    page_info.pszTitle = L"SHA-256";
    page_info.pfnDlgProc = PropertyPageProc;
    page_info.lParam = (LPARAM)self;

    ShellExtensionAddRef(self);
    page = CreatePropertySheetPageW(&page_info);
    if (page == 0) {
        ShellExtensionRelease(self);
        return E_OUTOFMEMORY;
    }

    if (!add_page(page, lparam)) {
        DestroyPropertySheetPage(page);
        if (!self->page_initialized)
            ShellExtensionRelease(self);
        return E_FAIL;
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ShellPropSheet_ReplacePage(
    IShellPropSheetExt *This, UINT page_id, LPFNADDPROPSHEETPAGE replace_with,
    LPARAM lparam)
{
    (void)This;
    (void)page_id;
    (void)replace_with;
    (void)lparam;
    return E_NOTIMPL;
}

HRESULT ShellExtensionCreate(IUnknown *outer, REFIID riid, void **ppv)
{
    ShellExtension *self;
    HRESULT result;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (outer != 0)
        return CLASS_E_NOAGGREGATION;

    self = (ShellExtension *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                       sizeof(*self));
    if (self == 0)
        return E_OUTOFMEMORY;

    self->lpVtbl = (IShellExtInitVtbl *)&g_shell_ext_init_vtbl;
    self->refs = 1;
    self->prop_sheet.lpVtbl =
        (IShellPropSheetExtVtbl *)&g_shell_prop_sheet_vtbl;

    (void)InterlockedIncrement(&g_object_count);
    result = ShellExtInit_QueryInterface((IShellExtInit *)self, riid, ppv);
    (void)ShellExtInit_Release((IShellExtInit *)self);
    return result;
}

void ShellExtensionAddRef(ShellExtension *extension)
{
    if (extension != 0)
        (void)InterlockedIncrement(&extension->refs);
}

void ShellExtensionRelease(ShellExtension *extension)
{
    if (extension != 0)
        (void)ShellExtInit_Release((IShellExtInit *)extension);
}

const wchar_t *ShellExtensionGetFilePath(const ShellExtension *extension)
{
    return extension != 0 ? extension->file_path : 0;
}

void ShellExtensionMarkPageInitialized(ShellExtension *extension)
{
    if (extension != 0)
        extension->page_initialized = TRUE;
}
