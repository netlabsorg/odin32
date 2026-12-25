/* ODIN 460 - clipboard API status/timing diagnostics.
 * Paired trace records carry no clipboard contents, format names, handles,
 * buffer addresses, or raw return values. Time and thread come from OdinTrace.
 * Return values and the caller's last error are preserved. */
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

static void clip460Enter(const char *tag)
{
    DWORD saved = GetLastError();
    OdinTraceExt(tag, 0, 0);
    SetLastError(saved);
}

static void clip460Leave(const char *tag, BOOL nonzero)
{
    DWORD saved = GetLastError();
    OdinTraceExt(tag, nonzero ? 1UL : 0UL, nonzero ? 0UL : saved);
    SetLastError(saved);
}

BOOL WIN32API OpenClipboard(HWND hwnd)
{
    clip460Enter("CLIP460-open-in");
    BOOL result = clip460OriginalOpenClipboard(hwnd);
    clip460Leave("CLIP460-open-out", result != 0);
    return result;
}

BOOL WIN32API CloseClipboard(void)
{
    clip460Enter("CLIP460-close-in");
    BOOL result = clip460OriginalCloseClipboard();
    clip460Leave("CLIP460-close-out", result != 0);
    return result;
}

HANDLE WIN32API GetClipboardData(UINT uFormat)
{
    clip460Enter("CLIP460-data-in");
    HANDLE result = clip460OriginalGetClipboardData(uFormat);
    clip460Leave("CLIP460-data-out", result != 0);
    return result;
}

UINT WIN32API EnumClipboardFormats(UINT uFormat)
{
    clip460Enter("CLIP460-enum-in");
    UINT result = clip460OriginalEnumClipboardFormats(uFormat);
    clip460Leave("CLIP460-enum-out", result != 0);
    return result;
}

int WIN32API GetClipboardFormatNameW(UINT uFormat, LPWSTR lpszFormatName, int cchMaxCount)
{
    clip460Enter("CLIP460-nameW-in");
    int result = clip460OriginalGetClipboardFormatNameW(uFormat, lpszFormatName, cchMaxCount);
    clip460Leave("CLIP460-nameW-out", result != 0);
    return result;
}

BOOL WIN32API IsClipboardFormatAvailable(UINT uFormat)
{
    clip460Enter("CLIP460-available-in");
    BOOL result = clip460OriginalIsClipboardFormatAvailable(uFormat);
    clip460Leave("CLIP460-available-out", result != 0);
    return result;
}

UINT WIN32API RegisterClipboardFormatW(LPCWSTR pszName)
{
    clip460Enter("CLIP460-registerW-in");
    UINT result = clip460OriginalRegisterClipboardFormatW(pszName);
    clip460Leave("CLIP460-registerW-out", result != 0);
    return result;
}
