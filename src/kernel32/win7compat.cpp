/*
 * KERNEL32 compatibility shims for APIs introduced after Windows Vista
 * (Windows 7 .. 10) that modern Win32 programs import directly.  The Odin32 PE
 * loader resolves every import when the module is loaded and an import that
 * cannot be resolved ends in the "non-existing api" message box (or in a
 * program that never starts), so each function the Microsoft C/C++ runtimes
 * and the OpenJDK 17 binaries import has to exist even if only as a cleanly
 * failing stub.  Added together with vistacompat.cpp.
 *
 * Real implementations: GlobalMemoryStatusEx, GetComputerNameExA,
 * GetDynamicTimeZoneInformation, TzSpecificLocalTimeToSystemTime (fixed
 * bias, no DST rules), CreateEventExW/CreateSemaphoreExW, GetQueuedCompletionStatusEx
 * (one entry per call), SetFileInformationByHandle (end-of-file and basic
 * times only), the NUMA queries (a single node) and the small constants
 * (IsWow64Process, GetLargePageMinimum, ...).
 *
 * Stubs that fail with ERROR_CALL_NOT_IMPLEMENTED: symbolic links, file
 * streams, ReOpenFile, the thread pool timer/wait objects, PSAPI module
 * enumeration.
 */
#include <os2win.h>
#include <winnls.h>
#include "odintrace.h"
#include <string.h>
#include <stdlib.h>
#include <win/thread.h>
#include <wprocess.h>
typedef VOID (WINAPI *LPFIBER_START_ROUTINE)(LPVOID);
#ifndef ERROR_ALREADY_FIBER
#define ERROR_ALREADY_FIBER 1280
#define ERROR_ALREADY_THREAD 1281
#endif

#define W7_ERROR_NOT_IMPL   ERROR_CALL_NOT_IMPLEMENTED

typedef struct {
    DWORD     dwLength;
    DWORD     dwMemoryLoad;
    ULONGLONG ullTotalPhys;
    ULONGLONG ullAvailPhys;
    ULONGLONG ullTotalPageFile;
    ULONGLONG ullAvailPageFile;
    ULONGLONG ullTotalVirtual;
    ULONGLONG ullAvailVirtual;
    ULONGLONG ullAvailExtendedVirtual;
} W7_MEMORYSTATUSEX;

typedef struct {
    LONG       Bias;
    WCHAR      StandardName[32];
    SYSTEMTIME StandardDate;
    LONG       StandardBias;
    WCHAR      DaylightName[32];
    SYSTEMTIME DaylightDate;
    LONG       DaylightBias;
    WCHAR      TimeZoneKeyName[128];
    BOOLEAN    DynamicDaylightTimeDisabled;
} W7_DYNAMIC_TZI;

typedef struct {
    DWORD cb;
    DWORD PageFaultCount;
    DWORD PeakWorkingSetSize;
    DWORD WorkingSetSize;
    DWORD QuotaPeakPagedPoolUsage;
    DWORD QuotaPagedPoolUsage;
    DWORD QuotaPeakNonPagedPoolUsage;
    DWORD QuotaNonPagedPoolUsage;
    DWORD PagefileUsage;
    DWORD PeakPagefileUsage;
} W7_PROCESS_MEMORY_COUNTERS;

typedef struct {
    ULONG_PTR Internal;
    ULONG_PTR InternalHigh;
    union { struct { DWORD Offset; DWORD OffsetHigh; }; PVOID Pointer; };
    HANDLE    hEvent;
} W7_OVERLAPPED;

typedef struct {
    ULONG_PTR     lpCompletionKey;
    W7_OVERLAPPED *lpOverlapped;
    ULONG_PTR     Internal;
    DWORD         dwNumberOfBytesTransferred;
} W7_OVERLAPPED_ENTRY;

extern "C" {

/*****************************************************************************
 * Memory of other processes is not accessible: only the calling process works
 *****************************************************************************/
LPVOID WINAPI VirtualAllocEx(HANDLE hProcess, LPVOID addr, DWORD size, DWORD type, DWORD protect)
{
    if(hProcess != GetCurrentProcess() && hProcess != (HANDLE)0) {
        SetLastError(W7_ERROR_NOT_IMPL);
        return NULL;
    }
    return VirtualAlloc(addr, size, type, protect);
}

BOOL WINAPI VirtualFreeEx(HANDLE hProcess, LPVOID addr, DWORD size, DWORD type)
{
    if(hProcess != GetCurrentProcess() && hProcess != (HANDLE)0) {
        SetLastError(W7_ERROR_NOT_IMPL);
        return FALSE;
    }
    return VirtualFree(addr, size, type);
}

/*****************************************************************************
 * Fibers
 *****************************************************************************/
/* IsThreadAFiber: implemented in fiber.cpp */

/*****************************************************************************
 * Time zones
 *****************************************************************************/
BOOL WINAPI TzSpecificLocalTimeToSystemTime(const TIME_ZONE_INFORMATION *tzi,
                                            const SYSTEMTIME *local, SYSTEMTIME *utc)
{
    TIME_ZONE_INFORMATION cur;
    FILETIME   ft;
    ULONGLONG  t;
    LONG       bias;
    DWORD      id;

    if(!local || !utc) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(!tzi) {
        id  = GetTimeZoneInformation(&cur);
        tzi = &cur;
    }
    else id = TIME_ZONE_ID_STANDARD;

    bias = tzi->Bias;
    //no transition rules evaluated: use the daylight bias only when the active zone says so
    if(id == TIME_ZONE_ID_DAYLIGHT) bias += tzi->DaylightBias;
    else                            bias += tzi->StandardBias;

    if(!SystemTimeToFileTime(local, &ft))
        return FALSE;
    t  = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    t += (LONGLONG)bias * 60 * 10000000;       //UTC = local + bias
    ft.dwLowDateTime  = (DWORD)t;
    ft.dwHighDateTime = (DWORD)(t >> 32);
    return FileTimeToSystemTime(&ft, utc);
}

DWORD WINAPI GetDynamicTimeZoneInformation(W7_DYNAMIC_TZI *dtzi)
{
    TIME_ZONE_INFORMATION tzi;
    DWORD id;

    if(!dtzi) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return TIME_ZONE_ID_INVALID;
    }
    id = GetTimeZoneInformation(&tzi);
    memset(dtzi, 0, sizeof(*dtzi));
    dtzi->Bias         = tzi.Bias;
    dtzi->StandardBias = tzi.StandardBias;
    dtzi->DaylightBias = tzi.DaylightBias;
    dtzi->StandardDate = tzi.StandardDate;
    dtzi->DaylightDate = tzi.DaylightDate;
    memcpy(dtzi->StandardName, tzi.StandardName, sizeof(dtzi->StandardName));
    memcpy(dtzi->DaylightName, tzi.DaylightName, sizeof(dtzi->DaylightName));
    return id;
}

/*****************************************************************************
 * Memory
 *****************************************************************************/
BOOL WINAPI GlobalMemoryStatusEx(W7_MEMORYSTATUSEX *ms)
{
    MEMORYSTATUS old;

    if(!ms || ms->dwLength != sizeof(W7_MEMORYSTATUSEX)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    old.dwLength = sizeof(old);
    GlobalMemoryStatus(&old);
    ms->dwMemoryLoad            = old.dwMemoryLoad;
    ms->ullTotalPhys            = old.dwTotalPhys;
    ms->ullAvailPhys            = old.dwAvailPhys;
    ms->ullTotalPageFile        = old.dwTotalPageFile;
    ms->ullAvailPageFile        = old.dwAvailPageFile;
    ms->ullTotalVirtual         = old.dwTotalVirtual;
    ms->ullAvailVirtual         = old.dwAvailVirtual;
    ms->ullAvailExtendedVirtual = 0;
    return TRUE;
}

SIZE_T WINAPI GetLargePageMinimum(void)
{
    return 0;                                   //large pages are not supported
}

BOOL WINAPI GetNumaHighestNodeNumber(PULONG highest)
{
    if(!highest) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *highest = 0;                               //one NUMA node
    return TRUE;
}

BOOL WINAPI GetNumaNodeProcessorMask(UCHAR node, ULONGLONG *mask)
{
    DWORD procmask = 0, sysmask = 0;

    if(node != 0 || !mask) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    GetProcessAffinityMask(GetCurrentProcess(), &procmask, &sysmask);
    *mask = sysmask;
    return TRUE;
}

LPVOID WINAPI VirtualAllocExNuma(HANDLE hProcess, LPVOID addr, SIZE_T size,
                                 DWORD type, DWORD protect, DWORD node)
{
    return VirtualAllocEx(hProcess, addr, size, type, protect);
}

/*****************************************************************************
 * Process / system information
 *****************************************************************************/
BOOL WINAPI IsWow64Process(HANDLE hProcess, PBOOL wow64)
{
    if(!wow64) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *wow64 = FALSE;
    return TRUE;
}

BOOL WINAPI ProcessIdToSessionId(DWORD pid, DWORD *session)
{
    if(!session) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *session = 0;
    return TRUE;
}

extern "C" DWORD OdinOpenProcessPid(HANDLE h);       // process.cpp
extern "C" DWORD OdinChildProcessPid(HANDLE h);
DWORD WINAPI GetProcessId(HANDLE hProcess)
{
    DWORD pid = OdinOpenProcessPid(hProcess);   //pseudo handle or OpenProcess handle
    if(!pid) pid = OdinChildProcessPid(hProcess);   //patch 530: CreateProcess handle
    if(pid) return pid;
    SetLastError(ERROR_INVALID_HANDLE);         //other process handles carry no id here
    return 0;
}

DWORD WINAPI GetCurrentProcessorNumber(void)
{
    return 0;
}

VOID WINAPI FlushProcessWriteBuffers(void)
{
    __sync_synchronize();
}

HWND WINAPI GetConsoleWindow(void)
{
    return 0;
}

BOOL WINAPI GetComputerNameExA(DWORD nameType, LPSTR buf, LPDWORD size)
{
    char  tmp[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = sizeof(tmp);

    if(!size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(!GetComputerNameA(tmp, &len))
        return FALSE;
    //NetBIOS, DNS host name, DNS domain, FQDN ...: the single name we know
    if(*size <= len) {
        *size = len + 1;
        SetLastError(ERROR_MORE_DATA);
        return FALSE;
    }
    if(buf) {
        memcpy(buf, tmp, len + 1);
    }
    *size = len;
    return TRUE;
}

int WINAPI GetGeoInfoA(DWORD geoId, DWORD geoType, LPSTR data, int cch, WORD lang)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return 0;
}

DWORD WINAPI GetUserGeoID(DWORD geoClass)
{
    return 0xFFFFFFFF;                          //GEOID_NOT_AVAILABLE
}

/*****************************************************************************
 * Patch 342: Windows Error Reporting. Odin has no WER, so excluding an
 * application from it has nothing to do (wer.dll is mapped to kernel32).
 *****************************************************************************/
LONG WINAPI WerAddExcludedApplication(LPCWSTR pwzExeName, BOOL bAllUsers)
{
    OdinTraceW("WER342-exclude", pwzExeName, bAllUsers, 0);
    return 0;   //S_OK
}

/*****************************************************************************
 * Patch 344: IdnToAscii / IdnToUnicode (normaliz.dll, kernel32 on Windows 7+).
 * Labels with non-ASCII characters are lowercased (simple case mapping, no
 * full NFKC nameprep) and Punycode encoded (RFC 3492) with the "xn--" prefix;
 * IdnToUnicode decodes "xn--" labels.  ASCII labels are copied unchanged.
 *****************************************************************************/
#define PUNY_BASE 36
#define PUNY_TMIN 1
#define PUNY_TMAX 26
#define PUNY_SKEW 38
#define PUNY_DAMP 700
#define PUNY_IBIAS 72
#define PUNY_IN   0x80
#define IDN_MAXLABEL 64

static DWORD puny_adapt(DWORD delta, DWORD numpoints, BOOL first)
{
    DWORD k = 0;
    delta = first ? delta / PUNY_DAMP : delta / 2;
    delta += delta / numpoints;
    while(delta > ((PUNY_BASE - PUNY_TMIN) * PUNY_TMAX) / 2) {
        delta /= PUNY_BASE - PUNY_TMIN;
        k += PUNY_BASE;
    }
    return k + (PUNY_BASE - PUNY_TMIN + 1) * delta / (delta + PUNY_SKEW);
}

static WCHAR puny_digit(DWORD d)
{
    return (WCHAR)(d < 26 ? 'a' + d : '0' + d - 26);
}

static int puny_value(WCHAR c)
{
    if(c >= '0' && c <= '9') return c - '0' + 26;
    if(c >= 'a' && c <= 'z') return c - 'a';
    if(c >= 'A' && c <= 'Z') return c - 'A';
    return -1;
}

//encode one label (len chars) to out; returns length or -1
static int puny_encode(const WCHAR *in, int len, WCHAR *out, int max)
{
    DWORD n = PUNY_IN, delta = 0, bias = PUNY_IBIAS, h, b, m, q, k, t;
    WCHAR lab[IDN_MAXLABEL];
    int i, o = 0;

    if(len >= IDN_MAXLABEL) return -1;
    for(i = 0; i < len; i++)
        lab[i] = ((in[i] >= 'A' && in[i] <= 'Z') || (in[i] >= 0xC0 && in[i] <= 0xDE && in[i] != 0xD7)) ? in[i] + 32 : in[i];
    if(max < 4) return -1;
    out[o++] = 'x'; out[o++] = 'n'; out[o++] = '-'; out[o++] = '-';
    for(i = 0; i < len; i++)
        if(lab[i] < 0x80) { if(o >= max) return -1; out[o++] = lab[i]; }
    h = b = o - 4;
    if(b > 0) { if(o >= max) return -1; out[o++] = '-'; }
    while(h < (DWORD)len) {
        m = 0xFFFFFFFF;
        for(i = 0; i < len; i++) if(lab[i] >= n && lab[i] < m) m = lab[i];
        delta += (m - n) * (h + 1);
        n = m;
        for(i = 0; i < len; i++) {
            if(lab[i] < n) delta++;
            if(lab[i] == n) {
                for(q = delta, k = PUNY_BASE; ; k += PUNY_BASE) {
                    t = k <= bias ? PUNY_TMIN : (k >= bias + PUNY_TMAX ? PUNY_TMAX : k - bias);
                    if(q < t) break;
                    if(o >= max) return -1;
                    out[o++] = puny_digit(t + (q - t) % (PUNY_BASE - t));
                    q = (q - t) / (PUNY_BASE - t);
                }
                if(o >= max) return -1;
                out[o++] = puny_digit(q);
                bias = puny_adapt(delta, h + 1, h == b);
                delta = 0;
                h++;
            }
        }
        delta++; n++;
    }
    return o;
}

//decode one label without the "xn--" prefix; returns length or -1
static int puny_decode(const WCHAR *in, int len, WCHAR *out, int max)
{
    DWORD n = PUNY_IN, i = 0, bias = PUNY_IBIAS, oldi, w, k, t;
    int b = -1, j, o = 0, pos, d;

    for(j = 0; j < len; j++) if(in[j] == '-') b = j;
    for(j = 0; j < b; j++) { if(o >= max) return -1; out[o++] = in[j]; }
    for(pos = b + 1; pos < len; ) {
        for(oldi = i, w = 1, k = PUNY_BASE; ; k += PUNY_BASE) {
            if(pos >= len) return -1;
            d = puny_value(in[pos++]);
            if(d < 0) return -1;
            i += d * w;
            t = k <= bias ? PUNY_TMIN : (k >= bias + PUNY_TMAX ? PUNY_TMAX : k - bias);
            if((DWORD)d < t) break;
            w *= PUNY_BASE - t;
        }
        bias = puny_adapt(i - oldi, o + 1, oldi == 0);
        n += i / (o + 1);
        i %= (o + 1);
        if(o >= max || n > 0xFFFF) return -1;
        memmove(out + i + 1, out + i, (o - i) * sizeof(WCHAR));
        out[i++] = (WCHAR)n;
        o++;
    }
    return o;
}

static int idn_convert(BOOL toAscii, LPCWSTR src, int cchSrc, LPWSTR dst, int cchDst)
{
    WCHAR buf[512], lab[IDN_MAXLABEL * 4];
    int len, i, start, o = 0, l, j;
    BOOL ascii, term = FALSE;

    if(!src || cchSrc == 0 || cchSrc < -1 || cchDst < 0 || (cchDst && !dst)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if(cchSrc == -1) { len = lstrlenW(src); term = TRUE; }
    else len = cchSrc;
    for(start = 0; start <= len; ) {
        for(i = start; i < len && src[i] != '.'; i++) ;
        l = i - start;
        ascii = TRUE;
        for(j = 0; j < l; j++) if(src[start + j] >= 0x80) ascii = FALSE;
        if(toAscii && !ascii)
            l = puny_encode(src + start, l, lab, sizeof(lab)/sizeof(WCHAR));
        else
        if(!toAscii && l > 4 && (src[start] | 0x20) == 'x' && (src[start+1] | 0x20) == 'n' &&
           src[start+2] == '-' && src[start+3] == '-')
            l = puny_decode(src + start + 4, l - 4, lab, sizeof(lab)/sizeof(WCHAR));
        else {
            if(l > (int)(sizeof(lab)/sizeof(WCHAR))) l = -1;
            else memcpy(lab, src + start, l * sizeof(WCHAR));
        }
        if(l < 0 || o + l + 1 >= (int)(sizeof(buf)/sizeof(WCHAR))) {
            SetLastError(ERROR_INVALID_NAME);
            return 0;
        }
        memcpy(buf + o, lab, l * sizeof(WCHAR));
        o += l;
        if(i < len) buf[o++] = '.';
        start = i + 1;
    }
    if(term) buf[o++] = 0;
    if(cchDst == 0) return o;
    if(o > cchDst) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    memcpy(dst, buf, o * sizeof(WCHAR));
    return o;
}

int WINAPI IdnToAscii(DWORD dwFlags, LPCWSTR lpUnicodeCharStr, int cchUnicodeChar,
                      LPWSTR lpASCIICharStr, int cchASCIIChar)
{
    int rc = idn_convert(TRUE, lpUnicodeCharStr, cchUnicodeChar, lpASCIICharStr, cchASCIIChar);
    OdinTraceW("IDN344-ascii", lpUnicodeCharStr, rc, dwFlags);
    return rc;
}

int WINAPI IdnToUnicode(DWORD dwFlags, LPCWSTR lpASCIICharStr, int cchASCIIChar,
                        LPWSTR lpUnicodeCharStr, int cchUnicodeChar)
{
    int rc = idn_convert(FALSE, lpASCIICharStr, cchASCIIChar, lpUnicodeCharStr, cchUnicodeChar);
    OdinTraceW("IDN344-unicode", lpASCIICharStr, rc, dwFlags);
    return rc;
}

/*****************************************************************************
 * Patch 347: imported by LibreOffice sal3.dll
 *****************************************************************************/
BOOL WINAPI SetProcessDEPPolicy(DWORD dwFlags)
{
    /* no DEP control on OS/2; accept the request as Windows does */
    OdinTrace("DEP347-set", NULL, dwFlags, 0);
    return TRUE;
}

BOOL WINAPI GetNamedPipeServerProcessId(HANDLE Pipe, PULONG ServerProcessId)
{
    /* the pipe server's process id is not tracked */
    if(ServerProcessId) *ServerProcessId = 0;
    OdinTrace("PIPE347-serverpid", NULL, (DWORD)Pipe, 0);
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

int WINAPI GetLocaleInfoEx(LPCWSTR lpLocaleName, DWORD LCType, LPWSTR lpLCData, int cchData);

int WINAPI GetUserDefaultLocaleName(LPWSTR lpLocaleName, int cchLocaleName)
{
    /* LOCALE_SNAME of the user locale (GetLocaleInfoEx falls back to en-US) */
    return GetLocaleInfoEx(NULL, 0x5C, lpLocaleName, cchLocaleName);
}

int WINAPI ResolveLocaleName(LPCWSTR lpNameToResolve, LPWSTR lpLocaleName, int cchLocaleName)
{
    int len;

    if(lpNameToResolve == NULL || lpNameToResolve[0] == 0)
        return GetUserDefaultLocaleName(lpLocaleName, cchLocaleName);
    /* no locale database: the given name is returned as the resolved name */
    len = lstrlenW(lpNameToResolve) + 1;
    if(cchLocaleName == 0 || lpLocaleName == NULL) return len;
    if(len > cchLocaleName) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    memcpy(lpLocaleName, lpNameToResolve, len * sizeof(WCHAR));
    return len;
}

/*****************************************************************************
 * PSAPI entry points that moved into kernel32 (K32*)
 *****************************************************************************/
BOOL WINAPI K32EnumProcessModules(HANDLE hProcess, HMODULE *mods, DWORD cb, LPDWORD needed)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return FALSE;
}

DWORD WINAPI K32GetModuleFileNameExA(HANDLE hProcess, HMODULE hModule, LPSTR name, DWORD size)
{
    if(hProcess != GetCurrentProcess()) {
        SetLastError(W7_ERROR_NOT_IMPL);
        return 0;
    }
    return GetModuleFileNameA(hModule, name, size);
}

BOOL WINAPI K32GetModuleInformation(HANDLE hProcess, HMODULE hModule, PVOID info, DWORD cb)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return FALSE;
}

BOOL WINAPI K32GetProcessMemoryInfo(HANDLE hProcess, W7_PROCESS_MEMORY_COUNTERS *pmc, DWORD cb)
{
    if(!pmc || cb < sizeof(DWORD)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(pmc, 0, cb < sizeof(*pmc) ? cb : sizeof(*pmc));
    pmc->cb = cb < sizeof(*pmc) ? cb : sizeof(*pmc);
    return TRUE;                                //counters are not tracked: report zero
}

/* QueryWorkingSetEx: Chrome's memory reports ask for each page of its shared memory
 * whether it is resident (else one "CountResidentBytes" error line per region).
 * Committed pages are reported resident (OS/2 has no cheap per-page query). */
typedef struct { PVOID VirtualAddress; ULONG_PTR VirtualAttributes; } W7_WS_EX_INFO;

BOOL WINAPI K32QueryWorkingSetEx(HANDLE hProcess, PVOID pv, DWORD cb)
{
    W7_WS_EX_INFO *e = (W7_WS_EX_INFO *)pv;
    DWORD n, i;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG lo = 1, hi = 0;               /* range of the last VirtualQuery (empty) */

    if(!pv || cb < sizeof(W7_WS_EX_INFO)) {
        SetLastError(ERROR_BAD_LENGTH);
        return FALSE;
    }
    n = cb / sizeof(W7_WS_EX_INFO);
    memset(&mbi, 0, sizeof(mbi));
    for(i = 0; i < n; i++) {
        ULONG a = (ULONG)e[i].VirtualAddress & ~0xFFF;
        ULONG attr = 0;
        if(!(a >= lo && a < hi)) {
            if(VirtualQuery((LPVOID)a, &mbi, sizeof(mbi)) == 0) {
                lo = 1; hi = 0;
                e[i].VirtualAttributes = 0;
                continue;
            }
            lo = (ULONG)mbi.BaseAddress;
            hi = lo + mbi.RegionSize;
        }
        if(mbi.State == MEM_COMMIT) {
            attr  = 1;                                  /* Valid */
            attr |= (mbi.Protect & 0x7FF) << 4;         /* Win32Protection */
            if(mbi.Type == MEM_MAPPED) attr |= (1 << 15) | (1 << 1);   /* Shared, ShareCount 1 */
        }
        e[i].VirtualAttributes = attr;
    }
    return TRUE;
}

USHORT WINAPI RtlCaptureStackBackTrace(ULONG skip, ULONG count, PVOID *frames, PULONG hash)
{
    if(hash) *hash = 0;
    return 0;                                   //no frames captured
}

/*****************************************************************************
 * Synchronisation objects with access/flags parameters
 *****************************************************************************/
HANDLE WINAPI CreateEventExW(LPSECURITY_ATTRIBUTES attr, LPCWSTR name, DWORD flags, DWORD access)
{
    return CreateEventW(attr, (flags & 0x1) != 0, (flags & 0x2) != 0, name);
}

HANDLE WINAPI CreateSemaphoreExW(LPSECURITY_ATTRIBUTES attr, LONG initial, LONG maxcount,
                                 LPCWSTR name, DWORD flags, DWORD access)
{
    return CreateSemaphoreW(attr, initial, maxcount, name);
}

/*****************************************************************************
 * I/O completion: one packet per call
 *****************************************************************************/
BOOL WINAPI GetQueuedCompletionStatusEx(HANDLE port, W7_OVERLAPPED_ENTRY *entries, ULONG count,
                                        PULONG removed, DWORD timeout, BOOL alertable)
{
    DWORD       bytes = 0;
    DWORD       key = 0;
    LPOVERLAPPED ov = NULL;
    BOOL        ok;

    if(!entries || count == 0 || !removed) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    ok = GetQueuedCompletionStatus(port, &bytes, &key, &ov, timeout);
    if(!ok && ov == NULL)
        return FALSE;                           //timeout or error: nothing dequeued
    entries[0].lpCompletionKey            = key;
    entries[0].lpOverlapped               = (W7_OVERLAPPED *)ov;
    entries[0].Internal                   = 0;
    entries[0].dwNumberOfBytesTransferred = bytes;
    *removed = 1;
    return TRUE;
}

BOOL WINAPI SetFileCompletionNotificationModes(HANDLE hFile, UCHAR flags)
{
    return TRUE;                                //packets are always queued: the only mode we have
}

/*****************************************************************************
 * Files
 *****************************************************************************/
BOOL WINAPI SetFileInformationByHandle(HANDLE hFile, DWORD infoClass, LPVOID info, DWORD size)
{
    switch(infoClass)
    {
    case 6:     //FileEndOfFileInfo
        if(size >= sizeof(LONGLONG)) {
            LONG lo = (LONG)((LONGLONG *)info)[0];
            LONG hi = (LONG)(((LONGLONG *)info)[0] >> 32);
            if(SetFilePointer(hFile, lo, &hi, FILE_BEGIN) == 0xFFFFFFFF && GetLastError() != NO_ERROR)
                return FALSE;
            return SetEndOfFile(hFile);
        }
        break;
    case 0: {   //FileBasicInfo: CreationTime, LastAccessTime, LastWriteTime, ChangeTime, Attributes
        if(size >= 4 * sizeof(LONGLONG)) {
            LONGLONG *t = (LONGLONG *)info;
            FILETIME c, a, w;
            c.dwLowDateTime = (DWORD)t[0]; c.dwHighDateTime = (DWORD)(t[0] >> 32);
            a.dwLowDateTime = (DWORD)t[1]; a.dwHighDateTime = (DWORD)(t[1] >> 32);
            w.dwLowDateTime = (DWORD)t[2]; w.dwHighDateTime = (DWORD)(t[2] >> 32);
            return SetFileTime(hFile, t[0] ? &c : NULL, t[1] ? &a : NULL, t[2] ? &w : NULL);
        }
        break;
    }
    default:
        break;
    }
    SetLastError(W7_ERROR_NOT_IMPL);
    return FALSE;
}

HANDLE WINAPI ReOpenFile(HANDLE hOriginal, DWORD access, DWORD share, DWORD flags)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return INVALID_HANDLE_VALUE;
}

BOOL WINAPI FindNextStreamW(HANDLE hFind, LPVOID data)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return FALSE;
}

BOOLEAN WINAPI CreateSymbolicLinkW(LPCWSTR link, LPCWSTR target, DWORD flags)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return FALSE;
}

/*****************************************************************************
 * Thread pool timer and wait objects (the C++ runtime imports them)
 *****************************************************************************/
PVOID WINAPI CreateThreadpoolTimer(PVOID callback, PVOID context, PVOID env)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return NULL;
}

VOID WINAPI SetThreadpoolTimer(PVOID timer, PFILETIME due, DWORD period, DWORD window)
{
}

VOID WINAPI WaitForThreadpoolTimerCallbacks(PVOID timer, BOOL cancelPending)
{
}

VOID WINAPI CloseThreadpoolTimer(PVOID timer)
{
}

PVOID WINAPI CreateThreadpoolWait(PVOID callback, PVOID context, PVOID env)
{
    SetLastError(W7_ERROR_NOT_IMPL);
    return NULL;
}

VOID WINAPI SetThreadpoolWait(PVOID wait, HANDLE h, PFILETIME timeout)
{
}

VOID WINAPI CloseThreadpoolWait(PVOID wait)
{
}

/*****************************************************************************
 * Processor groups and jobs (queried by the Java 21 VM; Odin has neither)
 *****************************************************************************/
DWORD WINAPI GetActiveProcessorCount(WORD group)
{
    SYSTEM_INFO si;
    if(group != 0 && group != 0xFFFF) {
        return 0;
    }
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors;
}

BOOL WINAPI GetProcessGroupAffinity(HANDLE hProcess, USHORT *pGroupCount, USHORT *pGroupArray)
{
    if(!pGroupCount || *pGroupCount < 1 || !pGroupArray) {
        if(pGroupCount) *pGroupCount = 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    *pGroupCount = 1;
    pGroupArray[0] = 0;
    return TRUE;
}

BOOL WINAPI IsProcessInJob(HANDLE hProcess, HANDLE hJob, PBOOL pResult)
{
    if(pResult) *pResult = FALSE;
    return TRUE;
}

BOOL WINAPI QueryInformationJobObject(HANDLE hJob, DWORD infoClass, PVOID info, DWORD cb, PDWORD pcbReturned)
{
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

VOID WINAPI RaiseFailFastException(PVOID record, PVOID context, DWORD flags)
{
    ExitProcess(0xC0000409);
}

} // extern "C"
