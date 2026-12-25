/*
 * SHLWAPI: ColorAdjustLuma.  Like Wine, the luminance adjustment is
 * accepted but not applied: the colour is returned unchanged.
 */
#include <os2win.h>
#include <winnls.h>

extern "C" COLORREF WINAPI ColorAdjustLuma(COLORREF clrRGB, int n, BOOL fScale)
{
    return clrRGB;
}

/*
 * patch 642 (PDF-XChange Viewer): SHFormatDateTimeW, ordinal 354 only. Date and/or time of a file in local
 * time, in the format of the user. Flags: 1 short time, 2 short date, 4 long date, 8 long time; none or
 * NULL: short date and short time. The relative forms ("today") are not used. Returns the number of
 * characters with the terminating 0.
 */
extern "C" int WINAPI SHLWAPI_354(const FILETIME *pft, DWORD *pdwFlags, LPWSTR pszBuf, UINT cchBuf)
{
    DWORD      fl = pdwFlags ? *pdwFlags : 3;
    FILETIME   ft;
    SYSTEMTIME st;
    int        n = 0, k;

    if(!pft || !pszBuf || !cchBuf) return 0;
    pszBuf[0] = 0;
    if(!(fl & 15)) fl |= 3;
    if(!FileTimeToLocalFileTime(pft, &ft) || !FileTimeToSystemTime(&ft, &st)) return 0;
    if(fl & 6) {
        k = GetDateFormatW(LOCALE_USER_DEFAULT, (fl & 4) ? DATE_LONGDATE : DATE_SHORTDATE, &st, NULL, pszBuf, cchBuf);
        if(!k) { pszBuf[0] = 0; return 0; }
        n = k - 1;
    }
    if((fl & 9) && (UINT)n + 3 < cchBuf) {
        int start = n;
        if(n) {
            if(fl & 4) pszBuf[n++] = ',';
            pszBuf[n++] = ' ';
        }
        k = GetTimeFormatW(LOCALE_USER_DEFAULT, (fl & 8) ? 0 : TIME_NOSECONDS, &st, NULL, pszBuf + n, cchBuf - n);
        n = k ? n + k - 1 : start;
        pszBuf[n] = 0;
    }
    return n + 1;
}
