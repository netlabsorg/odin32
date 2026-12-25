/* $Id: virtual.cpp,v 1.55 2003-04-02 11:03:32 sandervl Exp $ */

/*
 * Win32 virtual memory functions
 *
 * Copyright 1998-1999 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 1998 Knut St. Osmundsen
 * Copyright 1998 Peter FitzSimmons
 * Copyright 2002-2003 Innotek Systemberatung GmbH (sandervl@innotek.de)
 *
 * Parts (VIRTUAL_MapFileA/W) based on Wine code (memory\virtual.c):
 *
 * Copyright 1997 Alexandre Julliard
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

#include <odin.h>
#include <odinwrap.h>

#include <os2win.h>
#include "odintrace.h"
#include <stdlib.h>
#include <string.h>
#include <win/virtual.h>
#include <win/thread.h>
#include <heapstring.h>
#include <handlemanager.h>
#include "mmap.h"
#include "oslibdos.h"
#include "oslibmem.h"

#define DBG_LOCALLOG    DBG_virtual
#include "dbglocal.h"

ODINDEBUGCHANNEL(KERNEL32-VIRTUAL)

#define PAGE_SHIFT 12

static volatile ULONG va341Fail = 0, va341Size = 0, va341Rc = 0;
extern "C" void OdinVaFail341(ULONG *v) {
    v[0] = va341Fail; v[1] = va341Size; v[2] = va341Rc;
}

#include "stall516.h"
#include <stdio.h>
#include <vmutex.h>
/* 494: ring of the last failed VirtualAlloc calls */
static volatile ULONG va494Total = 0;
static ULONG va494Ring[8][8];
/* 526 (diagnostic): failures WITHOUT a wanted address are the ones that matter;
 * the 494 ring is flooded by fixed-address attempts. */
extern "C" void OdinProbe526(ULONG size, ULONG *w);
static volatile ULONG va526Total = 0;
static ULONG va526Ring[4][16];
extern "C" ULONG OdinVaRing526(ULONG idx, ULONG *out) {
    if(idx == 0xFFFFFFFFUL) return va526Total;
    if(idx >= 4) return 0;
    for(int i = 0; i < 16; i++) out[i] = va526Ring[idx][i];
    return va526Ring[idx][0] != 0;
}
extern "C" ULONG OdinVaRing494(ULONG idx, ULONG *out) {
    if(idx == 0xFFFFFFFFUL) return va494Total;
    if(idx >= 8) return 0;
    for(int i = 0; i < 8; i++) out[i] = va494Ring[idx][i];
    return va494Ring[idx][7] != 0;
}

/***********************************************************************
 *             CreateFileMapping32A   (KERNEL32.46)
 * Creates a named or unnamed file-mapping object for the specified file
 *
 * RETURNS
 *  Handle: Success
 *  0: Mapping object does not exist
 *  NULL: Failure
 */
extern "C" void Odin394Note(const char *, unsigned long, unsigned long, unsigned long);
HANDLE WINAPI CreateFileMappingA(
                HANDLE hFile,   /* [in] Handle of file to map */
                SECURITY_ATTRIBUTES *sa, /* [in] Optional security attributes*/
                DWORD protect,   /* [in] Protection for mapping object */
                DWORD size_high, /* [in] High-order 32 bits of object size */
                DWORD size_low,  /* [in] Low-order 32 bits of object size */
                LPCSTR name      /* [in] Name of file-mapping object */ )
{
 HANDLE hFileMap;

   dprintf(("CreateFileMappingA: %x %x %x%x %s", hFile, protect, size_high, size_low, name));
   hFileMap = HMCreateFileMapping(hFile, sa, protect, size_high, size_low, name);
   { DWORD e394 = GetLastError(); Odin394Note(hFileMap ? "CFMOK394" : "CFMERR394", (DWORD)hFile, protect, hFileMap ? size_low : e394); SetLastError(e394); }
   OdinTrace("CreateFileMapping", name, (DWORD)hFile, (DWORD)hFileMap);
   OdinTrace("CreateFileMapping-args", NULL, protect, size_low);
   dprintf(("CreateFileMappingA returned %x", hFileMap));
   return hFileMap;
}


/***********************************************************************
 *             CreateFileMapping32W   (KERNEL32.47)
 * See CreateFileMapping32A
 */
HANDLE WINAPI CreateFileMappingW( HANDLE hFile, LPSECURITY_ATTRIBUTES attr,
                                      DWORD protect, DWORD size_high,
                                      DWORD size_low, LPCWSTR name )
{
    LPSTR nameA = HEAP_strdupWtoA( GetProcessHeap(), 0, name );
    HANDLE ret = CreateFileMappingA( hFile, attr, protect,
                                         size_high, size_low, nameA );
    HeapFree( GetProcessHeap(), 0, nameA );
    return ret;
}


/***********************************************************************
 *             OpenFileMapping32A   (KERNEL32.397)
 * Opens a named file-mapping object.
 *
 * RETURNS
 *  Handle: Success
 *  NULL: Failure
 */
HANDLE WINAPI OpenFileMappingA(
                DWORD access,   /* [in] Access mode */
                BOOL inherit, /* [in] Inherit flag */
                LPCSTR name )   /* [in] Name of file-mapping object */
{
    dprintf(("OpenFileMappingA: %x %d %s", access, inherit, name));
    return HMOpenFileMapping(access, inherit, name);
}


/***********************************************************************
 *             OpenFileMapping32W   (KERNEL32.398)
 * See OpenFileMapping32A
 */
HANDLE WINAPI OpenFileMappingW( DWORD access, BOOL inherit, LPCWSTR name)
{
    LPSTR nameA = HEAP_strdupWtoA( GetProcessHeap(), 0, name );
    HANDLE ret = OpenFileMappingA( access, inherit, nameA );
    HeapFree( GetProcessHeap(), 0, nameA );
    return ret;
}


extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
/* 528 (diagnostic): the last map/unmap calls of this process, for a crash that
 * reads from an address which should be (or was) a mapped view.
 * w: seq kind(1 map, 0 unmap) addr size offset access handle err caller */
extern "C" int OdinView528(ULONG addr, ULONG *w, char *name);
static volatile ULONG map528Seq = 0;
static ULONG map528Ring[256][9];
static void map528Note(ULONG kind, ULONG addr, ULONG size, ULONG offset,
                       ULONG access, ULONG handle, ULONG err, ULONG caller)
{
    ULONG seq = __sync_add_and_fetch(&map528Seq, 1);
    ULONG *r = map528Ring[seq & 255];
    if(kind && addr) {                      /* size 0 = whole mapping */
        ULONG w[6]; char name[32];
        if(OdinView528(addr, w, name)) size = w[1];
    }
    r[1] = kind; r[2] = addr; r[3] = size; r[4] = offset; r[5] = access;
    r[6] = handle; r[7] = err; r[8] = caller; r[0] = seq;
}
extern "C" ULONG OdinMapRing528(ULONG back, ULONG *w)
{
    ULONG last = map528Seq;
    if(!w) return last;
    if(back >= 256 || back >= last) return 0;
    for(int i = 0; i < 9; i++) w[i] = map528Ring[(last - back) & 255][i];
    return w[0] == last - back;
}
// 371: record the actual Win32 API return site, not the internal Ex wrapper.
static LPVOID odin371Map(HANDLE handle, DWORD access, DWORD offset_high,
                        DWORD offset_low, DWORD count, LPVOID addr, DWORD caller)
{
    LPVOID mv = HMMapViewOfFileEx(handle, access, offset_high, offset_low, count, addr);
    DWORD err = GetLastError();
    map528Note(1, (ULONG)mv, count, offset_low, access, (DWORD)handle, mv ? 0 : err, caller);
    Odin394Note(mv ? "MAPOK394" : "MAPERR394", (DWORD)handle, mv ? (DWORD)mv : err, count);
    OdinTrace("MapViewOfFileEx", NULL, (DWORD)mv, (DWORD)handle);
    OdinTrace("MapViewOfFileEx-args", NULL, access, count);
    if(mv == NULL) OdinTrace("MapViewOfFileEx-fail", NULL, err, count);
    if(count >= 8*1024*1024 || count == 0 || mv == NULL) {
        // Match result address to VIEW369 in the same process/thread.
        OdinEvent348("MAPCALL371", caller, (DWORD)handle, (DWORD)mv);
        OdinEvent348("MAPARGS371", count, offset_low, access);
        if(offset_high || addr)
            OdinEvent348("MAPEX371", offset_high, (DWORD)addr, caller);
        if(!mv) OdinEvent348("MAPERR371", caller, err, count);
    }
    SetLastError(err);
    return mv;
}

/***********************************************************************
 *             MapViewOfFile   (KERNEL32.385)
 * Maps a view of a file into the address space
 *
 * RETURNS
 *  Starting address of mapped view
 *  NULL: Failure
 */
LPVOID WINAPI MapViewOfFile(
              HANDLE mapping,  /* [in] File-mapping object to map */
              DWORD access,      /* [in] Access mode */
              DWORD offset_high, /* [in] High-order 32 bits of file offset */
              DWORD offset_low,  /* [in] Low-order 32 bits of file offset */
              DWORD count        /* [in] Number of bytes to map */
)
{
    return odin371Map(mapping, access, offset_high, offset_low, count,
                      NULL, (DWORD)__builtin_return_address(0));
}


/***********************************************************************
 *             MapViewOfFileEx   (KERNEL32.386)
 * Maps a view of a file into the address space
 *
 * RETURNS
 *  Starting address of mapped view
 *  NULL: Failure
 */
LPVOID WINAPI MapViewOfFileEx(
              HANDLE handle,   /* [in] File-mapping object to map */
              DWORD access,      /* [in] Access mode */
              DWORD offset_high, /* [in] High-order 32 bits of file offset */
              DWORD offset_low,  /* [in] Low-order 32 bits of file offset */
              DWORD count,       /* [in] Number of bytes to map */
              LPVOID addr        /* [in] Suggested starting address for mapped view */
)
{
  return odin371Map(handle, access, offset_high, offset_low, count,
                    addr, (DWORD)__builtin_return_address(0));
}


/***********************************************************************
 *             FlushViewOfFile   (KERNEL32.262)
 * Writes to the disk a byte range within a mapped view of a file
 *
 * RETURNS
 *  TRUE: Success
 *  FALSE: Failure
 */
BOOL WINAPI FlushViewOfFile(
              LPCVOID base, /* [in] Start address of byte range to flush */
              DWORD cbFlush /* [in] Number of bytes in range */
)
{
 Win32MemMap *map;
 DWORD offset;
 BOOL ret;

    if (!base)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    map = Win32MemMapView::findMapByView((ULONG)base, &offset, MEMMAP_ACCESS_READ);
    if(map == NULL) {
        //This is what NT4, SP6 returns for an invalid view address
        SetLastError( ERROR_INVALID_ADDRESS );
        return FALSE;
    }
    ret = map->flushView((ULONG)base, offset, cbFlush);
    map->Release();
    return ret;
}


/***********************************************************************
 *             UnmapViewOfFile   (KERNEL32.540)
 * Unmaps a mapped view of a file.
 *
 * NOTES
 *  Should addr be an LPCVOID?
 *
 * RETURNS
 *  TRUE: Success
 *  FALSE: Failure
 */
BOOL WINAPI UnmapViewOfFile(LPVOID addr /* [in] Address where mapped view begins */
)
{
    Win32MemMap *map;
    BOOL  ret;

    if (!addr)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    map528Note(0, (ULONG)addr, 0, 0, 0, 0, 0, (DWORD)__builtin_return_address(0));
    map = Win32MemMapView::findMapByView((ULONG)addr);
    if(map == NULL) {
        OdinEvent348("UNMAPMISS369", (ULONG)addr, 0, 0);
        SetLastError( ERROR_FILE_NOT_FOUND );
        return FALSE;
    }
    ret = map->unmapViewOfFile(addr);
    map->Release();
    if(!ret) {
        DWORD err = GetLastError();
        OdinEvent348("UNMAPFAIL369", (ULONG)addr, err, 0);
        SetLastError(err);
    }
    return ret;
}

/***********************************************************************
 *             VIRTUAL_MapFileW
 *
 * Helper function to map a file to memory:
 *  name            -   file name
 *  [RETURN] ptr        -   pointer to mapped file
 */
HANDLE WINAPI VIRTUAL_MapFileW( LPCWSTR name , LPVOID *lpMapping, BOOL fReadIntoMemory)
{
    HANDLE hFile, hMapping = -1;

    hFile = CreateFileW( name, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, 0);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        hMapping = CreateFileMappingA( hFile, NULL, PAGE_READONLY | ((fReadIntoMemory) ? SEC_COMMIT : 0), 0, 0, NULL );
        CloseHandle( hFile );
        if (hMapping)
        {
            *lpMapping = MapViewOfFile( hMapping, FILE_MAP_READ, 0, 0, 0 );
        }
    }
    return hMapping;
}

/***********************************************************************
 *             VIRTUAL_MapFileA
 *
 * Helper function to map a file to memory:
 *  name            -   file name
 *  [RETURN] ptr        -   pointer to mapped file
 */
HANDLE WINAPI VIRTUAL_MapFileA( LPCSTR name , LPVOID *lpMapping, BOOL fReadIntoMemory)
{
    HANDLE hFile, hMapping = -1;

    hFile = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL,
                        OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, 0);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        hMapping = CreateFileMappingA( hFile, NULL, PAGE_READONLY | ((fReadIntoMemory) ? SEC_COMMIT : 0), 0, 0, NULL );
        CloseHandle( hFile );
        if (hMapping)
        {
            *lpMapping = MapViewOfFile( hMapping, FILE_MAP_READ, 0, 0, 0 );
        }
    }
    return hMapping;
}
//******************************************************************************
// Translate OS2 page attributes to Windows attribute, state and type values
//******************************************************************************
void TranslateOS2PageAttr(DWORD os2attr, DWORD *lpdwWinProtect, DWORD *lpdwWinState,
                          DWORD *lpdwWinType)
{
    DWORD State, Type;

    if(!lpdwWinState) lpdwWinState = &State;
    if(!lpdwWinType)  lpdwWinType = &Type;

    *lpdwWinProtect  = 0;
    *lpdwWinState    = 0;
    *lpdwWinType     = 0;

    //Windows protection values are exclusive: never combine PAGE_READWRITE
    //with PAGE_EXECUTE_READWRITE (0x44). Acrobat 5 checks VirtualQuery's
    //Protect for 2/4/0x20/0x40 before it draws a toolbar icon and skipped
    //every icon in Odin's (executable) heap memory.
    if(os2attr & PAG_EXECUTE) {
        if(os2attr & PAG_WRITE)
            *lpdwWinProtect = PAGE_EXECUTE_READWRITE;
        else
        if(os2attr & PAG_READ)
            *lpdwWinProtect = PAGE_EXECUTE_READ;
        else
            *lpdwWinProtect = PAGE_EXECUTE;
    }
    else
    if(os2attr & PAG_WRITE)
        *lpdwWinProtect = PAGE_READWRITE;
    else
    if(os2attr & PAG_READ)
        *lpdwWinProtect = PAGE_READONLY;

    if(os2attr & PAG_GUARD)
        *lpdwWinProtect |= PAGE_GUARD;

    if(os2attr & PAG_FREE)
        *lpdwWinState = MEM_FREE;
    else
    if(os2attr & PAG_COMMIT)
        *lpdwWinState = MEM_COMMIT;
    else
        *lpdwWinState = MEM_RESERVE;

    //TODO: MEM_MAPPED & MEM_IMAGE (==SEC_IMAGE)
    if(!(os2attr & PAG_SHARED))
        *lpdwWinType = MEM_PRIVATE;

    // Pages can be committed but not necessarily accessible!!
    if (!(os2attr & (PAG_READ | PAG_WRITE | PAG_EXECUTE | PAG_GUARD)))
        *lpdwWinProtect = PAGE_NOACCESS;

}
//******************************************************************************
// Translate Windows page attributes to OS/2 page attributes
//******************************************************************************
void TranslateWinPageAttr(DWORD dwProtect, DWORD *lpdwOS2Attr)
{
    *lpdwOS2Attr = 0;

    if(dwProtect & PAGE_READONLY)     *lpdwOS2Attr |= PAG_READ;
    if(dwProtect & PAGE_READWRITE)    *lpdwOS2Attr |= (PAG_READ | PAG_WRITE);
    if(dwProtect & PAGE_WRITECOPY)    *lpdwOS2Attr |= (PAG_READ | PAG_WRITE);

    if(dwProtect & PAGE_EXECUTE)      *lpdwOS2Attr |= (PAG_EXECUTE | PAG_READ);
    if(dwProtect & PAGE_EXECUTE_READ) *lpdwOS2Attr |= (PAG_EXECUTE | PAG_READ);
    if(dwProtect & PAGE_EXECUTE_READWRITE)
        *lpdwOS2Attr |= (PAG_EXECUTE | PAG_WRITE | PAG_READ);
    if(dwProtect & PAGE_EXECUTE_WRITECOPY)
        *lpdwOS2Attr |= (PAG_EXECUTE | PAG_WRITE | PAG_READ);

    if(dwProtect & PAGE_GUARD)
        *lpdwOS2Attr |= PAG_GUARD;

    if(dwProtect & PAGE_NOACCESS)     *lpdwOS2Attr |= PAG_READ; //can't do this in OS/2
}


#define OBJ_LOCSPECIFIC 0x1000

/*
 * Patch 321: decommit cache. Chromium's allocators decommit (VirtualFree MEM_DECOMMIT)
 * and recommit (VirtualAlloc MEM_COMMIT) the same small ranges again and again: up to
 * 1600 such calls a second, each a DosSetMem in the kernel, and every recommitted page
 * faulted in again (zero fill) when touched. A decommitted read/write range of 4..256 KB
 * now stays committed and is remembered; when the same range is committed again it is
 * only cleared (Windows hands out recommitted pages as zeros). The cache holds at most
 * 64 ranges / 24 MB; older ones are really decommitted. Ranges that are released,
 * protected or committed in another shape are really decommitted first.
 * Only with ODIN_DECOMMITCACHE=1 (patch 323).
 * Patch 517: entries used to be really decommitted after the lock had been
 * given up. Another thread could commit the same range in between and then had
 * its live pages taken away (the crash while scrolling). One mutex now covers
 * every change of the list together with its DosSetMem, and the callers no
 * longer skip it just because the list looks empty.
 */
extern "C" volatile ULONG g_stDccHit, g_stDccPut;   /* hangdump.cpp (STAT dch/dcp) */
#define DCC_MAX     64
#define DCC_MAXSIZE (256*1024)
#define DCC_MAXSUM  (24*1024*1024)
typedef struct { ULONG addr, size; } DCCENT;
static DCCENT        dcc[DCC_MAX];
static int           dccN = 0;
static ULONG         dccSum = 0;
static VMutex        dccMutex;
static volatile ULONG vt562WalkN = 0, vt562WalkUs = 0;     /* 562: size search before a release */
static int           dccState = 0;        //0 unknown, 1 on, -1 off

/* 560: ODIN_DECOMMITCACHE=2, dccState 2: page by page, oslibmem.cpp / pagecache560.h */
extern "C" int   OdinPc560Init(void);
extern "C" int   OdinPc560Free(ULONG addr, ULONG size);
extern "C" int   OdinPc560Commit(ULONG addr, ULONG size);
extern "C" void  OdinPc560Flush(ULONG addr, ULONG size);
extern "C" void  OdinPc560Forget(ULONG addr, ULONG size);
extern "C" ULONG OdinPc560Count(void);
extern "C" int   OdinPc567Ahead(ULONG addr, ULONG size);
extern "C" ULONG OdinPc567Count(ULONG *pages);
static BOOL ahead567(void)              /* ODIN_COMMITAHEAD=0 switches it off */
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_COMMITAHEAD"); on = !(e && *e == '0'); }
    return on;
}
static void dccEnter() { dccMutex.enter(); }
static void dccLeave() { dccMutex.leave(); }
static int  dccOn()
{
    if(dccState == 0) {
        /* patch 323: only with ODIN_DECOMMITCACHE=1. Few hits (~20/s against ~900
         * VirtualAlloc/s) and Supermium crashed while scrolling fast with it. */
        const char *e = getenv("ODIN_DECOMMITCACHE");
        if(e && *e == '2') {
            if(OdinPc560Init()) dccState = 2;
            return dccState > 0;                /* another thread may still be starting it */
        }
        dccState = (e && *e == '1') ? 1 : -1;
    }
    return dccState > 0;
}
//take entry i out (lock held); returns it
static DCCENT dccTake(int i)
{
    DCCENT e = dcc[i];
    dcc[i] = dcc[--dccN];
    dccSum -= e.size;
    return e;
}
//really decommit all cached ranges that overlap [addr, addr+size); lock held
static void dccFlushLocked(ULONG addr, ULONG size)
{
    int i;
    for(i = 0; i < dccN; ) {
        if(dcc[i].addr < addr + size && addr < dcc[i].addr + dcc[i].size) {
            DCCENT e = dccTake(i);
            OSLibDosSetMem((LPVOID)e.addr, e.size, PAG_DECOMMIT);
        }
        else i++;
    }
}
static void dccFlushRange(ULONG addr, ULONG size)
{
    if(dccState <= 0) return;
    if(dccState == 2) { OdinPc560Flush(addr, size); return; }
    dccEnter();
    dccFlushLocked(addr, size);
    dccLeave();
}
//a MEM_COMMIT of exactly a cached range: clear it and hand it out
static BOOL dccCommit(ULONG addr, ULONG size)
{
    int i, found = -1;
    if(dccState <= 0) return FALSE;
    if(dccState == 2) {
        if(!OdinPc560Commit(addr, size)) {
            if(size > 0x2000 || !ahead567()) return FALSE;
            ULONG off;                  //not for memory of a mapped view
            Win32MemMap *map = Win32MemMapView::findMapByView(addr, &off, MEMMAP_ACCESS_READ);
            if(map) { map->Release(); return FALSE; }
            return OdinPc567Ahead(addr, size) != 0;
        }
        __sync_fetch_and_add(&g_stDccHit, size >> 12);
        return TRUE;
    }
    dccEnter();
    for(i = 0; i < dccN; i++)
        if(dcc[i].addr == addr && dcc[i].size == size) { found = i; break; }
    if(found >= 0) dccTake(found);
    else dccFlushLocked(addr, size);     //other shape: back to the real state
    dccLeave();
    if(found < 0) return FALSE;
    memset((LPVOID)addr, 0, size);
    __sync_fetch_and_add(&g_stDccHit, 1);
    return TRUE;
}
//a MEM_DECOMMIT: keep the range (TRUE) if it is small and fully committed read/write
static BOOL dccDecommit(ULONG addr, ULONG size)
{
    ULONG cb = size, fl = 0;
    if(!dccOn() || (addr & 0xFFF) || size < 0x1000 || (size > DCC_MAXSIZE && dccState != 2) || (size & 0xFFF))
        return FALSE;
    {   //not for memory of a mapped view
        ULONG off;
        Win32MemMap *map = Win32MemMapView::findMapByView(addr, &off, MEMMAP_ACCESS_READ);
        if(map) { map->Release(); return FALSE; }
    }
    if(dccState == 2) {
        if(!OdinPc560Free(addr, size)) return FALSE;
        __sync_fetch_and_add(&g_stDccPut, size >> 12);
        return TRUE;
    }
    dccEnter();
    dccFlushLocked(addr, size);          //no overlapping entries
    if(OSLibDosQueryMem((LPVOID)addr, &cb, &fl) || cb < size ||
       (fl & (PAG_COMMIT|PAG_READ|PAG_WRITE|PAG_EXECUTE|PAG_GUARD)) != (PAG_COMMIT|PAG_READ|PAG_WRITE)) {
        dccLeave();
        return FALSE;
    }
    while(dccN && (dccN >= DCC_MAX || dccSum + size > DCC_MAXSUM)) {
        DCCENT e = dccTake(0);           //make room: the oldest goes for real
        OSLibDosSetMem((LPVOID)e.addr, e.size, PAG_DECOMMIT);
    }
    dcc[dccN].addr = addr; dcc[dccN].size = size; dccN++;
    dccSum += size;
    dccLeave();
    __sync_fetch_and_add(&g_stDccPut, 1);
    return TRUE;
}
//******************************************************************************
//NOTE: Do NOT set the last error to ERROR_SUCCESS if successful. Windows
//      does not do this either!
//******************************************************************************
extern "C" volatile ULONG g_stVa, g_stVf, g_stVq;     /* hangdump.cpp (patch 314) */
extern "C" volatile ULONG g_va379Probe, g_va379Deny;
extern "C" int Odin379SampleEnabled(void);
extern "C" void Odin398AnonCommit(ULONG size, ULONG rc);
extern "C" void Odin379Record(ULONG op, ULONG caller, ULONG addr, ULONG size,
                               ULONG flags, ULONG protect, ULONG result, ULONG err);
extern "C" DWORD OdinAlign380Reserve(LPVOID *out, DWORD flags, BOOL *ambiguous414, const ULONG *avoid426, ULONG count426);
extern "C" BOOL OdinAlign405Commit(LPVOID *out, DWORD size, DWORD flags, DWORD *result);
extern "C" int OdinW32k568Reserve(LPVOID *out, DWORD flags, ULONG *step, ULONG *detail, ULONG *raw390, ULONG *span390, ULONG *attr390, ULONG *rc390);
static LPVOID WIN32API va379Impl(LPVOID lpvAddress,
                             DWORD  cbSize,
                             DWORD  fdwAllocationType,
                             DWORD  fdwProtect, const ULONG *avoid426, ULONG count426)
{
    PVOID Address;
    ULONG flag = 0, base;
    ULONG remainder;
    DWORD rc;

    if (cbSize > 0x7fc00000)  /* 2Gb - 4Mb */
    {
        dprintf(("VirtualAlloc: size too large"));
        SetLastError( ERROR_OUTOFMEMORY );
        return NULL;
    }

    // MEM_RESET / MEM_RESET_UNDO: the contents of the committed pages are no
    // longer (again) of interest. OS/2 has nothing like it; the pages simply
    // keep their contents, which is always allowed. Chromium PartitionAlloc
    // (DiscardSystemPages) CHECKs that this succeeds.
    if(fdwAllocationType == 0x00080000 /*MEM_RESET*/ ||
       fdwAllocationType == 0x01000000 /*MEM_RESET_UNDO*/)
    {
        if(lpvAddress == NULL || cbSize == 0) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        return lpvAddress;
    }
    // We're ignoring MEM_TOP_DOWN for now
    if (!(fdwAllocationType & (MEM_COMMIT | MEM_RESERVE)) ||
       (fdwAllocationType & ~(MEM_COMMIT | MEM_RESERVE | MEM_TOP_DOWN)))
    {
        dprintf(("VirtualAlloc: Invalid parameter"));
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }

    //round address and size to page boundaries
    remainder  = (ULONG)lpvAddress & 0xFFF;
    lpvAddress = (LPVOID)((ULONG)lpvAddress & ~0xFFF);
    Address    = lpvAddress;

    cbSize    += remainder;
    remainder  = cbSize & 0xFFF;
    cbSize    &= ~0xFFF;
    if(remainder)
        cbSize += PAGE_SIZE;

    //decommit cache (patch 321)
    if(lpvAddress && dccState > 0) {
        if(fdwAllocationType == MEM_COMMIT && fdwProtect == PAGE_READWRITE) {
            if(dccCommit((ULONG)lpvAddress, cbSize))
                return lpvAddress;
        }
        else dccFlushRange((ULONG)lpvAddress, cbSize);
    }

    //Translate windows page attributes (flag is reset to 0!!)
    TranslateWinPageAttr(fdwProtect, &flag);

    if(fdwAllocationType & MEM_COMMIT)
    {
        dprintf(("VirtualAlloc: commit\n"));
        flag |= PAG_COMMIT;
    }

    // The below doesn't seem to be true any longer, at least when it comes to
    // Odin and Java. Need to do more testing to make sure
#if 1
    if(fdwAllocationType & MEM_RESERVE) {
        //SvL: DosRead crashes if memory is initially reserved with write
        //     access disabled (OS/2 bug) even if the commit sets the page
        //     flags to read/write:
        // DosSetMem does not alter the 16 bit selectors so if you change memory
        // attributes and then access the memory with a 16 bit API (such as DosRead),
        // it will have the old (alloc time) attributes
        flag |= PAG_READ|PAG_WRITE;
    }
#endif

    //just do this if other options are used
    if(!(flag & (PAG_READ | PAG_WRITE | PAG_EXECUTE)) || flag == 0)
    {
        dprintf(("VirtualAlloc: Unknown protection flags, default to read/write"));
        flag |= PAG_READ | PAG_WRITE;
    }

    if(lpvAddress)
    {
        Win32MemMap *map;
        ULONG offset, nrpages, accessflags = 0;

        nrpages = cbSize >> PAGE_SHIFT;
        if(cbSize & 0xFFF)
            nrpages++;

        if(flag & PAG_READ) {
            accessflags |= MEMMAP_ACCESS_READ;
        }
        if(flag & PAG_WRITE) {
            accessflags |= MEMMAP_ACCESS_WRITE;
        }
        if(flag & PAG_EXECUTE) {
            accessflags |= MEMMAP_ACCESS_EXECUTE;
        }
        map = Win32MemMapView::findMapByView((ULONG)lpvAddress, &offset, accessflags);
        if(map && (fdwAllocationType & MEM_RESERVE)) {
            //Reserving at an address inside a mapped view (a loaded DLL image or a
            //mapped file) must fail as on Windows; the caller picks another address.
            //Chromium's PartitionAlloc reserves at random hint addresses and got the
            //memory of D3DCOMPILER_47.DLL here, then crashed writing to it.
            map->Release();
            OdinTrace("VirtualAlloc-reserve-inview", NULL, (DWORD)lpvAddress, cbSize);
            SetLastError(ERROR_INVALID_ADDRESS);
            return NULL;
        }
        if(map) {
            //TODO: We don't allow protection flag changes for mmaped files now
            map->commitPage((ULONG)lpvAddress, offset, FALSE, nrpages);
            map->Release();
            return lpvAddress;
        }
        /* trying to allocate memory at specified address */
        if(fdwAllocationType & MEM_RESERVE)
        {
            //Chromium's PartitionAlloc reserves its 2 MB super pages at random hint
            //addresses and takes another address when a hint fails. Hints below
            //512 MB took the address space that the whole system shares for shared
            //memory (51 super pages = 102 MB in Supermium, the shared arena ran out,
            //PM/WPS hung). Such reservations (2 MB aligned, multiples of 2 MB) below
            //512 MB fail as an occupied address would; the program then asks for
            //memory without an address and gets high memory.
            //Patch 324: only while high memory still has room for it. When it is full,
            //DosAllocMem without an address returns low memory, PartitionAlloc then asks
            //for the 2 MB aligned address inside it, was refused here, and tried again
            //forever (about 3000 VirtualAlloc a second, every other thread waiting on its
            //lock: hang from bild.de to YouTube).
            BOOL fHighFree = FALSE;
            if((ULONG)lpvAddress < 0x20000000 && ((ULONG)lpvAddress & 0x1FFFFF) == 0 &&
               cbSize >= 0x200000 && (cbSize & 0x1FFFFF) == 0)
            {
                __sync_fetch_and_add(&g_va379Probe, 1);
                PVOID probe = NULL;
                if(OSLibDosAllocMem(&probe, cbSize, PAG_READ) == 0) {
                    fHighFree = ((ULONG)probe >= 0x20000000);
                    OSLibDosFreeMem(probe);
                }
            }
            if(fHighFree)
            {
                __sync_fetch_and_add(&g_va379Deny, 1);
                static int cntLowHint = 0;
                if(cntLowHint++ < 20) OdinTrace("VirtualAlloc-lowhint", NULL, (DWORD)lpvAddress, cbSize);
                SetLastError(ERROR_INVALID_ADDRESS);
                return NULL;
            }
            //Windows: reserving a range that is already reserved/committed fails.  Without this check the
            //request "succeeded" on memory owned by someone else (e.g. a loaded PE image) and the caller's
            //later VirtualFree(MEM_RELEASE) freed that owner's whole allocation (Supermium/Chromium probes
            //an address this way right after a DLL was loaded there).
            if(1)
            {
                ULONG qsize = cbSize, qflags = 0;
                DWORD qrc = OSLibDosQueryMem(lpvAddress, &qsize, &qflags);
                OdinTrace("VALLOC-q", NULL, qrc, qflags);
                if(qrc == 0 && !(qflags & 0x4000 /*PAG_FREE*/))
                {
                    SetLastError(ERROR_INVALID_ADDRESS);
                    return NULL;
                }
            }
            rc = OSLibDosAllocMem(&Address, cbSize, flag |OBJ_LOCSPECIFIC);
            dprintf(("Allocation at specified address: %x. rc: %i", Address, rc));
            if (rc)
            {
                SetLastError(ERROR_OUTOFMEMORY);
                return NULL;
            }
            dprintf(("Allocated at specified address: %x. rc: %i", Address, rc));
            return(Address);
        }
    }

    // Patch 398: a NULL-address commit has no existing OS/2 region to commit.
    // Use the same allocation fallback directly, preserving the original
    // fixed-address path and the common success/error handling below.
    if(!lpvAddress && cbSize && (fdwAllocationType & MEM_COMMIT))
    {
        Address = NULL;
        /* 405: test naturally aligned anonymous committed RW blocks of the
         * two sizes observed in the retry loop. Fixed requests are unchanged. */
        if(!OdinAlign405Commit(&Address, cbSize, flag, &rc))
            rc = OSLibDosAllocMem(&Address, cbSize, flag);
        Odin398AnonCommit(cbSize, rc);
    }
    else if(fdwAllocationType & MEM_COMMIT)
    {
        Address = lpvAddress;

        //try to commit the pages
        rc = OSLibDosSetMem(lpvAddress, cbSize, flag);

        //might try to commit larger part with same base address
        if(rc == OSLIB_ERROR_ACCESS_DENIED && cbSize > PAGE_SIZE )
        {
            rc = 0; // report success only after the entire range was processed
            while(cbSize)
            {
                //check if the app tries to commit an already commited part of memory or change the protection flags
                ULONG size = cbSize, os2flags, newrc;
                newrc = OSLibDosQueryMem(lpvAddress, &size, &os2flags);
                if(newrc == 0 && size && !(os2flags & PAG_FREE))
                {
                    if(size > cbSize) size = cbSize;
                    if((size & (PAGE_SIZE-1)) || (ULONG)lpvAddress > 0xffffffffUL - size) {
                        rc = ERROR_INVALID_ADDRESS;
                        break;
                    }
                    if(os2flags & PAG_COMMIT)
                    {
                        dprintf(("VirtualAlloc: commit on committed memory"));
                        if((flag & (PAG_READ|PAG_WRITE|PAG_EXECUTE)) != (os2flags & (PAG_READ|PAG_WRITE|PAG_EXECUTE)))
                        {   //change protection flags
                            DWORD tmp;
                            if(VirtualProtect(lpvAddress, size, fdwProtect, &tmp) == FALSE)
                            {
                                dprintf(("ERROR: VirtualAlloc: commit on committed memory -> VirtualProtect failed!!"));
                                return NULL;
                            }
                        }
                    }
                    else
                    {   //commit this page (or range of pages)
                        rc = OSLibDosSetMem(lpvAddress, size, flag);
                        if(rc) {
                            dprintf(("Unexpected DosSetMem error %x", rc));
                            break;
                        }
                    }
                }
                else {
                    dprintf(("Unexpected DosQueryMem error %x", newrc));
                    rc = newrc ? newrc : ERROR_INVALID_ADDRESS;
                    break;
                }
                cbSize -= size;

                lpvAddress = (LPVOID)((char *)lpvAddress + size);
            }//while(cbSize)

        }
        else
        {
            if(rc == OSLIB_ERROR_INVALID_ADDRESS) {
                rc = OSLibDosAllocMem(&Address, cbSize, flag );
            }
            else {
                if(rc) {
                    //check if the app tries to commit an already commited part of memory or change the protection flags
                    ULONG size = cbSize, os2flags, newrc;
                    newrc = OSLibDosQueryMem(lpvAddress, &size, &os2flags);
                    if(newrc == 0) {
                        if(size >= cbSize && (os2flags & PAG_COMMIT)) {
                                dprintf(("VirtualAlloc: commit on committed memory"));
                                if((flag & (PAG_READ|PAG_WRITE|PAG_EXECUTE)) != (os2flags & (PAG_READ|PAG_WRITE|PAG_EXECUTE)))
                                {   //change protection flags
                                    DWORD tmp;
                                    if(VirtualProtect(lpvAddress, cbSize, fdwProtect, &tmp) == TRUE) {
                                        return lpvAddress;
                                    }
                                    dprintf(("ERROR: VirtualAlloc: commit on committed memory -> VirtualProtect failed!!"));
                                    return NULL;
                                }
                                //else everything ok
                                return lpvAddress;
                        }
                        else    dprintf(("Unexpected DosSetMem error %x", rc));
                    }
                    else {
                        dprintf(("Unexpected DosQueryMem error %x", newrc));
                    }
                }
            }
        }
    }
    else
    {
        // Only the observed anonymous, reserve-only, no-access superpage request.
        // Fixed addresses, commit, and other sizes keep their original path.
        if(!lpvAddress && fdwAllocationType == MEM_RESERVE &&
           fdwProtect == PAGE_NOACCESS && cbSize == 0x200000UL) {
            ULONG step568=0, detail568=0, raw390=0, span390=0, attr390=0, rc390=0;
            int w32k568=OdinW32k568Reserve(&Address,flag,&step568,&detail568,&raw390,&span390,&attr390,&rc390);
            if(getenv("ODIN_W32K568") && step568==7) {
                OdinTrace("W32K390-RAW-SPAN", NULL, raw390, span390);
                OdinTrace("W32K390-QUERY", NULL, rc390, attr390);
            }
            if(getenv("ODIN_W32K568")) OdinTrace("W32K568-STEP", NULL, step568, detail568);
            if(getenv("ODIN_W32K568")) OdinTrace("W32K568-RESULT", NULL, (DWORD)w32k568, w32k568==0 ? (DWORD)Address : 0);
            if(w32k568==0) return Address;
            if(w32k568==2) { SetLastError(ERROR_OUTOFMEMORY); return NULL; }
            BOOL ambiguous414=FALSE;
            if(OdinAlign380Reserve(&Address,flag,&ambiguous414,avoid426,count426)==0) return Address;
            if(ambiguous414) { SetLastError(ERROR_OUTOFMEMORY); return NULL; }
        }
        Address = lpvAddress;
        rc = OSLibDosAllocMem(&Address, cbSize, flag);
    }

    if(rc)
    {
        va341Size = cbSize; va341Rc = rc;
        __sync_fetch_and_add(&va341Fail, 1);
        dprintf(("DosSetMem returned %d\n", rc));
        SetLastError( ERROR_OUTOFMEMORY );
        return(NULL);
    }

    dprintf(("VirtualAlloc returned %X\n", Address));
    return(Address);
}
//******************************************************************************
//NOTE: Do NOT set the last error to ERROR_SUCCESS if successful. Windows
//      does not do this either!
//******************************************************************************
static BOOL WIN32API vf379Impl(LPVOID lpvAddress,
                          DWORD  cbSize,
                          DWORD  FreeType)
{
    DWORD rc;

    if((DWORD)lpvAddress >= 0x32B00000 && (DWORD)lpvAddress < 0x32C70000) { OdinTrace("VFREE", NULL, (DWORD)lpvAddress, FreeType); OdinTrace("VFREE-sz", NULL, cbSize, (DWORD)__builtin_return_address(0)); }
    // verify parameters
    if((FreeType & MEM_RELEASE) && (cbSize != 0))
    {
        dprintf(("WARNING: VirtualFree: invalid parameter!!"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return(FALSE);
    }

    if((FreeType & MEM_DECOMMIT) && (FreeType & MEM_RELEASE))
    {
        dprintf(("WARNING: VirtualFree: invalid parameter!!"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return(FALSE);
    }

    /* Assuming that we don't allocate memory in the first 64kb. */
    if ((unsigned)lpvAddress < 0x10000)
    {
        if (!lpvAddress)
            dprintf(("WARNING: VirtualFree: bogus address %p!!", lpvAddress));
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }

    // decommit memory
    if (FreeType &  MEM_DECOMMIT)
    {
        // check if app wants to decommit stack pages -> don't allow that!
        // (VAC runtime uses last stack page to store some internal
        //  data; if freed pe/pec will crash during exit)

        TEB *teb = GetThreadTEB();
        if(teb) {
            DWORD stacktop    = (DWORD)teb->stack_top;
            DWORD stackbottom = (DWORD)teb->stack_low;

            stackbottom = stackbottom & ~0xFFFF;   //round down to 64kb boundary
            stacktop    = stacktop & ~0xFFF;

            if(lpvAddress >= (PVOID)stackbottom && lpvAddress < (PVOID)stacktop) {
                //pretend we did was was asked
                dprintf(("WARNING: app tried to decommit stack pages; pretend success"));
                return TRUE;
            }
        }
        //small read/write ranges stay committed in the decommit cache (patch 321)
        if(dccDecommit((ULONG)lpvAddress, cbSize))
            return TRUE;
        dccFlushRange((ULONG)lpvAddress & ~0xFFF, cbSize ? cbSize : 0x1000);
        // decommit memory block
        rc = OSLibDosSetMem(lpvAddress, cbSize, PAG_DECOMMIT);
        if(rc && rc != 32803 && cbSize)
        {
            //DosSetMem refuses ranges that contain pages which are not committed
            //(or that span several allocations); Windows decommits whatever is
            //committed and succeeds.  Chromium's PartitionAlloc decommits such
            //ranges and CHECKs the result.  Walk the range run by run.
            DWORD addr = (DWORD)lpvAddress & ~0xFFF;
            DWORD end  = ((DWORD)lpvAddress + cbSize + 0xFFF) & ~0xFFF;
            DWORD rcWalk = 0;

            while(addr < end)
            {
                DWORD cbRun = end - addr, fl = 0;
                if(OSLibDosQueryMem((LPVOID)addr, &cbRun, &fl) || cbRun == 0 || (fl & PAG_FREE)) {
                    rcWalk = 487; //ERROR_INVALID_ADDRESS
                    break;
                }
                cbRun = (cbRun + 0xFFF) & ~0xFFF;
                if(cbRun > end - addr) cbRun = end - addr;
                if(fl & PAG_COMMIT) {
                    DWORD rc2 = OSLibDosSetMem((LPVOID)addr, cbRun, PAG_DECOMMIT);
                    if(rc2 && rc2 != 32803) { rcWalk = rc2; break; }
                }
                addr += cbRun;
            }
            {
                static int nDecTrace = 40;
                if(nDecTrace > 0) {
                    nDecTrace--;
                    OdinTrace("VirtualFree-decommit-walk", NULL, (DWORD)lpvAddress, (cbSize & ~0xFFF) | (rc & 0xFFF));
                    OdinTrace("VirtualFree-decommit-walkrc", NULL, rcWalk, addr);
                }
            }
            rc = rcWalk;
        }
        if(rc)
        {
            if(rc == 32803) { //SvL: ERROR_ALIAS
                dprintf(("KERNEL32:VirtualFree:OsLibSetMem rc = #%d; app tries to decommit aliased memory; ignore", rc));
                return(TRUE);
            }
            dprintf(("KERNEL32:VirtualFree:OsLibSetMem rc = #%d\n", rc));
            SetLastError(ERROR_INVALID_ADDRESS);
            return(FALSE);
        }
    }

    // release memory
    if (FreeType &  MEM_RELEASE)
    {
        //cached ranges of this block: decommit them for real before it goes (patch 321)
        //565: with dccState 2 oslibmem.cpp does it. The walk below ran to the end of
        //the arena and dropped the marks of other blocks, whose next commit then
        //got pages with old contents.
        if(dccState == 1) {
            ULONG cb = 0x7FFFFFFF - (ULONG)lpvAddress, fl = 0, total = 0, a = (ULONG)lpvAddress;
            ULONG t562 = OdinStallBegin();
            //size of the allocation: walk its runs until the next allocation starts
            while(total < 0x10000000) {
                cb = 0x10000000 - total;
                if(OSLibDosQueryMem((LPVOID)(a + total), &cb, &fl) || cb == 0 || (fl & PAG_FREE)) break;
                if(total && (fl & PAG_BASE)) break;
                total += (cb + 0xFFF) & ~0xFFF;
            }
            if(t562) { __sync_fetch_and_add(&vt562WalkN, 1); __sync_fetch_and_add(&vt562WalkUs, OdinStallBegin() - t562); }
            if(total) dccFlushRange(a, total);
        }
        rc = OSLibDosFreeMem(lpvAddress); // free the memory block
        if(rc)
        {
            dprintf(("KERNEL32:VirtualFree:OsLibFreeMem rc = #%d\n", rc));
            SetLastError(ERROR_INVALID_ADDRESS);
            return(FALSE);
        }
    }
    return TRUE;
}
/* 379: sample completed calls, preserving the original arguments and Win32 result.
 * Separate counters, prime stride to avoid the observed two-alloc/one-free rhythm.
 * No logging, allocation or blocking on this path. */
/* 412: observe consecutive completed VirtualAlloc/VirtualFree calls per
 * thread. A match is a hint only. The released object is never reused. */
extern "C" unsigned long OdinCurrentTid(void);
extern "C" int OdinRetry412(ULONG target, ULONG size, ULONG extent, BOOL reserveOnly, BOOL executable);
extern "C" void Odin412ReserveRecord(ULONG tid, ULONG op, ULONG caller, ULONG addr, ULONG size, ULONG flags, ULONG protect, ULONG result, ULONG err, ULONG route);
extern "C" void OdinTrim414Backing(ULONG base, ULONG size, ULONG *raw, ULONG *extent);
extern "C" int OdinTrim414Fixed(ULONG target, ULONG size, ULONG alignment,
                                BOOL reserveOnly, BOOL executable, ULONG oldRaw, ULONG oldExtent);
struct Retry412 { ULONG base, extent, phase, reserveOnly, protection, native414, backing414; };
static Retry412 retry412[1024];
/* 426: only consecutive fixed-fail -> anon-reserve -> release cycles
 * on the same thread. No address is kept reserved between calls. */
struct Rotate426 { ULONG phase, anon, used, next, recent[8]; };
static Rotate426 rotate426[1024];
static BOOL eligible426(DWORD size, DWORD flags, DWORD protect)
{
    return size==0x200000UL && flags==MEM_RESERVE && protect==PAGE_NOACCESS;
}
static void reset426(Rotate426 *p)
{
    p->phase=p->anon=p->used=p->next=0;
}
static void alloc426(Rotate426 *p, LPVOID addr, BOOL eligible, LPVOID result)
{
    if(!eligible) { reset426(p); return; }
    if(addr && !result && (ULONG)addr>=0x20000000UL &&
       !((ULONG)addr&0x1fffffUL)) {
        if(p->phase!=3) reset426(p);
        p->phase=1;
    } else if(!addr && result && p->phase==1 &&
              (ULONG)result>=0x20000000UL && !((ULONG)result&0x1fffffUL)) {
        p->anon=(ULONG)result; p->phase=2;
    } else reset426(p);
}
static void release426(Rotate426 *p, LPVOID addr, DWORD size, DWORD flags, BOOL result)
{
    if(p->phase!=2 || (ULONG)addr!=p->anon || size ||
       flags!=MEM_RELEASE || !result) { reset426(p); return; }
    p->phase=3;
    for(ULONG i=0;i<p->used;i++) if(p->recent[i]==(ULONG)addr) return;
    p->recent[p->next]=(ULONG)addr;
    p->next=(p->next+1)%8;
    if(p->used<8) ++p->used;
}
extern "C" BOOL OdinArena521Claim(ULONG addr, ULONG size, BOOL commit);
/* 564: see super564.h */
extern "C" void OdinSuper564Stats(ULONG *out);
extern "C" void OdinBan564Mark(ULONG base, ULONG size);
extern "C" BOOL OdinBan564Hit(ULONG base, ULONG size);
extern "C" ULONG OdinPool566Purge(BOOL all);        /* blockpool566.h */
extern "C" void OdinPool566Stats(ULONG *out);
extern "C" int  OdinSuper564Reserve(LPVOID *out, ULONG size, ULONG flags, BOOL avoid);
#include "super568.h"
static Super564 super564[1024];
static BOOL on564(void)
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_SUPERALIGN"); on = !(e && *e == '0'); }
    return on;
}
static BOOL reserve564(DWORD size, DWORD flags, DWORD protect)
{
    return flags == MEM_RESERVE && protect == PAGE_NOACCESS && size >= 0x100000UL &&
           size <= 0x4000000UL && !(size & 0xffffUL);
}
extern "C" BOOL OdinLow417Enabled(void);
extern "C" int OdinRetry417Low(ULONG target, ULONG size, ULONG extent, ULONG oldBase);
static volatile ULONG lowStop417;
extern "C" ULONG OdinLowStop417(void) { return lowStop417; }
static BOOL match417(Retry412 r, ULONG addr, ULONG size, ULONG flags, ULONG protect)
{
    return r.phase==2 && r.reserveOnly && r.protection==PAGE_NOACCESS &&
           flags==MEM_RESERVE && protect==PAGE_NOACCESS &&
           r.extent==0x3f0000UL && size==0x200000UL &&
           r.base>=0x10000UL && r.base<=0x20000000UL-r.extent &&
           !(r.base&0xffffUL) && addr>=r.base &&
           !(addr&0x1fffffUL) && addr-r.base<=r.extent-size;
}
static volatile ULONG count412[15];
/* 416: aggregate the exact 2 MiB reserve-only class without extra allocator
 * operations. Distinguish anonymous, low hint and high hint outcomes. */
static volatile ULONG super416[12];
extern "C" void OdinSuper416Stats(ULONG *out)
{
    for(int i=0;i<12;i++) out[i]=super416[i];
}
static void super416Record(LPVOID addr, LPVOID result)
{
    ULONG slot=!addr ? 0 : (ULONG)addr<0x20000000UL ? 4 : 8;
    ULONG k=!result ? 1 :
        (!addr ? ((ULONG)result>=0x20000000UL &&
                   !((ULONG)result&0x1fffffUL)) : result==addr) ? 2 : 3;
    __sync_fetch_and_add(&super416[slot],1);
    __sync_fetch_and_add(&super416[slot+k],1);
}
extern "C" void OdinStats412(ULONG *out)
{
    for(int i=0;i<15;i++) out[i]=count412[i];
}
static BOOL match412(Retry412 r, ULONG addr, ULONG size, ULONG flags, ULONG protect)
{
    if(r.phase!=2 || !size || (size&0xffffUL) || size>0x7fc00000UL ||
       r.extent<=size || r.extent-size>0x1f0000UL ||
       r.base<0x20000000UL || (r.base&0xffffUL) || r.base>addr ||
       r.base>0xffffffffUL-r.extent) return FALSE;
    if(protect!=r.protection) return FALSE;
    if(r.reserveOnly ? (flags!=MEM_RESERVE || protect!=PAGE_NOACCESS) :
       (flags!=(MEM_RESERVE|MEM_COMMIT) ||
        (protect!=PAGE_READWRITE && protect!=PAGE_EXECUTE_READWRITE))) return FALSE;
    // Chromium overallocates by alignment minus one Windows granule.
    // Only the first aligned window fully inside the released range fits.
    const ULONG pad=r.extent-size;
    const ULONG alignment=pad+0x10000UL;
    return !(alignment&(alignment-1)) && !(addr&(alignment-1)) &&
           addr-r.base<=pad;
}
/* Patch 562 (only with ODIN_STALL): which kinds of VirtualAlloc/VirtualFree calls take the time? */
struct Vt562 { ULONG op, size, flags, prot, caller, n, us, max, tid; };
#define VT562_ROWS 512
static Vt562 vt562[VT562_ROWS];
static volatile int vt562Lock = 0;
static void vt562Take(void) { for(int i = 0; __sync_lock_test_and_set(&vt562Lock, 1); i++) Sleep(i < 4 ? 0 : 1); }
/* op: 1 alloc, 2 free; +4 with an address, +8 failed */
static void vt562Add(ULONG op, ULONG size, ULONG flags, ULONG prot, ULONG caller, ULONG start)
{
    ULONG us = OdinStallBegin() - start, tid = OdinCurrentTid();
    if((LONG)us < 0) us = 0;
    ULONG h = (size >> 12) * 31 + flags * 7 + prot * 13 + op * 101 + (caller >> 2);
    vt562Take();
    for(ULONG i = 0; i < 24; i++) {
        Vt562 *r = &vt562[(h + i) & (VT562_ROWS - 1)];
        if(!r->n) { r->op = op; r->size = size; r->flags = flags; r->prot = prot; r->caller = caller; r->max = 0; r->us = 0; }
        else if(r->op != op || r->size != size || r->flags != flags || r->prot != prot || r->caller != caller) continue;
        r->n++; r->us += us; r->tid = tid;
        if(us > r->max) r->max = us;
        break;
    }
    __sync_lock_release(&vt562Lock);
}
/* the most expensive rows since the last call, at most room bytes */
extern "C" int OdinVt562Text(char *out, ULONG now, int room)
{
    static Vt562 copy[VT562_ROWS];
    int n = 0, i, k;
    vt562Take();
    memcpy(copy, vt562, sizeof(copy));
    memset(vt562, 0, sizeof(vt562));
    __sync_lock_release(&vt562Lock);
    n += sprintf(out, "VW562 %lu walks %lu us %lu\r\n", (unsigned long)now, (unsigned long)vt562WalkN, (unsigned long)vt562WalkUs);
    ULONG s566[5];
    OdinPool566Stats(s566);
    ULONG a567, p567;
    a567 = OdinPc567Count(&p567);
    n += sprintf(out + n, "CA567 %lu ahead %lu pages %lu\r\n", (unsigned long)now, (unsigned long)a567, (unsigned long)p567);
    n += sprintf(out + n, "BP566 %lu put %lu take %lu full %lu purged %lu bytes %lx marked %lu\r\n",
                 (unsigned long)now, (unsigned long)s566[0], (unsigned long)s566[1], (unsigned long)s566[2],
                 (unsigned long)s566[3], (unsigned long)s566[4], (unsigned long)OdinPc560Count());
    ULONG s564[8];
    OdinSuper564Stats(s564);
    n += sprintf(out + n, "SA564 %lu req %lu avoid %lu done %lu held %lu none %lu refused %lu failed %lu maxheld %lu\r\n",
                 (unsigned long)now, (unsigned long)s564[0], (unsigned long)s564[1], (unsigned long)s564[2],
                 (unsigned long)s564[3], (unsigned long)s564[4], (unsigned long)s564[5], (unsigned long)s564[6], (unsigned long)s564[7]);
    for(k = 0; k < 12 && n + 160 < room; k++) {
        int b = -1;
        for(i = 0; i < VT562_ROWS; i++) if(copy[i].n && (b < 0 || copy[i].us > copy[b].us)) b = i;
        if(b < 0 || copy[b].us < 5000) break;
        n += sprintf(out + n, "VT562 %lu op %lu size %lx flags %lx prot %lx at %lx n %lu us %lu max %lu tid %lu\r\n",
                     (unsigned long)now, (unsigned long)copy[b].op, (unsigned long)copy[b].size, (unsigned long)copy[b].flags,
                     (unsigned long)copy[b].prot, (unsigned long)copy[b].caller, (unsigned long)copy[b].n,
                     (unsigned long)copy[b].us, (unsigned long)copy[b].max, (unsigned long)copy[b].tid);
        copy[b].n = 0;
    }
    return n;
}

/* Patch 559 (only with ODIN_STALL): how big are the ranges that are decommitted, what does it
 * cost, and how many of the pages are committed again how soon? One time stamp per page. */
static volatile ULONG vf559N[7], vf559Pages[7], vf559Us[7];     /* [6] = MEM_RELEASE */
static volatile ULONG vf559Age[6], vf559Fresh;
static ULONG *volatile vf559Page = NULL;
static volatile LONG   vf559Init = 0;
static int vf559Class(ULONG size)
{
    return size <= 0x1000 ? 0 : size <= 0x4000 ? 1 : size <= 0x10000 ? 2 : size <= 0x40000 ? 3 : size <= 0x100000 ? 4 : 5;
}
static void vf559Free(ULONG addr, ULONG size, ULONG flags, ULONG start, BOOL ok)
{
    ULONG us = OdinStallBegin() - start, now, i, n;
    if((LONG)us < 0) us = 0;
    if(flags & MEM_RELEASE) {
        __sync_fetch_and_add(&vf559N[6], 1);
        __sync_fetch_and_add(&vf559Us[6], us);
        return;
    }
    if(!ok || !size) return;
    int c = vf559Class(size);
    n = ((addr & 0xFFF) + size + 0xFFF) >> 12;
    __sync_fetch_and_add(&vf559N[c], 1);
    __sync_fetch_and_add(&vf559Pages[c], n);
    __sync_fetch_and_add(&vf559Us[c], us);
    if(!vf559Page && __sync_bool_compare_and_swap(&vf559Init, 0, 1)) {
        LPVOID p = NULL;
        if(OSLibDosAllocMem(&p, 0x400000, PAG_READ | PAG_WRITE | PAG_COMMIT) == 0) vf559Page = (ULONG *)p;
    }
    if(!vf559Page || n > 0x8000) return;
    now = GetTickCount() | 1;
    for(i = 0; i < n; i++) vf559Page[((addr >> 12) + i) & 0xFFFFF] = now;
}
static void vf559Commit(ULONG addr, ULONG size, ULONG flags)
{
    ULONG n = ((addr & 0xFFF) + size + 0xFFF) >> 12, i, now, a[6] = {0,0,0,0,0,0}, fresh = 0;
    if(!vf559Page || !n || n > 0x40000) return;
    now = GetTickCount();
    for(i = 0; i < n; i++) {
        ULONG *p = &vf559Page[((addr >> 12) + i) & 0xFFFFF], s = *p;
        if(!s) { fresh++; continue; }
        *p = 0;
        if(flags & MEM_RESERVE) { fresh++; continue; }
        s = now - s;
        if((LONG)s < 0) s = 0;
        a[s < 100 ? 0 : s < 1000 ? 1 : s < 5000 ? 2 : s < 30000 ? 3 : s < 120000 ? 4 : 5]++;
    }
    if(!(flags & MEM_COMMIT)) return;
    for(i = 0; i < 6; i++) if(a[i]) __sync_fetch_and_add(&vf559Age[i], a[i]);
    if(fresh) __sync_fetch_and_add(&vf559Fresh, fresh);
}
extern "C" int OdinVf559Text(char *out, ULONG now)
{
    int n = sprintf(out, "VF559 %lu size:calls/pages/us", (unsigned long)now), i;
    static const char *nm[7] = {"4k","16k","64k","256k","1m","big","release"};
    for(i = 0; i < 7; i++)
        n += sprintf(out + n, " %s:%lu/%lu/%lu", nm[i], (unsigned long)vf559N[i], (unsigned long)vf559Pages[i], (unsigned long)vf559Us[i]);
    n += sprintf(out + n, " recommit<100ms,1s,5s,30s,120s,later %lu %lu %lu %lu %lu %lu fresh %lu\r\n",
                 (unsigned long)vf559Age[0], (unsigned long)vf559Age[1], (unsigned long)vf559Age[2],
                 (unsigned long)vf559Age[3], (unsigned long)vf559Age[4], (unsigned long)vf559Age[5], (unsigned long)vf559Fresh);
    return n;
}

LPVOID WIN32API VirtualAlloc(LPVOID addr, DWORD size, DWORD flags, DWORD protect)
{
    ULONG t562 = OdinStallBegin();
    Stall516 stall516(STALL_VALLOC, (unsigned long)(addr));
    ULONG ticket = __sync_fetch_and_add(&g_stVa, 1);
    DWORD saved412=GetLastError();
    ULONG tid412=OdinCurrentTid();
    Retry412 *p412=(tid412 && tid412<1024) ? &retry412[tid412] : NULL;
    Rotate426 *r426=p412 ? &rotate426[tid412] : NULL;
    BOOL eligible=eligible426(size,flags,protect);
    ULONG n426=0;
    if(r426 && eligible && !addr && r426->phase==1 && r426->used) {
        const char *opt=getenv("ODIN_ROT426");
        if(!(opt && !strcmp(opt,"0"))) n426=r426->used;
    }
    int code412=-1, code417=-1, code564=-1;
    BOOL stop417=FALSE;
    Super564 *s564=(tid412 && tid412<1024) ? &super564[tid412] : NULL;
    BOOL want564=s564 && reserve564(size,flags,protect) && on564();
    LPVOID addr564=NULL;
    if(s564) {
        int what568=before568(s564,(ULONG)addr,size,want564);
        if(what568==1) {
            //the program would refuse this address again
            if(t562) vt562Add(1|4|8,size,flags,protect,(ULONG)__builtin_return_address(0),t562);
            SetLastError(ERROR_INVALID_ADDRESS);
            return NULL;
        }
        //2 MB blocks come from the arena, which skips refused slots when n426 is set
        if(want564 && s564->refused && !addr && size==0x200000UL && r426 && !n426) n426=1;
        if(what568==2) {
            code564=OdinSuper564Reserve(&addr564,size,PAG_READ|PAG_WRITE,s564->refused!=0);
            //nothing found that suits: the normal way
        }
    }
    /* 521/522: a fixed reservation inside free arena slots */
    BOOL claim521=addr &&
        ((flags==MEM_RESERVE && protect==PAGE_NOACCESS &&
          OdinArena521Claim((ULONG)addr,size,FALSE)) ||
         (flags==(MEM_RESERVE|MEM_COMMIT) && protect==PAGE_READWRITE &&
          OdinArena521Claim((ULONG)addr,size,TRUE)));
    if(p412) {
        Retry412 prev=*p412;
        p412->phase=0;
        if(claim521) {
        } else if(OdinLow417Enabled() && match417(prev,(ULONG)addr,size,flags,protect)) {
            code417=OdinRetry417Low((ULONG)addr,size,prev.extent,prev.base);
        } else if(OdinLow417Enabled() && prev.phase==3 && !addr &&
                  size==0x3f0000UL && flags==MEM_RESERVE && protect==PAGE_NOACCESS) {
            // Previous exact LOW replay failed. Stop repeating the same
            // anonymous/release/fixed cycle until another VA/VF call.
            stop417=TRUE;
            __sync_fetch_and_add(&lowStop417,1);
        } else if(match412(prev,(ULONG)addr,size,flags,protect)) {
            // 418: the just-released Windows extent is also a usable geometry
            // hint when no custom native backing was recorded. Fresh native
            // ownership and containment are still checked by Trim414Fixed.
            ULONG hint418=prev.native414 ? prev.native414 : prev.base;
            ULONG span418=prev.native414 ? prev.backing414 : prev.extent;
            code412=OdinTrim414Fixed((ULONG)addr,size,prev.extent-size+0x10000UL,
                                      prev.reserveOnly,protect==PAGE_EXECUTE_READWRITE,
                                      hint418,span418);
            if(code412<0)
                code412=OdinRetry412((ULONG)addr,size,prev.extent,prev.reserveOnly,
                                      protect==PAGE_EXECUTE_READWRITE);
            if(protect==PAGE_EXECUTE_READWRITE) {
                if(__sync_fetch_and_add(&count412[code412 ? 14 : 13],1)<8) {
                    OdinTrace("EXEC412-target-size",NULL,(ULONG)addr,size);
                    OdinTrace("EXEC412-tid-rc",NULL,tid412,code412);
                }
            }
            if(prev.extent-size==0x10000UL) {
                if(__sync_fetch_and_add(&count412[code412 ? 12 : 11],1)<8) {
                    OdinTrace("ALIGN412-128K",NULL,(ULONG)addr,size);
                    OdinTrace("ALIGN412-tid-rc",NULL,tid412,code412);
                }
            }
            if(prev.reserveOnly) {
                ULONG slot412=code412 ? 10 : 9;
                if(__sync_fetch_and_add(&count412[slot412],1)<8) {
                    OdinTrace("RES412-base-extent",NULL,prev.base,prev.extent);
                    OdinTrace("RES412-target-size",NULL,(ULONG)addr,size);
                    OdinTrace("RES412-tid-rc",NULL,tid412,code412);
                }
            }
            __sync_fetch_and_add(&count412[code412],1);
            if(count412[code412]<=8) {
                OdinTrace("SEQ412-ALLOC-RELEASE",NULL,prev.base,prev.extent);
                OdinTrace("SEQ412-FIXED",NULL,(ULONG)addr,size);
                OdinTrace("SEQ412-RC",NULL,tid412,code412);
            }
        }
    }
    SetLastError(saved412);
    LPVOID result=NULL;
    if(code564==0) result=addr564;
    else if(code564==2) SetLastError(ERROR_OUTOFMEMORY);
    else if(claim521 || code417==0) result=addr;
    else if(code417>=0 || stop417) SetLastError(ERROR_OUTOFMEMORY);
    else if(code412==0) result=addr;
    else if(code412==6) SetLastError(ERROR_OUTOFMEMORY);
    else result=va379Impl(addr,size,flags,protect,n426 ? r426->recent : NULL,n426);
    //567: another thread may have marked pages of this range while we committed them
    if(result && addr && (flags&MEM_COMMIT) && dccState==2 && OdinPc560Count())
        OdinPc560Forget((ULONG)addr&~0xfffUL,size+((ULONG)addr&0xfffUL));
    if(!result && size && !addr && OdinPool566Purge(TRUE)) {
        //566: out of memory, but blocks were only being kept
        SetLastError(saved412);
        result=va379Impl(addr,size,flags,protect,NULL,0);
    }
    if(!result && size) {
        ULONG k494 = __sync_fetch_and_add(&va494Total, 1) & 7;
        va494Ring[k494][0] = (ULONG)addr; va494Ring[k494][1] = size;
        va494Ring[k494][2] = flags; va494Ring[k494][3] = protect;
        va494Ring[k494][4] = GetLastError(); va494Ring[k494][5] = tid412;
        va494Ring[k494][6] = (ULONG)__builtin_return_address(0);
        va494Ring[k494][7] = 1;
        if(!addr) {
            ULONG err526 = GetLastError();
            ULONG seq526 = __sync_add_and_fetch(&va526Total, 1);
            ULONG *r = va526Ring[(seq526 - 1) & 3];
            r[0] = seq526; r[1] = size; r[2] = flags; r[3] = protect;
            r[4] = err526; r[5] = va341Rc; r[6] = tid412;
            OdinProbe526(size, r + 7);              /* r[7..13] */
            SetLastError(err526);
        }
    }
    if(t562) {
        DWORD err562 = GetLastError();
        vt562Add(1 | (addr ? 4 : 0) | (result ? 0 : 8), size, flags, protect, (ULONG)__builtin_return_address(0), t562);
        SetLastError(err562);
    }
    if(vf559Page && result && size) {
        DWORD err559 = GetLastError();
        vf559Commit((ULONG)(addr ? addr : result), size, addr ? flags : flags | MEM_RESERVE);
        SetLastError(err559);
    }
    if(want564) after568(s564,(ULONG)addr,size,(ULONG)result);
    if(r426) alloc426(r426,addr,eligible,result);
    if(p412) {
        p412->phase=0;
        if((code417>0 || stop417) && OdinLow417Enabled()) p412->phase=3;
        if(!addr && result && ((ULONG)result>=0x20000000UL ||
           (OdinLow417Enabled() && size==0x3f0000UL &&
            flags==MEM_RESERVE && protect==PAGE_NOACCESS &&
            (ULONG)result>=0x10000UL && (ULONG)result<=0x20000000UL-size)) &&
           ((flags==(MEM_RESERVE|MEM_COMMIT) &&
             (protect==PAGE_READWRITE || protect==PAGE_EXECUTE_READWRITE)) ||
            (flags==MEM_RESERVE && protect==PAGE_NOACCESS)) &&
           size>=0x20000UL && !(size&0xffffUL)) {
            p412->reserveOnly=(flags==MEM_RESERVE);
            p412->protection=protect;
            p412->base=(ULONG)result;
            p412->extent=size;
            p412->native414=0; p412->backing414=0;
            p412->phase=1;
            __sync_fetch_and_add(&count412[7],1);
        }
    }
    if(size==0x200000UL && flags==MEM_RESERVE && protect==PAGE_NOACCESS)
        super416Record(addr,result);
    if(flags==MEM_RESERVE && protect==PAGE_NOACCESS && size>=0x20000UL &&
       Odin379SampleEnabled()) {
        DWORD err=GetLastError();
        Odin412ReserveRecord(tid412,0,(ULONG)__builtin_return_address(0),
                             (ULONG)addr,size,flags,protect,(ULONG)result,
                             result ? 0 : err,(ULONG)(code412+1));
        SetLastError(err);
    }
    if(ticket % 31 == 0 && Odin379SampleEnabled()) {
        DWORD err = GetLastError();
        Odin379Record(0, (ULONG)__builtin_return_address(0), (ULONG)addr,
                      size, flags, protect, (ULONG)result, result ? 0 : err);
        SetLastError(err);
    }
    return result;
}
BOOL WIN32API VirtualFree(LPVOID addr, DWORD size, DWORD flags)
{
    ULONG t559 = OdinStallBegin();
    Stall516 stall516(STALL_VFREE, (unsigned long)(addr));
    ULONG ticket = __sync_fetch_and_add(&g_stVf, 1);
    DWORD saved412=GetLastError();
    ULONG tid412=OdinCurrentTid();
    Retry412 *p412=(tid412 && tid412<1024) ? &retry412[tid412] : NULL;
    BOOL candidate412=p412 && p412->phase==1 && p412->base==(ULONG)addr &&
                      flags==MEM_RELEASE && size==0;
    ULONG kind412=candidate412 ? p412->reserveOnly : 0;
    ULONG protection412=candidate412 ? p412->protection : 0;
    ULONG extent412=candidate412 ? p412->extent : 0;
    ULONG raw414=0, backing414=0;
    if(candidate412) OdinTrim414Backing((ULONG)addr,extent412,&raw414,&backing414);
    if(p412) p412->phase=0;
    SetLastError(saved412);
    BOOL result = vf379Impl(addr, size, flags);
    if(t559) {
        DWORD err559 = GetLastError();
        vf559Free((ULONG)addr, size, flags, t559, result);
        vt562Add(2 | 4 | (result ? 0 : 8), size, flags, 0, (ULONG)__builtin_return_address(0), t559);
        SetLastError(err559);
    }
    if(tid412 && tid412<1024)
        release568(&super564[tid412],(ULONG)addr,flags==MEM_RELEASE && result);
    if(p412) release426(&rotate426[tid412],addr,size,flags,result);
    if(p412) {
        p412->phase=0;
        if(candidate412 && result) {
            p412->base=(ULONG)addr;
            p412->reserveOnly=kind412;
            p412->protection=protection412;
            p412->extent=extent412;
            p412->native414=raw414; p412->backing414=backing414;
            p412->phase=2;
            __sync_fetch_and_add(&count412[8],1);
        }
    }
    if(flags==MEM_RELEASE && (ULONG)addr>=0x20000000UL &&
       Odin379SampleEnabled()) {
        DWORD err=GetLastError();
        Odin412ReserveRecord(tid412,1,(ULONG)__builtin_return_address(0),
                             (ULONG)addr,size,flags,0,(ULONG)result,
                             result ? 0 : err,0);
        SetLastError(err);
    }
    if(ticket % 31 == 0 && Odin379SampleEnabled()) {
        DWORD err = GetLastError();
        Odin379Record(1, (ULONG)__builtin_return_address(0), (ULONG)addr,
                      size, flags, 0, (ULONG)result, result ? 0 : err);
        SetLastError(err);
    }
    return result;
}
//******************************************************************************
//LPVOID lpvAddress;            /* address of region of committed pages       */
//DWORD  cbSize;                /* size of the region                         */
//DWORD  fdwNewProtect;         /* desired access protection                  */
//PDWORD pfdwOldProtect;        /* address of variable to get old protection  */
//TODO: Not 100% complete
//TODO: SetLastError on failure
//******************************************************************************

BOOL WIN32API VirtualProtect(LPVOID lpvAddress,
                             DWORD  cbSize,
                             DWORD  fdwNewProtect,
                             DWORD* pfdwOldProtect)
{
    Stall516 stall516(STALL_VPROTECT, (unsigned long)(lpvAddress));
    DWORD rc;
    DWORD  cb = cbSize;
    ULONG  pageFlags = 0;
    int npages;

    Win32MemMapView::traceSharedProtect372((ULONG)lpvAddress, cbSize, fdwNewProtect);
    if(dccState > 0) dccFlushRange((ULONG)lpvAddress & ~0xFFF, cbSize + ((ULONG)lpvAddress & 0xFFF));   //patch 321

    if(pfdwOldProtect == NULL) {
        dprintf(("WARNING: pfdwOldProtect == NULL"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return(FALSE);
    }

    SetLastError(ERROR_SUCCESS);

    rc = OSLibDosQueryMem(lpvAddress, &cb, &pageFlags);
    if(rc) {
        dprintf(("DosQueryMem returned %d\n", rc));
        return(FALSE);
    }
    dprintf(("Old memory flags %X\n", pageFlags));
    TranslateOS2PageAttr(pageFlags, pfdwOldProtect, NULL, NULL);

    TranslateWinPageAttr(fdwNewProtect, &pageFlags);

    dprintf(("New memory flags %X\n", pageFlags));
    if(pageFlags == 0) {
        dprintf(("pageFlags == 0\n"));
        return(TRUE);   //nothing to do
    }
    ULONG offset = ((ULONG)lpvAddress & 0xFFF);
    npages = (cbSize >> 12);

    cb = (cbSize & 0xFFF) + offset; // !!! added, some optimization :)
    if( cb > 0 ) { // changed
        npages++;
    }
    if( cb > 4096 ) { // changed, note '>' sign ( not '>=' ) 4096 is exactly one page
        npages++;
    }

    lpvAddress = (LPVOID)((int)lpvAddress & ~0xFFF);
    cbSize     = npages*4096;
    dprintf(("lpvAddress = %X, cbSize = %d\n", lpvAddress, cbSize));

    rc = OSLibDosSetMem(lpvAddress, cbSize, pageFlags);
    if(rc) {
        dprintf(("DosSetMem returned %d\n", rc));
        return(FALSE);
    }
    return(TRUE);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API VirtualQuery(LPCVOID lpvAddress,
                            LPMEMORY_BASIC_INFORMATION pmbiBuffer,
                            DWORD   cbLength)
{
    __sync_fetch_and_add(&g_stVq, 1);
    ULONG  cbRangeSize, dAttr;
    DWORD  rc;
    LPVOID lpBase;

    SetLastError(ERROR_SUCCESS);

    if(pmbiBuffer == NULL || cbLength != sizeof(MEMORY_BASIC_INFORMATION)) // check parameters
    {
        dprintf(("WARNING: invalid parameter"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;                             // nothing to return
    }

    // determine exact page range
    lpBase = (LPVOID)((ULONG)lpvAddress & 0xFFFFF000);
    cbRangeSize = -1;

    //the filler behind a 64kb aligned allocation is free memory as far as Windows is concerned
    ULONG ulAllocEnd = 0;
    int   allocState = OSLibDosQueryAllocEnd((ULONG)lpBase, &ulAllocEnd);

    //Patch 626: do not ask for more than what is used below. DosQueryMem walks page by page to the end
    //of the object (Chromium asks after every shared memory it maps: 2 ms each on average, up to 58).
    //In the map pool size and base come from the pool itself, only the first page's state counts;
    //a VirtualAlloc'ed range is cut off at its end anyway.
    ULONG poolBase626 = 0, poolSize626 = 0;
    BOOL  pool626 = mmPoolQuery((ULONG)lpBase, &poolBase626, &poolSize626);
    if(pool626) cbRangeSize = 0x1000;
    else
    if(allocState == 1 && ulAllocEnd > (ULONG)lpBase)
        cbRangeSize = (ulAllocEnd - (ULONG)lpBase + 0xFFF) & ~0xFFF;

    rc = OSLibDosQueryMem(lpBase, &cbRangeSize, &dAttr);
    //Pages of a loaded PE image are loaded on first access; Windows reports them
    //as committed with the protection of their section (Chromium checks that its
    //read-only "prot" section reads back as PAGE_READONLY). Load the page now.
    if(rc == 0 && !(dAttr & PAG_COMMIT))
    {
        ULONG offset;
        Win32MemMap *map = Win32MemMapView::findMapByView((ULONG)lpBase, &offset, MEMMAP_ACCESS_READ);
        if(map) {
            if(map->isImageMap()) {
                map->commitPage((ULONG)lpBase, offset, FALSE);
                cbRangeSize = -1;
                rc = OSLibDosQueryMem(lpBase, &cbRangeSize, &dAttr);
            }
            map->Release();
        }
    }
    if(rc==487 || allocState == 2)
    {
        // On OS/2, ERROR_INVALID_ADDRESS (478) is returned for unallocated or
        // freed private memory (for unallocated shared memory DosQueryMem
        // succeeds with PAG_FREE). However on Windows (per MSDN), VirtualQuery
        // succeeds with MEM_FREE for any address that is within the addressable
        // space of the process. Provide a rough simulation here.

        dprintf(("WARNING: VirtualQuery: OSLibDosQueryMem(0x%08X,%d) returned %d, "
                 "returning MEM_FREE for one page!",
                 lpBase, cbLength, rc));

        memset(pmbiBuffer, 0, sizeof(MEMORY_BASIC_INFORMATION));
        pmbiBuffer->BaseAddress = lpBase;
        pmbiBuffer->RegionSize  = 0x1000;
        pmbiBuffer->State       = MEM_FREE;
        return sizeof(MEMORY_BASIC_INFORMATION);
    }
    if(rc)
    {
        dprintf(("VirtualQuery - OSLibDosQueryMem %x %x returned %d\n",
                  lpBase, cbLength, rc));
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    memset(pmbiBuffer, 0, sizeof(MEMORY_BASIC_INFORMATION));

    pmbiBuffer->BaseAddress = lpBase;
    //round to next page boundary
    pmbiBuffer->RegionSize  = (cbRangeSize + 0xFFF) & 0xFFFFF000;
    //never report memory behind the end of the VirtualAlloc'ed range
    if(allocState == 1 && (ULONG)lpBase + pmbiBuffer->RegionSize > ulAllocEnd) {
        pmbiBuffer->RegionSize = ulAllocEnd - (ULONG)lpBase;
    }

    TranslateOS2PageAttr(dAttr, &pmbiBuffer->Protect, &pmbiBuffer->State, &pmbiBuffer->Type);

    //TODO: This is not correct: AllocationProtect should contain the protection
    //      flags used in the initial call to VirtualAlloc
    pmbiBuffer->AllocationProtect = pmbiBuffer->Protect;
    if(pool626 && allocState != 1) dAttr = 0;           //626: no record, the search for the base is not needed
    else
    pmbiBuffer->AllocationBase    = OSLibDosFindMemBase(lpBase, &dAttr);
    if(dAttr) {
        TranslateOS2PageAttr(dAttr, &pmbiBuffer->AllocationProtect, NULL, NULL);
    }
    {   //a map from the map pool (or its low alias) is an allocation of its own
        if(pool626) {
            pmbiBuffer->AllocationBase = (LPVOID)poolBase626;
            pmbiBuffer->RegionSize     = poolBase626 + poolSize626 - (ULONG)lpBase;
        }
    }
    Win32MemMapView::traceSharedQuery375((ULONG)lpBase,
        (ULONG)pmbiBuffer->AllocationBase, pmbiBuffer->RegionSize);
    {   //The calling thread's own stack: report its allocation base 256 KB higher.
        //Chromium (Blink) measures the stack with VirtualQuery(AllocationBase) and
        //lets V8 use nearly all of it (this overrides --js-flags=--stack-size).
        //Odin's API calls need much more stack than Windows' do, so deep scripts
        //ran into the guard page inside KERNEL32 (SYS3171, welt.de). Odin reserves
        //at least 768 KB where Windows gives Chromium 512 KB; the hidden part keeps
        //room for Odin below what Chromium thinks is the end of the stack.
        TEB *teb = GetThreadTEB();
        if(teb && (ULONG)lpBase >= (ULONG)teb->stack_low && (ULONG)lpBase < (ULONG)teb->stack_top &&
           (ULONG)pmbiBuffer->AllocationBase <= (ULONG)teb->stack_low + 0x1000)
        {
            ULONG total = (ULONG)teb->stack_top - (ULONG)teb->stack_low;
            ULONG hide  = 0x40000;
            if(total >= 0x80000) {
                if(total - hide < 0x80000) hide = total - 0x80000;   //show at least 512 KB
                if((ULONG)lpBase >= (ULONG)teb->stack_low + hide)     //not for the hidden part itself
                    pmbiBuffer->AllocationBase = (LPVOID)((ULONG)teb->stack_low + hide);
            }
        }
    }
#if 0
    dprintf(("Memory region alloc base          0x%08x", pmbiBuffer->AllocationBase));
    dprintf(("Memory region alloc protect flags %x", pmbiBuffer->AllocationProtect));
    dprintf(("Memory region base                0x%08x", pmbiBuffer->BaseAddress));
    dprintf(("Memory region protect flags       %x", pmbiBuffer->Protect));
    dprintf(("Memory region region size         0x%08x", pmbiBuffer->RegionSize));
    dprintf(("Memory region state               0x%08x", pmbiBuffer->State));
    dprintf(("Memory region type                0x%08x", pmbiBuffer->Type));
#endif
    return sizeof(MEMORY_BASIC_INFORMATION);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API VirtualLock(LPVOID lpAddress, DWORD dwSize)
{
    dprintf(("VirtualLock at %d; %d bytes - stub (TRUE)\n", (int)lpAddress, dwSize));
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API VirtualUnlock(LPVOID lpAddress, DWORD dwSize)
{
    dprintf(("VirtualUnlock at %d; %d bytes - stub (TRUE)\n", (int)lpAddress, dwSize));
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

/*****************************************************************************
 * Name      : BOOL VirtualProtectEx
 * Purpose   : The VirtualProtectEx function changes the access protection on
 *             a region of committed pages in the virtual address space of a specified
 *             process. Note that this function differs from VirtualProtect,
 *             which changes the access protection on the calling process only.
 * Parameters: HANDLE hProcess       handle of process
 *             LPVOID lpvAddress     address of region of committed pages
 *             DWORD  cbSize         size of region
 *             DWORD  fdwNewProtect  desired access protection
 *             PDWORD pfdwOldProtect address of variable to get old protection
 * Variables :
 * Result    : size of target buffer
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API VirtualProtectEx(HANDLE  hProcess,
                               LPVOID  lpvAddress,
                               DWORD   cbSize,
                               DWORD   fdwNewProtect,
                               LPDWORD pfdwOldProtect)
{
  // only execute API, if this is the current process !
  if (GetCurrentProcess() == hProcess)
    return VirtualProtect(lpvAddress, cbSize, fdwNewProtect, pfdwOldProtect);
  else
  {
    SetLastError(ERROR_ACCESS_DENIED); // deny access to other processes
    return FALSE;
  }
}


/*****************************************************************************
 * Name      : DWORD VirtualQueryEx
 * Purpose   : The VirtualQueryEx function provides information about a range
 *             of pages within the virtual address space of a specified process.
 * Parameters: HANDLE  hProcess                     handle of process
 *             LPCVOID  lpvAddress                  address of region
 *             LPMEMORY_BASIC_INFORMATION pmbiBuffer address of information buffer
 *             DWORD  cbLength                      size of buffer
 * Variables :
 * Result    : number of bytes returned in buffer
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

DWORD WIN32API VirtualQueryEx(HANDLE hProcess,
                              LPCVOID lpvAddress,
                              LPMEMORY_BASIC_INFORMATION pmbiBuffer,
                              DWORD   cbLength)
{
  // only execute API, if this is the current process !
  if (GetCurrentProcess() == hProcess)
    return VirtualQuery(lpvAddress, pmbiBuffer, cbLength);
  else
  {
    SetLastError(ERROR_ACCESS_DENIED); // deny access to other processes
    return FALSE;
  }
}

//******************************************************************************
// Private Odin api
//******************************************************************************
LPVOID VirtualAllocShared(DWORD cbSize, DWORD  fdwAllocationType,
                          DWORD fdwProtect, LPSTR name)
{
  LPVOID Address;
  ULONG flag = 0, base;
  DWORD rc;

  dprintf(("VirtualAllocShared: %x %x %x %s", cbSize, fdwAllocationType, fdwProtect, name));

  if (cbSize > 0x7fc00000)  /* 2Gb - 4Mb */
  {
    dprintf(("VirtualAllocShared: size too large"));
        SetLastError( ERROR_OUTOFMEMORY );
        return NULL;
  }

  if (!(fdwAllocationType & (MEM_COMMIT | MEM_RESERVE)) ||
       (fdwAllocationType & ~(MEM_COMMIT | MEM_RESERVE)))
  {
    dprintf(("VirtualAllocShared: Invalid parameter"));
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
  }

  //Translate windows page attributes (flag is reset to 0!!)
  TranslateWinPageAttr(fdwProtect, &flag);

  if(fdwAllocationType & MEM_COMMIT)
  {
        dprintf(("VirtualAllocShared: commit\n"));
      flag |= PAG_COMMIT;
  }

  //just do this if other options are used
  if(!(flag & (PAG_READ | PAG_WRITE | PAG_EXECUTE)) || flag == 0)
  {
    dprintf(("VirtualAllocShared: Unknown protection flags, default to read/write"));
    flag |= PAG_READ | PAG_WRITE;
  }

  rc = OSLibDosAllocSharedMem(&Address, cbSize, flag, name);

  if(rc)
  {
    dprintf(("DosAllocSharedMem returned %d\n", rc));
    SetLastError( ERROR_OUTOFMEMORY );
    return(NULL);
  }

  dprintf(("VirtualAllocShared returned %X\n", Address));
  return(Address);
}
//******************************************************************************
//******************************************************************************
//******************************************************************************
#include "scale573.h"
#include "audio584.h"
