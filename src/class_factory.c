#include "class_factory.h"

#include <string.h>

#include "guids.h"
#include "module_state.h"
#include "shell_extension.h"

typedef struct ClassFactory {
    IClassFactoryVtbl *lpVtbl;
    volatile LONG refs;
    CLSID clsid;
} ClassFactory;

static HRESULT STDMETHODCALLTYPE ClassFactory_QueryInterface(
    IClassFactory *This, REFIID riid, void **ppv);
static ULONG STDMETHODCALLTYPE ClassFactory_AddRef(IClassFactory *This);
static ULONG STDMETHODCALLTYPE ClassFactory_Release(IClassFactory *This);
static HRESULT STDMETHODCALLTYPE ClassFactory_CreateInstance(
    IClassFactory *This, IUnknown *outer, REFIID riid, void **ppv);
static HRESULT STDMETHODCALLTYPE ClassFactory_LockServer(
    IClassFactory *This, BOOL lock);

static const IClassFactoryVtbl g_class_factory_vtbl = {
    ClassFactory_QueryInterface,
    ClassFactory_AddRef,
    ClassFactory_Release,
    ClassFactory_CreateInstance,
    ClassFactory_LockServer
};

static HRESULT STDMETHODCALLTYPE ClassFactory_QueryInterface(
    IClassFactory *This, REFIID riid, void **ppv)
{
    ClassFactory *self = (ClassFactory *)This;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IClassFactory)) {
        *ppv = self;
        (void)InterlockedIncrement(&self->refs);
        return S_OK;
    }

    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ClassFactory_AddRef(IClassFactory *This)
{
    ClassFactory *self = (ClassFactory *)This;

    return (ULONG)InterlockedIncrement(&self->refs);
}

static ULONG STDMETHODCALLTYPE ClassFactory_Release(IClassFactory *This)
{
    ClassFactory *self = (ClassFactory *)This;
    LONG refs = InterlockedDecrement(&self->refs);

    if (refs == 0) {
        (void)InterlockedDecrement(&g_object_count);
        (void)HeapFree(GetProcessHeap(), 0, self);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE ClassFactory_CreateInstance(
    IClassFactory *This, IUnknown *outer, REFIID riid, void **ppv)
{
    ClassFactory *self = (ClassFactory *)This;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (outer != 0)
        return CLASS_E_NOAGGREGATION;

    if (!IsEqualCLSID(&self->clsid, &CLSID_Sha256ShellExtension))
        return CLASS_E_CLASSNOTAVAILABLE;

    return ShellExtensionCreate(0, riid, ppv);
}

static HRESULT STDMETHODCALLTYPE ClassFactory_LockServer(
    IClassFactory *This, BOOL lock)
{
    (void)This;

    if (lock)
        (void)InterlockedIncrement(&g_object_count);
    else
        (void)InterlockedDecrement(&g_object_count);
    return S_OK;
}

HRESULT ClassFactoryCreate(REFCLSID clsid, REFIID riid, void **ppv)
{
    ClassFactory *factory;
    HRESULT result;

    if (ppv == 0)
        return E_POINTER;
    *ppv = 0;

    if (clsid == 0 || riid == 0)
        return E_INVALIDARG;

    factory = (ClassFactory *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                        sizeof(*factory));
    if (factory == 0)
        return E_OUTOFMEMORY;

    factory->lpVtbl = (IClassFactoryVtbl *)&g_class_factory_vtbl;
    factory->refs = 1;
    memcpy(&factory->clsid, clsid, sizeof(factory->clsid));

    (void)InterlockedIncrement(&g_object_count);
    result = ClassFactory_QueryInterface((IClassFactory *)factory, riid, ppv);
    (void)ClassFactory_Release((IClassFactory *)factory);
    return result;
}
