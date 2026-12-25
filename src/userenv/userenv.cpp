/*
 * userenv - user profile / environment functions for Odin32.
 * Supermium (Chromium) delay-loads USERENV.DLL during browser start-up and
 * aborts if the DLL cannot be loaded.
 *
 * There is one user. Every profile directory is the Odin Windows directory
 * (%UNIXROOT%\var\lib\odin), whose "Application Data" etc. Odin already uses.
 * Group policy and app containers do not exist.
 */
#include <os2win.h>
#include <string.h>

#define UE_E_NOTIMPL   ((HRESULT)0x80004001L)
#define UE_HKCU        ((HANDLE)0x80000001)

extern "C" {

/* copy the Windows directory into buf (size in chars incl. 0) like userenv does */
static BOOL ueDirA(LPSTR buf, LPDWORD pcch)
{
    char  dir[MAX_PATH];
    DWORD len;

    if(!pcch) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    len = GetWindowsDirectoryA(dir, sizeof(dir));
    if(len == 0 || len >= sizeof(dir)) return FALSE;
    if(!buf || *pcch < len + 1) {
        *pcch = len + 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buf, dir, len + 1);
    *pcch = len + 1;
    return TRUE;
}

static BOOL ueDirW(LPWSTR buf, LPDWORD pcch)
{
    WCHAR dir[MAX_PATH];
    DWORD len;

    if(!pcch) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    len = GetWindowsDirectoryW(dir, MAX_PATH);
    if(len == 0 || len >= MAX_PATH) return FALSE;
    if(!buf || *pcch < len + 1) {
        *pcch = len + 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buf, dir, (len + 1) * sizeof(WCHAR));
    *pcch = len + 1;
    return TRUE;
}

BOOL WINAPI GetUserProfileDirectoryA(HANDLE hToken, LPSTR buf, LPDWORD pcch)        { return ueDirA(buf, pcch); }
BOOL WINAPI GetUserProfileDirectoryW(HANDLE hToken, LPWSTR buf, LPDWORD pcch)       { return ueDirW(buf, pcch); }
BOOL WINAPI GetProfilesDirectoryA(LPSTR buf, LPDWORD pcch)                          { return ueDirA(buf, pcch); }
BOOL WINAPI GetProfilesDirectoryW(LPWSTR buf, LPDWORD pcch)                         { return ueDirW(buf, pcch); }
BOOL WINAPI GetAllUsersProfileDirectoryA(LPSTR buf, LPDWORD pcch)                   { return ueDirA(buf, pcch); }
BOOL WINAPI GetAllUsersProfileDirectoryW(LPWSTR buf, LPDWORD pcch)                  { return ueDirW(buf, pcch); }
BOOL WINAPI GetDefaultUserProfileDirectoryA(LPSTR buf, LPDWORD pcch)                { return ueDirA(buf, pcch); }
BOOL WINAPI GetDefaultUserProfileDirectoryW(LPWSTR buf, LPDWORD pcch)               { return ueDirW(buf, pcch); }

/* Unicode environment block of the current process (double-0 terminated) */
BOOL WINAPI CreateEnvironmentBlock(LPVOID *lpEnv, HANDLE hToken, BOOL bInherit)
{
    LPWSTR env, p, copy;
    DWORD  cb;

    if(!lpEnv) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *lpEnv = NULL;
    env = GetEnvironmentStringsW();
    if(!env) return FALSE;
    for(p = env; *p; p += lstrlenW(p) + 1) ;
    cb = (DWORD)((char *)(p + 1) - (char *)env);
    copy = (LPWSTR)HeapAlloc(GetProcessHeap(), 0, cb + sizeof(WCHAR));
    if(copy) {
        memcpy(copy, env, cb);
        copy[cb / sizeof(WCHAR)] = 0;
    }
    FreeEnvironmentStringsW(env);
    if(!copy) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    *lpEnv = copy;
    return TRUE;
}

BOOL WINAPI DestroyEnvironmentBlock(LPVOID lpEnv)
{
    if(lpEnv) HeapFree(GetProcessHeap(), 0, lpEnv);
    return TRUE;
}

BOOL WINAPI ExpandEnvironmentStringsForUserA(HANDLE hToken, LPCSTR src, LPSTR dst, DWORD cch)
{
    DWORD n = ExpandEnvironmentStringsA(src, dst, cch);
    if(n == 0) return FALSE;
    if(n > cch) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI ExpandEnvironmentStringsForUserW(HANDLE hToken, LPCWSTR src, LPWSTR dst, DWORD cch)
{
    DWORD n = ExpandEnvironmentStringsW(src, dst, cch);
    if(n == 0) return FALSE;
    if(n > cch) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return TRUE;
}

/* PROFILEINFO: dwSize, dwFlags, lpUserName, lpProfilePath, lpDefaultPath,
 * lpServerName, lpPolicyPath, hProfile (offset 28) */
static BOOL ueLoadProfile(LPVOID pi)
{
    if(!pi || *(DWORD *)pi < 32) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *(HANDLE *)((char *)pi + 28) = UE_HKCU;
    return TRUE;
}

BOOL WINAPI LoadUserProfileA(HANDLE hToken, LPVOID lpProfileInfo)   { return ueLoadProfile(lpProfileInfo); }
BOOL WINAPI LoadUserProfileW(HANDLE hToken, LPVOID lpProfileInfo)   { return ueLoadProfile(lpProfileInfo); }
BOOL WINAPI UnloadUserProfile(HANDLE hToken, HANDLE hProfile)       { return TRUE; }

BOOL WINAPI GetProfileType(DWORD *pdwFlags)
{
    if(!pdwFlags) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *pdwFlags = 0;      /* local profile */
    return TRUE;
}

/* app containers (Windows 8+) */
HRESULT WINAPI CreateAppContainerProfile(LPCWSTR name, LPCWSTR display, LPCWSTR desc,
                                         LPVOID caps, DWORD count, LPVOID *sid)
{
    if(sid) *sid = NULL;
    return UE_E_NOTIMPL;
}
HRESULT WINAPI DeleteAppContainerProfile(LPCWSTR name)                          { return UE_E_NOTIMPL; }
HRESULT WINAPI DeriveAppContainerSidFromAppContainerName(LPCWSTR name, LPVOID *sid)
{
    if(sid) *sid = NULL;
    return UE_E_NOTIMPL;
}
HRESULT WINAPI GetAppContainerFolderPath(LPCWSTR sid, LPWSTR *path)
{
    if(path) *path = NULL;
    return UE_E_NOTIMPL;
}
HRESULT WINAPI GetAppContainerRegistryLocation(DWORD access, HKEY *key)
{
    if(key) *key = NULL;
    return UE_E_NOTIMPL;
}

/* group policy: none, refreshes never happen */
BOOL   WINAPI RegisterGPNotification(HANDLE hEvent, BOOL bMachine)   { return TRUE; }
BOOL   WINAPI UnregisterGPNotification(HANDLE hEvent)                { return TRUE; }
BOOL   WINAPI RefreshPolicy(BOOL bMachine)                           { return TRUE; }
BOOL   WINAPI RefreshPolicyEx(BOOL bMachine, DWORD dwOptions)        { return TRUE; }
HANDLE WINAPI EnterCriticalPolicySection(BOOL bMachine)              { return (HANDLE)1; }
BOOL   WINAPI LeaveCriticalPolicySection(HANDLE hSection)            { return TRUE; }

} // extern "C"
