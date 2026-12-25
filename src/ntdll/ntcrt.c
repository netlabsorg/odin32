/*
 * C runtime functions that NTDLL.DLL exports on Windows (the "small CRT" of
 * ntdll). Newer programs take them from ntdll with GetProcAddress, e.g.
 * Supermium's XP layer PWRP_K32.DLL (strstr) - a missing one ends as a call
 * to address 0. All cdecl, implemented with the C library.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <errno.h>

typedef unsigned short NTWCHAR;
typedef long long      NTLL;
typedef unsigned long long NTULL;

#define C __attribute__((cdecl))

/* strings and memory */
char *   C NTCRT_strstr(const char *a, const char *b)            { return strstr(a, b); }
char *   C NTCRT_strchr(const char *s, int c)                    { return strchr(s, c); }
char *   C NTCRT_strrchr(const char *s, int c)                   { return strrchr(s, c); }
size_t   C NTCRT_strlen(const char *s)                           { return strlen(s); }
int      C NTCRT_strcmp(const char *a, const char *b)            { return strcmp(a, b); }
int      C NTCRT_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
char *   C NTCRT_strcpy(char *d, const char *s)                  { return strcpy(d, s); }
char *   C NTCRT_strncpy(char *d, const char *s, size_t n)       { return strncpy(d, s, n); }
char *   C NTCRT_strcat(char *d, const char *s)                  { return strcat(d, s); }
char *   C NTCRT_strncat(char *d, const char *s, size_t n)       { return strncat(d, s, n); }
size_t   C NTCRT_strcspn(const char *s, const char *r)           { return strcspn(s, r); }
size_t   C NTCRT_strspn(const char *s, const char *r)            { return strspn(s, r); }
char *   C NTCRT_strpbrk(const char *s, const char *r)           { return strpbrk(s, r); }
long     C NTCRT_strtol(const char *s, char **e, int b)          { return strtol(s, e, b); }
unsigned long C NTCRT_strtoul(const char *s, char **e, int b)    { return strtoul(s, e, b); }
void *   C NTCRT_memchr(const void *s, int c, size_t n)          { return memchr(s, c, n); }

size_t C NTCRT_strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

size_t C NTCRT_wcsnlen(const NTWCHAR *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

/* secure variants: 0 = ok, 22 = EINVAL, 34 = ERANGE */
int C NTCRT_memcpy_s(void *d, size_t dn, const void *s, size_t n)
{
    if (!d || (!s && n)) return 22;
    if (n > dn) { memset(d, 0, dn); return 34; }
    memcpy(d, s, n);
    return 0;
}

int C NTCRT_memmove_s(void *d, size_t dn, const void *s, size_t n)
{
    if (!d || (!s && n)) return 22;
    if (n > dn) return 34;
    memmove(d, s, n);
    return 0;
}

int C NTCRT_strcpy_s(char *d, size_t dn, const char *s)
{
    size_t n;
    if (!d || !dn) return 22;
    if (!s) { d[0] = 0; return 22; }
    n = strlen(s);
    if (n >= dn) { d[0] = 0; return 34; }
    memcpy(d, s, n + 1);
    return 0;
}

int C NTCRT_strcat_s(char *d, size_t dn, const char *s)
{
    size_t l;
    if (!d || !dn || !s) return 22;
    l = NTCRT_strnlen(d, dn);
    if (l == dn) return 22;
    return NTCRT_strcpy_s(d + l, dn - l, s);
}

int C NTCRT_strncpy_s(char *d, size_t dn, const char *s, size_t n)
{
    size_t l;
    if (!d || !dn) return 22;
    if (!s) { d[0] = 0; return n ? 22 : 0; }
    l = NTCRT_strnlen(s, n);
    if (l >= dn) { d[0] = 0; return 34; }
    memcpy(d, s, l);
    d[l] = 0;
    return 0;
}

int C NTCRT_wcscpy_s(NTWCHAR *d, size_t dn, const NTWCHAR *s)
{
    size_t n;
    if (!d || !dn) return 22;
    if (!s) { d[0] = 0; return 22; }
    n = NTCRT_wcsnlen(s, dn);
    if (n >= dn) { d[0] = 0; return 34; }
    memcpy(d, s, (n + 1) * 2);
    return 0;
}

int C NTCRT_wcscat_s(NTWCHAR *d, size_t dn, const NTWCHAR *s)
{
    size_t l;
    if (!d || !dn || !s) return 22;
    l = NTCRT_wcsnlen(d, dn);
    if (l == dn) return 22;
    return NTCRT_wcscpy_s(d + l, dn - l, s);
}

int C NTCRT_wcsncpy_s(NTWCHAR *d, size_t dn, const NTWCHAR *s, size_t n)
{
    size_t l;
    if (!d || !dn) return 22;
    if (!s) { d[0] = 0; return n ? 22 : 0; }
    l = NTCRT_wcsnlen(s, n);
    if (l >= dn) { d[0] = 0; return 34; }
    memcpy(d, s, l * 2);
    d[l] = 0;
    return 0;
}

/* character classes (C locale) */
int C NTCRT_isalnum(int c)  { return isalnum(c & 0xFF); }
int C NTCRT_isalpha(int c)  { return isalpha(c & 0xFF); }
int C NTCRT_iscntrl(int c)  { return iscntrl(c & 0xFF); }
int C NTCRT_isdigit(int c)  { return isdigit(c & 0xFF); }
int C NTCRT_isgraph(int c)  { return isgraph(c & 0xFF); }
int C NTCRT_islower(int c)  { return islower(c & 0xFF); }
int C NTCRT_isprint(int c)  { return isprint(c & 0xFF); }
int C NTCRT_ispunct(int c)  { return ispunct(c & 0xFF); }
int C NTCRT_isspace(int c)  { return isspace(c & 0xFF); }
int C NTCRT_isupper(int c)  { return isupper(c & 0xFF); }
int C NTCRT_isxdigit(int c) { return isxdigit(c & 0xFF); }
int C NTCRT_tolower(int c)  { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
int C NTCRT_toupper(int c)  { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
int C NTCRT___isascii(int c){ return (unsigned)c < 0x80; }
int C NTCRT___toascii(int c){ return c & 0x7F; }
int C NTCRT_iswascii(NTWCHAR c) { return c < 0x80; }
int C NTCRT_iswalnum(NTWCHAR c) { return c < 0x80 ? isalnum(c) : 0; }
int C NTCRT_iswgraph(NTWCHAR c) { return c < 0x80 ? isgraph(c) : c > 0xA0; }
int C NTCRT_iswprint(NTWCHAR c) { return c < 0x80 ? isprint(c) : c >= 0xA0; }

/* numbers */
int  C NTCRT_atoi(const char *s)  { return atoi(s); }
long C NTCRT_atol(const char *s)  { return atol(s); }
NTLL C NTCRT__atoi64(const char *s) { return strtoll(s, NULL, 10); }
int  C NTCRT_abs(int v)   { return v < 0 ? -v : v; }
long C NTCRT_labs(long v) { return v < 0 ? -v : v; }

static NTLL wtoll(const NTWCHAR *s)
{
    NTLL v = 0;
    int  neg = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-' || *s == '+') neg = (*s++ == '-');
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

int  C NTCRT__wtoi(const NTWCHAR *s)   { return (int)wtoll(s); }
long C NTCRT__wtol(const NTWCHAR *s)   { return (long)wtoll(s); }
NTLL C NTCRT__wtoi64(const NTWCHAR *s) { return wtoll(s); }

static char *u64toa(NTULL v, char *buf, int radix, int neg)
{
    char tmp[72];
    int  i = 0, j = 0;
    if (radix < 2 || radix > 36) { buf[0] = 0; return buf; }
    do { int d = (int)(v % radix); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= radix; } while (v);
    if (neg) buf[j++] = '-';
    while (i) buf[j++] = tmp[--i];
    buf[j] = 0;
    return buf;
}

static NTWCHAR *u64tow(NTULL v, NTWCHAR *buf, int radix, int neg)
{
    char a[72];
    int  i;
    u64toa(v, a, radix, neg);
    for (i = 0; a[i]; i++) buf[i] = (unsigned char)a[i];
    buf[i] = 0;
    return buf;
}

char *    C NTCRT__i64toa(NTLL v, char *b, int r)     { return (r == 10 && v < 0) ? u64toa((NTULL)-v, b, r, 1) : u64toa((NTULL)v, b, r, 0); }
char *    C NTCRT__ui64toa(NTULL v, char *b, int r)   { return u64toa(v, b, r, 0); }
NTWCHAR * C NTCRT__i64tow(NTLL v, NTWCHAR *b, int r)  { return (r == 10 && v < 0) ? u64tow((NTULL)-v, b, r, 1) : u64tow((NTULL)v, b, r, 0); }
NTWCHAR * C NTCRT__ui64tow(NTULL v, NTWCHAR *b, int r){ return u64tow(v, b, r, 0); }
NTWCHAR * C NTCRT__itow(int v, NTWCHAR *b, int r)     { return NTCRT__i64tow(v, b, r); }
NTWCHAR * C NTCRT__ltow(long v, NTWCHAR *b, int r)    { return NTCRT__i64tow(v, b, r); }
NTWCHAR * C NTCRT__ultow(unsigned long v, NTWCHAR *b, int r) { return u64tow(v, b, r, 0); }

/* formatting */
int C NTCRT_vsprintf(char *b, const char *f, va_list a)             { return vsprintf(b, f, a); }
int C NTCRT__vscprintf(const char *f, va_list a)                    { return vsnprintf(NULL, 0, f, a); }

int C NTCRT_sprintf(char *b, const char *f, ...)
{
    va_list a; int r;
    va_start(a, f); r = vsprintf(b, f, a); va_end(a);
    return r;
}

int C NTCRT__snprintf(char *b, size_t n, const char *f, ...)
{
    va_list a; int r;
    va_start(a, f); r = vsnprintf(b, n, f, a); va_end(a);
    if (r >= (int)n) r = -1;          /* Windows: -1 when truncated, no terminator promise */
    return r;
}

int C NTCRT_sscanf(const char *s, const char *f, ...)
{
    va_list a; int r;
    va_start(a, f); r = vsscanf(s, f, a); va_end(a);
    return r;
}

/* sorting, searching */
void C NTCRT_qsort(void *b, size_t n, size_t w, int (*cmp)(const void *, const void *))
{
    qsort(b, n, w, cmp);
}

void * C NTCRT_bsearch(const void *k, const void *b, size_t n, size_t w,
                       int (*cmp)(const void *, const void *))
{
    return bsearch(k, b, n, w, cmp);
}

/* math */
double C NTCRT_floor(double x)          { return floor(x); }
double C NTCRT_ceil(double x)           { return ceil(x); }
double C NTCRT_sqrt(double x)           { return sqrt(x); }
double C NTCRT_pow(double x, double y)  { return pow(x, y); }
double C NTCRT_sin(double x)            { return sin(x); }
double C NTCRT_cos(double x)            { return cos(x); }
double C NTCRT_tan(double x)            { return tan(x); }
double C NTCRT_atan(double x)           { return atan(x); }
double C NTCRT_atan2(double y, double x){ return atan2(y, x); }
double C NTCRT_log(double x)            { return log(x); }
double C NTCRT_fabs(double x)           { return fabs(x); }

/* errno of the caller's thread (one per process here) */
static int ntcrtErrno = 0;
int * C NTCRT__errno(void) { return &ntcrtErrno; }

int NTCRT__fltused = 0x9875;
