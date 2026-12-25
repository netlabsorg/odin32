/*
 * SetupAPI stubs
 *
 * Copyright 2000 James Hatheway
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include <string.h>
#include "wine/debug.h"
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winnls.h"
#include "setupapi.h"
#include "fdi.h"

#ifdef __WIN32OS2__
extern VOID WIN32API OdinTraceStrExt(const char *tag, const char *str, DWORD a, DWORD b);
#endif

WINE_DEFAULT_DEBUG_CHANNEL(setupapi);


/***********************************************************************
 * Patch 708: SetupIterateCabinet with FDI of CABINET.DLL. It was a stub that always failed, so a program that
 * asks for the file list of a cabinet (setup of Office XP) took its source for corrupt.
 */
typedef HFDI (__cdecl *FDICREATE708)(PFNALLOC, PFNFREE, PFNOPEN, PFNREAD, PFNWRITE, PFNCLOSE, PFNSEEK, int, PERF);
typedef BOOL (__cdecl *FDICOPY708)(HFDI, char *, char *, int, PFNFDINOTIFY, PFNFDIDECRYPT, void *);
typedef BOOL (__cdecl *FDIDESTROY708)(HFDI);

/* The structures of the callback; only pointers to the strings differ between A and W. */
typedef struct { const void *CabinetPath, *CabinetFile, *DiskName; USHORT SetId, CabinetNumber; } CABINFO708;
typedef struct { LPCSTR NameInCabinet; DWORD FileSize, Win32Error; WORD DosDate, DosTime, DosAttribs;
                 CHAR FullTargetName[MAX_PATH]; } FILEINCAB708A;
typedef struct { LPCWSTR NameInCabinet; DWORD FileSize, Win32Error; WORD DosDate, DosTime, DosAttribs;
                 WCHAR FullTargetName[MAX_PATH]; } FILEINCAB708W;
typedef struct { const void *Target, *Source; UINT Win32Error; DWORD Flags; } FILEPATHS708;

typedef struct {
    PSP_FILE_CALLBACK_A handler;        /* A and W have the same parameters */
    BOOL  unicode;
    PVOID context;
    DWORD error;                        /* last error of a callback that ended the iteration */
    char  cabinet[MAX_PATH];            /* full name of the open cabinet */
    char  target[MAX_PATH];             /* file being extracted */
} ITER708;

static void * __cdecl alloc708(ULONG cb)  { return HeapAlloc(GetProcessHeap(), 0, cb); }
static void   __cdecl free708(void *pv)   { if(pv) HeapFree(GetProcessHeap(), 0, pv); }
static INT_PTR __cdecl open708(char *name, int oflag, int pmode)
{
    HANDLE h = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    return h == INVALID_HANDLE_VALUE ? 0 : (INT_PTR)h;      /* as in msi: FDI of Odin and Wine takes 0 for an error */
}
static UINT __cdecl read708(INT_PTR hf, void *pv, UINT cb)
{
    DWORD n = 0;
    return ReadFile((HANDLE)hf, pv, cb, &n, NULL) ? n : 0;
}
static UINT __cdecl write708(INT_PTR hf, void *pv, UINT cb)
{
    DWORD n = 0;
    return WriteFile((HANDLE)hf, pv, cb, &n, NULL) ? n : 0;
}
static int  __cdecl close708(INT_PTR hf)  { return CloseHandle((HANDLE)hf) ? 0 : -1; }
static long __cdecl seek708(INT_PTR hf, long dist, int type) { return SetFilePointer((HANDLE)hf, dist, NULL, type); }

static WCHAR *wide708(const char *s, WCHAR *buf)
{
    if(!MultiByteToWideChar(CP_ACP, 0, s ? s : "", -1, buf, MAX_PATH)) buf[0] = 0;
    return buf;
}

/* "D:\X\NAME.CAB" -> "D:\X\" */
static void pathOf708(const char *full, char *path)
{
    char *p;
    lstrcpynA(path, full, MAX_PATH);
    p = strrchr(path, '\\');
    if(p) p[1] = 0; else path[0] = 0;
}

static UINT cabInfo708(ITER708 *it, UINT msg, PFDINOTIFICATION f, char *newPath)
{
    CABINFO708 ci;
    char  path[MAX_PATH];
    WCHAR w1[MAX_PATH], w2[MAX_PATH], w3[MAX_PATH], wNew[MAX_PATH];
    UINT  rc;

    pathOf708(it->cabinet, path);
    ci.SetId         = f->setID;
    ci.CabinetNumber = f->iCabinet;
    ci.CabinetPath   = it->unicode ? (void *)wide708(path, w1)    : (void *)path;
    ci.CabinetFile   = it->unicode ? (void *)wide708(f->psz1, w2) : (void *)f->psz1;
    ci.DiskName      = it->unicode ? (void *)wide708(f->psz2, w3) : (void *)f->psz2;
    wNew[0] = 0;
    rc = it->handler(it->context, msg, (UINT)&ci, it->unicode && newPath ? (UINT)wNew : (UINT)newPath);
    if(it->unicode && newPath) WideCharToMultiByte(CP_ACP, 0, wNew, -1, newPath, MAX_PATH, NULL, NULL);
    return rc;
}

static INT_PTR __cdecl notify708(FDINOTIFICATIONTYPE type, PFDINOTIFICATION f)
{
    ITER708 *it = (ITER708 *)f->pv;
    WCHAR    w1[MAX_PATH], w2[MAX_PATH];
    UINT     rc;

    switch(type)
    {
    case fdintCABINET_INFO:
        cabInfo708(it, SPFILENOTIFY_CABINETINFO, f, NULL);
        return 0;

    case fdintNEXT_CABINET:
    {
        char newPath[MAX_PATH];
        newPath[0] = 0;
        rc = cabInfo708(it, SPFILENOTIFY_NEEDNEWCABINET, f, newPath);
        if(rc) { it->error = rc; return -1; }
        /* psz3 is a buffer of 256 characters */
        if(newPath[0] && strlen(newPath) < 255) strcpy(f->psz3, newPath);
        return 0;
    }

    case fdintCOPY_FILE:
    {
        HANDLE h;
        if(it->unicode) {
            FILEINCAB708W fi;
            ZeroMemory(&fi, sizeof(fi));
            fi.NameInCabinet = wide708(f->psz1, w1);
            fi.FileSize = f->cb; fi.DosDate = f->date; fi.DosTime = f->time; fi.DosAttribs = f->attribs;
            rc = it->handler(it->context, SPFILENOTIFY_FILEINCABINET, (UINT)&fi, (UINT)wide708(it->cabinet, w2));
            WideCharToMultiByte(CP_ACP, 0, fi.FullTargetName, -1, it->target, MAX_PATH, NULL, NULL);
            it->error = fi.Win32Error;
        }
        else {
            FILEINCAB708A fi;
            ZeroMemory(&fi, sizeof(fi));
            fi.NameInCabinet = f->psz1;
            fi.FileSize = f->cb; fi.DosDate = f->date; fi.DosTime = f->time; fi.DosAttribs = f->attribs;
            rc = it->handler(it->context, SPFILENOTIFY_FILEINCABINET, (UINT)&fi, (UINT)it->cabinet);
            lstrcpynA(it->target, fi.FullTargetName, MAX_PATH);
            it->error = fi.Win32Error;
        }
        if(rc == FILEOP_SKIP) return 0;
        if(rc != FILEOP_DOIT) {
            if(!it->error) it->error = ERROR_OPERATION_ABORTED;
            return -1;
        }
        h = CreateFileA(it->target, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if(h == INVALID_HANDLE_VALUE) { it->error = GetLastError(); return -1; }
        return (INT_PTR)h;
    }

    case fdintCLOSE_FILE_INFO:
    {
        FILEPATHS708 fp;
        FILETIME ftLocal, ft;
        DWORD    attr = f->attribs & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                      FILE_ATTRIBUTE_ARCHIVE);
        if(DosDateTimeToFileTime(f->date, f->time, &ftLocal) && LocalFileTimeToFileTime(&ftLocal, &ft))
            SetFileTime((HANDLE)f->hf, &ft, NULL, &ft);
        CloseHandle((HANDLE)f->hf);
        SetFileAttributesA(it->target, attr ? attr : FILE_ATTRIBUTE_NORMAL);
        fp.Target     = it->unicode ? (void *)wide708(it->target, w1)  : (void *)it->target;
        fp.Source     = it->unicode ? (void *)wide708(it->cabinet, w2) : (void *)it->cabinet;
        fp.Win32Error = 0;
        fp.Flags      = 0;
        rc = it->handler(it->context, SPFILENOTIFY_FILEEXTRACTED, (UINT)&fp, 0);
        if(rc) { it->error = rc; return -1; }
        return TRUE;
    }

    default:                            /* fdintPARTIAL_FILE, fdintENUMERATE */
        return 0;
    }
}

static BOOL iterate708(LPCSTR file, BOOL unicode, PSP_FILE_CALLBACK_A handler, PVOID context)
{
    ITER708 it;
    ERF     erf;
    HMODULE hCab;
    HFDI    hfdi;
    FDICREATE708  pCreate;
    FDICOPY708    pCopy;
    FDIDESTROY708 pDestroy;
    char   *name, path[MAX_PATH];
    DWORD   n, err;
    BOOL    ret = FALSE;

    if(!file || !handler) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    ZeroMemory(&it, sizeof(it));
    ZeroMemory(&erf, sizeof(erf));
    n = GetFullPathNameA(file, MAX_PATH, it.cabinet, &name);
    if(!n || n >= MAX_PATH || !(name = strrchr(it.cabinet, '\\')) || !name[1]) {
        SetLastError(ERROR_INVALID_NAME);
        return FALSE;
    }
    name++;
    if(GetFileAttributesA(it.cabinet) == 0xFFFFFFFF) { SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    pathOf708(it.cabinet, path);
    it.handler = handler;
    it.unicode = unicode;
    it.context = context;

    hCab = LoadLibraryA("CABINET.DLL");
    if(!hCab) return FALSE;
    pCreate  = (FDICREATE708)GetProcAddress(hCab, "FDICreate");
    pCopy    = (FDICOPY708)GetProcAddress(hCab, "FDICopy");
    pDestroy = (FDIDESTROY708)GetProcAddress(hCab, "FDIDestroy");
    err = ERROR_PROC_NOT_FOUND;
    if(pCreate && pCopy && pDestroy) {
        err = ERROR_NOT_ENOUGH_MEMORY;
        hfdi = pCreate(alloc708, free708, open708, read708, write708, close708, seek708, cpuUNKNOWN, &erf);
        if(hfdi) {
            ret = pCopy(hfdi, name, path, 0, notify708, NULL, &it);
            err = it.error;
            if(!ret && !err)
                err = erf.erfOper == FDIERROR_CABINET_NOT_FOUND ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_DATA;
            pDestroy(hfdi);
        }
    }
    FreeLibrary(hCab);
    SetLastError(ret ? ERROR_SUCCESS : err);
    return ret;
}

/***********************************************************************
 *		SetupIterateCabinetA (SETUPAPI.@)
 */
BOOL WINAPI SetupIterateCabinetA(PCSTR CabinetFile, DWORD Reserved,
                                 PSP_FILE_CALLBACK_A MsgHandler, PVOID Context)
{
    BOOL rc = iterate708(CabinetFile, FALSE, MsgHandler, Context);
    DWORD err = GetLastError();
#ifdef __WIN32OS2__
    OdinTraceStrExt("SETUP708-iterate", CabinetFile ? CabinetFile : "(null)", rc, err);
#endif
    SetLastError(err);
    return rc;
}

/***********************************************************************
 *		SetupIterateCabinetW (SETUPAPI.@)
 */
BOOL WINAPI SetupIterateCabinetW(PWSTR CabinetFile, DWORD Reserved,
                                 PSP_FILE_CALLBACK_W MsgHandler, PVOID Context)
{
    char name[MAX_PATH];

    if(!CabinetFile || !WideCharToMultiByte(CP_ACP, 0, CabinetFile, -1, name, sizeof(name), NULL, NULL)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return iterate708(name, TRUE, (PSP_FILE_CALLBACK_A)MsgHandler, Context);
}


/***********************************************************************
 *		TPWriteProfileString (SETUPX.62)
 */
BOOL WINAPI TPWriteProfileString16( LPCSTR section, LPCSTR entry, LPCSTR string )
{
    FIXME( "%s %s %s: stub\n", debugstr_a(section), debugstr_a(entry), debugstr_a(string) );
    return TRUE;
}


/***********************************************************************
 *		suErrorToIds  (SETUPX.61)
 */
DWORD WINAPI suErrorToIds16( WORD w1, WORD w2 )
{
    FIXME( "%x %x: stub\n", w1, w2 );
    return 0;
}

/***********************************************************************
 *		SetupDiOpenClassRegKeyExW  (SETUPAPI.@)
 *
 * WINAPI in description not given
 */
HKEY WINAPI SetupDiOpenClassRegKeyExW(LPGUID class, DWORD access, DWORD flags, LPCWSTR  machine, PVOID reserved)
{
  FIXME("\n");
  return INVALID_HANDLE_VALUE;
}

/***********************************************************************
 *		SetupDiGetClassDescriptionExW  (SETUPAPI.@)
 */
BOOL WINAPI SetupDiGetClassDescriptionExW (GUID* class, LPCWSTR desc, DWORD size, PDWORD required, LPCWSTR  machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		SetupDiClassNameFromGuidExW  (SETUPAPI.@)
 */
BOOL WINAPI SetupDiClassNameFromGuidExW (GUID* class, LPCWSTR desc, DWORD size, PDWORD required, LPCWSTR  machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		SetupDiBuildClassInfoListExW  (SETUPAPI.@)
 */
BOOL WINAPI SetupDiBuildClassInfoListExW(DWORD flags, LPGUID list, DWORD size, PDWORD required,  LPCWSTR  machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		SetupDiGetDeviceInfoListDetailW  (SETUPAPI.@)
 */
BOOL WINAPI SetupDiGetDeviceInfoListDetailW(HDEVINFO devinfo, PSP_DEVINFO_DATA devinfo_data )
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		SetupDiCreateDeviceInfoListExW  (SETUPAPI.@)
 */
HDEVINFO WINAPI SetupDiCreateDeviceInfoListExW(LPGUID class, HWND parend, LPCWSTR machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		  (SETUPAPI.@)
 *
 * NO WINAPI in description given
 */
HDEVINFO WINAPI SetupDiGetClassDevsExW(LPGUID class, LPCWSTR filter, HWND parent, DWORD flags, HDEVINFO deviceset, LPCWSTR machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		SetupDiClassGuidsFromNameExW  (SETUPAPI.@)
 */
BOOL WINAPI SetupDiClassGuidsFromNameExW(LPCWSTR class, LPGUID list, DWORD size, PDWORD required,  LPCWSTR  machine, PVOID reserved)
{
  FIXME("\n");
  return FALSE;
}

/***********************************************************************
 *		CM_Connect_MachineW  (SETUPAPI.@)
 */
DWORD WINAPI CM_Connect_MachineW(LPCWSTR name, void * machine)
{
#define  CR_SUCCESS       0x00000000
#define  CR_ACCESS_DENIED 0x00000033
  FIXME("\n");
  return  CR_ACCESS_DENIED;
}

/***********************************************************************
 *		CM_Disconnect_Machine  (SETUPAPI.@)
 */
DWORD WINAPI CM_Disconnect_Machine(DWORD handle)
{
  FIXME("\n");
  return  CR_SUCCESS;

}
