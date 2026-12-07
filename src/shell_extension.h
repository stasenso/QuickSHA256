#ifndef SHELL_EXTENSION_H
#define SHELL_EXTENSION_H

#include <windows.h>
#include <shlobj.h>

typedef struct ShellExtension ShellExtension;

HRESULT ShellExtensionCreate(IUnknown *outer, REFIID riid, void **ppv);
void ShellExtensionAddRef(ShellExtension *extension);
void ShellExtensionRelease(ShellExtension *extension);
const wchar_t *ShellExtensionGetFilePath(const ShellExtension *extension);
void ShellExtensionMarkPageInitialized(ShellExtension *extension);

#endif
