/*
 * CRTDLL.DLL for Odin: the functions and variables CRTDLL (the C runtime of
 * Windows 95/98) has and MSVCRT does not. Everything else is forwarded to
 * MSVCRT in crtdll.def.
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */
#include <os2win.h>
#include <string.h>
#include <stdarg.h>

/* ---------------------------------------------------------------- data */
unsigned int CRTDLL__basemajor_dll   = 0;
unsigned int CRTDLL__baseminor_dll   = 0;
unsigned int CRTDLL__baseversion_dll = 0;
unsigned int CRTDLL__cpumode_dll     = 0;
unsigned int CRTDLL__osmajor_dll     = 4;           /* Windows 98 */
unsigned int CRTDLL__osminor_dll     = 10;
unsigned int CRTDLL__osmode_dll      = 0;
unsigned int CRTDLL__osversion_dll   = 0x0A04;
static char  tzStd[] = "GMT", tzDst[] = "GMT";
char        *CRTDLL__tzname[2] = { tzStd, tzDst };

/* ------------------------------------------------------- MSVCRT helpers */
static FARPROC msvcrtProc(const char *name)
{
    static HMODULE hMsvcrt = 0;
    if(!hMsvcrt) hMsvcrt = LoadLibraryA("MSVCRT.DLL");
    return hMsvcrt ? GetProcAddress(hMsvcrt, name) : NULL;
}

/* CRTDLL: __GetMainArgs(argc, argv, envp, expand); MSVCRT has a fifth
   argument (start info with the new-handler mode) */
typedef struct { int newmode; } STARTUPINFO_CRT;
typedef int (__cdecl *PFN_GETMAINARGS)(int *, char ***, char ***, int, STARTUPINFO_CRT *);

void __cdecl CRTDLL___GetMainArgs(int *argc, char ***argv, char ***envp, int expand)
{
    STARTUPINFO_CRT si;
    PFN_GETMAINARGS pfn = (PFN_GETMAINARGS)msvcrtProc("__getmainargs");
    si.newmode = 0;
    if(pfn) pfn(argc, argv, envp, expand, &si);
}

typedef long (__cdecl *PFN_GETOSFHANDLE)(int);
int __cdecl CRTDLL__chsize(int fd, long size)
{
    PFN_GETOSFHANDLE pfn = (PFN_GETOSFHANDLE)msvcrtProc("_get_osfhandle");
    HANDLE h;
    LONG   cur;
    if(!pfn) return -1;
    h = (HANDLE)pfn(fd);
    if(h == INVALID_HANDLE_VALUE) return -1;
    cur = SetFilePointer(h, 0, NULL, FILE_CURRENT);
    if(SetFilePointer(h, size, NULL, FILE_BEGIN) == 0xFFFFFFFF) return -1;
    if(!SetEndOfFile(h)) return -1;
    SetFilePointer(h, cur, NULL, FILE_BEGIN);
    return 0;
}

typedef int (__cdecl *PFN_VSNWPRINTF)(WCHAR *, size_t, const WCHAR *, va_list);
int __cdecl CRTDLL__snwprintf(WCHAR *buf, size_t n, const WCHAR *fmt, ...)
{
    PFN_VSNWPRINTF pfn = (PFN_VSNWPRINTF)msvcrtProc("_vsnwprintf");
    va_list va;
    int     ret = -1;
    if(!pfn) return -1;
    va_start(va, fmt);
    ret = pfn(buf, n, fmt, va);
    va_end(va);
    return ret;
}

/* ----------------------------------------- not supported here: fail */
int  __cdecl CRTDLL__execlpe(const char *name, ...)  { return -1; }
int  __cdecl CRTDLL__spawnle(int mode, const char *name, ...)  { return -1; }
int  __cdecl CRTDLL__spawnlpe(int mode, const char *name, ...) { return -1; }
void * __cdecl CRTDLL__popen(const char *cmd, const char *mode) { return NULL; }
int  __cdecl CRTDLL__pclose(void *f) { return -1; }
int  __cdecl CRTDLL__pipe(int *fds, unsigned int size, int mode) { return -1; }
int  __cdecl CRTDLL_raise(int sig) { return 0; }

/* Windows layout of struct lconv: 10 strings, then 8 chars */
static struct {
    char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol,
         *currency_symbol, *mon_decimal_point, *mon_thousands_sep,
         *mon_grouping, *positive_sign, *negative_sign;
    char  int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space,
          n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
} lconvC = { ".", "", "", "", "", "", "", "", "", "",
             127, 127, 127, 127, 127, 127, 127, 127 };
void * __cdecl CRTDLL_localeconv(void) { return &lconvC; }

/* ------------------------------------- single byte string functions */
char * __cdecl CRTDLL__strdec(const char *start, const char *cur)
{
    return (char *)((cur > start) ? cur - 1 : NULL);
}
char * __cdecl CRTDLL__strinc(const char *p)                { return (char *)(p + 1); }
char * __cdecl CRTDLL__strninc(const char *p, size_t n)     { return (char *)(p + n); }
unsigned int __cdecl CRTDLL__strnextc(const char *p)        { return (unsigned char)*p; }
size_t __cdecl CRTDLL__strncnt(const char *p, size_t n)
{
    size_t len = strlen(p);
    return (len < n) ? len : n;
}
char * __cdecl CRTDLL__strspnp(const char *s1, const char *s2)
{
    s1 += strspn(s1, s2);
    return *s1 ? (char *)s1 : NULL;
}
