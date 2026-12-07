#ifndef CLASS_FACTORY_H
#define CLASS_FACTORY_H

#include <windows.h>

HRESULT ClassFactoryCreate(REFCLSID clsid, REFIID riid, void **ppv);

#endif
