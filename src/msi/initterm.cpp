/*
 * MSI DLL entry point (Odin): registers the LX module as a Win32 DLL and
 * forwards the DLL notifications to Wine's DllMain in msi_main.c.
 */
#define  INCL_DOSMODULEMGR
#define  INCL_DOSPROCESS
#include <os2wrap.h>                   /* Odin32 OS/2 api wrappers         */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <odin.h>
#include <win32type.h>
#include <winconst.h>
#include <odinlx.h>
#include <misc.h>
#include <initdll.h>

// Win32 resource table (produced by wrc)
extern DWORD msi_PEResTab;

static HMODULE dllHandle = 0;

extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved);

static BOOL WINAPI MsiLibMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID fImpLoad)
{
    return DllMain(hinstDLL, fdwReason, fImpLoad);
}

ULONG SYSTEM DLL_InitMsi(ULONG hModule)
{
    CheckVersionFromHMOD(PE2LX_VERSION, hModule);

    dllHandle = RegisterLxDll(hModule, MsiLibMain, (PVOID)&msi_PEResTab);
    if (dllHandle == 0)
        return -1;

    return 0;
}

void SYSTEM DLL_TermMsi(ULONG hModule)
{
    if (dllHandle)
       UnregisterLxDll(dllHandle);
}

ULONG SYSTEM DLL_Init(ULONG hModule)
{
    if (DLL_InitDefault(hModule) == -1)
        return -1;
    return DLL_InitMsi(hModule);
}

void SYSTEM DLL_Term(ULONG hModule)
{
    DLL_TermMsi(hModule);
    DLL_TermDefault(hModule);
}
