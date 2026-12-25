/* Patch 590: filling the pages of a mapped file while other threads can already see them.
 * A page becomes visible to all threads the moment it is committed; the file data can only be
 * copied in afterwards. What another thread (on another processor) wrote in between was
 * overwritten. Chromium's metrics file is new and full of zeros, so the copy only destroyed the
 * first entries of the other threads ("corrupt=1", crashes in chrome.dll).
 * 1. A freshly committed page is zero: copy only pages with something else in the file.
 * 2. While a page is still writable before its protection is set to read only, a write is not
 *    noticed and never got to the file. Compare afterwards; whatever differs is dirty. */
static int mm590IsZero(const char *p, ULONG n)
{
    for(; n >= 4; p += 4, n -= 4) if(*(const ULONG *)p) return 0;
    for(; n; p++, n--) if(*p) return 0;
    return 1;
}
static void mm590Fill(char *dst, const char *src, ULONG n)
{
    while(n) {
        ULONG k = n > 0x1000 ? 0x1000 : n;
        if(!mm590IsZero(src, k)) memcpy(dst, src, k);
        dst += k; src += k; n -= k;
    }
}
/* does this page (n bytes) differ from what was read (have bytes, zeros behind them)? */
static int mm590Changed(const char *page, ULONG n, const char *src, ULONG have)
{
    if(have > n) have = n;
    if(have && memcmp(page, src, have)) return 1;
    page += have; n -= have;
    for(; n && ((ULONG)page & 3); page++, n--) if(*page) return 1;
    return !mm590IsZero(page, n);
}
