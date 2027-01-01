/*
 * AVIFIL32 DLL entry point (Odin): registers the LX module as a Win32 DLL and
 * forwards the DLL notifications to Wine's DllMain in factory.c.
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
extern DWORD avifil32_PEResTab;

static HMODULE dllHandle = 0;

extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved);

static BOOL WINAPI AviLibMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID fImpLoad)
{
    return DllMain(hinstDLL, fdwReason, fImpLoad);
}

ULONG SYSTEM DLL_InitAvi(ULONG hModule)
{
    CheckVersionFromHMOD(PE2LX_VERSION, hModule);

    dllHandle = RegisterLxDll(hModule, AviLibMain, (PVOID)&avifil32_PEResTab);
    if (dllHandle == 0)
        return -1;

    return 0;
}

void SYSTEM DLL_TermAvi(ULONG hModule)
{
    if (dllHandle)
       UnregisterLxDll(dllHandle);
}

ULONG SYSTEM DLL_Init(ULONG hModule)
{
    if (DLL_InitDefault(hModule) == -1)
        return -1;
    return DLL_InitAvi(hModule);
}

void SYSTEM DLL_Term(ULONG hModule)
{
    DLL_TermAvi(hModule);
    DLL_TermDefault(hModule);
}
