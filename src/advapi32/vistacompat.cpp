/*
 * ADVAPI32: RegGetValueW (Windows Vista / XP SP3 and later).
 * Open the optional sub key, query the value, apply the RRF_RT_* type filter.
 * REG_EXPAND_SZ values are returned unexpanded; RRF_ZEROONFAILURE honoured.
 */
#include <os2win.h>
#include <winreg.h>
#include <winnt.h>
#include <string.h>
#include <stdlib.h>

#define VC_RRF_RT_REG_NONE        0x00000001
#define VC_RRF_RT_REG_SZ          0x00000002
#define VC_RRF_RT_REG_EXPAND_SZ   0x00000004
#define VC_RRF_RT_REG_BINARY      0x00000008
#define VC_RRF_RT_REG_DWORD       0x00000010
#define VC_RRF_RT_REG_MULTI_SZ    0x00000020
#define VC_RRF_RT_REG_QWORD       0x00000040
#define VC_RRF_RT_ANY             0x0000FFFF
#define VC_RRF_ZEROONFAILURE      0x20000000

extern "C" LONG WINAPI RegGetValueW(HKEY hkey, LPCWSTR lpSubKey, LPCWSTR lpValue,
                                    DWORD dwFlags, LPDWORD pdwType, PVOID pvData,
                                    LPDWORD pcbData)
{
    HKEY   hSub = hkey;
    DWORD  type = 0, cb = 0;
    LONG   rc;
    DWORD  filter = dwFlags & VC_RRF_RT_ANY;

    if(pvData && !pcbData) {
        return ERROR_INVALID_PARAMETER;
    }
    rc = ERROR_SUCCESS;
    if(lpSubKey && lpSubKey[0]) {
        rc = RegOpenKeyExW(hkey, lpSubKey, 0, KEY_QUERY_VALUE, &hSub);
    }
    if(rc == ERROR_SUCCESS) {
        if(pcbData) cb = *pcbData;
        rc = RegQueryValueExW(hSub, lpValue, NULL, &type, (LPBYTE)pvData, pcbData ? &cb : NULL);
        if(rc == ERROR_SUCCESS || rc == ERROR_MORE_DATA) {
            if(pcbData) *pcbData = cb;
            if(pdwType) *pdwType = type;
            if(rc == ERROR_SUCCESS && filter && filter != VC_RRF_RT_ANY) {
                DWORD bit;
                switch(type) {
                case REG_NONE:       bit = VC_RRF_RT_REG_NONE; break;
                case REG_SZ:         bit = VC_RRF_RT_REG_SZ; break;
                case REG_EXPAND_SZ:  bit = VC_RRF_RT_REG_EXPAND_SZ; break;
                case REG_BINARY:     bit = VC_RRF_RT_REG_BINARY; break;
                case REG_DWORD:      bit = VC_RRF_RT_REG_DWORD; break;
                case REG_MULTI_SZ:   bit = VC_RRF_RT_REG_MULTI_SZ; break;
                case 11:             bit = VC_RRF_RT_REG_QWORD; break;
                default:             bit = 0; break;
                }
                if(!(filter & bit)) {
                    rc = ERROR_UNSUPPORTED_TYPE;
                }
            }
        }
        if(hSub != hkey) {
            RegCloseKey(hSub);
        }
    }
    if(rc != ERROR_SUCCESS && (dwFlags & VC_RRF_ZEROONFAILURE) && pvData && pcbData) {
        memset(pvData, 0, *pcbData);
    }
    return rc;
}

/*****************************************************************************
 * Security descriptor / token functions imported by java.nio's file attribute
 * code.  Odin has no security model, so they fail cleanly.
 *****************************************************************************/
BOOL WINAPI AddAccessDeniedAceEx(PACL acl, DWORD rev, DWORD flags, DWORD mask, PSID sid)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* "S-1-<authority>-<sub>-..." or a two-letter SDDL alias -> SID (LocalAlloc).
 * Chromium builds its well-known SIDs this way and CHECKs the result. */
static const struct { const char *alias; const char *sid; } vcSidAlias[] = {
    { "WD", "S-1-1-0" },      { "CO", "S-1-3-0" },      { "CG", "S-1-3-1" },
    { "NU", "S-1-5-2" },      { "IU", "S-1-5-4" },      { "SU", "S-1-5-6" },
    { "AN", "S-1-5-7" },      { "PS", "S-1-5-10" },     { "AU", "S-1-5-11" },
    { "RC", "S-1-5-12" },     { "SY", "S-1-5-18" },     { "LS", "S-1-5-19" },
    { "NS", "S-1-5-20" },     { "BA", "S-1-5-32-544" }, { "BU", "S-1-5-32-545" },
    { "BG", "S-1-5-32-546" }, { "PU", "S-1-5-32-547" }, { "LW", "S-1-16-4096" },
    { "ME", "S-1-16-8192" },  { "HI", "S-1-16-12288" }, { "SI", "S-1-16-16384" },
    { "AC", "S-1-15-2-1" },
};

static BOOL vcStringToSid(const char *s, PSID *psid)
{
    DWORD sub[15];
    unsigned long long auth = 0;
    int   n = 0, i;
    BYTE *p;
    char *end;

    if(!s || !psid) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(i = 0; i < (int)(sizeof(vcSidAlias) / sizeof(vcSidAlias[0])); i++)
        if(s[0] == vcSidAlias[i].alias[0] && s[1] == vcSidAlias[i].alias[1] && s[2] == 0) {
            s = vcSidAlias[i].sid;
            break;
        }
    if((s[0] != 'S' && s[0] != 's') || s[1] != '-' || s[2] != '1' || s[3] != '-') {
        SetLastError(ERROR_INVALID_SID);
        return FALSE;
    }
    s += 4;
    auth = strtoul(s, &end, 10);
    if(end == s) {
        SetLastError(ERROR_INVALID_SID);
        return FALSE;
    }
    s = end;
    while(*s == '-' && n < 15) {
        s++;
        sub[n++] = strtoul(s, &end, 10);
        if(end == s) {
            SetLastError(ERROR_INVALID_SID);
            return FALSE;
        }
        s = end;
    }
    if(*s) {
        SetLastError(ERROR_INVALID_SID);
        return FALSE;
    }
    p = (BYTE *)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, 8 + 4 * n);
    if(!p) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    p[0] = 1;                       /* Revision */
    p[1] = (BYTE)n;                 /* SubAuthorityCount */
    for(i = 0; i < 6; i++)          /* IdentifierAuthority, big endian */
        p[2 + i] = (BYTE)(auth >> (8 * (5 - i)));
    memcpy(p + 8, sub, 4 * n);
    *psid = (PSID)p;
    return TRUE;
}

BOOL WINAPI ConvertStringSidToSidW(LPCWSTR str, PSID *sid)
{
    char buf[256];
    int  i;

    if(!str) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(i = 0; str[i] && i < 255; i++) buf[i] = (char)str[i];
    buf[i] = 0;
    return vcStringToSid(buf, sid);
}

extern "C" BOOL WINAPI ConvertStringSidToSidA(LPCSTR str, PSID *sid)
{
    return vcStringToSid(str, sid);
}

/* SDDL string -> security descriptor. Odin has no security model: every
 * string yields a self-relative descriptor with a NULL DACL (access for
 * everyone), freed by the caller with LocalFree. Supermium/Chromium builds
 * its named pipe and shared memory security attributes this way. */
static BOOL vcMakeOpenSD(PVOID *sd, PULONG size)
{
    BYTE *p;

    if(!sd) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    p = (BYTE *)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, 20);
    if(!p) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    p[0] = 1;                               /* Revision */
    *(WORD *)(p + 2) = 0x8000 | 0x0004;     /* SE_SELF_RELATIVE | SE_DACL_PRESENT, Dacl offset 0 = NULL DACL */
    *sd = p;
    if(size) *size = 20;
    return TRUE;
}

/* Odin keeps no real ACLs: hand out a minimal self-relative descriptor (revision 1, no owner/group/ACLs) so callers
 * that only pass it on (Chromium's chrome_elf.dll builds one for its shared objects) work. */
static BOOL minimalSecurityDescriptor(PVOID *sd, PULONG size)
{
    BYTE *p;
    if(!sd) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    p = (BYTE *)LocalAlloc(LPTR, 20);
    if(!p) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    p[0] = 1;                       /* Revision */
    p[3] = 0x80;                    /* Control: SE_SELF_RELATIVE */
    *sd = p;
    if(size)
        *size = 20;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorA(LPCSTR str, DWORD rev, PVOID *sd, PULONG size)
{
    if(!str) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return vcMakeOpenSD(sd, size);
}

extern "C" BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorW(LPCWSTR str, DWORD rev, PVOID *sd, PULONG size)
{
    if(!str) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return vcMakeOpenSD(sd, size);
}

BOOL WINAPI DuplicateTokenEx(HANDLE token, DWORD access, LPSECURITY_ATTRIBUTES attr,
                             DWORD level, DWORD type, PHANDLE newToken)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI SaferiIsExecutableFileType(LPCWSTR path, BOOLEAN fromShell)
{
    return FALSE;
}
