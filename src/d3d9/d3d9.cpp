/*
 * d3d9 - Direct3D 9 stub (patch 346)
 * Odin32 compatibility DLL for programs that import d3d9.dll (LibreOffice
 * mergedlo.dll: Direct3DCreate9).  There is no Direct3D: Direct3DCreate9
 * returns NULL as on a system without Direct3D 9.
 */
#include <os2win.h>

#define VC_D3DERR_NOTAVAILABLE  ((LONG)0x8876086A)

extern "C" {

LPVOID WINAPI Direct3DCreate9(UINT SDKVersion)
{
    return NULL;
}

LONG WINAPI Direct3DCreate9Ex(UINT SDKVersion, LPVOID *ppD3D)
{
    if(ppD3D) *ppD3D = NULL;
    return VC_D3DERR_NOTAVAILABLE;
}

} // extern "C"
