/* Odin32 MSVCRT - patch 647: locale and time functions that programs built with
 * MinGW import (libstdc++, Qt 4): localeconv, wcsxfrm, wcsftime, _tzname,
 * __lc_codepage.  Built on kLIBC like modern.c.  Only the "C" locale has data here,
 * which is what setlocale() of this library offers for numbers and money, too.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>

typedef unsigned short mrt_wchar;

extern unsigned int __stdcall GetACP(void);
extern int __stdcall WideCharToMultiByte(unsigned int cp, unsigned long flags, const mrt_wchar *src, int srclen,
                                         char *dst, int dstlen, const char *defchar, int *used);
extern int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags, const char *src, int srclen,
                                         mrt_wchar *dst, int dstlen);

/* code page of the locale, 0 = "C" locale (data export, set by locale.c) */
unsigned int MSVCRT___lc_codepage = 0;

/* struct lconv as the Microsoft runtime has it (kLIBC orders the fields differently) */
struct mrt_lconv {
    char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol;
    char *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
    char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space;
    char p_sign_posn, n_sign_posn;
};

struct mrt_lconv *mrt_localeconv(void)
{
    static char empty[2] = "", point[2] = ".";
    static struct mrt_lconv lc = {
        point, empty, empty, empty, empty, empty, empty, empty, empty, empty,
        127, 127, 127, 127, 127, 127, 127, 127      /* CHAR_MAX: not available */
    };
    return &lc;
}

/* wcscoll() compares the plain values, so the key is the string itself */
size_t mrt_wcsxfrm(mrt_wchar *dst, const mrt_wchar *src, size_t n)
{
    size_t len = 0, i;
    if (!src) return (size_t)0x7FFFFFFF;
    while (src[len]) len++;
    if (dst && n) {
        for (i = 0; i < n - 1 && i < len; i++) dst[i] = src[i];
        dst[i] = 0;
    }
    return len;
}

size_t mrt_wcsftime(mrt_wchar *dst, size_t max, const mrt_wchar *fmt, const int *mstm)
{
    struct tm t;
    char  *f, *b;
    int    n, cb;
    size_t r = 0;

    if (!dst || !max || !fmt || !mstm) return 0;
    *dst = 0;
    /* the structure of the program has only the first nine fields */
    memset(&t, 0, sizeof(t));
    t.tm_sec  = mstm[0]; t.tm_min  = mstm[1]; t.tm_hour = mstm[2];
    t.tm_mday = mstm[3]; t.tm_mon  = mstm[4]; t.tm_year = mstm[5];
    t.tm_wday = mstm[6]; t.tm_yday = mstm[7]; t.tm_isdst = mstm[8];

    n = WideCharToMultiByte(GetACP(), 0, fmt, -1, NULL, 0, NULL, NULL);
    if (n <= 1 || max > 0x100000) return 0;
    cb = (int)max * 2 + 1;
    f = (char *)malloc(n);
    b = (char *)malloc(cb);
    if (f && b) {
        WideCharToMultiByte(GetACP(), 0, fmt, -1, f, n, NULL, NULL);
        if (strftime(b, cb, f, &t)) {
            n = MultiByteToWideChar(GetACP(), 0, b, -1, dst, (int)max);
            if (n > 0) r = (size_t)(n - 1);
            else *dst = 0;
        }
    }
    free(f);
    free(b);
    return r;
}

/* names of the time zone (data export), filled by _tzset from TZ=CET-1CDT,... */
static char tzstd[64] = "", tzdst[64] = "";
char *MSVCRT__tzname[2] = { tzstd, tzdst };

static const char *tzword(const char *s, char *out, int size)
{
    int n = 0;
    while ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) {
        if (n < size - 1) out[n++] = *s;
        s++;
    }
    out[n] = 0;
    return s;
}

void mrt_tzset(void)
{
    const char *s;
    tzset();
    s = getenv("TZ");
    if (!s || !*s) return;
    s = tzword(s, tzstd, sizeof(tzstd));
    while (*s == '-' || *s == '+' || *s == ':' || (*s >= '0' && *s <= '9')) s++;
    tzword(s, tzdst, sizeof(tzdst));
}
