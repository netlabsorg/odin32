/*
 * KERNEL32 functions of Windows XP .. 10 that newer programs (Supermium /
 * Chromium with its XP layer PWRP_K32.DLL) take from the system kernel32.
 * Where the layer finds no system function it installs a stub that shows
 * "Implementation_<name>" and stops the program (int 3); so the function has
 * to exist here. Where OS/2 has no equivalent it reports "not supported" or
 * does nothing, like a Windows without the feature.
 */
#include <os2win.h>
#include "winreg.h"
#include "winnt.h"
#include "winerror.h"
#include <win/winnls.h>
#include <string.h>
#include <stdlib.h>
#include "odintrace.h"

extern "C" {

/* defined elsewhere in KERNEL32, not declared by the headers used here */
DWORD  WINAPI GetFinalPathNameByHandleW(HANDLE, LPWSTR, DWORD, DWORD);
LANGID WINAPI GetUserDefaultUILanguage(void);
BOOL   WINAPI VerifyVersionInfoW(LPOSVERSIONINFOEXW, DWORD, DWORDLONG);

/*****************************************************************************
 * Activation contexts (side-by-side): one fake context, nothing to activate.
 * The DLL search of private assemblies is done by the loader (EXE manifest).
 *****************************************************************************/
#define W7_FAKE_ACTCTX ((HANDLE)0x00AC0001)

HANDLE WINAPI CreateActCtxW(PVOID actctx)        { return W7_FAKE_ACTCTX; }
HANDLE WINAPI CreateActCtxA(PVOID actctx)        { return W7_FAKE_ACTCTX; }
VOID   WINAPI AddRefActCtx(HANDLE h)             { }
VOID   WINAPI ReleaseActCtx(HANDLE h)            { }
BOOL   WINAPI ZombifyActCtx(HANDLE h)            { return TRUE; }

BOOL WINAPI ActivateActCtx(HANDLE h, ULONG_PTR *cookie)
{
    if (cookie) *cookie = 1;
    return TRUE;
}

BOOL WINAPI DeactivateActCtx(DWORD flags, ULONG_PTR cookie) { return TRUE; }

BOOL WINAPI GetCurrentActCtx(HANDLE *h)
{
    if (h) *h = 0;
    return TRUE;
}

/* Patch 664: OSETUP.DLL of Office 2010. Only the gregorian calendar, with the names of the locale */
INT WINAPI GetCalendarInfoW(LCID lcid, DWORD calendar, DWORD type, LPWSTR buf, INT size, LPDWORD value)
{
    DWORD t = type & 0xFFFF, lc = 0, num = 0;
    char  a[16];
    INT   n;

    if      (t >= 0x07 && t <= 0x0D) lc = 0x2A + t - 0x07;      /* LOCALE_SDAYNAME1.. */
    else if (t >= 0x0E && t <= 0x14) lc = 0x31 + t - 0x0E;      /* LOCALE_SABBREVDAYNAME1.. */
    else if (t >= 0x15 && t <= 0x20) lc = 0x38 + t - 0x15;      /* LOCALE_SMONTHNAME1.. */
    else if (t >= 0x22 && t <= 0x2D) lc = 0x44 + t - 0x22;      /* LOCALE_SABBREVMONTHNAME1.. */
    else if (t == 0x05) lc = 0x1F;                              /* LOCALE_SSHORTDATE */
    else if (t == 0x06) lc = 0x20;                              /* LOCALE_SLONGDATE */
    else if (t == 0x2F) lc = 0x1006;                            /* LOCALE_SYEARMONTH */
    if (lc && !(type & 0x20000000)) return GetLocaleInfoW(lcid, lc, buf, size);

    if      (t == 0x01) num = calendar;                         /* CAL_ICALINTVALUE */
    else if (t == 0x30) num = 2029;                             /* CAL_ITWODIGITYEARMAX */
    else if (t != 0x03 && t != 0x02 && t != 0x04 && t != 0x21 && t != 0x2E) {
        SetLastError(ERROR_INVALID_FLAGS);
        return 0;
    }
    if (type & 0x20000000) {                                    /* CAL_RETURN_NUMBER */
        if (!value) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
        *value = num;
        return sizeof(DWORD) / sizeof(WCHAR);
    }
    a[0] = 0;
    if (t == 0x02) strcpy(a, "Gregorian");
    else if (t == 0x01 || t == 0x30 || t == 0x03) {
        char *p = a + sizeof(a) - 1;
        DWORD v = num;
        *p = 0;
        do { *--p = (char)('0' + v % 10); v /= 10; } while (v);
        memmove(a, p, strlen(p) + 1);
    }
    n = strlen(a) + 1;
    if (!size) return n;
    if (!buf || size < n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (INT i = 0; i < n; i++) buf[i] = (unsigned char)a[i];
    return n;
}

BOOL WINAPI QueryActCtxW(DWORD flags, HANDLE h, PVOID sub, ULONG cls,
                         PVOID buf, SIZE_T cb, SIZE_T *needed)
{
    /* Patch 660: ActivationContextBasicInformation {HANDLE, flags}. The "isolation aware" code of Microsoft's headers
     * asks for it before every LoadLibrary and does not load the DLL if this fails (setup.exe of Office 2010: called
     * the functions of UXTHEME.DLL through NULL). CreateActCtxW gives the same handle. */
    if (cls == 1) {
        if (needed) *needed = 2 * sizeof(DWORD);
        if (!buf || cb < 2 * sizeof(DWORD)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        ((HANDLE *)buf)[0] = W7_FAKE_ACTCTX;
        ((DWORD *)buf)[1]  = 0;
        return TRUE;
    }
    if (needed) *needed = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI FindActCtxSectionStringW(DWORD flags, const void *ext, ULONG id,
                                     LPCWSTR str, PVOID data)
{
    SetLastError(14007 /* ERROR_SXS_KEY_NOT_FOUND */);
    return FALSE;
}

BOOL WINAPI FindActCtxSectionStringA(DWORD flags, const void *ext, ULONG id,
                                     LPCSTR str, PVOID data)
{
    SetLastError(14007);
    return FALSE;
}

BOOL WINAPI FindActCtxSectionGuid(DWORD flags, const void *ext, ULONG id,
                                  const void *guid, PVOID data)
{
    SetLastError(14007);
    return FALSE;
}

/*****************************************************************************
 * Process and thread policies: accepted, nothing to enforce
 *****************************************************************************/
BOOL WINAPI SetProcessMitigationPolicy(DWORD policy, PVOID buf, SIZE_T cb) { return TRUE; }

BOOL WINAPI GetProcessMitigationPolicy(HANDLE h, DWORD policy, PVOID buf, SIZE_T cb)
{
    if (buf && cb) memset(buf, 0, cb);
    return TRUE;
}

BOOL WINAPI SetProcessInformation(HANDLE h, DWORD cls, PVOID info, DWORD cb) { return TRUE; }
BOOL WINAPI SetThreadInformation(HANDLE h, DWORD cls, PVOID info, DWORD cb)  { return TRUE; }

BOOL WINAPI GetThreadInformation(HANDLE h, DWORD cls, PVOID info, DWORD cb)
{
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

BOOL WINAPI GetProcessDEPPolicy(HANDLE h, LPDWORD flags, PBOOL permanent)
{
    if (flags) *flags = 0;
    if (permanent) *permanent = FALSE;
    return TRUE;
}

DWORD WINAPI GetSystemDEPPolicy(void) { return 0; /* AlwaysOff */ }

BOOL WINAPI SetThreadStackGuarantee(PULONG size)
{
    if (size) *size = 0;
    return TRUE;
}

/*****************************************************************************
 * Error modes
 *****************************************************************************/
static DWORD w7ThreadErrorMode = 0;

UINT WINAPI GetErrorMode(void)
{
    UINT old = SetErrorMode(0);
    SetErrorMode(old);
    return old;
}

DWORD WINAPI GetThreadErrorMode(void) { return w7ThreadErrorMode; }

BOOL WINAPI SetThreadErrorMode(DWORD mode, LPDWORD old)
{
    if (old) *old = w7ThreadErrorMode;
    w7ThreadErrorMode = mode;
    return TRUE;
}

/*****************************************************************************
 * DLL search path settings: Odin's loader keeps its own search order
 *****************************************************************************/
BOOL  WINAPI SetDefaultDllDirectories(DWORD flags)       { return TRUE; }
PVOID WINAPI AddDllDirectory(LPCWSTR dir)                { return (PVOID)1; }
BOOL  WINAPI RemoveDllDirectory(PVOID cookie)            { return TRUE; }
BOOL  WINAPI SetSearchPathMode(DWORD flags)              { return TRUE; }
BOOL  WINAPI NeedCurrentDirectoryForExePathW(LPCWSTR n)  { return TRUE; }
BOOL  WINAPI NeedCurrentDirectoryForExePathA(LPCSTR n)   { return TRUE; }

DWORD WINAPI GetDllDirectoryW(DWORD cch, LPWSTR buf)
{
    if (buf && cch) buf[0] = 0;
    return 0;
}

DWORD WINAPI GetDllDirectoryA(DWORD cch, LPSTR buf)
{
    if (buf && cch) buf[0] = 0;
    return 0;
}

/*****************************************************************************
 * I/O
 *****************************************************************************/
BOOL WINAPI CancelIoEx(HANDLE h, LPOVERLAPPED ov) { return CancelIo(h); }

BOOL WINAPI CancelSynchronousIo(HANDLE thread)
{
    SetLastError(ERROR_NOT_FOUND);
    return FALSE;
}

BOOL WINAPI GetOverlappedResultEx(HANDLE h, LPOVERLAPPED ov, LPDWORD bytes,
                                  DWORD ms, BOOL alertable)
{
    if (ov && ms) {
        HANDLE ev = ov->hEvent ? ov->hEvent : h;
        if (WaitForSingleObject(ev, ms) == WAIT_TIMEOUT) {
            SetLastError(WAIT_TIMEOUT);
            return FALSE;
        }
    }
    return GetOverlappedResult(h, ov, bytes, ms ? TRUE : FALSE);
}

BOOL WINAPI SetFileValidData(HANDLE h, LONGLONG len)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

DWORD WINAPI GetFinalPathNameByHandleA(HANDLE h, LPSTR buf, DWORD cch, DWORD flags)
{
    WCHAR w[MAX_PATH * 2];
    DWORD n = GetFinalPathNameByHandleW(h, w, MAX_PATH * 2, flags);
    if (!n || n >= MAX_PATH * 2) return n;
    n = WideCharToMultiByte(CP_ACP, 0, w, -1, NULL, 0, NULL, NULL);
    if (!buf || cch < n) return n;
    WideCharToMultiByte(CP_ACP, 0, w, -1, buf, cch, NULL, NULL);
    return n - 1;
}

/*****************************************************************************
 * Threads, processors, memory
 *****************************************************************************/
VOID WINAPI GetCurrentThreadStackLimits(PULONG_PTR low, PULONG_PTR high)
{
    ULONG_PTR base, limit;
    __asm__ __volatile__("movl %%fs:4, %0\n\tmovl %%fs:8, %1" : "=r"(base), "=r"(limit));
    if (low)  *low  = limit;
    if (high) *high = base;
}

DWORD WINAPI GetProcessIdOfThread(HANDLE thread) { return GetCurrentProcessId(); }
WORD  WINAPI GetActiveProcessorGroupCount(void)  { return 1; }

BOOL WINAPI GetNumaProcessorNode(UCHAR proc, PUCHAR node)
{
    if (node) *node = 0;
    return TRUE;
}

BOOL WINAPI GetPhysicallyInstalledSystemMemory(ULONGLONG *kb)
{
    MEMORYSTATUS ms;
    if (!kb) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatus(&ms);
    *kb = (ULONGLONG)ms.dwTotalPhys / 1024;
    return TRUE;
}

BOOL WINAPI GetFirmwareType(PDWORD type)
{
    if (type) *type = 1; /* FirmwareTypeBios */
    return TRUE;
}

UINT WINAPI GetSystemFirmwareTable(DWORD prov, DWORD id, PVOID buf, DWORD cb)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

UINT WINAPI EnumSystemFirmwareTables(DWORD prov, PVOID buf, DWORD cb)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

BOOL WINAPI IsWow64Process2(HANDLE h, USHORT *proc, USHORT *native)
{
    if (proc)   *proc   = 0;       /* IMAGE_FILE_MACHINE_UNKNOWN: not WOW64 */
    if (native) *native = 0x014C;  /* IMAGE_FILE_MACHINE_I386 */
    return TRUE;
}

BOOL WINAPI Wow64DisableWow64FsRedirection(PVOID *old)
{
    if (old) *old = NULL;
    return TRUE;
}

BOOL    WINAPI Wow64RevertWow64FsRedirection(PVOID old)      { return TRUE; }
BOOLEAN WINAPI Wow64EnableWow64FsRedirection(BOOLEAN enable) { return TRUE; }

UINT WINAPI GetSystemWow64DirectoryW(LPWSTR buf, UINT cch)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

UINT WINAPI GetSystemWow64DirectoryA(LPSTR buf, UINT cch)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

LPVOID WINAPI TlsGetValue2(DWORD index) { return TlsGetValue(index); }

/*****************************************************************************
 * Toolhelp module list: not available
 *****************************************************************************/
BOOL WINAPI Module32FirstW(HANDLE snap, PVOID me) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
BOOL WINAPI Module32NextW(HANDLE snap, PVOID me)  { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
/* Module32First/Module32Next: toolhelp.cpp */

BOOL WINAPI K32EnumProcesses(DWORD *pids, DWORD cb, DWORD *needed)
{
    if (pids && cb >= sizeof(DWORD)) pids[0] = GetCurrentProcessId();
    if (needed) *needed = sizeof(DWORD);
    return TRUE;
}

/*****************************************************************************
 * Synchronization objects with flags
 *****************************************************************************/
HANDLE WINAPI CreateMutexExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD access)
{
    return CreateMutexW(sa, (flags & 1) ? TRUE : FALSE, name);    /* CREATE_MUTEX_INITIAL_OWNER */
}

HANDLE WINAPI CreateMutexExA(LPSECURITY_ATTRIBUTES sa, LPCSTR name, DWORD flags, DWORD access)
{
    return CreateMutexA(sa, (flags & 1) ? TRUE : FALSE, name);
}

HANDLE WINAPI CreateEventExA(LPSECURITY_ATTRIBUTES sa, LPCSTR name, DWORD flags, DWORD access)
{
    return CreateEventA(sa, (flags & 1) ? TRUE : FALSE,           /* CREATE_EVENT_MANUAL_RESET */
                        (flags & 2) ? TRUE : FALSE, name);         /* CREATE_EVENT_INITIAL_SET */
}

HANDLE WINAPI CreateSemaphoreExA(LPSECURITY_ATTRIBUTES sa, LONG init, LONG max,
                                 LPCSTR name, DWORD flags, DWORD access)
{
    return CreateSemaphoreA(sa, init, max, name);
}

/*****************************************************************************
 * Locale names
 *****************************************************************************/
static int w7LocaleName(LCID lcid, LPWSTR buf, int cch)
{
    WCHAR lang[16], ctry[16], name[40];
    int   n;
    if (!GetLocaleInfoW(lcid, 0x59 /* LOCALE_SISO639LANGNAME */, lang, 16)) return 0;
    if (!GetLocaleInfoW(lcid, 0x5A /* LOCALE_SISO3166CTRYNAME */, ctry, 16)) return 0;
    lstrcpyW(name, lang);
    n = lstrlenW(name);
    name[n] = '-';
    lstrcpyW(name + n + 1, ctry);
    n = lstrlenW(name) + 1;
    if (!buf || !cch) return n;
    if (cch < n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    lstrcpyW(buf, name);
    return n;
}

/*****************************************************************************
 * Patch 628: locale names <-> LCIDs (Vista+), imported by LibreOffice 26
 * (ICU 78, i18nlangtag). Unknown names give 0 with ERROR_INVALID_PARAMETER,
 * ICU then uses its own tables. es-ES is 0x0C0A; 0x040A (traditional sort)
 * gives the same name.
 *****************************************************************************/
static const struct { WORD lcid; const char *name; } w7Loc628[] = {
    {0x0401,"ar-SA"}, {0x0801,"ar-IQ"}, {0x0C01,"ar-EG"}, {0x1001,"ar-LY"}, {0x1401,"ar-DZ"},
    {0x1801,"ar-MA"}, {0x1C01,"ar-TN"}, {0x2001,"ar-OM"}, {0x2401,"ar-YE"}, {0x2801,"ar-SY"},
    {0x2C01,"ar-JO"}, {0x3001,"ar-LB"}, {0x3401,"ar-KW"}, {0x3801,"ar-AE"}, {0x3C01,"ar-BH"},
    {0x4001,"ar-QA"}, {0x0402,"bg-BG"}, {0x0403,"ca-ES"}, {0x0404,"zh-TW"}, {0x0804,"zh-CN"},
    {0x0C04,"zh-HK"}, {0x1004,"zh-SG"}, {0x1404,"zh-MO"}, {0x0405,"cs-CZ"}, {0x0406,"da-DK"},
    {0x0407,"de-DE"}, {0x0807,"de-CH"}, {0x0C07,"de-AT"}, {0x1007,"de-LU"}, {0x1407,"de-LI"},
    {0x0408,"el-GR"}, {0x0409,"en-US"}, {0x0809,"en-GB"}, {0x0C09,"en-AU"}, {0x1009,"en-CA"},
    {0x1409,"en-NZ"}, {0x1809,"en-IE"}, {0x1C09,"en-ZA"}, {0x2009,"en-JM"}, {0x2809,"en-BZ"},
    {0x2C09,"en-TT"}, {0x3009,"en-ZW"}, {0x3409,"en-PH"}, {0x3C09,"en-HK"}, {0x4009,"en-IN"},
    {0x4409,"en-MY"}, {0x4809,"en-SG"}, {0x4C09,"en-AE"}, {0x040A,"es-ES"}, {0x0C0A,"es-ES"}, {0x080A,"es-MX"},
    {0x100A,"es-GT"}, {0x140A,"es-CR"}, {0x180A,"es-PA"}, {0x1C0A,"es-DO"},
    {0x200A,"es-VE"}, {0x240A,"es-CO"}, {0x280A,"es-PE"}, {0x2C0A,"es-AR"}, {0x300A,"es-EC"},
    {0x340A,"es-CL"}, {0x380A,"es-UY"}, {0x3C0A,"es-PY"}, {0x400A,"es-BO"}, {0x440A,"es-SV"},
    {0x480A,"es-HN"}, {0x4C0A,"es-NI"}, {0x500A,"es-PR"}, {0x540A,"es-US"}, {0x5C0A,"es-CU"},
    {0x040B,"fi-FI"}, {0x040C,"fr-FR"}, {0x080C,"fr-BE"}, {0x0C0C,"fr-CA"}, {0x100C,"fr-CH"},
    {0x140C,"fr-LU"}, {0x180C,"fr-MC"}, {0x200C,"fr-RE"}, {0x240C,"fr-CD"}, {0x280C,"fr-SN"},
    {0x2C0C,"fr-CM"}, {0x300C,"fr-CI"}, {0x340C,"fr-ML"}, {0x380C,"fr-MA"}, {0x3C0C,"fr-HT"},
    {0x040D,"he-IL"}, {0x040E,"hu-HU"}, {0x040F,"is-IS"}, {0x0410,"it-IT"}, {0x0810,"it-CH"},
    {0x0411,"ja-JP"}, {0x0412,"ko-KR"}, {0x0413,"nl-NL"}, {0x0813,"nl-BE"}, {0x0414,"nb-NO"},
    {0x0814,"nn-NO"}, {0x0415,"pl-PL"}, {0x0416,"pt-BR"}, {0x0816,"pt-PT"}, {0x0417,"rm-CH"},
    {0x0418,"ro-RO"}, {0x0818,"ro-MD"}, {0x0419,"ru-RU"}, {0x0819,"ru-MD"}, {0x041A,"hr-HR"},
    {0x101A,"hr-BA"}, {0x141A,"bs-Latn-BA"}, {0x241A,"sr-Latn-RS"}, {0x281A,"sr-Cyrl-RS"},
    {0x041B,"sk-SK"}, {0x041C,"sq-AL"}, {0x041D,"sv-SE"}, {0x081D,"sv-FI"}, {0x041E,"th-TH"},
    {0x041F,"tr-TR"}, {0x0420,"ur-PK"}, {0x0820,"ur-IN"}, {0x0421,"id-ID"}, {0x0422,"uk-UA"},
    {0x0423,"be-BY"}, {0x0424,"sl-SI"}, {0x0425,"et-EE"}, {0x0426,"lv-LV"}, {0x0427,"lt-LT"},
    {0x0429,"fa-IR"}, {0x042A,"vi-VN"}, {0x042B,"hy-AM"}, {0x042C,"az-Latn-AZ"}, {0x042D,"eu-ES"},
    {0x042F,"mk-MK"}, {0x0430,"st-ZA"}, {0x0431,"ts-ZA"}, {0x0432,"tn-ZA"}, {0x0832,"tn-BW"},
    {0x0433,"ve-ZA"}, {0x0434,"xh-ZA"}, {0x0435,"zu-ZA"}, {0x0436,"af-ZA"}, {0x0437,"ka-GE"},
    {0x0438,"fo-FO"}, {0x0439,"hi-IN"}, {0x043A,"mt-MT"}, {0x043B,"se-NO"}, {0x083B,"se-SE"},
    {0x0C3B,"se-FI"}, {0x083C,"ga-IE"}, {0x043E,"ms-MY"}, {0x083E,"ms-BN"}, {0x043F,"kk-KZ"},
    {0x0440,"ky-KG"}, {0x0441,"sw-KE"}, {0x0442,"tk-TM"}, {0x0443,"uz-Latn-UZ"}, {0x0444,"tt-RU"},
    {0x0445,"bn-IN"}, {0x0845,"bn-BD"}, {0x0446,"pa-IN"}, {0x0846,"pa-PK"}, {0x0447,"gu-IN"},
    {0x0448,"or-IN"}, {0x0449,"ta-IN"}, {0x0849,"ta-LK"}, {0x044A,"te-IN"}, {0x044B,"kn-IN"},
    {0x044C,"ml-IN"}, {0x044D,"as-IN"}, {0x044E,"mr-IN"}, {0x044F,"sa-IN"}, {0x0450,"mn-MN"},
    {0x0451,"bo-CN"}, {0x0C51,"dz-BT"}, {0x0452,"cy-GB"}, {0x0453,"km-KH"}, {0x0454,"lo-LA"},
    {0x0455,"my-MM"}, {0x0456,"gl-ES"}, {0x0859,"sd-PK"}, {0x045B,"si-LK"}, {0x045E,"am-ET"},
    {0x0860,"ks-IN"}, {0x0461,"ne-NP"}, {0x0861,"ne-IN"}, {0x0462,"fy-NL"}, {0x0463,"ps-AF"},
    {0x0465,"dv-MV"}, {0x0467,"ff-NG"}, {0x0867,"ff-SN"}, {0x0468,"ha-Latn-NG"}, {0x046A,"yo-NG"},
    {0x046D,"ba-RU"}, {0x046E,"lb-LU"}, {0x046F,"kl-GL"}, {0x0470,"ig-NG"}, {0x0471,"kr-NG"},
    {0x0472,"om-ET"}, {0x0473,"ti-ET"}, {0x0873,"ti-ER"}, {0x0474,"gn-PY"}, {0x0476,"la-VA"},
    {0x0477,"so-SO"}, {0x0478,"ii-CN"}, {0x047E,"br-FR"}, {0x0480,"ug-CN"}, {0x0481,"mi-NZ"},
    {0x0482,"oc-FR"}, {0x0483,"co-FR"}, {0x0487,"rw-RW"}, {0x0488,"wo-SN"}, {0x0491,"gd-GB"},
    {0x0492,"ku-IQ"}
};
#define W7_NLOC628        ((int)(sizeof(w7Loc628) / sizeof(w7Loc628[0])))
#define W7_NEUTRAL628     0x08000000                /* LOCALE_ALLOW_NEUTRAL_NAMES */

static int w7LocEq628(LPCWSTR w, const char *a, int n)   /* n: length to compare, w has to end there */
{
    int i;
    for (i = 0; i < n; i++) {
        WCHAR c = w[i];
        char  d = a[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c == '_') c = '-';
        if (d >= 'A' && d <= 'Z') d += 32;
        if (c != (WCHAR)(unsigned char)d) return 0;
    }
    return w[n] == 0;
}
static int w7LangLen628(const char *a) { const char *p = strchr(a, '-'); return p ? (int)(p - a) : (int)strlen(a); }

LCID WINAPI LocaleNameToLCID(LPCWSTR name, DWORD flags)
{
    int i, hit = -1;
    if (!name) return GetUserDefaultLCID();                              /* LOCALE_NAME_USER_DEFAULT */
    if (!name[0]) return 0x7F;                                           /* LOCALE_NAME_INVARIANT */
    if (w7LocEq628(name, "!x-sys-default-locale", 21)) return GetSystemDefaultLCID();
    for (i = 0; i < W7_NLOC628; i++) {
        if (w7Loc628[i].lcid != 0x040A && w7LocEq628(name, w7Loc628[i].name, strlen(w7Loc628[i].name)))
            return w7Loc628[i].lcid;
        if (w7LocEq628(name, w7Loc628[i].name, w7LangLen628(w7Loc628[i].name)) &&
            (hit < 0 || w7Loc628[hit].lcid == 0x040A)) hit = i;          /* only the language: "de" */
    }
    if (hit >= 0) return (flags & W7_NEUTRAL628) ? (w7Loc628[hit].lcid & 0x3FF) : w7Loc628[hit].lcid;
    SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}

int WINAPI LCIDToLocaleName(LCID lcid, LPWSTR buf, int cch, DWORD flags)
{
    const char *s = NULL;
    int   i, n = 0;
    if (cch < 0 || (cch > 0 && !buf)) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    lcid &= 0xFFFF;                                                      /* without the sort order */
    if (lcid == 0 || lcid == 0x400) lcid = GetUserDefaultLCID() & 0xFFFF;
    else if (lcid == 0x800)         lcid = GetSystemDefaultLCID() & 0xFFFF;
    if (lcid == 0x7F) s = "";
    for (i = 0; i < W7_NLOC628 && !s; i++) {
        if (w7Loc628[i].lcid == lcid) { s = w7Loc628[i].name; n = strlen(s); }
        else if (lcid < 0x400 && (DWORD)(w7Loc628[i].lcid & 0x3FF) == lcid) {
            s = w7Loc628[i].name;
            n = (flags & W7_NEUTRAL628) ? w7LangLen628(s) : (int)strlen(s);
        }
    }
    if (!s) return w7LocaleName(lcid, buf, cch);
    if (!cch) return n + 1;
    if (cch < n + 1) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (i = 0; i < n; i++) buf[i] = (WCHAR)(unsigned char)s[i];
    buf[n] = 0;
    return n + 1;
}

int WINAPI GetNumberFormatEx(LPCWSTR name, DWORD flags, LPCWSTR value, const NUMBERFMTW *fmt, LPWSTR buf, int cch)
{
    LCID lcid = LocaleNameToLCID(name, 0);
    if (!lcid) return 0;
    return GetNumberFormatW(lcid, flags, value, fmt, buf, cch);
}

int WINAPI GetCurrencyFormatEx(LPCWSTR name, DWORD flags, LPCWSTR value, const CURRENCYFMTW *fmt, LPWSTR buf, int cch)
{
    LCID lcid = LocaleNameToLCID(name, 0);
    if (!lcid) return 0;
    return GetCurrencyFormatW(lcid, flags, value, fmt, buf, cch);
}

int WINAPI GetSystemDefaultLocaleName(LPWSTR buf, int cch)
{
    return w7LocaleName(GetSystemDefaultLCID(), buf, cch);
}

LANGID WINAPI GetSystemDefaultUILanguage(void) { return GetUserDefaultUILanguage(); }
LANGID WINAPI GetThreadUILanguage(void)        { return GetUserDefaultUILanguage(); }

/*****************************************************************************
 * EnumUILanguages (Windows 2000+): one installed UI language, the user's.
 * Flags 0 / MUI_LANGUAGE_ID (0x4): 4-digit hex LANGID ("0407").
 * MUI_LANGUAGE_NAME (0x8): locale name ("de-DE").
 * LibreOffice's MSI helper DLL imports the A form (patch 328).
 *****************************************************************************/
typedef BOOL (CALLBACK *W7_UILANGPROCA)(LPSTR, LONG_PTR);
typedef BOOL (CALLBACK *W7_UILANGPROCW)(LPWSTR, LONG_PTR);

BOOL WINAPI EnumUILanguagesW(W7_UILANGPROCW proc, DWORD flags, LONG_PTR param)
{
    WCHAR buf[40];
    LANGID lang = GetUserDefaultUILanguage();
    if (!proc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (flags & 0x8) {
        if (!w7LocaleName(MAKELCID(lang, SORT_DEFAULT), buf, 40))
            return FALSE;
    } else {
        static const char hex[] = "0123456789abcdef";
        buf[0] = hex[(lang >> 12) & 15]; buf[1] = hex[(lang >> 8) & 15];
        buf[2] = hex[(lang >> 4) & 15];  buf[3] = hex[lang & 15];
        buf[4] = 0;
    }
    OdinTraceW("UIL328-w", buf, flags, lang);
    proc(buf, param);
    return TRUE;
}

BOOL WINAPI EnumUILanguagesA(W7_UILANGPROCA proc, DWORD flags, LONG_PTR param)
{
    WCHAR wbuf[40];
    char  buf[40];
    LANGID lang = GetUserDefaultUILanguage();
    if (!proc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (flags & 0x8) {
        int i;
        if (!w7LocaleName(MAKELCID(lang, SORT_DEFAULT), wbuf, 40))
            return FALSE;
        for (i = 0; wbuf[i] && i < 40 - 1; i++) buf[i] = (char)wbuf[i];
        buf[i] = 0;
    } else {
        static const char hex[] = "0123456789abcdef";
        buf[0] = hex[(lang >> 12) & 15]; buf[1] = hex[(lang >> 8) & 15];
        buf[2] = hex[(lang >> 4) & 15];  buf[3] = hex[lang & 15];
        buf[4] = 0;
    }
    OdinTrace("UIL328-a", buf, flags, lang);
    proc(buf, param);
    return TRUE;
}

BOOL WINAPI GetComputerNameExW(DWORD type, LPWSTR buf, LPDWORD size)
{
    return GetComputerNameW(buf, size);
}

BOOL WINAPI VerifyVersionInfoA(LPOSVERSIONINFOEXA info, DWORD mask, DWORDLONG cond)
{
    OSVERSIONINFOEXW w;
    if (!info) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    memset(&w, 0, sizeof(w));
    w.dwOSVersionInfoSize = sizeof(w);
    w.dwMajorVersion    = info->dwMajorVersion;
    w.dwMinorVersion    = info->dwMinorVersion;
    w.dwBuildNumber     = info->dwBuildNumber;
    w.dwPlatformId      = info->dwPlatformId;
    w.wServicePackMajor = info->wServicePackMajor;
    w.wServicePackMinor = info->wServicePackMinor;
    return VerifyVersionInfoW(&w, mask, cond);
}

BOOL WINAPI GetTimeZoneInformationForYear(USHORT year, PVOID dtzi, LPTIME_ZONE_INFORMATION tzi)
{
    if (!tzi) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    return GetTimeZoneInformation(tzi) != TIME_ZONE_ID_INVALID;
}

/*****************************************************************************
 * Registry helpers of Vista+
 *****************************************************************************/
#define W7_RRF_RT_ANY          0x0000FFFF
#define W7_RRF_NOEXPAND        0x10000000
#define W7_RRF_ZEROONFAILURE   0x20000000

static BOOL w7TypeOk(DWORD type, DWORD flags)
{
    DWORD bit;
    if ((flags & W7_RRF_RT_ANY) == W7_RRF_RT_ANY) return TRUE;
    bit = (type < 16) ? (1UL << type) : 0;     /* RRF_RT_REG_SZ = 2 = 1<<REG_SZ, ... */
    return (flags & bit) != 0;
}

LONG WINAPI RegGetValueW(HKEY key, LPCWSTR sub, LPCWSTR value, DWORD flags,
                         LPDWORD type, PVOID data, LPDWORD cb)
{
    HKEY  hk = key;
    DWORD t = 0;
    LONG  rc;

    if (sub && sub[0]) {
        rc = RegOpenKeyExW(key, sub, 0, KEY_QUERY_VALUE, &hk);
        if (rc) return rc;
    }
    rc = RegQueryValueExW(hk, value, NULL, &t, (LPBYTE)data, cb);
    if (hk != key) RegCloseKey(hk);
    if (rc == 0 && !w7TypeOk(t, flags)) rc = ERROR_UNSUPPORTED_TYPE;
    if (rc && (flags & W7_RRF_ZEROONFAILURE) && data && cb) memset(data, 0, *cb);
    if (type) *type = t;
    return rc;
}

LONG WINAPI RegGetValueA(HKEY key, LPCSTR sub, LPCSTR value, DWORD flags,
                         LPDWORD type, PVOID data, LPDWORD cb)
{
    HKEY  hk = key;
    DWORD t = 0;
    LONG  rc;

    if (sub && sub[0]) {
        rc = RegOpenKeyExA(key, sub, 0, KEY_QUERY_VALUE, &hk);
        if (rc) return rc;
    }
    rc = RegQueryValueExA(hk, value, NULL, &t, (LPBYTE)data, cb);
    if (hk != key) RegCloseKey(hk);
    if (rc == 0 && !w7TypeOk(t, flags)) rc = ERROR_UNSUPPORTED_TYPE;
    if (rc && (flags & W7_RRF_ZEROONFAILURE) && data && cb) memset(data, 0, *cb);
    if (type) *type = t;
    return rc;
}

LONG WINAPI RegDeleteKeyExW(HKEY key, LPCWSTR sub, DWORD sam, DWORD res)
{
    return RegDeleteKeyW(key, sub);
}

LONG WINAPI RegDeleteKeyExA(HKEY key, LPCSTR sub, DWORD sam, DWORD res)
{
    return RegDeleteKeyA(key, sub);
}

LONG WINAPI RegDeleteTreeW(HKEY key, LPCWSTR sub)
{
    HKEY  hk = key;
    WCHAR name[256];
    DWORD n;
    LONG  rc;

    if (sub && sub[0]) {
        rc = RegOpenKeyExW(key, sub, 0, KEY_ALL_ACCESS, &hk);
        if (rc) return rc;
    }
    for (;;) {
        n = 256;
        if (RegEnumKeyExW(hk, 0, name, &n, NULL, NULL, NULL, NULL) != 0) break;
        if (RegDeleteTreeW(hk, name) != 0) break;
    }
    if (hk != key) {
        RegCloseKey(hk);
        return RegDeleteKeyW(key, sub);
    }
    return 0;
}

LONG WINAPI RegDeleteTreeA(HKEY key, LPCSTR sub)
{
    WCHAR w[MAX_PATH];
    if (!sub) return RegDeleteTreeW(key, NULL);
    MultiByteToWideChar(CP_ACP, 0, sub, -1, w, MAX_PATH);
    return RegDeleteTreeW(key, w);
}

/*****************************************************************************
 * Security tokens: these live in ADVAPI32 (KERNEL32 forwards on Windows 7+)
 *****************************************************************************/
typedef BOOL (WINAPI *PFN_OPT)(HANDLE, DWORD, PHANDLE);
typedef BOOL (WINAPI *PFN_OTT)(HANDLE, DWORD, BOOL, PHANDLE);

BOOL WINAPI OpenProcessToken(HANDLE proc, DWORD access, PHANDLE tok)
{
    PFN_OPT fn = (PFN_OPT)GetProcAddress(LoadLibraryA("ADVAPI32.DLL"), "OpenProcessToken");
    if (fn) return fn(proc, access, tok);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI OpenThreadToken(HANDLE thread, DWORD access, BOOL self, PHANDLE tok)
{
    PFN_OTT fn = (PFN_OTT)GetProcAddress(LoadLibraryA("ADVAPI32.DLL"), "OpenThreadToken");
    if (fn) return fn(thread, access, self, tok);
    SetLastError(ERROR_NO_TOKEN);
    return FALSE;
}

/*****************************************************************************
 * Multimedia timer functions that KERNEL32 exports on Windows 8+
 *****************************************************************************/
DWORD WINAPI timeGetTime(void)              { return GetTickCount(); }
UINT  WINAPI timeBeginPeriod(UINT period)   { return 0; }
UINT  WINAPI timeEndPeriod(UINT period)     { return 0; }

MMRESULT WINAPI timeGetDevCaps(LPTIMECAPS caps, UINT cb)
{
    if (!caps || cb < 8) return 97; /* TIMERR_NOCANDO */
    ((UINT *)caps)[0] = 1;          /* wPeriodMin */
    ((UINT *)caps)[1] = 1000000;    /* wPeriodMax */
    return 0;
}

} /* extern "C" */

/*****************************************************************************
 * RtlCaptureContext(CONTEXT *): registers of the caller, as after its return
 * (x86 CONTEXT: Edi 9C, Esi A0, Ebx A4, Edx A8, Ecx AC, Eax B0, Ebp B4,
 * Eip B8, SegCs BC, EFlags C0, Esp C4, SegSs C8, SegGs 8C .. SegDs 98)
 *****************************************************************************/
__asm__(
    ".text\n"
    ".globl _RtlCaptureContext@4\n"
    "_RtlCaptureContext@4:\n"
    "    pushl %ebx\n"
    "    movl  8(%esp), %ebx\n"
    "    movl  %eax, 0xB0(%ebx)\n"
    "    movl  %ecx, 0xAC(%ebx)\n"
    "    movl  %edx, 0xA8(%ebx)\n"
    "    movl  (%esp), %eax\n"
    "    movl  %eax, 0xA4(%ebx)\n"
    "    movl  %esi, 0xA0(%ebx)\n"
    "    movl  %edi, 0x9C(%ebx)\n"
    "    movl  %ebp, 0xB4(%ebx)\n"
    "    movl  4(%esp), %eax\n"
    "    movl  %eax, 0xB8(%ebx)\n"
    "    leal  12(%esp), %eax\n"
    "    movl  %eax, 0xC4(%ebx)\n"
    "    pushfl\n"
    "    popl  %eax\n"
    "    movl  %eax, 0xC0(%ebx)\n"
    "    xorl  %eax, %eax\n"
    "    movw  %cs, %ax\n"
    "    movl  %eax, 0xBC(%ebx)\n"
    "    movw  %ss, %ax\n"
    "    movl  %eax, 0xC8(%ebx)\n"
    "    movw  %ds, %ax\n"
    "    movl  %eax, 0x98(%ebx)\n"
    "    movw  %es, %ax\n"
    "    movl  %eax, 0x94(%ebx)\n"
    "    movw  %fs, %ax\n"
    "    movl  %eax, 0x90(%ebx)\n"
    "    movw  %gs, %ax\n"
    "    movl  %eax, 0x8C(%ebx)\n"
    "    movl  $0x00010007, (%ebx)\n"   /* CONTEXT_FULL */
    "    popl  %ebx\n"
    "    ret   $4\n"
);
