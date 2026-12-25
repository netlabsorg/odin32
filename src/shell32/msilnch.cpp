/*
 * MSILNCH - start an advertised (install on first use) MSI shortcut
 *
 * Usage: MSILNCH {ProductCode} Feature {ComponentCode} [arguments]
 *
 * Windows resolves the darwin descriptor of such a shortcut when it is
 * started: MSI installs the feature if necessary and returns the key file
 * of the component, which is then run.  shell32 (patch 308) creates the
 * WPS object of an advertised shortcut with this program, because a WPS
 * program object needs an existing executable.
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */

#include <windows.h>
#include <odinlx.h>
#include <stdio.h>
#include <string.h>

extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

typedef UINT (WINAPI *PFN_MsiProvideComponentA)(LPCSTR, LPCSTR, LPCSTR, DWORD, LPSTR, LPDWORD);

static int WIN32API EntryPoint(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                               LPSTR lpCmdLine, int nCmdShow);

int main(int argc, char *argv[])
{
    RegisterLxExe(EntryPoint, NULL);
    return 0;
}

/* copy the next blank separated (optionally quoted) token */
static const char *next_token(const char *p, char *out, int cb)
{
    int n = 0;
    while(*p == ' ' || *p == '\t') p++;
    if(*p == '"') {
        p++;
        while(*p && *p != '"') { if(n < cb - 1) out[n++] = *p; p++; }
        if(*p == '"') p++;
    }
    else {
        while(*p && *p != ' ' && *p != '\t') { if(n < cb - 1) out[n++] = *p; p++; }
    }
    out[n] = 0;
    return p;
}

static void trace(const char *what, const char *s, DWORD a, DWORD b)
{
    char buf[400];
    snprintf(buf, sizeof(buf), "MSIL308-%s %s", what, s ? s : "");
    buf[sizeof(buf) - 1] = 0;
    OdinTraceExt(buf, a, b);
}

static int WIN32API EntryPoint(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                               LPSTR lpCmdLine, int nCmdShow)
{
    char  szProduct[64], szFeature[64], szComponent[64], szDummy[MAX_PATH];
    char  szPath[MAX_PATH], szDir[MAX_PATH], szMsg[512];
    char *cmd, *bs;
    const char *p, *rest;
    DWORD len;
    UINT  rc;
    HMODULE hMsi;
    PFN_MsiProvideComponentA pfnProvide;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    p = GetCommandLineA();
    p = next_token(p, szDummy, sizeof(szDummy));        /* program name */
    p = next_token(p, szProduct, sizeof(szProduct));
    p = next_token(p, szFeature, sizeof(szFeature));
    rest = next_token(p, szComponent, sizeof(szComponent));
    while(*rest == ' ' || *rest == '\t') rest++;
    trace("args", rest, 0, 0);

    if(szProduct[0] != '{' || !szFeature[0] || szComponent[0] != '{') {
        MessageBoxA(NULL, "Usage: MSILNCH {ProductCode} Feature {ComponentCode} [arguments]",
                    "MSILNCH", MB_OK | MB_ICONERROR);
        return 1;
    }

    hMsi = LoadLibraryA("MSI.DLL");
    pfnProvide = hMsi ? (PFN_MsiProvideComponentA)GetProcAddress(hMsi, "MsiProvideComponentA") : NULL;
    if(!pfnProvide) {
        MessageBoxA(NULL, "MSI.DLL (MsiProvideComponentA) not found.", "MSILNCH",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    /* installs the feature if it is only advertised (INSTALLMODE_DEFAULT) */
    len = sizeof(szPath);
    szPath[0] = 0;
    rc = pfnProvide(szProduct, szFeature, szComponent, 0, szPath, &len);
    trace("provide", szPath, rc, len);
    if(rc != ERROR_SUCCESS || !szPath[0]) {
        snprintf(szMsg, sizeof(szMsg),
                  "Windows Installer could not provide feature %s of product %s (error %u).",
                  szFeature, szProduct, rc);
        szMsg[sizeof(szMsg) - 1] = 0;
        MessageBoxA(NULL, szMsg, "MSILNCH", MB_OK | MB_ICONERROR);
        return 1;
    }

    /* working directory: the folder of the program */
    lstrcpynA(szDir, szPath, sizeof(szDir));
    bs = strrchr(szDir, '\\');
    if(bs && bs > szDir + 2) *bs = 0;
    else if(bs) bs[1] = 0;

    cmd = (char *)HeapAlloc(GetProcessHeap(), 0, strlen(szPath) + strlen(rest) + 4);
    if(!cmd) return 1;
    sprintf(cmd, "\"%s\"%s%s", szPath, *rest ? " " : "", rest);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if(!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, szDir, &si, &pi)) {
        rc = GetLastError();
        trace("createprocess-fail", cmd, rc, 0);
        snprintf(szMsg, sizeof(szMsg), "Could not start %s (error %u).", szPath, rc);
        szMsg[sizeof(szMsg) - 1] = 0;
        MessageBoxA(NULL, szMsg, "MSILNCH", MB_OK | MB_ICONERROR);
        HeapFree(GetProcessHeap(), 0, cmd);
        return 1;
    }
    trace("started", cmd, pi.dwProcessId, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    HeapFree(GetProcessHeap(), 0, cmd);
    return 0;
}
