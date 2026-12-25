/*
 * ADVAPI32: security, credential and event tracing functions imported by the
 * Mozilla Firefox 160+ binaries.  Odin has no security model and no ETW, so the
 * functions fail cleanly (or succeed without doing anything for tracing).
 */
#include <os2win.h>
#include <win/winsvc.h>
#include <win/winreg.h>
#include <string.h>

extern "C" {

BOOL WINAPI AddMandatoryAce(PVOID acl, DWORD rev, DWORD flags, DWORD policy, PVOID labelSid)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

VOID WINAPI BuildTrusteeWithSidW(PVOID trustee, PVOID sid)
{
    if(trustee) {
        memset(trustee, 0, 20);          /* TRUSTEE_W: 5 DWORDs */
        ((DWORD *)trustee)[4] = (DWORD)sid;
    }
}

BOOL WINAPI CreatePrivateObjectSecurityEx(PVOID parent, PVOID creator, PVOID *newDesc, PVOID objType,
                                          BOOL isContainer, ULONG autoInherit, HANDLE token, PVOID genericMapping)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* CreateWellKnownSid: the SIDs of the common well known accounts and mandatory labels */
typedef struct {
    int   type;            /* WELL_KNOWN_SID_TYPE */
    BYTE  authority;       /* last byte of the identifier authority */
    BYTE  count;           /* number of sub authorities */
    DWORD sub[2];
} WKSID;

static const WKSID wkSids[] = {
    {  0, 0, 1, { 0, 0 } },            /* WinNullSid                    S-1-0-0 */
    {  1, 1, 1, { 0, 0 } },            /* WinWorldSid                   S-1-1-0 */
    {  2, 2, 1, { 0, 0 } },            /* WinLocalSid                   S-1-2-0 */
    {  3, 3, 1, { 0, 0 } },            /* WinCreatorOwnerSid            S-1-3-0 */
    {  4, 3, 1, { 1, 0 } },            /* WinCreatorGroupSid            S-1-3-1 */
    {  7, 5, 0, { 0, 0 } },            /* WinNtAuthoritySid             S-1-5 */
    {  8, 5, 1, { 1, 0 } },            /* WinDialupSid                  S-1-5-1 */
    {  9, 5, 1, { 2, 0 } },            /* WinNetworkSid                 S-1-5-2 */
    { 10, 5, 1, { 3, 0 } },            /* WinBatchSid                   S-1-5-3 */
    { 11, 5, 1, { 4, 0 } },            /* WinInteractiveSid             S-1-5-4 */
    { 12, 5, 1, { 6, 0 } },            /* WinServiceSid                 S-1-5-6 */
    { 13, 5, 1, { 7, 0 } },            /* WinAnonymousSid               S-1-5-7 */
    { 15, 5, 1, { 9, 0 } },            /* WinEnterpriseControllersSid   S-1-5-9 */
    { 16, 5, 1, { 10, 0 } },           /* WinSelfSid                    S-1-5-10 */
    { 17, 5, 1, { 11, 0 } },           /* WinAuthenticatedUserSid       S-1-5-11 */
    { 18, 5, 1, { 12, 0 } },           /* WinRestrictedCodeSid          S-1-5-12 */
    { 19, 5, 1, { 13, 0 } },           /* WinTerminalServerSid          S-1-5-13 */
    { 20, 5, 1, { 14, 0 } },           /* WinRemoteLogonIdSid           S-1-5-14 */
    { 22, 5, 1, { 18, 0 } },           /* WinLocalSystemSid             S-1-5-18 */
    { 23, 5, 1, { 19, 0 } },           /* WinLocalServiceSid            S-1-5-19 */
    { 24, 5, 1, { 20, 0 } },           /* WinNetworkServiceSid          S-1-5-20 */
    { 25, 5, 1, { 32, 0 } },           /* WinBuiltinDomainSid           S-1-5-32 */
    { 26, 5, 2, { 32, 544 } },         /* WinBuiltinAdministratorsSid   S-1-5-32-544 */
    { 27, 5, 2, { 32, 545 } },         /* WinBuiltinUsersSid            S-1-5-32-545 */
    { 28, 5, 2, { 32, 546 } },         /* WinBuiltinGuestsSid           S-1-5-32-546 */
    { 29, 5, 2, { 32, 547 } },         /* WinBuiltinPowerUsersSid       S-1-5-32-547 */
    { 51, 5, 1, { 33, 0 } },           /* WinWriteRestrictedCodeSid     S-1-5-33 */
    { 64, 5, 2, { 64, 10 } },          /* WinNTLMAuthenticationSid      S-1-5-64-10 */
    { 65, 16, 1, { 0, 0 } },           /* WinUntrustedLabelSid          S-1-16-0 */
    { 66, 16, 1, { 4096, 0 } },        /* WinLowLabelSid                S-1-16-4096 */
    { 67, 16, 1, { 8192, 0 } },        /* WinMediumLabelSid             S-1-16-8192 */
    { 68, 16, 1, { 12288, 0 } },       /* WinHighLabelSid               S-1-16-12288 */
    { 69, 16, 1, { 16384, 0 } },       /* WinSystemLabelSid             S-1-16-16384 */
};

BOOL WINAPI CreateWellKnownSid(DWORD type, PVOID domainSid, PVOID sid, PDWORD cb)
{
    unsigned i;
    DWORD    need;
    BYTE    *p = (BYTE *)sid;

    if(cb == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(i = 0; i < sizeof(wkSids) / sizeof(wkSids[0]); i++) {
        if((DWORD)wkSids[i].type != type)
            continue;
        need = 8 + 4 * wkSids[i].count;
        if(*cb < need || p == NULL) {
            *cb = need;
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        memset(p, 0, need);
        p[0] = 1;                                 /* revision */
        p[1] = wkSids[i].count;
        p[7] = wkSids[i].authority;               /* big endian identifier authority */
        memcpy(p + 8, wkSids[i].sub, 4 * wkSids[i].count);
        *cb = need;
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

/* >>> 674 */
/* ---- account names, patch 674 -------------------------------------------------------------
 * LookupAccountName was a stub, LookupAccountSid called every SID "Administrator" and never
 * asked for a bigger buffer.  The setup of Office 2010 builds the access list of its COM server
 * from the names of well known accounts. */
typedef struct {
    BYTE        authority, count;
    DWORD       sub[2];
    const char *name;
    BYTE        domain;            /* 0 none, 1 NT AUTHORITY, 2 BUILTIN */
} ACCNAME674;

static const ACCNAME674 accNames674[] = {
    {  1, 1, {  0, 0 }, "Everyone", 0 },
    {  2, 1, {  0, 0 }, "LOCAL", 0 },
    {  3, 1, {  0, 0 }, "CREATOR OWNER", 0 },
    {  3, 1, {  1, 0 }, "CREATOR GROUP", 0 },
    {  5, 1, {  1, 0 }, "DIALUP", 1 },
    {  5, 1, {  2, 0 }, "NETWORK", 1 },
    {  5, 1, {  3, 0 }, "BATCH", 1 },
    {  5, 1, {  6, 0 }, "SERVICE", 1 },
    {  5, 1, {  7, 0 }, "ANONYMOUS LOGON", 1 },
    {  5, 1, {  9, 0 }, "ENTERPRISE DOMAIN CONTROLLERS", 1 },
    {  5, 1, { 10, 0 }, "SELF", 1 },
    {  5, 1, { 11, 0 }, "Authenticated Users", 1 },
    {  5, 1, { 12, 0 }, "RESTRICTED", 1 },
    {  5, 1, { 13, 0 }, "TERMINAL SERVER USER", 1 },
    {  5, 1, { 18, 0 }, "SYSTEM", 1 },
    {  5, 1, { 19, 0 }, "LOCAL SERVICE", 1 },
    {  5, 1, { 20, 0 }, "NETWORK SERVICE", 1 },
    {  5, 2, { 32, 544 }, "Administrators", 2 },
    {  5, 2, { 32, 545 }, "Users", 2 },
    {  5, 2, { 32, 546 }, "Guests", 2 },
    {  5, 2, { 32, 547 }, "Power Users", 2 },
    /* the user of the process token has this SID in Odin: last, so that a lookup by SID says "Administrator" */
    {  5, 1, {  4, 0 }, "Administrator", 3 },
    {  5, 1, {  4, 0 }, "INTERACTIVE", 1 },
};
#define NACC674 (sizeof(accNames674) / sizeof(accNames674[0]))
static const char *const accDomains674[] = { "", "NT AUTHORITY", "BUILTIN", "DOMAIN" };

/* one of the two strings: FALSE if it does not fit; *cch as on Windows */
static BOOL putName674(LPWSTR dst, LPDWORD cch, const char *src)
{
    DWORD n = strlen(src), i;
    if(!cch) return TRUE;
    if(!dst || *cch < n + 1) {
        *cch = n + 1;
        return FALSE;
    }
    for(i = 0; i <= n; i++) dst[i] = (WCHAR)(BYTE)src[i];
    *cch = n;
    return TRUE;
}

static DWORD accUse674(const ACCNAME674 *a)      /* SID_NAME_USE: User, Alias, WellKnownGroup */
{
    return a->domain == 3 ? 1 : (a->domain == 2 ? 4 : 5);
}

BOOL WINAPI LookupAccountSidW(LPCWSTR system, PSID psid, LPWSTR account, LPDWORD accountSize,
                              LPWSTR domain, LPDWORD domainSize, PSID_NAME_USE use)
{
    const BYTE *sid = (const BYTE *)psid;
    const ACCNAME674 *a = NULL;
    unsigned i;
    BOOL ok1, ok2;

    if(!sid) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(i = 0; i < NACC674; i++) {
        a = &accNames674[i];
        if(sid[7] == a->authority && sid[1] == a->count && !memcmp(sid + 8, a->sub, 4 * a->count)) break;
    }
    if(i == NACC674) a = &accNames674[NACC674 - 2];              /* unknown: the user, as before */
    ok1 = putName674(account, accountSize, a->name);
    ok2 = putName674(domain, domainSize, accDomains674[a->domain]);
    if(use) *(DWORD *)use = accUse674(a);
    if(!ok1 || !ok2) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI LookupAccountSidA(LPCSTR system, PSID sid, LPSTR account, LPDWORD accountSize,
                              LPSTR domain, LPDWORD domainSize, PSID_NAME_USE use)
{
    WCHAR acc[64], dom[64];
    DWORD na = 64, nd = 64, i;
    BOOL  ok = TRUE;

    if(!LookupAccountSidW(NULL, sid, acc, &na, dom, &nd, use)) return FALSE;
    if(accountSize) {
        if(!account || *accountSize < na + 1) { *accountSize = na + 1; ok = FALSE; }
        else { for(i = 0; i <= na; i++) account[i] = (char)acc[i]; *accountSize = na; }
    }
    if(domainSize) {
        if(!domain || *domainSize < nd + 1) { *domainSize = nd + 1; ok = FALSE; }
        else { for(i = 0; i <= nd; i++) domain[i] = (char)dom[i]; *domainSize = nd; }
    }
    if(!ok) SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return ok;
}

static int lower674(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

BOOL WINAPI LookupAccountNameW(LPCWSTR system, LPCWSTR account, PSID psid, LPDWORD cbSid,
                               LPWSTR domain, LPDWORD cchDomain, PSID_NAME_USE use)
{
    const ACCNAME674 *a = NULL;
    LPCWSTR  name = account, p;
    BYTE    *sid = (BYTE *)psid;
    unsigned i, k;
    DWORD    need;
    BOOL     ok;

    if(!account || !cbSid || !cchDomain) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(p = account; *p; p++) if(*p == '\\') name = p + 1;       /* DOMAIN\name */
    for(i = 0; i < NACC674; i++) {
        a = &accNames674[i];
        for(k = 0; a->name[k] && lower674(name[k]) == lower674(a->name[k]); k++) ;
        if(!a->name[k] && !name[k]) break;
    }
    if(i == NACC674) {                                           /* the user of this system? */
        WCHAR user[128];
        DWORD n = 128;
        a = NULL;
        if(GetUserNameW(user, &n)) {
            for(k = 0; user[k] && lower674(name[k]) == lower674(user[k]); k++) ;
            if(!user[k] && !name[k] && k) a = &accNames674[NACC674 - 2];
        }
        if(!a) {
            SetLastError(1332);                                  /* ERROR_NONE_MAPPED */
            return FALSE;
        }
    }
    need = 8 + 4 * a->count;
    ok   = sid && *cbSid >= need;
    *cbSid = need;
    if(!putName674(domain, cchDomain, accDomains674[a->domain])) ok = FALSE;
    if(!ok) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(sid, 0, need);
    sid[0] = 1;
    sid[1] = a->count;
    sid[7] = a->authority;
    memcpy(sid + 8, a->sub, 4 * a->count);
    if(use) *(DWORD *)use = accUse674(a);
    return TRUE;
}

BOOL WINAPI LookupAccountNameA(LPCSTR system, LPCSTR account, PSID sid, LPDWORD cbSid,
                               LPSTR domain, LPDWORD cchDomain, PSID_NAME_USE use)
{
    WCHAR acc[256], dom[64];
    DWORD nd = 64, i;
    BOOL  ok;

    if(!account || !cbSid || !cchDomain) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(!MultiByteToWideChar(0, 0, account, -1, acc, 256)) return FALSE;
    dom[0] = 0;
    ok = LookupAccountNameW(NULL, acc, sid, cbSid, dom, &nd, use);
    if(!ok && GetLastError() != ERROR_INSUFFICIENT_BUFFER) return FALSE;
    if(!domain || *cchDomain < nd + 1) { *cchDomain = nd + 1; ok = FALSE; }
    else { for(i = 0; i <= nd; i++) domain[i] = (char)dom[i]; *cchDomain = nd; }
    if(!ok) SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return ok;
}

/* ---- access lists, patch 674: these three were stubs ---- */
/* end of the last entry, 0 if the list is damaged */
static BYTE *aclEnd674(PACL acl)
{
    BYTE *b = (BYTE *)acl, *p = b + 8, *end;
    int   n;
    if(!acl) return NULL;
    end = b + *(WORD *)(b + 2);
    for(n = *(WORD *)(b + 4); n > 0; n--) {
        if(p + 4 > end || *(WORD *)(p + 2) < 4) return NULL;
        p += *(WORD *)(p + 2);
        if(p > end) return NULL;
    }
    return p;
}

static BOOL addAce674(PACL acl, DWORD mask, PSID psid, BYTE type)
{
    BYTE *b = (BYTE *)acl, *sid = (BYTE *)psid, *p = aclEnd674(acl);
    DWORD need;
    if(!p || !sid) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    need = 16 + 4 * sid[1];                       /* header, mask, SID */
    if(p + need > b + *(WORD *)(b + 2)) {
        SetLastError(1344);                       /* ERROR_ALLOTTED_SPACE_EXCEEDED */
        return FALSE;
    }
    p[0] = type;
    p[1] = 0;
    *(WORD *)(p + 2)  = (WORD)need;
    *(DWORD *)(p + 4) = mask;
    memcpy(p + 8, sid, need - 8);
    (*(WORD *)(b + 4))++;
    return TRUE;
}

BOOL WINAPI AddAccessAllowedAce(PACL acl, DWORD rev, DWORD mask, PSID sid) { return addAce674(acl, mask, sid, 0); }
BOOL WINAPI AddAccessDeniedAce(PACL acl, DWORD rev, DWORD mask, PSID sid)  { return addAce674(acl, mask, sid, 1); }

BOOL WINAPI GetAclInformation(PACL acl, LPVOID info, DWORD len, ACL_INFORMATION_CLASS cls)
{
    BYTE  *b = (BYTE *)acl, *p = aclEnd674(acl);
    DWORD *out = (DWORD *)info;
    if(!p || !out) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(len < ((int)cls == 2 ? 12 : 4)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if((int)cls == 1) {                           /* AclRevisionInformation */
        out[0] = b[0];
        return TRUE;
    }
    if((int)cls == 2) {                           /* AclSizeInformation */
        out[0] = *(WORD *)(b + 4);
        out[1] = p - b;
        out[2] = *(WORD *)(b + 2) - out[1];
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}
/* <<< 674 */

/* CredDeleteA, CredReadA and CredWriteA are in cred.c (exported through advapi32.def) */

DWORD WINAPI GetNamedSecurityInfoW(LPCWSTR name, DWORD objType, DWORD info, PVOID *owner, PVOID *group,
                                   PVOID *dacl, PVOID *sacl, PVOID *desc)
{
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* Owner and group are the user SID of the process token (or a fixed SID when the token has none);
 * the DACL is an empty ACL.  With LABEL_SECURITY_INFORMATION the SACL holds a mandatory label ACE
 * (medium integrity, S-1-16-8192) as Windows returns it.  The descriptor is a self-relative
 * SECURITY_DESCRIPTOR in LocalAlloc'ed memory, as the caller frees it with LocalFree. */
DWORD WINAPI GetSecurityInfo(HANDLE h, DWORD objType, DWORD info, PVOID *owner, PVOID *group,
                             PVOID *dacl, PVOID *sacl, PVOID *desc)
{
    static const BYTE fallbackSid[] = { 1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0 };    /* S-1-5-18 */
    static const BYTE labelAcl[] = {
        2, 0, 28, 0, 1, 0, 0, 0,                 /* ACL: revision 2, size 28, one ACE */
        0x11, 0, 20, 0, 1, 0, 0, 0,             /* SYSTEM_MANDATORY_LABEL_ACE, size 20, mask NO_WRITE_UP */
        1, 1, 0, 0, 0, 0, 0, 16, 0x00, 0x20, 0, 0 /* S-1-16-8192 */
    };
    BYTE   tokbuf[256];
    DWORD  retlen = 0, sidlen, saclOff, daclOff, total;
    const BYTE *sid = fallbackSid;
    HANDLE token = 0;
    BYTE  *sd;

    if(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if(GetTokenInformation(token, TokenUser, tokbuf, sizeof(tokbuf), &retlen) && ((DWORD *)tokbuf)[0])
            sid = *(const BYTE **)tokbuf;
        CloseHandle(token);
    }
    sidlen  = 8 + 4 * sid[1];
    daclOff = 20 + 2 * sidlen;
    saclOff = daclOff + 8;
    total   = saclOff + sizeof(labelAcl);
    sd = (BYTE *)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, total);
    if(!sd)
        return ERROR_NOT_ENOUGH_MEMORY;
    sd[0] = 1;                                   /* revision */
    ((WORD *)sd)[1] = 0x8000 | 0x4 | 0x10;       /* SE_SELF_RELATIVE, SE_DACL_PRESENT, SE_SACL_PRESENT */
    ((DWORD *)sd)[1] = 20;                       /* owner offset */
    ((DWORD *)sd)[2] = 20 + sidlen;              /* group offset */
    ((DWORD *)sd)[3] = saclOff;                  /* SACL offset */
    ((DWORD *)sd)[4] = daclOff;                  /* DACL offset: an empty ACL (revision 2, size 8, no ACEs) */
    memcpy(sd + 20, sid, sidlen);
    memcpy(sd + 20 + sidlen, sid, sidlen);
    sd[daclOff] = 2;
    sd[daclOff + 2] = 8;
    memcpy(sd + saclOff, labelAcl, sizeof(labelAcl));
    if(owner) *owner = sd + 20;
    if(group) *group = sd + 20 + sidlen;
    if(dacl)  *dacl = sd + daclOff;
    if(sacl)  *sacl = sd + saclOff;
    if(desc)  *desc = sd;
    else      LocalFree(sd);
    return ERROR_SUCCESS;
}

/* Odin has no object security: setting it succeeds and changes nothing */
DWORD WINAPI SetNamedSecurityInfoW(LPWSTR name, DWORD objType, DWORD info, PVOID owner, PVOID group,
                                   PVOID dacl, PVOID sacl)
{
    return ERROR_SUCCESS;
}

DWORD WINAPI SetSecurityInfo(HANDLE h, DWORD objType, DWORD info, PVOID owner, PVOID group,
                             PVOID dacl, PVOID sacl)
{
    return ERROR_SUCCESS;
}

DWORD WINAPI SetEntriesInAclW(ULONG count, PVOID entries, PVOID oldAcl, PVOID *newAcl)
{
    if(newAcl)
        *newAcl = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}

LONG WINAPI RegDisablePredefinedCache(void)
{
    return ERROR_SUCCESS;
}

/* event tracing: do nothing, successfully */
DWORD WINAPI RegisterTraceGuidsW(PVOID cb, PVOID ctx, PVOID ctrlGuid, ULONG count, PVOID guids,
                                 LPCWSTR mof, LPCWSTR mofRes, ULONGLONG *handle)
{
    if(handle)
        *handle = 0;
    return ERROR_SUCCESS;
}

/* Patch 659: setup.exe of Office 2010 */
DWORD WINAPI RegisterTraceGuidsA(PVOID cb, PVOID ctx, PVOID ctrlGuid, ULONG count, PVOID guids,
                                 LPCSTR mof, LPCSTR mofRes, ULONGLONG *handle)
{
    if(handle)
        *handle = 0;
    return ERROR_SUCCESS;
}

UCHAR WINAPI GetTraceEnableLevel(ULONGLONG handle)
{
    return 0;
}

ULONG WINAPI GetTraceEnableFlags(ULONGLONG handle)
{
    return 0;
}

DWORD WINAPI UnregisterTraceGuids(ULONGLONG handle)
{
    return ERROR_SUCCESS;
}

DWORD WINAPI TraceEvent(ULONGLONG handle, PVOID header)
{
    return ERROR_SUCCESS;
}

ULONGLONG WINAPI GetTraceLoggerHandle(PVOID buffer)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return (ULONGLONG)0xFFFFFFFF;
}

} // extern "C"

/* Patch 664: OSETUP.DLL of Office 2010. SERVICE_STATUS_PROCESS = SERVICE_STATUS (7 DWORDs), process id, flags */
extern "C" BOOL WINAPI QueryServiceStatusEx(SC_HANDLE service, DWORD infoLevel, LPBYTE buf, DWORD size, LPDWORD needed)
{
    if(infoLevel != 0 /* SC_STATUS_PROCESS_INFO */) {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }
    if(needed)
        *needed = 9 * sizeof(DWORD);
    if(!buf || size < 9 * sizeof(DWORD)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(buf, 0, 9 * sizeof(DWORD));
    return QueryServiceStatus(service, (LPSERVICE_STATUS)buf);
}

/* Patch 709: GetCurrentHwProfile was missing (setup of Office XP). One hardware profile, state "docked" as reported
 * for a desktop PC. The GUID is made once and kept in the registry at the same place as on Windows. */
extern "C" BOOL WINAPI SystemFunction036(PVOID buf, ULONG len);

#define DOCKED709 2                     /* DOCKINFO_DOCKED */
typedef struct { DWORD dockInfo; char  guid[39]; char  name[80]; } HWPROF709A;
typedef struct { DWORD dockInfo; WCHAR guid[39]; WCHAR name[80]; } HWPROF709W;

static BOOL hwGuid709(char *guid)       /* 39 characters */
{
    static const char key[] = "SYSTEM\\CurrentControlSet\\Control\\IDConfigDB\\Hardware Profiles\\0001";
    unsigned char b[16];
    DWORD size = 39, type = 0, disp;
    HKEY  hk;
    int   i, n = 0;

    if(RegCreateKeyExA(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hk, &disp) != ERROR_SUCCESS)
        return FALSE;
    if(RegQueryValueExA(hk, "HwProfileGuid", NULL, &type, (LPBYTE)guid, &size) == ERROR_SUCCESS &&
       type == REG_SZ && size == 39 && guid[0] == '{' && guid[38] == 0)
    {
        RegCloseKey(hk);
        return TRUE;
    }
    memset(b, 0, sizeof(b));
    if(!SystemFunction036(b, sizeof(b))) {
        SYSTEMTIME st;
        DWORD v[4];
        GetSystemTime(&st);
        memcpy(b, &st, sizeof(b));
        memcpy(v, b, sizeof(b));
        v[0] ^= GetTickCount() * 0x9E3779B1; v[2] ^= v[0] * 0x85EBCA77; v[3] ^= v[2] * 0xC2B2AE3D;
        memcpy(b, v, sizeof(b));
    }
    b[6] = (unsigned char)((b[6] & 0x0F) | 0x40);
    b[8] = (unsigned char)((b[8] & 0x3F) | 0x80);
    guid[n++] = '{';
    for(i = 0; i < 16; i++) {
        if(i == 4 || i == 6 || i == 8 || i == 10) guid[n++] = '-';
        guid[n++] = "0123456789abcdef"[b[i] >> 4];
        guid[n++] = "0123456789abcdef"[b[i] & 15];
    }
    guid[n++] = '}';
    guid[n] = 0;
    RegSetValueExA(hk, "HwProfileGuid", 0, REG_SZ, (LPBYTE)guid, 39);
    RegCloseKey(hk);
    return TRUE;
}

extern "C" BOOL WINAPI GetCurrentHwProfileA(PVOID info)
{
    HWPROF709A *p = (HWPROF709A *)info;
    char guid[40];

    if(!p) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if(!hwGuid709(guid)) { SetLastError(ERROR_REGISTRY_CORRUPT); return FALSE; }
    memset(p, 0, sizeof(*p));
    p->dockInfo = DOCKED709;
    strcpy(p->guid, guid);
    strcpy(p->name, "Profile 1");
    return TRUE;
}

extern "C" BOOL WINAPI GetCurrentHwProfileW(PVOID info)
{
    HWPROF709W *p = (HWPROF709W *)info;
    HWPROF709A  a;
    int i;

    if(!p) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if(!GetCurrentHwProfileA(&a)) return FALSE;
    memset(p, 0, sizeof(*p));
    p->dockInfo = a.dockInfo;
    for(i = 0; a.guid[i]; i++) p->guid[i] = (WCHAR)a.guid[i];
    for(i = 0; a.name[i]; i++) p->name[i] = (WCHAR)a.name[i];
    return TRUE;
}
