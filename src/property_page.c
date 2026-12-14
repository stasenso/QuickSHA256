#include "property_page.h"

#include <commctrl.h>
#include <prsht.h>
#include <strsafe.h>
#include <uxtheme.h>

#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <stddef.h>

#include "clipboard.h"
#include "hash_worker.h"
#include "module_state.h"
#include "resource.h"
#include "sha256_adapter.h"
#include "shell_extension.h"

#define HASH_STATE_MESSAGE (WM_APP + 1)
#define PAGE_CONTEXT_PROPERTY L"QuickSHA256.PageContext"

#define COLOR_RESULT_MATCH RGB(0, 128, 0)
#define COLOR_RESULT_MISMATCH RGB(192, 0, 0)
#define COLOR_RESULT_WARNING RGB(180, 95, 0)
#define COLOR_ERROR RGB(192, 0, 0)

typedef struct PageContext {
    ShellExtension *extension;
    HashJob *job;
    BOOL activated;
    BOOL job_finished;
    BOOL has_digest;
    HashRunStatus last_status;
    wchar_t digest_hex[HASH_DIGEST_HEX_SIZE];
    COLORREF result_color;
    COLORREF status_color;
    HFONT digest_font;
} PageContext;

typedef UINT(WINAPI *GetDpiForWindowProc)(HWND);

static PageContext *GetPageContext(HWND dialog)
{
    return (PageContext *)GetPropW(dialog, PAGE_CONTEXT_PROPERTY);
}

static LANGID CurrentUiLanguage(void)
{
    LANGID language = GetUserDefaultUILanguage();

    if (PRIMARYLANGID(language) == LANG_RUSSIAN)
        return MAKELANGID(LANG_RUSSIAN, SUBLANG_RUSSIAN_RUSSIA);
    return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
}

static UINT LoadLocalizedString(UINT id, wchar_t *buffer, UINT capacity)
{
    LANGID language;
    UINT block;
    UINT index;
    HRSRC resource;
    HGLOBAL global;
    const BYTE *data;
    DWORD size;
    DWORD offset;
    UINT entry;

    if (buffer == 0 || capacity == 0)
        return 0;
    buffer[0] = L'\0';

    language = CurrentUiLanguage();
    block = id / 16u + 1u;
    index = id % 16u;

    resource = FindResourceExW(g_hInstance, RT_STRING,
                               MAKEINTRESOURCEW(block), language);
    if (resource == 0) {
        resource = FindResourceExW(
            g_hInstance, RT_STRING, MAKEINTRESOURCEW(block),
            MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
    }
    if (resource == 0)
        return 0;

    global = LoadResource(g_hInstance, resource);
    if (global == 0)
        return 0;

    data = (const BYTE *)LockResource(global);
    size = SizeofResource(g_hInstance, resource);
    if (data == 0 || size < 2)
        return 0;

    offset = 0;
    for (entry = 0; entry < 16; ++entry) {
        WORD length;
        DWORD bytes;

        if (offset + 2u > size)
            return 0;
        length = *(const WORD *)(data + offset);
        offset += 2u;
        bytes = (DWORD)length * 2u;
        if (offset + bytes > size)
            return 0;

        if (entry == index) {
            UINT copy = length;
            if (copy >= capacity)
                copy = capacity - 1u;
            if (copy != 0)
                memcpy(buffer, data + offset, (size_t)copy * sizeof(wchar_t));
            buffer[copy] = L'\0';
            return copy;
        }
        offset += bytes;
    }

    return 0;
}

static void SetLocalizedText(HWND dialog, int control, UINT string_id)
{
    wchar_t text[512];

    if (LoadLocalizedString(string_id, text, ARRAYSIZE(text)) == 0)
        text[0] = L'\0';
    (void)SetDlgItemTextW(dialog, control, text);
}

static void FormatLocalizedText(HWND dialog, int control, UINT string_id,
                                DWORD code)
{
    wchar_t format[256];
    wchar_t text[512];

    if (LoadLocalizedString(string_id, format, ARRAYSIZE(format)) == 0)
        format[0] = L'\0';
    if (FAILED(StringCchPrintfW(text, ARRAYSIZE(text), format,
                                (unsigned long)code))) {
        text[0] = L'\0';
    }
    (void)SetDlgItemTextW(dialog, control, text);
}

static void FormatSpeed(double bytes_per_second, wchar_t *buffer,
                        size_t capacity)
{
    if (bytes_per_second >= 1024.0 * 1024.0 * 1024.0) {
        (void)StringCchPrintfW(buffer, capacity, L"%.1f GB/s",
                               bytes_per_second / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes_per_second >= 1024.0 * 1024.0) {
        (void)StringCchPrintfW(buffer, capacity, L"%.1f MB/s",
                               bytes_per_second / (1024.0 * 1024.0));
    } else if (bytes_per_second >= 1024.0) {
        (void)StringCchPrintfW(buffer, capacity, L"%.1f KB/s",
                               bytes_per_second / 1024.0);
    } else {
        (void)StringCchPrintfW(buffer, capacity, L"%llu B/s",
                               (unsigned long long)bytes_per_second);
    }
}

static unsigned PercentOf(uint64_t processed, uint64_t total, BOOL finished,
                          HashRunStatus status)
{
    double percent;

    if (total == 0) {
        if (!finished)
            return 0u;
        if (status == HASH_RUN_OK || status == HASH_RUN_FILE_CHANGED)
            return 100u;
        return 0u;
    }
    if (processed >= total)
        return 100u;

    percent = ((double)processed * 100.0) / (double)total;
    if (percent <= 0.0)
        return 0u;
    if (percent >= 100.0)
        return 100u;
    return (unsigned)percent;
}

static UINT WindowDpi(HWND window)
{
    static GetDpiForWindowProc get_dpi = 0;
    static BOOL resolved = FALSE;
    UINT dpi = 0;

    if (!resolved) {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 != 0) {
            get_dpi = (GetDpiForWindowProc)(void *)GetProcAddress(
                user32, "GetDpiForWindow");
        }
        resolved = TRUE;
    }

    if (get_dpi != 0)
        dpi = get_dpi(window);
    if (dpi == 0) {
        HDC dc = GetDC(window);
        if (dc != 0) {
            dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSY);
            (void)ReleaseDC(window, dc);
        }
    }
    return dpi != 0 ? dpi : 96u;
}

static HFONT CreateDigestFont(HWND dialog)
{
    UINT dpi = WindowDpi(dialog);
    int height = -MulDiv(9, (int)dpi, 72);

    return CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       FIXED_PITCH | FF_MODERN, L"Consolas");
}

static void ApplyDigestFont(HWND dialog, PageContext *context)
{
    HWND digest = GetDlgItem(dialog, IDC_DIGEST_EDIT);
    HWND reference = GetDlgItem(dialog, IDC_REFERENCE_EDIT);

    if (context->digest_font == 0)
        return;
    if (digest != 0)
        SendMessageW(digest, WM_SETFONT, (WPARAM)context->digest_font, TRUE);
    if (reference != 0)
        SendMessageW(reference, WM_SETFONT, (WPARAM)context->digest_font, TRUE);
}

static void SetStatus(HWND dialog, PageContext *context, UINT string_id,
                      COLORREF color)
{
    SetLocalizedText(dialog, IDC_STATUS_TEXT, string_id);
    context->status_color = color;
    InvalidateRect(GetDlgItem(dialog, IDC_STATUS_TEXT), 0, TRUE);
}

static void SetStatusFormat(HWND dialog, PageContext *context, UINT string_id,
                            DWORD code)
{
    FormatLocalizedText(dialog, IDC_STATUS_TEXT, string_id, code);
    context->status_color = COLOR_ERROR;
    InvalidateRect(GetDlgItem(dialog, IDC_STATUS_TEXT), 0, TRUE);
}

static void SetResult(HWND dialog, PageContext *context, UINT string_id,
                      COLORREF color)
{
    SetLocalizedText(dialog, IDC_RESULT_TEXT, string_id);
    context->result_color = color;
    InvalidateRect(GetDlgItem(dialog, IDC_RESULT_TEXT), 0, TRUE);
}

static void UpdateComparison(HWND dialog, PageContext *context)
{
    wchar_t raw[256];
    wchar_t reference[HASH_DIGEST_HEX_SIZE];
    int length;
    int start;
    int end;
    size_t count;
    COLORREF default_color = GetSysColor(COLOR_WINDOWTEXT);

    length = GetWindowTextW(GetDlgItem(dialog, IDC_REFERENCE_EDIT), raw,
                            ARRAYSIZE(raw));
    if (length < 0)
        length = 0;

    start = 0;
    end = length;
    while (start < end && iswspace(raw[start]))
        ++start;
    while (end > start && iswspace(raw[end - 1]))
        --end;
    count = (size_t)(end - start);

    if (count == 0) {
        SetResult(dialog, context, IDS_RESULT_NONE, default_color);
        return;
    }

    if (count != HASH_DIGEST_HEX_SIZE - 1u) {
        SetResult(dialog, context, IDS_RESULT_INVALID, COLOR_RESULT_WARNING);
        return;
    }

    memcpy(reference, raw + start,
           (HASH_DIGEST_HEX_SIZE - 1u) * sizeof(wchar_t));
    reference[HASH_DIGEST_HEX_SIZE - 1u] = L'\0';

    if (!Sha256AdapterIsValidHex(reference)) {
        SetResult(dialog, context, IDS_RESULT_INVALID, COLOR_RESULT_WARNING);
        return;
    }

    if (!context->has_digest ||
        context->last_status == HASH_RUN_RUNNING) {
        SetResult(dialog, context, IDS_RESULT_WAITING, default_color);
        return;
    }

    if (context->last_status == HASH_RUN_FILE_CHANGED) {
        SetResult(dialog, context, IDS_RESULT_UNRELIABLE,
                  COLOR_RESULT_WARNING);
        return;
    }

    if (context->last_status != HASH_RUN_OK) {
        SetResult(dialog, context, IDS_RESULT_NONE, default_color);
        return;
    }

    if (Sha256AdapterHexEquals(context->digest_hex, reference)) {
        SetResult(dialog, context, IDS_RESULT_MATCH, COLOR_RESULT_MATCH);
    } else {
        SetResult(dialog, context, IDS_RESULT_MISMATCH, COLOR_RESULT_MISMATCH);
    }
}

static void RenderSnapshot(HWND dialog, PageContext *context)
{
    HashJobSnapshot snapshot;
    wchar_t buffer[128];
    unsigned percent;

    if (context->job == 0)
        return;

    HashJobGetSnapshot(context->job, &snapshot);

    percent = PercentOf(snapshot.bytes_processed, snapshot.file_size,
                        snapshot.finished, snapshot.status);
    SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETPOS,
                        (WPARAM)(percent * 10u), 0);
    if (SUCCEEDED(StringCchPrintfW(buffer, ARRAYSIZE(buffer), L"%u%%",
                                   percent))) {
        (void)SetDlgItemTextW(dialog, IDC_PERCENT_TEXT, buffer);
    }
    FormatSpeed(snapshot.bytes_per_second, buffer, ARRAYSIZE(buffer));
    (void)SetDlgItemTextW(dialog, IDC_SPEED_TEXT, buffer);

    if (!snapshot.finished) {
        context->last_status = HASH_RUN_RUNNING;
        if (snapshot.started) {
            SetStatus(dialog, context, IDS_STATUS_CALCULATING,
                      GetSysColor(COLOR_WINDOWTEXT));
        } else {
            SetStatus(dialog, context, IDS_STATUS_READY,
                      GetSysColor(COLOR_WINDOWTEXT));
        }
        EnableWindow(GetDlgItem(dialog, IDC_COPY_BUTTON), FALSE);
        EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), FALSE);
        EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), TRUE);
        UpdateComparison(dialog, context);
        return;
    }

    context->job_finished = TRUE;
    context->last_status = snapshot.status;

    if (snapshot.digest_hex[0] != L'\0') {
        if (SUCCEEDED(StringCchCopyW(context->digest_hex,
                                     ARRAYSIZE(context->digest_hex),
                                     snapshot.digest_hex))) {
            context->has_digest = TRUE;
            (void)SetDlgItemTextW(dialog, IDC_DIGEST_EDIT,
                                  context->digest_hex);
        }
    } else {
        context->has_digest = FALSE;
        context->digest_hex[0] = L'\0';
        (void)SetDlgItemTextW(dialog, IDC_DIGEST_EDIT, L"");
    }

    switch (snapshot.status) {
    case HASH_RUN_OK:
        SetStatus(dialog, context, IDS_STATUS_DONE,
                  GetSysColor(COLOR_WINDOWTEXT));
        break;
    case HASH_RUN_CANCELLED:
        SetStatus(dialog, context, IDS_STATUS_CANCELLED, COLOR_RESULT_WARNING);
        break;
    case HASH_RUN_OPEN_FAILED:
        SetStatusFormat(dialog, context, IDS_STATUS_OPEN_ERROR_FMT,
                        snapshot.win32_error);
        break;
    case HASH_RUN_READ_FAILED:
        SetStatusFormat(dialog, context, IDS_STATUS_READ_ERROR_FMT,
                        snapshot.win32_error);
        break;
    case HASH_RUN_FILE_CHANGED:
        SetStatus(dialog, context, IDS_STATUS_FILE_CHANGED,
                  COLOR_RESULT_WARNING);
        break;
    case HASH_RUN_TOO_LARGE:
        SetStatus(dialog, context, IDS_STATUS_TOO_LARGE, COLOR_ERROR);
        break;
    case HASH_RUN_OUT_OF_MEMORY:
        SetStatus(dialog, context, IDS_STATUS_OUT_OF_MEMORY, COLOR_ERROR);
        break;
    case HASH_RUN_HASH_FAILED:
        SetStatus(dialog, context, IDS_STATUS_HASH_ERROR, COLOR_ERROR);
        break;
    default:
        SetStatus(dialog, context, IDS_STATUS_INTERNAL_ERROR, COLOR_ERROR);
        break;
    }

    EnableWindow(GetDlgItem(dialog, IDC_COPY_BUTTON),
                 context->has_digest ? TRUE : FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), TRUE);
    EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), FALSE);
    UpdateComparison(dialog, context);
}

static void ResetToComputing(HWND dialog, PageContext *context)
{
    context->job_finished = FALSE;
    context->has_digest = FALSE;
    context->digest_hex[0] = L'\0';
    context->last_status = HASH_RUN_RUNNING;

    (void)SetDlgItemTextW(dialog, IDC_DIGEST_EDIT, L"");
    (void)SetDlgItemTextW(dialog, IDC_PERCENT_TEXT, L"0%");
    (void)SetDlgItemTextW(dialog, IDC_SPEED_TEXT, L"");
    SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETPOS, 0, 0);
    SetStatus(dialog, context, IDS_STATUS_CALCULATING,
              GetSysColor(COLOR_WINDOWTEXT));

    EnableWindow(GetDlgItem(dialog, IDC_COPY_BUTTON), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), TRUE);
    UpdateComparison(dialog, context);
}

static void StartHash(HWND dialog, PageContext *context)
{
    const wchar_t *path = ShellExtensionGetFilePath(context->extension);

    if (path == 0)
        return;

    if (context->job != 0) {
        HashJobDetach(context->job);
        HashJobCancel(context->job);
        HashJobRelease(context->job);
        context->job = 0;
    }

    context->job = HashJobCreate(path, dialog, HASH_STATE_MESSAGE);
    if (context->job == 0) {
        context->job_finished = TRUE;
        context->last_status = HASH_RUN_INTERNAL_ERROR;
        context->has_digest = FALSE;
        SetStatus(dialog, context, IDS_STATUS_INTERNAL_ERROR, COLOR_ERROR);
        EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), TRUE);
        EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), FALSE);
        return;
    }

    ResetToComputing(dialog, context);
    if (!HashJobStart(context->job)) {
        HashJobRelease(context->job);
        context->job = 0;
        context->job_finished = TRUE;
        context->last_status = HASH_RUN_INTERNAL_ERROR;
        SetStatus(dialog, context, IDS_STATUS_INTERNAL_ERROR, COLOR_ERROR);
        EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), TRUE);
        EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), FALSE);
    }
}

static void CopyDigest(HWND dialog, PageContext *context)
{
    DWORD error = 0;

    if (!context->has_digest)
        return;

    if (ClipboardCopyTextW(dialog, context->digest_hex, &error)) {
        SetStatus(dialog, context, IDS_STATUS_COPIED,
                  GetSysColor(COLOR_WINDOWTEXT));
    } else {
        SetStatusFormat(dialog, context, IDS_STATUS_COPY_ERROR_FMT, error);
    }
}

static INT_PTR HandleInitDialog(HWND dialog, LPARAM lparam)
{
    const PROPSHEETPAGEW *page_info = (const PROPSHEETPAGEW *)lparam;
    ShellExtension *extension;
    PageContext *context;
    INITCOMMONCONTROLSEX common_controls;

    if (page_info == 0 || page_info->dwSize < sizeof(PROPSHEETPAGEW))
        return FALSE;

    extension = (ShellExtension *)page_info->lParam;
    if (extension == 0)
        return FALSE;

    context = (PageContext *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                       sizeof(*context));
    if (context == 0)
        return FALSE;

    context->extension = extension;
    context->last_status = HASH_RUN_RUNNING;
    context->result_color = GetSysColor(COLOR_WINDOWTEXT);
    context->status_color = GetSysColor(COLOR_WINDOWTEXT);

    if (!SetPropW(dialog, PAGE_CONTEXT_PROPERTY, (HANDLE)context)) {
        (void)HeapFree(GetProcessHeap(), 0, context);
        return FALSE;
    }
    ShellExtensionMarkPageInitialized(extension);

    common_controls.dwSize = sizeof(common_controls);
    common_controls.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    (void)InitCommonControlsEx(&common_controls);

    SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETRANGE32, 0, 1000);
    SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETPOS, 0, 0);

    (void)SetDlgItemTextW(dialog, IDC_BACKEND_TEXT, Sha256AdapterBackendName());
    SetLocalizedText(dialog, IDC_STATUS_TEXT, IDS_STATUS_READY);
    SetLocalizedText(dialog, IDC_RESULT_TEXT, IDS_RESULT_NONE);
    (void)SetDlgItemTextW(dialog, IDC_DIGEST_EDIT, L"");
    (void)SetDlgItemTextW(dialog, IDC_PERCENT_TEXT, L"0%");
    (void)SetDlgItemTextW(dialog, IDC_SPEED_TEXT, L"");

    EnableWindow(GetDlgItem(dialog, IDC_COPY_BUTTON), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_RECALC_BUTTON), TRUE);
    EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), FALSE);

    context->digest_font = CreateDigestFont(dialog);
    ApplyDigestFont(dialog, context);

    return TRUE;
}

INT_PTR CALLBACK PropertyPageProc(HWND dialog, UINT message, WPARAM wparam,
                                  LPARAM lparam)
{
    PageContext *context = GetPageContext(dialog);

    switch (message) {
    case WM_INITDIALOG:
        return HandleInitDialog(dialog, lparam);

    case WM_NOTIFY:
        if (context != 0) {
            const NMHDR *header = (const NMHDR *)lparam;
            if (header != 0 && header->code == PSN_SETACTIVE) {
                if (!context->activated) {
                    context->activated = TRUE;
                    StartHash(dialog, context);
                }
            }
        }
        return 0;

    case WM_COMMAND:
        if (context == 0)
            return FALSE;
        switch (LOWORD(wparam)) {
        case IDC_COPY_BUTTON:
            if (HIWORD(wparam) == BN_CLICKED)
                CopyDigest(dialog, context);
            return TRUE;
        case IDC_RECALC_BUTTON:
            if (HIWORD(wparam) == BN_CLICKED)
                StartHash(dialog, context);
            return TRUE;
        case IDC_CANCEL_BUTTON:
            if (HIWORD(wparam) == BN_CLICKED && context->job != 0) {
                HashJobCancel(context->job);
                SetStatus(dialog, context, IDS_STATUS_CANCELLING,
                          COLOR_RESULT_WARNING);
                EnableWindow(GetDlgItem(dialog, IDC_CANCEL_BUTTON), FALSE);
            }
            return TRUE;
        case IDC_REFERENCE_EDIT:
            if (HIWORD(wparam) == EN_CHANGE) {
                UpdateComparison(dialog, context);
                return TRUE;
            }
            break;
        default:
            break;
        }
        return FALSE;

    case HASH_STATE_MESSAGE:
        if (context != 0)
            RenderSnapshot(dialog, context);
        return TRUE;

    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wparam;
        HWND control = (HWND)lparam;
        int control_id = GetDlgCtrlID(control);

        if (control_id == IDC_DIGEST_EDIT ||
            control_id == IDC_REFERENCE_EDIT) {
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            return (INT_PTR)GetSysColorBrush(COLOR_WINDOW);
        }

        /* Paint the actual page background, including themed textures, rather
           than assuming that a property sheet uses COLOR_3DFACE. */
        if (FAILED(DrawThemeParentBackground(control, dc, NULL)))
            return FALSE;

        SetBkMode(dc, TRANSPARENT);
        if (control_id == IDC_RESULT_TEXT && context != 0) {
            SetTextColor(dc, context->result_color);
        } else if (control_id == IDC_STATUS_TEXT && context != 0) {
            SetTextColor(dc, context->status_color);
        } else {
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        }
        return (INT_PTR)GetStockObject(HOLLOW_BRUSH);
    }

    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        (void)RedrawWindow(dialog, NULL, NULL,
                           RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        return FALSE;

    case WM_DPICHANGED:
        if (context != 0) {
            HFONT font = CreateDigestFont(dialog);
            if (font != 0) {
                if (context->digest_font != 0)
                    (void)DeleteObject(context->digest_font);
                context->digest_font = font;
                ApplyDigestFont(dialog, context);
            }
        }
        return TRUE;

    case WM_DESTROY:
        if (context != 0 && context->job != 0) {
            HashJobDetach(context->job);
            HashJobCancel(context->job);
            HashJobRelease(context->job);
            context->job = 0;
        }
        return TRUE;

    case WM_NCDESTROY:
        if (context != 0) {
            if (context->job != 0) {
                HashJobDetach(context->job);
                HashJobCancel(context->job);
                HashJobRelease(context->job);
                context->job = 0;
            }
            if (context->digest_font != 0)
                (void)DeleteObject(context->digest_font);
            ShellExtensionRelease(context->extension);
            (void)RemovePropW(dialog, PAGE_CONTEXT_PROPERTY);
            (void)HeapFree(GetProcessHeap(), 0, context);
        }
        return TRUE;

    default:
        break;
    }

    return FALSE;
}
