/* $Id: dde.cpp,v 1.16 2003-01-21 11:47:46 sandervl Exp $ */

/*
 * Win32 default window API functions for OS/2
 *
 * Copyright 1998 Sander van Leeuwen
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <string.h>
#include <os2win.h>
#include <unicode.h>
#include <ddeml.h>
#include <dde.h>
#include <odinwrap.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <winbase.h>
#include <dbgwrap.h>

/* Office 95 DDE diagnostics: do not change any Win32 return values. */
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
/* kernel32: setup program running (or ODIN_COMPAT_WINDIR set)? */
extern "C" BOOL WIN32API OdinInstallerCompat(void);
static BOOL o95DdeTraceEnabled(void)
{
    return OdinInstallerCompat();
}
/* the Windows directory the programs see (private Odin Windows folder) */
static const char *o95WinDir(void)
{
    static char dir[260];
    if (!dir[0])
        GetWindowsDirectoryA(dir, sizeof(dir));
    return dir;
}

/* Office 95: a real, opt-in DDEML PROGMAN service.  Service lifetime is
 * the USER32 module; every XTYP_EXECUTE command must actually succeed before
 * we acknowledge it.  No fabricated client handles or transaction results.
 */
extern "C" BOOL WIN32API OSLibWinCreateObject(LPSTR, LPSTR, LPSTR, LPSTR,
                                                LPSTR, LPSTR, INT, BOOL);
static DWORD o95ProgmanInst = 0;
static HSZ o95ProgmanService = 0;
static char o95ProgmanGroup[128] = "Microsoft Office";

static void o95ProgmanTrace(const char *name, DWORD a, DWORD b)
{
    if (o95DdeTraceEnabled()) OdinTraceExt(name, a, b);
}

static BOOL o95ProgmanSame(const char *a, const char *b)
{
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b))
            return FALSE;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

/* Read a quoted or unquoted DDE argument, preserving Windows backslashes.
 * The old Program Manager syntax doubles quotes ("") inside quoted fields.
 */
static const char *o95ProgmanArg(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    BOOL quoted = FALSE;
    if (!p || !out || !cap) return NULL;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '"') { quoted = TRUE; ++p; }
    while (*p) {
        if (quoted && *p == '"') {
            if (p[1] == '"') { ++p; }
            else { ++p; break; }
        }
        else if (!quoted && (*p == ',' || *p == ')')) break;
        if (n+1 < cap) out[n++] = *p;
        ++p;
    }
    out[n] = 0;
    while (*p == ' ' || *p == '\t') ++p;
    return (*p == ',') ? p+1 : p;
}

static BOOL o95ProgmanSafeName(const char *p)
{
    if (!p || !*p || strlen(p) > 95 || strstr(p, "..")) return FALSE;
    for (; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':' || *p == '*' ||
            *p == '?' || *p == '<' || *p == '>' || *p == '|' || *p == '"')
            return FALSE;
    return TRUE;
}

static BOOL o95ProgmanDirectories(char *base, size_t size)
{
    const char *windir = o95WinDir();
    size_t n;
    if (!windir || !*windir || strlen(windir) + 56 +
        strlen(o95ProgmanGroup) >= size) return FALSE;
    strcpy(base, windir);
    n = strlen(base);
    while (n && (base[n-1] == '\\' || base[n-1] == '/')) base[--n] = 0;
    strcat(base, "\\Start Menu");
    if (!CreateDirectoryA(base, NULL)) return FALSE;
    strcat(base, "\\Programs");
    if (!CreateDirectoryA(base, NULL)) return FALSE;
    strcat(base, "\\");
    strcat(base, o95ProgmanGroup);
    return CreateDirectoryA(base, NULL);
}

static BOOL o95ProgmanExecuteOne(const char *cmd)
{
    char op[40], a[512], b[128], folder[512], link[640];
    const char *p = cmd;
    size_t n = 0;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '[') ++p;
    while (*p == ' ' || *p == '\t') ++p;
    while (isalpha((unsigned char)*p) && n+1 < sizeof(op)) op[n++] = *p++;
    op[n] = 0;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '(') return FALSE;
    ++p;
    if (o95ProgmanSame(op, "CreateGroup")) {
        o95ProgmanArg(p, a, sizeof(a));
        if (!o95ProgmanSafeName(a)) return FALSE;
        strcpy(o95ProgmanGroup, a);
        return o95ProgmanDirectories(folder, sizeof(folder));
    }
    if (o95ProgmanSame(op, "ShowGroup")) {
        o95ProgmanArg(p, a, sizeof(a));
        if (!o95ProgmanSafeName(a)) return FALSE;
        strcpy(o95ProgmanGroup, a);
        /* There is no window to show: the corresponding WPS group exists. */
        return o95ProgmanDirectories(folder, sizeof(folder));
    }
    if (o95ProgmanSame(op, "AddItem")) {
        p = o95ProgmanArg(p, a, sizeof(a));
        o95ProgmanArg(p, b, sizeof(b));
        if (!b[0]) {
            const char *base = strrchr(a, '\\');
            base = base ? base+1 : a;
            strncpy(b, base, sizeof(b)-1);
            b[sizeof(b)-1] = 0;
        }
        if (!a[0] || !o95ProgmanSafeName(b) || !o95ProgmanDirectories(folder, sizeof(folder)))
            return FALSE;
        if (strlen(folder) + strlen(b) + 7 >= sizeof(link)) return FALSE;
        strcpy(link, folder);
        strcat(link, "\\");
        strcat(link, b);
        strcat(link, ".lnk");
        /* Existing Odin WPS bridge creates WPFolder and WPProgram objects,
         * plus a corresponding .lnk record in the isolated start menu. */
        return OSLibWinCreateObject(a, (LPSTR)"", (LPSTR)"", link,
                                    b, (LPSTR)"", 0, FALSE);
    }
    return FALSE;
}

static BOOL o95ProgmanExecute(HDDEDATA data)
{
    char command[4096];
    DWORD got = O32_DdeGetData(data, command, sizeof(command)-1, 0);
    const char *p;
    BOOL seen = FALSE;
    if (!got || got >= sizeof(command)) return FALSE;
    command[got] = 0;
    o95ProgmanTrace("O95-PROGMAN-ExecuteLength", got, 0);
    p = command;
    while (*p) {
        const char *end;
        char one[2048];
        size_t len;
        while (*p && *p != '[') ++p;
        if (!*p) break;
        end = strchr(p, ']');
        if (!end) return FALSE;
        len = (size_t)(end-p+1);
        if (len >= sizeof(one)) return FALSE;
        memcpy(one, p, len);
        one[len] = 0;
        seen = TRUE;
        if (o95DdeTraceEnabled()) {
            char tag[110];
            sprintf(tag, "O95-PROGMAN-Cmd:%-.85s", one);
            OdinTraceExt(tag, (DWORD)len, 0);
        }
        if (!o95ProgmanExecuteOne(one)) {
            o95ProgmanTrace("O95-PROGMAN-CommandFAIL", (DWORD)one[1], len);
            return FALSE;
        }
        o95ProgmanTrace("O95-PROGMAN-CommandOK", (DWORD)one[1], len);
        p = end+1;
    }
    return seen;
}

/* PROGMAN [Groups] is a DDE XTYP_REQUEST, not an execute command.
 * Return the actual group names under the isolated compatibility Start Menu.
 * An empty NUL-terminated CF_TEXT handle represents no groups.
 */
static HDDEDATA o95ProgmanRequestGroups(HSZ item, UINT fmt)
{
    const char *windir = o95WinDir();
    char pattern[640];
    char result[8192];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    size_t used = 0;
    size_t n;
    HDDEDATA data;

    if (!windir || !*windir || strlen(windir) + 36 >= sizeof(pattern) ||
        fmt != CF_TEXT) return 0;
    strcpy(pattern, windir);
    n = strlen(pattern);
    while (n && (pattern[n-1] == '\\' || pattern[n-1] == '/'))
        pattern[--n] = 0;
    strcat(pattern, "\\Start Menu\\Programs\\*");
    result[0] = 0;
    h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            size_t len;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                !strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, ".."))
                continue;
            len = strlen(fd.cFileName);
            if (used + len + 3 >= sizeof(result)) {
                FindClose(h);
                o95ProgmanTrace("O95-PROGMAN-GroupsOverflow", used, len);
                return 0;
            }
            memcpy(result + used, fd.cFileName, len);
            used += len;
            result[used++] = '\r';
            result[used++] = '\n';
            result[used] = 0;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    data = O32_DdeCreateDataHandle(o95ProgmanInst, result,
                    (DWORD)(used + 1), 0, item, CF_TEXT, 0);
    o95ProgmanTrace("O95-PROGMAN-GroupsResult", (DWORD)data, (DWORD)used);
    return data;
}

static HDDEDATA EXPENTRY_O32 o95ProgmanCallback(UINT type, UINT fmt, HCONV conv,
                HSZ topic, HSZ item, HDDEDATA data, DWORD x1, DWORD x2)
{
    char name[64];
    (void)fmt; (void)conv; (void)item; (void)x1; (void)x2;
    if (type == XTYP_CONNECT) {
        if (!topic || !O32_DdeQueryString(o95ProgmanInst, topic, name,
                                           sizeof(name), CP_WINANSI)) return 0;
        return o95ProgmanSame(name, "PROGMAN") ? (HDDEDATA)TRUE : 0;
    }
    if (type == XTYP_REQUEST) {
        if (!item || !O32_DdeQueryString(o95ProgmanInst, item, name,
                                           sizeof(name), CP_WINANSI)) return 0;
        o95ProgmanTrace("O95-PROGMAN-Request", (DWORD)item, (DWORD)fmt);
        if (o95ProgmanSame(name, "Groups"))
            return o95ProgmanRequestGroups(item, fmt);
        o95ProgmanTrace("O95-PROGMAN-UnknownRequest", (DWORD)item, 0);
        return 0;
    }
    if (type == XTYP_EXECUTE) {
        BOOL ok = o95ProgmanExecute(data);
        o95ProgmanTrace("O95-PROGMAN-ExecuteResult", (DWORD)ok, 0);
        return (HDDEDATA)(ok ? DDE_FACK : DDE_FNOTPROCESSED);
    }
    return 0;
}

static BOOL o95ProgmanStart(void)
{
    UINT err;
    if (o95ProgmanInst) return TRUE;
    err = O32_DdeInitialize(&o95ProgmanInst, (PFNCALLBACK_O32)o95ProgmanCallback, 0, 0);
    if (err) {
        o95ProgmanInst = 0;
        o95ProgmanTrace("O95-PROGMAN-InitFAIL", err, 0);
        return FALSE;
    }
    o95ProgmanService = O32_DdeCreateStringHandle(o95ProgmanInst,
                                                   "PROGMAN", CP_WINANSI);
    if (!o95ProgmanService ||
        !O32_DdeNameService(o95ProgmanInst, o95ProgmanService, 0, DNS_REGISTER)) {
        o95ProgmanTrace("O95-PROGMAN-RegisterFAIL", o95ProgmanInst,
                         O32_DdeGetLastError(o95ProgmanInst));
        if (o95ProgmanService) O32_DdeFreeStringHandle(o95ProgmanInst, o95ProgmanService);
        O32_DdeUninitialize(o95ProgmanInst);
        o95ProgmanService = 0;
        o95ProgmanInst = 0;
        return FALSE;
    }
    o95ProgmanTrace("O95-PROGMAN-Registered", o95ProgmanInst, (DWORD)o95ProgmanService);
    return TRUE;
}

#define DBG_LOCALLOG	DBG_dde
#include "dbglocal.h"

#define DBGWRAP_MODULE "USER32"
#include <dbgwrap.h>

#ifdef DEBUG
#undef DBG_LOCALLOG
#define DBG_LOCALLOG	DBG_dde
DEBUGWRAP12(DdeAbandonTransaction)
DEBUGWRAP8(DdeAccessData)
DEBUGWRAP16(DdeAddData)
DEBUGWRAP32(DdeClientTransaction)
DEBUGWRAP8(DdeCmpStringHandles)
DEBUGWRAP16(DdeConnect)
DEBUGWRAP20(DdeConnectList)
DEBUGWRAP28(DdeCreateDataHandle)
DEBUGWRAP12(DdeCreateStringHandleA)
DEBUGWRAP12(DdeCreateStringHandleW)
DEBUGWRAP4(DdeDisconnect)
DEBUGWRAP4(DdeDisconnectList)
DEBUGWRAP12(DdeEnableCallback)
DEBUGWRAP4(DdeFreeDataHandle)
DEBUGWRAP8(DdeFreeStringHandle)
DEBUGWRAP16(DdeGetData)
DEBUGWRAP4(DdeGetLastError)
DEBUGWRAP4(DdeImpersonateClient)
DEBUGWRAP16(DdeInitializeA)
DEBUGWRAP16(DdeInitializeW)
DEBUGWRAP8(DdeKeepStringHandle)
DEBUGWRAP16(DdeNameService)
DEBUGWRAP12(DdePostAdvise)
DEBUGWRAP12(DdeQueryConvInfo)
DEBUGWRAP8(DdeQueryNextServer)
DEBUGWRAP20(DdeQueryStringA)
DEBUGWRAP20(DdeQueryStringW)
DEBUGWRAP4(DdeReconnect)
DEBUGWRAP12(DdeSetQualityOfService)
DEBUGWRAP12(DdeSetUserHandle)
DEBUGWRAP4(DdeUnaccessData)
DEBUGWRAP4(DdeUninitialize)
DEBUGWRAP8(FreeDDElParam)
DEBUGWRAP8(ImpersonateDdeClientWindow)
DEBUGWRAP12(PackDDElParam)
DEBUGWRAP20(ReuseDDElParam)
DEBUGWRAP16(UnpackDDElParam)
#endif

//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeAbandonTransaction( DWORD arg1, HCONV arg2, DWORD  arg3)
{
    dprintf(("USER32: DdeAbandonTransaction %x %x %x", arg1, arg2, arg3));
    return O32_DdeAbandonTransaction(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
PBYTE WIN32API DdeAccessData(HDDEDATA arg1, PDWORD  arg2)
{
    dprintf(("USER32: DdeAccessData %x %x", arg1, arg2));
    return O32_DdeAccessData(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
HDDEDATA WIN32API DdeAddData( HDDEDATA arg1, LPBYTE arg2, DWORD arg3, DWORD  arg4)
{
    dprintf(("USER32: DdeAddData %x %x %x %x", arg1, arg2, arg3, arg4));
    return O32_DdeAddData(arg1, (PVOID)arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
HDDEDATA WIN32API DdeClientTransaction(LPBYTE arg1, DWORD arg2, HCONV arg3, 
                                       HSZ arg4, UINT arg5, UINT arg6, DWORD arg7, 
                                       LPDWORD arg8)
{
    dprintf(("USER32: DdeClientTransaction %x %x %x %x %x %x %x %x", arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8));

    HDDEDATA result = O32_DdeClientTransaction((PVOID)arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8);
    if (o95DdeTraceEnabled()) {
        OdinTraceExt("O95-DDE-Transaction", (DWORD)arg3, (DWORD)result);
        if (!result)
            OdinTraceExt("O95-DDE-TransactionFAIL", arg6, arg7);
    }
    return result;
}
//******************************************************************************
//******************************************************************************
int WIN32API DdeCmpStringHandles( HSZ arg1, HSZ  arg2)
{
    dprintf(("USER32: DdeCmpStringHandles %x %x", arg1, arg2));

    return O32_DdeCmpStringHandles(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
HCONV WIN32API DdeConnect(DWORD idInst, HSZ hszService, HSZ hszTopic, 
                          LPCONVCONTEXT pCC)
{
 HCONV rc;

    /* Only intercept actual PROGMAN conversations in the isolated Office
     * test.  All other DDE conversations keep their original behavior. */
    if (o95DdeTraceEnabled() && hszService && hszTopic) {
        char service[64], topic[64];
        if (O32_DdeQueryString(idInst, hszService, service, sizeof(service), CP_WINANSI) &&
            O32_DdeQueryString(idInst, hszTopic, topic, sizeof(topic), CP_WINANSI) &&
            o95ProgmanSame(service, "PROGMAN") && o95ProgmanSame(topic, "PROGMAN"))
            o95ProgmanStart();
    }
    rc = O32_DdeConnect(idInst, hszService, hszTopic, pCC);
    dprintf(("USER32: DdeConnect %x %x %x %x returned %d (%x)", idInst, hszService, hszTopic, pCC, rc, DdeGetLastError(idInst)));
    if (o95DdeTraceEnabled()) {
        OdinTraceExt("O95-DDE-ConnectServiceTopic", (DWORD)hszService, (DWORD)hszTopic);
        OdinTraceExt("O95-DDE-Connect", idInst, (DWORD)rc);
        if (!rc)
            OdinTraceExt("O95-DDE-ConnectFAIL", idInst, O32_DdeGetLastError(idInst));
    }
    return rc;
}
//******************************************************************************
//******************************************************************************
HCONVLIST WIN32API DdeConnectList(DWORD arg1, HSZ arg2, HSZ arg3, HCONVLIST arg4, LPCONVCONTEXT  arg5)
{

    dprintf(("USER32: DdeConnectList %x %x %x %x %x", arg1, arg2, arg3, arg4, arg5));

    return O32_DdeConnectList(arg1, arg2, arg3, arg4, arg5);
}
//******************************************************************************
//******************************************************************************
HDDEDATA WIN32API DdeCreateDataHandle(DWORD arg1, LPBYTE arg2, DWORD arg3, DWORD arg4, 
                                      HSZ arg5, UINT arg6, UINT  arg7)
{
    dprintf(("USER32: DdeCreateDataHandle %x %x %x %x %x %x %x", arg1, arg2, arg3, arg4, arg5, arg6, arg7));
    return O32_DdeCreateDataHandle(arg1, (PVOID)arg2, arg3, arg4, arg5, arg6, arg7);
}
//******************************************************************************
//******************************************************************************
HSZ WIN32API DdeCreateStringHandleA(DWORD idInst, LPCSTR lpszString, int codepage)
{
 HSZ rc;

    rc = O32_DdeCreateStringHandle(idInst, lpszString, codepage);
    dprintf(("USER32: DdeCreateStringHandleA %x %s %x returned %x", idInst, lpszString, codepage, rc));
    if (o95DdeTraceEnabled()) {
        char tag[128];
        sprintf(tag, "O95-DDE-StringA:%-.80s", lpszString ? lpszString : "(null)");
        OdinTraceExt(tag, (DWORD)rc, (DWORD)codepage);
    }
    return rc;
}
//******************************************************************************
//******************************************************************************
HSZ WIN32API DdeCreateStringHandleW(DWORD arg1, LPCWSTR arg2, int arg3)
{
 char *astring = UnicodeToAsciiString((LPWSTR)arg2);
 HSZ   rc;

    dprintf(("USER32:  DdeCreateStringHandleW DOESN'T WORK\n"));
    rc = O32_DdeCreateStringHandle(arg1, astring, arg3);
    if (o95DdeTraceEnabled()) {
        char tag[128];
        sprintf(tag, "O95-DDE-StringW:%-.80s", astring ? astring : "(null)");
        OdinTraceExt(tag, (DWORD)rc, (DWORD)arg3);
    }
    FreeAsciiString(astring);
    return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeDisconnect(HCONV arg1)
{
    dprintf(("USER32: DdeDisconnect %x", arg1));

    return O32_DdeDisconnect(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeDisconnectList( HCONVLIST arg1)
{
    dprintf(("USER32: DdeDisconnectList %x", arg1));

    return O32_DdeDisconnectList(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeEnableCallback(DWORD arg1, HCONV arg2, UINT  arg3)
{
    dprintf(("USER32: DdeEnableCallback %x %x %x", arg1, arg2, arg3));

    return O32_DdeEnableCallback(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeFreeDataHandle( HDDEDATA arg1)
{
    dprintf(("USER32: DdeFreeDataHandle %x", arg1));

    return O32_DdeFreeDataHandle(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeFreeStringHandle(DWORD arg1, HSZ  arg2)
{
    dprintf(("USER32: DdeFreeStringHandle %x %x", arg1, arg2));

    return O32_DdeFreeStringHandle(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API DdeGetData( HDDEDATA arg1, LPBYTE arg2, DWORD arg3, DWORD  arg4)
{
    dprintf(("USER32: DdeGetData %x %x %x %x", arg1, arg2, arg3, arg4));

    return O32_DdeGetData(arg1, (PVOID)arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API DdeGetLastError(DWORD arg1)
{
    dprintf(("USER32: DdeGetLastError %x", arg1));

    UINT result = O32_DdeGetLastError(arg1);
    if (o95DdeTraceEnabled() && result)
        OdinTraceExt("O95-DDE-LastError", arg1, result);
    return result;
}
#ifdef USING_OPEN32
//******************************************************************************
//******************************************************************************
HDDEDATA EXPENTRY_O32 DdeCallback(UINT uType, UINT uFmt, HCONV hconv, HSZ hsz1, 
                                  HSZ hsz2, HDDEDATA hdata, DWORD dwData1, 
                                  DWORD dwData2) 
{
   dprintf(("DdeCallback %x %x %x %x %x %x %x %x", uType, uFmt, hconv, hsz1, hsz2,
            hdata, dwData1, dwData2));
   return 0;
}
#endif
//******************************************************************************
//******************************************************************************
UINT WIN32API DdeInitializeA(PDWORD lpidInst, PFNCALLBACK pfnCallback, 
                             DWORD afCmd, DWORD ulRes)
{
 UINT ret;

#ifdef USING_OPEN32
    ret = O32_DdeInitialize(lpidInst, (PFNCALLBACK_O32)DdeCallback, afCmd, ulRes);
#else
    ret = O32_DdeInitialize(lpidInst, (PFNCALLBACK_O32)pfnCallback, afCmd, ulRes);
#endif
    dprintf(("USER32: DdeInitialize %x %x %x %x returned %x", lpidInst, pfnCallback, afCmd, ulRes, ret));
    if (o95DdeTraceEnabled()) {
        OdinTraceExt("O95-DDE-InitializeA", ret, lpidInst ? *lpidInst : 0);
        if (ret)
            OdinTraceExt("O95-DDE-InitFAIL", afCmd, ret);
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API DdeInitializeW(PDWORD lpidInst, PFNCALLBACK pfnCallback, 
                             DWORD afCmd, DWORD ulRes)
{
 UINT ret;

    // NOTE: This will not work as is (needs UNICODE support)
#ifdef USING_OPEN32
    ret = O32_DdeInitialize(lpidInst, (PFNCALLBACK_O32)DdeCallback, afCmd, ulRes);
#else
    ret = O32_DdeInitialize(lpidInst, (PFNCALLBACK_O32)pfnCallback, afCmd, ulRes);
#endif
    dprintf(("USER32: DdeInitializeW %x %x %x %x returned %x", lpidInst, pfnCallback, afCmd, ulRes, ret));
    if (o95DdeTraceEnabled()) {
        OdinTraceExt("O95-DDE-InitializeW", ret, lpidInst ? *lpidInst : 0);
        if (ret)
            OdinTraceExt("O95-DDE-InitFAIL", afCmd, ret);
    }
    return ret;
//    return O32_DdeInitialize(arg1, arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeKeepStringHandle(DWORD arg1, HSZ arg2)
{
    dprintf(("USER32: DdeKeepStringHandle %x %x", arg1, arg2));

    return O32_DdeKeepStringHandle(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
HDDEDATA WIN32API DdeNameService( DWORD arg1, HSZ  arg2, HSZ  arg3, UINT  arg4)
{
    dprintf(("USER32: DdeNameService %x %x %x %x", arg1, arg2, arg3, arg4));

    return O32_DdeNameService(arg1, arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdePostAdvise(DWORD arg1, HSZ arg2, HSZ  arg3)
{

    dprintf(("USER32:  DdePostAdvise\n"));

    return O32_DdePostAdvise(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API DdeQueryConvInfo( HCONV arg1, DWORD arg2, LPCONVINFO  arg3)
{

    dprintf(("USER32:  DdeQueryConvInfo\n"));

    return O32_DdeQueryConvInfo(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
HCONV WIN32API DdeQueryNextServer( HCONVLIST arg1, HCONV  arg2)
{

    dprintf(("USER32:  DdeQueryNextServer\n"));

    return O32_DdeQueryNextServer(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API DdeQueryStringA(DWORD arg1, HSZ arg2, LPSTR arg3, DWORD arg4, int  arg5)
{

    dprintf(("USER32:  DdeQueryStringA\n"));

    return O32_DdeQueryString(arg1, arg2, arg3, arg4, arg5);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API DdeQueryStringW(DWORD arg1, HSZ arg2, LPWSTR arg3, DWORD arg4, int  arg5)
{
 char *astring = UnicodeToAsciiString(arg3);
 DWORD rc;

    dprintf(("USER32:  DdeQueryStringW\n"));
    rc = O32_DdeQueryString(arg1, arg2, astring, arg4, arg5);
    FreeAsciiString(astring);
    return rc;
}
//******************************************************************************
//******************************************************************************
HCONV WIN32API DdeReconnect( HCONV arg1)
{

    dprintf(("USER32:  DdeReconnect\n"));

    return O32_DdeReconnect(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeSetUserHandle( HCONV arg1, DWORD arg2, DWORD  arg3)
{

    dprintf(("USER32:  DdeSetUserHandle\n"));

    return O32_DdeSetUserHandle(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeUnaccessData( HDDEDATA arg1)
{

    dprintf(("USER32:  DdeUnaccessData\n"));

    return O32_DdeUnaccessData(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DdeUninitialize(DWORD arg1)
{

    dprintf(("USER32:  DdeUninitialize\n"));

    return O32_DdeUninitialize(arg1);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FreeDDElParam( UINT arg1, LONG  arg2)
{
    dprintf(("USER32:  FreeDDElParam\n"));

    return O32_FreeDDElParam(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
LONG WIN32API PackDDElParam(UINT arg1, UINT arg2, UINT  arg3)
{
    dprintf(("USER32:  PackDDElParam\n"));

    return O32_PackDDElParam(arg1, arg2, arg3);
}
//******************************************************************************
//******************************************************************************
LPARAM WIN32API ReuseDDElParam(LPARAM arg1, UINT arg2, UINT arg3, UINT arg4, UINT arg5)
{
    dprintf(("USER32:  ReuseDDElParam\n"));

    return O32_ReuseDDElParam(arg1, arg2, arg3, arg4, arg5);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API UnpackDDElParam(UINT arg1, LPARAM arg2, PUINT arg3, PUINT arg4)
{
    dprintf(("USER32:  UnpackDDElParam\n"));

    return O32_UnpackDDElParam(arg1, arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
/*****************************************************************************
 * Name      : BOOL WIN32API DdeImpersonateClient
 * Purpose   : The DdeImpersonateClient function impersonates a dynamic data
 *             exchange (DDE) client application in a DDE client conversation.
 * Parameters: HCONV hConv handle of the DDE conversation
 * Variables :
 * Result    : If the function succeeds, the return value is TRUE.
 *             If the function fails, the return value is FALSE. To get
 *             extended error information, call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Thu, 1998/02/26 11:55]
 *****************************************************************************/

BOOL WIN32API DdeImpersonateClient(HCONV hConv)
{
  dprintf(("USER32:DdeImpersonateClient (%08x) not implemented.\n",
         hConv));

  return (TRUE);
}


/*****************************************************************************
 * Name      : BOOL WIN32API DdeSetQualityOfService
 * Purpose   : The DdeSetQualityOfService function specifies the quality of
 *             service a raw DDE application desires for future DDE conversations
 *             it initiates.
 * Parameters:
 * Variables :
 * Result    : If the function succeeds, the return value is TRUE.
 *             If the function fails, the return value is FALSE. To get
 *             extended error information, call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Thu, 1998/02/26 11:55]
 *****************************************************************************/

BOOL WIN32API DdeSetQualityOfService (HWND hwndClient,
                                         CONST SECURITY_QUALITY_OF_SERVICE *pqosNew,
                                         PSECURITY_QUALITY_OF_SERVICE pqosPrev)
{
  dprintf(("USER32:DdeSetQualityOfService(%08xh,%08xh,%08x) not implemented.\n",
         hwndClient,
         pqosNew,
         pqosPrev));

  return (FALSE);
}
/*****************************************************************************
 * Name      : BOOL WIN32API ImpersonateDdeClientWindow
 * Purpose   : The ImpersonateDdeClientWindow function enables a DDE server
 *             application to impersonate a DDE client application's security
 *             context in order to protect secure server data from unauthorized
 *             DDE clients.
 * Parameters: HWND hWndClient handle of DDE client window
 *             HWND hWndServer handle of DDE server window
 * Variables :
 * Result    : If the function succeeds, the return value is TRUE.
 *             If the function fails, the return value is FALSE. To get extended
 *               error information, call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Thu, 1998/02/26 11:55]
 *****************************************************************************/

BOOL WIN32API ImpersonateDdeClientWindow(HWND hWndClient,
                                            HWND hWndServer)
{
  dprintf(("USER32:ImpersonateDdeClientWindow (%08xh,%08x) not implemented.\n",
         hWndClient,
         hWndServer));

  return (FALSE);
}
