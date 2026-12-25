extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
/* $Id: mmap.cpp,v 1.72 2004-04-06 14:20:20 sandervl Exp $ */

/*
 * Win32 Memory mapped file & view classes
 *
 * Copyright 1999-2003 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * NOTE: Memory mapping DOES NOT work when kernel-mode code causes
 *       a pagefault in the memory mapped object. (exceptions aren't
 *       dispatched to our exception handler until after the kernel mode
 *       call returns (too late))
 *
 * NOTE: Are apps allowed to change the protection flags of memory mapped pages?
 *       I'm assuming they aren't for now.
 *
 * TODO: Handles returned should be usable by all apis that accept file handles
 * TODO: Sharing memory mapped files between multiple processes
 * TODO: Memory mapped files with views that extend the file (not 100% correct now)
 * TODO: Suspend all threads when a page is committed (possible that another thread
 *       accesses the same memory before the page is read from disk
 * TODO: File maps for new files (must select an initial size)!
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <os2win.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "odintrace.h"
#include <win/virtual.h>
#include <odincrt.h>
#include <handlemanager.h>
#include "mmap.h"
#include "oslibdos.h"
#include "oslibmem.h"
#include "winimagepeldr.h"
#include <custombuild.h>
#include "asmutil.h"

#define DBG_LOCALLOG    DBG_mmap
#include "dbglocal.h"

#include "grow587.h"
#include "mmfill590.h"

static LPCSTR pszMMapSemName = MEMMAP_CRITSECTION_NAME;

//******************************************************************************
//******************************************************************************
void WIN32API SetCustomMMapSemName(LPSTR pszSemName)
{
    pszMMapSemName = pszSemName;
}
//******************************************************************************
//******************************************************************************
void InitializeMemMaps()
{
    if(globalmapcritsect.hevLock == 0) {
         dprintf(("InitializeMemMaps -> create shared critical section"));
    }
    else {
         dprintf(("InitializeMemMaps -> access shared critical section"));
    }
    DosAccessCriticalSection(&globalmapcritsect, pszMMapSemName);
}
//******************************************************************************
//******************************************************************************
void FinalizeMemMaps()
{
    DosDeleteCriticalSection(&globalmapcritsect);
}
//******************************************************************************
//******************************************************************************
Win32MemMap::Win32MemMap(HANDLE hfile, ULONG size, ULONG fdwProtect, LPSTR lpszName)
               : nrMappings(0), pMapping(NULL), mMapAccess(0), referenced(1),
                 image(0), pWriteBitmap(NULL), lpszFileName(NULL)
{
    next = NULL;

    hOrgMemFile = hfile;
    hMemFile = (HANDLE)-1; // 443: own only a successfully duplicated file handle

    mSize      = size;
    mProtFlags = fdwProtect;

    mProcessId  = GetCurrentProcessId();

    if(lpszName) {
        lpszMapName = (char *)_smalloc(strlen(lpszName)+1);
        strcpy(lpszMapName, lpszName);
    }
    else  lpszMapName = NULL;
}
//******************************************************************************
//Map constructor used for executable image maps (only used internally)
//******************************************************************************
Win32MemMap::Win32MemMap(Win32PeLdrImage *pImage, ULONG baseAddress, ULONG size)
               : nrMappings(0), pMapping(NULL), mMapAccess(0), referenced(1),
                 image(0), pWriteBitmap(NULL), lpszFileName(NULL)
{
    next = NULL;

    hMemFile = hOrgMemFile = -1;

    mSize      = size;
    mProtFlags = PAGE_READWRITE;
    mProcessId = GetCurrentProcessId();

    pMapping   = (LPVOID)baseAddress;

    image      = pImage;
    lpszMapName= NULL;
}
//******************************************************************************
//******************************************************************************
BOOL Win32MemMap::Init(DWORD aMSize)
{
    mapMutex.enter();
    if(hOrgMemFile != (HANDLE)-1)
    {
        lpszFileName = (char *)_smalloc(MMAP_MAX_FILENAME_LENGTH);
        if(!lpszFileName) { OdinEvent348("MMAPINIT392", 1, (ULONG)hOrgMemFile, aMSize); goto fail; }
        if(HMGetFileNameFromHandle(hOrgMemFile, lpszFileName, MMAP_MAX_FILENAME_LENGTH) == FALSE) {
            OdinEvent348("MMAPINIT392", 2, (ULONG)hOrgMemFile, GetLastError());
            goto fail;
        }
        HANDLE duplicate = (HANDLE)-1;
        if(HMDuplicateHandle(GetCurrentProcess(), hOrgMemFile, GetCurrentProcess(),
                           &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS) == FALSE)
        {
            dprintf(("Win32MemMap::Init: DuplicateHandle failed!"));
            OdinEvent348("MMAPINIT392", 3, (ULONG)hOrgMemFile, GetLastError());
            goto fail;
        }
        hMemFile = duplicate;
        mSize = SetFilePointer(hMemFile, 0, NULL, FILE_BEGIN);
        mSize = SetFilePointer(hMemFile, 0, NULL, FILE_END);
        if(mSize == -1) {
            dprintf(("Win32MemMap::init: SetFilePointer failed to set pos end"));
            OdinEvent348("MMAPINIT392", 4, (ULONG)hMemFile, GetLastError());
            goto fail;
        }
        if (mSize < aMSize)
        {
            dprintf(("Win32MemMap::init: file size %d, memory map size %d", mSize, aMSize));
            //Froloff: Need to check if exist the possibility of file to memory
            //         mapping not from the beginning of file
            ULONG old587 = mSize;
            mSize = SetFilePointer(hMemFile, aMSize, NULL, FILE_BEGIN);
            // Commit filesize changes onto disk
            if(SetEndOfFile(hMemFile)) OdinGrow587(hMemFile, old587, aMSize);
        }
#if 0
        //SvL: Temporary limitation of size (Warp Server Advanced doesn't allow
        //     one to reserve more than 450 MB (unless you override the virtual
        //     memory max limit) of continuous memory; (Warp 4 much less))
        if(mSize > 64*1024*1024) {
            mSize = 64*1024*1024;
        }
#endif
    }
    // Allocate the memory for the map right now
    if(allocateMap() == FALSE) {
        OdinEvent348("MMAPFAIL391-alloc", aMSize, mSize, (ULONG)mProtFlags);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto fail;
    }

    dprintf(("CreateFileMappingA for file %x, prot %x size %d, name %s", hMemFile, mProtFlags, mSize, lpszMapName));
    mapMutex.leave();
    publish443();
    return TRUE;
fail:
    mapMutex.leave();
    return FALSE;
}
//******************************************************************************
//******************************************************************************
// MAP443-LIFETIME: only fully initialized objects enter the lookup registry.
// The initial reference belongs to the creator, not to the registry.
extern "C" const char *OdinMap443Marker(void) { return "MAP443-LIFETIME"; }
void Win32MemMap::publish443()
{
    DosEnterCriticalSection(&globalmapcritsect);
    next = memmaps;
    memmaps = this;
    DosLeaveCriticalSection(&globalmapcritsect);
}
void Win32MemMap::unlink443Locked()
{
    Win32MemMap **link = &memmaps;
    while(*link && *link != this) link = &(*link)->next;
    if(*link == this) *link = next;
    next = NULL;
}
static void mmReadHandleDrop(void *map);   //below (patch 313)
extern "C" void OdinPc560Flush(ULONG addr, ULONG size);     //oslibmem.cpp
Win32MemMap::~Win32MemMap()
{
    Win32MemMapView::deleteViews(this); //delete all views of our memory mapped file

    dprintf(("Win32MemMap dtor: deleting map %x %x", pMapping, mSize));

    mapMutex.enter();
    if(pMapping && !image) {
        dprintf(("Free map memory"));
        if(lpszMapName) {
                extern volatile ULONG g_mmShN, g_mmShB;
                OSLibDosFreeMem(pMapping);
                __sync_fetch_and_sub(&g_mmShN, 1);
                __sync_fetch_and_sub(&g_mmShB, (mSize + 0xFFFF) & ~0xFFFF);
        }
        else
        if(!mmPoolFree(pMapping))
                VirtualFree(pMapping, 0, MEM_RELEASE);

        pMapping = NULL;
    }
    mmReadHandleDrop(this);
    if(hMemFile != -1) {
        dprintf(("Win32MemMap dtor: closing memory file %x", hMemFile));
        CloseHandle(hMemFile);
        hMemFile = -1;
    }
    if(pWriteBitmap) free(pWriteBitmap);
    if(lpszMapName) free(lpszMapName);
    if(lpszFileName) free(lpszFileName);

    mapMutex.leave();


}
//******************************************************************************
//******************************************************************************
int Win32MemMap::Release()
{
    // Fast path: dropping a nonfinal reference does not lock the registry.
    // The final decrement and unlink are one transaction with all lookups.
    // Never hold the registry lock across the destructor / native file I/O.
    for(;;) {
        ULONG count = __sync_fetch_and_add(&referenced, 0);
        if(count > 1) {
            if(__sync_bool_compare_and_swap(&referenced, count, count-1))
                return count-1;
            continue;
        }
        if(!count) return 0; // shutdown/reentrant cleanup of an already retired object
        DosEnterCriticalSection(&globalmapcritsect);
        ULONG remaining = __sync_sub_and_fetch(&referenced, 1);
        if(!remaining) unlink443Locked();
        DosLeaveCriticalSection(&globalmapcritsect);
        if(!remaining) delete this;
        return remaining;
    }
}
//******************************************************************************
// Win32MemMap::commitRange
//
// Commit a range of pages
//
// Parameters:
//
//   ULONG ulFaultAddr          - exception address
//   ULONG ulOffset             - offset in memory map
//   BOOL  fWriteAccess         - TRUE  -> write exception
//                                FALSE -> read exception
//   int   nrpages              - number of pages
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
//Synchronous read handles for maps whose own handle is an overlapped one (patch 313).
//Used under the map's mapMutex; the table has its own spin lock.
#define MMRD_MAX 32
static struct { void *map; HANDLE h; } mmRd[MMRD_MAX];
static volatile LONG mmRdLock = 0;
static void mmRdEnter() { for(int i = 0; __sync_lock_test_and_set(&mmRdLock, 1); i++) Sleep(i < 4 ? 0 : 1); }     // 558
static void mmRdLeave() { __sync_lock_release(&mmRdLock); }

static HANDLE mmReadHandle(void *map, const char *fileName)
{
    HANDLE h = INVALID_HANDLE_VALUE;
    int i, freeSlot = -1;
    mmRdEnter();
    for(i = 0; i < MMRD_MAX; i++) {
        if(mmRd[i].map == map) { h = mmRd[i].h; break; }
        if(!mmRd[i].map && freeSlot < 0) freeSlot = i;
    }
    mmRdLeave();
    if(h != INVALID_HANDLE_VALUE) return h;
    if(!fileName || !fileName[0]) return INVALID_HANDLE_VALUE;
    h = CreateFileA(fileName, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if(h == INVALID_HANDLE_VALUE) return h;
    mmRdEnter();
    for(i = 0; i < MMRD_MAX && mmRd[i].map; i++) ;
    if(i < MMRD_MAX) { mmRd[i].map = map; mmRd[i].h = h; mmRdLeave(); return h; }
    mmRdLeave();
    //table full: the caller reads and we cannot keep it; leak-free fallback
    //is not possible here, so keep the old behaviour of a temporary handle
    return h;   //closed by mmReadHandleRelease
}

//close a handle that is not in the table (table was full)
static void mmReadHandleRelease(void *map, HANDLE h)
{
    int i, kept = 0;
    mmRdEnter();
    for(i = 0; i < MMRD_MAX; i++) if(mmRd[i].map == map && mmRd[i].h == h) kept = 1;
    mmRdLeave();
    if(!kept) CloseHandle(h);
}

//the map goes away: close its read handle
static void mmReadHandleDrop(void *map)
{
    HANDLE h = INVALID_HANDLE_VALUE;
    int i;
    mmRdEnter();
    for(i = 0; i < MMRD_MAX; i++)
        if(mmRd[i].map == map) { h = mmRd[i].h; mmRd[i].map = NULL; mmRd[i].h = 0; break; }
    mmRdLeave();
    if(h != INVALID_HANDLE_VALUE && h != 0) CloseHandle(h);
}

/* Patch 623: only the state of the pages that are wanted now. VirtualQuery asks for the whole rest
 * of the object, and DosQueryMem walks through it page by page; done for every page of a buffer of
 * 6.8 MB that took 4.9 s (ReadFile into shared memory while the first page of a site is loaded). */
static void mmQuery623(ULONG addr, ULONG size, MEMORY_BASIC_INFORMATION *info)
{
    DWORD cb = (size + 0xFFF) & ~0xFFF, fl = 0;
    if(OSLibDosQueryMem((LPVOID)addr, &cb, &fl) != 0 || cb == 0) {
        info->State      = MEM_FREE;            // as VirtualQuery does it
        info->RegionSize = 0x1000;
        return;
    }
    info->State      = (fl & 0x10 /*PAG_COMMIT*/) ? MEM_COMMIT : MEM_RESERVE;
    info->RegionSize = (cb + 0xFFF) & ~0xFFF;
}

BOOL Win32MemMap::commitRange(ULONG ulFaultAddr, ULONG offset, BOOL fWriteAccess, int nrpages)
{
    LPVOID lpPageFaultAddr = (LPVOID)((ULONG)pMapping + offset);
    DWORD  pageAddr        = (DWORD)lpPageFaultAddr & ~0xFFF;

    dprintf(("Win32MemMap::commitRange %x (faultaddr %x)", pageAddr, lpPageFaultAddr));

    //623: maps without a file have no dirty pages to track, commitPage takes any number at once
    if(fWriteAccess && hMemFile == -1 && !image && !(mProtFlags & PAGE_WRITECOPY))
        return commitPage(ulFaultAddr, offset, TRUE, nrpages);

    if(fWriteAccess)
    {//writes are handled on a per-page basis
        for(int i=0;i<nrpages;i++)
        {
            if(commitPage(ulFaultAddr, offset, TRUE, 1) == FALSE) {
                dprintf(("Win32MemMap::commit: commitPage failed!!"));
                return FALSE;
            }
            ulFaultAddr += PAGE_SIZE;
            offset      += PAGE_SIZE;
        }
        return TRUE;
    }
    else    return commitPage(ulFaultAddr, offset, FALSE, nrpages);
}
/* Patch 615 (log only): the first page of the index of Chromium's disk cache, when it is read from
 * the file and when it is written back. Number of entries, last file number, crash mark. */
static void index615(const char *what, const ULONG *p, ULONG size)
{
    static volatile LONG n = 0;
    if(size >= 64 && p[0] == 0xC104CAC3 && n < 40) {      //621: data_N: number and entry size, entries, updating
        InterlockedIncrement((LPLONG)&n);
        OdinEvent348(*what == 'I' && what[3] == 'R' ? "BLKREAD621" : "BLKWRITE621",
                     (p[2] << 16) | (p[3] & 0xFFFF), (p[4] << 16) | (p[5] & 0xFFFF), p[14]);
        return;
    }
    if(size < 64 || p[0] != 0xC103CAC3 || n >= 40) return;
    InterlockedIncrement((LPLONG)&n);
    OdinEvent348("IDXMORE621", p[9], p[14], p[7]);        //experiment, damage mark, table length
    OdinEvent348(what, p[2], p[4], p[8]);
}
//******************************************************************************
// Win32MemMap::commitPage
//
// Handle a pagefault for a memory map
//
// Parameters:
//
//   ULONG ulFaultAddr          - exception address
//   ULONG ulOffset             - offset in memory map
//   BOOL  fWriteAccess         - TRUE  -> write exception
//                                FALSE -> read exception
//   int   nrpages              - number of pages
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
// NOTE:
//   We handle only one pages for write access!
//
// REMARKS:
//   We determine whether a page has been modified by checking it's protection flags
//   If the write flag is set, this means commitPage had to enable this due to a pagefault
//   (all pages are readonly until the app tries to write to it)
//******************************************************************************
BOOL Win32MemMap::commitPage(ULONG ulFaultAddr, ULONG offset, BOOL fWriteAccess, int nrpages)
{
 MEMORY_BASIC_INFORMATION memInfo;
 LPVOID lpPageFaultAddr = (LPVOID)((ULONG)pMapping + offset);
 DWORD pageAddr         = (DWORD)lpPageFaultAddr & ~0xFFF;
 DWORD oldProt, newProt, nrBytesRead;
 int i;

  //serialize page commits of this map (two threads faulting on the same page)
  mapMutex.enter();

  if(image) {
      mapMutex.leave();
      return image->commitPage(pageAddr, fWriteAccess);
  }

  if(fWriteAccess && (mProtFlags & PAGE_WRITECOPY))
  {//this is a COW map, call commitGuardPage to handle write faults
      BOOL rcGuard = commitGuardPage(ulFaultAddr, offset, fWriteAccess);
      mapMutex.leave();
      return rcGuard;
  }

  dprintf(("Win32MemMap::commitPage %x (faultaddr %x)", pageAddr, lpPageFaultAddr));

  //align at page boundary
  offset &= ~0xFFF;

  //If it's a write access violation and the view is readonly, then fail
  if(fWriteAccess) {
      Win32MemMapView *view = Win32MemMapView::findView(ulFaultAddr);
      if(view) {
          if(!(view->getAccessFlags() & MEMMAP_ACCESS_WRITE)) {
              dprintf(("Write access for a readonly view!!"));
              mapMutex.leave();
              return FALSE;
          }
      }
      else {
          DebugInt3(); //can't happen
          mapMutex.leave();
          return FALSE;
      }
  }

  int faultsize = nrpages*PAGE_SIZE;

  //Maps without a file (page file backed shared memory) never need dirty
  //page tracking: commit them read/write at once and NRPAGES_TOCOMMIT pages
  //per fault.  This saves the second (write) fault on every page and most
  //of the exceptions (Chromium touches thousands of such pages).
  BOOL fAnon = (hMemFile == -1);
  BOOL fRW   = fWriteAccess || fAnon;

  if(fWriteAccess && !fAnon)
  {//write access needs special care, so do that on a per page basis
      dprintf(("Write access -> handle only one page"));
      faultsize = PAGE_SIZE;
  }

  offset = pageAddr - (ULONG)pMapping;
  if(offset >= mSize) {
      //tail of the last page (Windows maps whole pages): commit it zero-filled
      faultsize = PAGE_SIZE;
  }
  else
  if(offset + faultsize > mSize) {
      faultsize = mSize - offset;
  }

  while(faultsize)
  {
        mmQuery623(pageAddr, faultsize, &memInfo);
        offset = pageAddr - (ULONG)pMapping;    //623: also for maps without a file, the views are updated with it
        memInfo.RegionSize = min(memInfo.RegionSize, faultsize);
        //Only changes the state of the pages with the same attribute flags
        //(returned in memInfo.RegionSize)
        //If it's smaller than the mNrPages, it simply means one or more of the
        //other pages have already been committed
        if(!(memInfo.State & MEM_COMMIT))
        {
            //File maps: read the data into a private buffer *before* the pages are
            //committed. Committed pages are visible through all views at once; a
            //second thread could write to them while ReadFile was still filling
            //them and its data was then overwritten with the file contents
            //(Chromium: "Corruption detected in shared-memory segment").
            LPSTR fileData = NULL;
            DWORD fileBytes = 0;
            if(hMemFile != -1)
            {
                DWORD size;

                offset = pageAddr - (ULONG)pMapping;
                size   = memInfo.RegionSize;
                if(offset >= mSize) size = 0;
                else
                if(offset + size > mSize) {
                    dprintf(("Adjusting size from %d to %d", size, mSize - offset));
                    size = mSize - offset;
                }
                if(size)
                {
                    DWORD fileSize = GetFileSize(hMemFile, NULL);
                    //the part behind the end of the file reads as zeros
                    if(fileSize == 0xFFFFFFFF || offset < fileSize)
                    {
                        fileData = (LPSTR)malloc(size);
                        if(fileData == NULL) goto fail;
                        if(SetFilePointer(hMemFile, offset, NULL, FILE_BEGIN) != offset ||
                           ReadFile(hMemFile, fileData, size, &fileBytes, NULL) == FALSE)
                        {
                            //The handle may be an overlapped one (FILE_FLAG_OVERLAPPED,
                            //Chromium's disk cache): read through a private synchronous
                            //handle of the file.
                            //(patch 313: the handle stays open for the life of the map;
                            // it was opened and closed again on every fault)
                            DWORD  err = GetLastError();
                            BOOL   ok  = FALSE;
                            HANDLE hRd = mmReadHandle(this, lpszFileName);
                            if(hRd != INVALID_HANDLE_VALUE) {
                                if(SetFilePointer(hRd, offset, NULL, FILE_BEGIN) == offset &&
                                   ReadFile(hRd, fileData, size, &fileBytes, NULL))
                                    ok = TRUE;
                                mmReadHandleRelease(this, hRd);
                            }
                            if(!ok) OdinTrace("MMAP-readfail", NULL, offset, err);
                            if(!ok) {
                                free(fileData);
                                goto fail;
                            }
                        }
                        if(fileBytes > size) fileBytes = size;
                    }
                }
            }

            //569: MEM_TOP_DOWN is ignored but keeps this away from the page cache: patch 567
            //committed the following pages as well, and they then passed for pages whose
            //file data had already been read
            if(VirtualAlloc((LPVOID)pageAddr, memInfo.RegionSize, MEM_COMMIT|MEM_TOP_DOWN, PAGE_READWRITE) == FALSE) {
                if(fileData) free(fileData);
                goto fail;
            }
            //fresh committed pages are zero; copy the file data in at once
            //(590: only what is not zero; kept for the comparison below)
            if(fileData) mm590Fill((char *)pageAddr, fileData, fileBytes);
            if(fileData && offset == 0) index615("IDXREAD615", (ULONG *)fileData, fileBytes);

            //Part of the memory map has been committed, so now we can change
            //the protection flags of the aliases (DosSetMem fails for reserved pages)
            updateViewPages(offset, memInfo.RegionSize, (fRW) ? PAGEVIEW_VIEW : PAGEVIEW_READONLY);
            //We set the protection flags to PAGE_READONLY, unless this pagefault
            //was due to a write access
            //This way we can track dirty pages which need to be flushed to
            //disk when FlushViewOfFile is called or the map is closed.
            if(!fRW)
            {
                if(VirtualProtect((LPVOID)pageAddr, memInfo.RegionSize, PAGE_READONLY, &oldProt) == FALSE) {
                    dprintf(("VirtualProtect %x %x PAGE_READWRITE failed with %d!!", pageAddr, memInfo.RegionSize, GetLastError()));
                    if(fileData) free(fileData);
                    goto fail;
                }
                //590: somebody wrote before the page was read only: it has to go to the file
                if(hMemFile != -1 && pWriteBitmap && !(mProtFlags & (PAGE_READONLY|PAGE_WRITECOPY)))
                {
                    for(ULONG o590 = 0; o590 < memInfo.RegionSize; o590 += PAGE_SIZE) {
                        ULONG n590 = memInfo.RegionSize - o590;
                        if(n590 > PAGE_SIZE) n590 = PAGE_SIZE;
                        if(mm590Changed((char *)pageAddr + o590, n590, fileData + o590,
                                        fileBytes > o590 ? fileBytes - o590 : 0))
                            markDirtyPages((pageAddr + o590 - (ULONG)pMapping) >> PAGE_SHIFT, 1);
                    }
                }
            }
            else
            {//make these pages as dirty
                ULONG startPage  = (pageAddr - (ULONG)pMapping) >> PAGE_SHIFT;
                ULONG nrPages    = memInfo.RegionSize >> PAGE_SHIFT;

                if(memInfo.RegionSize & 0xFFF)
                    nrPages++;

                dprintf(("Mark %d page(s) starting at %x as dirty", nrPages, pageAddr));
                markDirtyPages(startPage, nrPages);

                //Write access means that the next time the corresponding COW page
                //is touched, we need to reload it. So set the GUARD flags.
                updateViewPages(offset, memInfo.RegionSize, PAGEVIEW_GUARD);
            }
            if(fileData) free(fileData);
        }
        else
        if(fWriteAccess)
        {
            //mark these pages as dirty
            ULONG startPage  = (pageAddr - (ULONG)pMapping) >> PAGE_SHIFT;
            ULONG nrPages    = memInfo.RegionSize >> PAGE_SHIFT;

            if(memInfo.RegionSize & 0xFFF)
                nrPages++;

            dprintf(("Mark %d page(s) starting at %x as dirty", nrPages, pageAddr));
            markDirtyPages(startPage, nrPages);

            //and turn on a write access
            if(VirtualProtect((LPVOID)pageAddr, memInfo.RegionSize, PAGE_READWRITE, &oldProt) == FALSE) {
                dprintf(("VirtualProtect %x %x PAGE_READWRITE failed with %d!!", pageAddr, memInfo.RegionSize, GetLastError()));
                goto fail;
            }
            //Now change all the aliased pages according to their view protection flags
            updateViewPages(offset, memInfo.RegionSize, PAGEVIEW_VIEW);

            //Write access means that the next time the corresponding COW page
            //is touched, we need to reload it. So set the GUARD flags.
            updateViewPages(offset, memInfo.RegionSize, PAGEVIEW_GUARD);
        }
        faultsize -= memInfo.RegionSize;
        pageAddr  += memInfo.RegionSize;
  }

  mapMutex.leave();
  return TRUE;
fail:
  mapMutex.leave();
  return FALSE;
}
//******************************************************************************
// Win32MemMap::commitGuardPage
//
// Handle a guard page exception for a copy-on-write view (one page only)
//
// Parameters:
//
//   ULONG ulFaultAddr          - exception address
//   ULONG ulOffset             - offset in memory map
//   BOOL  fWriteAccess         - TRUE  -> write exception
//                                FALSE -> read exception
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
BOOL Win32MemMap::commitGuardPage(ULONG ulFaultAddr, ULONG ulOffset, BOOL fWriteAccess)
{
   MEMORY_BASIC_INFORMATION memInfo;
   BOOL   ret;
   DWORD  pageAddr = ulFaultAddr & ~0xFFF;
   DWORD  dwNewProt, dwOldProt;

   dprintf(("Win32MemMap::commitGuardPage %x (faultaddr %x)", pageAddr, ulFaultAddr));

   //align at page boundary
   ulOffset &= ~0xFFF;

   //commit a single page in the original mapping (pretend read access)
   ret = commitPage(ulFaultAddr, ulOffset, FALSE, 1);
   if(ret == FALSE) {
       DebugInt3();
       goto fail;
   }
   //clear PAGE_GUARD flag, since this page must now be made accessible
   dwNewProt = mProtFlags & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY);
   if(dwNewProt & PAGE_WRITECOPY) {
       dwNewProt |= PAGE_GUARD;
   }
   dwNewProt &= ~PAGE_GUARD;
   if(VirtualProtect((LPVOID)pageAddr, PAGE_SIZE, dwNewProt, &dwOldProt) == FALSE) {
       dprintf(("Win32MemMap::commitGuardPage: VirtualProtect %x 0x1000 %x failed!!", pageAddr, dwNewProt));
       goto fail;
   }
   //copy the data from the original mapping to the COW page
   memcpy((LPVOID)pageAddr, (char *)pMapping+ulOffset, PAGE_SIZE);

   if(fWriteAccess)
   {//copy on write; mark pages as private
        DWORD startpage = (ulOffset) >> PAGE_SHIFT;

        dprintf(("Win32MemMap::commitGuardPage: write access -> mark page as private"));

        Win32MemMapView *view = Win32MemMapView::findView(ulFaultAddr);
        if(view)
        {
            view->markCOWPages(startpage, 1);
        }
        else DebugInt3(); //oh, oh
   }
   else
   {//read access; must set the map + all views to READONLY to track write access

       dprintf(("Win32MemMap::commitGuardPage: read access -> set page as READONLY in map + all views"));

       //first the memory map page
       if(VirtualProtect((LPVOID)pageAddr, PAGE_SIZE, PAGE_READONLY, &dwOldProt) == FALSE) {
           dprintf(("Win32MemMap::commitGuardPage: VirtualProtect %x 0x1000 %x failed!!", pageAddr, dwNewProt));
           goto fail;
       }
       //now for any views that exist
       updateViewPages(ulOffset, PAGE_SIZE, PAGEVIEW_READONLY);
   }

   return TRUE;
fail:
   return FALSE;
}
//******************************************************************************
// Win32MemMap::updateViewPages
//
// Update the page flags of all views
//
// Parameters:
//
//   ULONG offset               - offset in memory map
//   ULONG size                 - range size
//   PAGEVIEW flags             - page flags
//       PAGEVIEW_READONLY      -> set page flags to readonly
//       PAGEVIEW_VIEW          -> set page flags to view default
//       PAGEVIEW_GUARD         -> set page flags of COW view to GUARD
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
BOOL Win32MemMap::updateViewPages(ULONG offset, ULONG size, PAGEVIEW flags)
{
    // 384: use a single count for stack allocation and the bounded lookup.
    ULONG capacity = __sync_fetch_and_add(&nrMappings, 0);
    Win32MemMapView **views = (Win32MemMapView **)alloca(sizeof(Win32MemMapView*)*capacity);
    int localmaps;

    if(views)
    {
        localmaps = Win32MemMapView::findViews(this, capacity, views);
        if((ULONG)localmaps <= capacity)
        {
            for(int i=0;i<localmaps;i++)
            {
                views[i]->changePageFlags(offset, size, flags);
            }
        }
        else {
            dprintf(("unexpected number of views %d vs %d", localmaps, nrMappings));
            DebugInt3(); //oh, oh
        }
    }
    return TRUE;
}
//******************************************************************************
// Win32MemMap::invalidatePages
//
// Invalidate map pages. (called by WriteFile)
//
// Parameters:
//
//   ULONG offset               - offset in memory map
//   ULONG size                 - invalid range size
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
BOOL Win32MemMap::invalidatePages(ULONG offset, ULONG size)
{
    ULONG diff = offset & 0xFFF;
    BOOL ret;

    offset &= ~0xFFF;
    size   += diff;
    //the file may have grown beyond the map
    if(offset >= mSize) return TRUE;
    if(offset + size > mSize) size = mSize - offset;

    dprintf(("Win32MemMap::invalidatePages %x %x", offset, size));
    ret = VirtualFree((LPSTR)pMapping + offset, size, MEM_DECOMMIT);
    //565: really decommit, not only mark (page cache, patch 560): the next access
    //has to fault to read the file again, and the pool may reuse this memory
    OdinPc560Flush((ULONG)pMapping + offset, size);
    if(ret == FALSE) {
        dprintf(("ERROR: Win32MemMap::invalidatePages: VirtualFree failed!!"));
    }
    //invalidate all shared COW pages too by setting the GUARD flag
    //(which forces a resync the next time the app touches them)
    return updateViewPages(offset, size, PAGEVIEW_GUARD);
}
//******************************************************************************
// Win32MemMap::allocateMap
//
// Allocate memory for the map if not yet already done.
//
// Returns:
//   FALSE                      - success
//   TRUE                       - failure
//
//******************************************************************************
BOOL Win32MemMap::allocateMap()
{
    ULONG fAlloc   = 0;

    fAlloc = MEM_RESERVE;

    //Memory has already been allocated for executable image maps (only used internally)
    if(!pMapping && nrMappings == 0)
    {//if not mapped, reserve/commit entire view
        //SvL: Always read/write access or else ReadFile will crash once we
        //     start committing pages.
        //     This is most likely an OS/2 bug and doesn't happen in Aurora
        //     when allocating memory with the PAG_ANY bit set. (without this
        //     flag it will also crash)
        //NOTE: If this is ever changed, then we must update setProtFlags!!!!

        //All named file mappings are shared (files & memory only)
        if(lpszMapName) {
            if(!strncmp(lpszMapName, "ODINX_", 6)) {
                /* patch 533: open it if another process made it, else create
                 * it committed and above 512 MB (0x400 = OBJ_ANY) */
                if(OSLibDosGetNamedSharedMem(&pMapping, lpszMapName) != 0) {
                    pMapping = NULL;
                    if(OSLibDosAllocSharedMem(&pMapping, mSize, 0x413, lpszMapName) != 0 &&
                       OSLibDosAllocSharedMem(&pMapping, mSize, 0x013, lpszMapName) != 0)
                        pMapping = NULL;
                }
            }
            else
                pMapping = VirtualAllocShared(mSize, fAlloc, PAGE_READWRITE, lpszMapName);
            if(pMapping) {
                extern volatile ULONG g_mmShN, g_mmShB;
                __sync_fetch_and_add(&g_mmShN, 1);
                __sync_fetch_and_add(&g_mmShB, (mSize + 0xFFFF) & ~0xFFFF);
            }
        }
        else {
            //small maps without file come from the map pool (see mmapview.cpp)
            if(hMemFile == -1 && !image)
                pMapping = mmPoolAlloc(mSize);
            if(pMapping == NULL)
                pMapping = VirtualAlloc(0, mSize, fAlloc, PAGE_READWRITE);
        }
        if(pMapping == NULL) {
            dprintf(("Win32MemMap::mapViewOfFile: VirtualAlloc %x %x failed!", mSize, fAlloc));
            goto fail;
        }
        //Windows NT seems to commit memory for memory maps, regardsless of the SEC_COMMIT flag
        if((hMemFile == -1 && !image) && !mmPoolIsHi((ULONG)pMapping) &&
           !(lpszMapName && !strncmp(lpszMapName, "ODINX_", 6))) {//commit memory (pool memory is committed)
            VirtualAlloc(pMapping, mSize, MEM_COMMIT|MEM_TOP_DOWN, PAGE_READWRITE);     //569
        }

        DWORD nrPages = mSize >> PAGE_SHIFT;
        if(mSize & 0xFFF)
           nrPages++;

        if(hMemFile != -1 && (mProtFlags & SEC_COMMIT)) {
            commitPage((ULONG)pMapping, 0, FALSE, nrPages);
        }
        //Allocate bitmap for all pages to keep track of write access (file maps only)
        //Necessary for FlushViewOfFile.
        if(hMemFile != -1) {
            int sizebitmap = nrPages/8 + 1;

            pWriteBitmap = (char *)_smalloc(sizebitmap);
            if(pWriteBitmap == NULL) {
                DebugInt3();
                goto fail;
            }
            memset(pWriteBitmap, 0, sizebitmap);
        }
    }
    return TRUE;

fail:
    return FALSE;
}
//******************************************************************************
// Win32MemMap::mapViewOfFile
//
// Map the view identified by addr
//
// Parameters:
//
//   ULONG size                 - size of view
//   ULONG offset               - offset in memory map
//   ULONG fdwAccess            - access flags
//                                FILE_MAP_WRITE, FILE_MAP_READ, FILE_MAP_COPY
//                                FILE_MAP_ALL_ACCESS
//
//
// Returns:
//   <>NULL                     - success, view address
//   NULL                       - failure
//
//******************************************************************************
LPVOID Win32MemMap::mapViewOfFile(ULONG size, ULONG offset, ULONG fdwAccess)
{
    DWORD processId = GetCurrentProcessId();

    ULONG why391 = 0;
    mapMutex.enter();
    ULONG memFlags = (mProtFlags & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY));
    Win32MemMapView *mapview;

    //@@@PH: if(fdwAccess & ~(FILE_MAP_WRITE|FILE_MAP_READ|FILE_MAP_COPY))
    // Docs say FILE_MAP_ALL_ACCESS is same as FILE_MAP_WRITE. Doesn't match reality though.
    if(fdwAccess & ~FILE_MAP_ALL_ACCESS)
        { why391 = 1; goto parmfail; }
    if((fdwAccess & FILE_MAP_WRITE) && !(mProtFlags & PAGE_READWRITE))
        { why391 = 2; goto parmfail; }
    // CreateFileMapping docs say that PAGE_WRITECOPY is equivalent to PAGE_READONLY and thus
    // is okay for FILE_MAP_READ too
    if((fdwAccess & FILE_MAP_READ) && !(mProtFlags & (PAGE_READWRITE|PAGE_READONLY|PAGE_WRITECOPY)))
        { why391 = 3; goto parmfail; }

    if (fdwAccess != FILE_MAP_ALL_ACCESS)
        if((fdwAccess & FILE_MAP_COPY) && !(mProtFlags & PAGE_WRITECOPY))
             { why391 = 4; goto parmfail; }

    // 384: reject overflow and zero-length views at/past the end.
    // Preserve the existing writable-file extension path for nonzero sizes.
    if(size > (ULONG)-1 - offset || (!size && offset >= mSize))
        { why391 = 5; goto parmfail; }
    if(offset+size > mSize && (!(fdwAccess & FILE_MAP_WRITE) || hMemFile == -1))
        { why391 = 6; goto parmfail; }

    //SvL: TODO: Doesn't work for multiple views
    if(offset+size > mSize) {
        mSize = offset+size;
    }

    mapview = new Win32MemMapView(this, offset, (size == 0) ? (mSize - offset) : size, fdwAccess);
    if(mapview == NULL) {
        why391 = 20; goto fail;
    }
    if(mapview->everythingOk() == FALSE) {
        dprintf(("Win32MemMap::mapViewOfFile: !mapview->everythingOk"));
        delete mapview;
        why391 = 21; goto fail;
    }
    mapMutex.leave();
    SetLastError(ERROR_SUCCESS);
    return mapview->getViewAddr();

parmfail:
    dprintf(("Win32MemMap::mapViewOfFile: invalid parameter (ERROR_ACCESS_DENIED)"));
    //NT4 SP6 returns ERROR_ACCESS_DENIED for most invalid parameters
    SetLastError(ERROR_ACCESS_DENIED);
fail:
    if(why391) { OdinEvent348("MMAPFAIL391", (fdwAccess << 8) | why391, size, offset); OdinEvent348("MMAPFAIL391b", mSize, mProtFlags, GetLastError()); }
    mapMutex.leave();
    return 0;
}
//******************************************************************************
// Win32MemMap::unmapViewOfFile
//
// Unmap the view identified by addr
//
// Parameters:
//
//   LPVOID addr                - view address; doesn't need to be the address
//                                returned by MapViewOfFile(Ex) (as MSDN clearly says);
//                                can be any address within the view range
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
BOOL Win32MemMap::unmapViewOfFile(LPVOID addr)
{
    Win32MemMapView *view;

    dprintf(("Win32MemMap::unmapViewOfFile %x (nrmaps=%d)", addr, nrMappings));
    mapMutex.enter();

    if(nrMappings == 0)
        goto fail;

    view = Win32MemMapView::findView((ULONG)addr);
    // 384: an unmap must identify an actual view base of this mapping.
    if(view == NULL || view->getViewAddr() != addr ||
       (view->getParentMap() != this && view->getOwnerMap() != this))
        goto fail;

    delete view;

    mapMutex.leave();

    SetLastError(ERROR_SUCCESS);
    return TRUE;
fail:
    mapMutex.leave();
    SetLastError(ERROR_INVALID_ADDRESS);
    return FALSE;
}
//******************************************************************************
//We determine whether a page has been modified by checking it's protection flags
//If the write flag is set, this means commitPage had to enable this due to a pagefault
//(all pages are readonly until the app tries to modify the contents of the page)
//
//TODO: Are apps allowed to change the protection flags of memory mapped pages?
//      I'm assuming they aren't for now.
//******************************************************************************
/* Patch 612: write a page of a mapped file. The handle can be one for overlapped access: Chromium's
 * disk cache opens its files that way. WriteFile without an OVERLAPPED structure fails with such a
 * handle, so the changes in the index and in the headers of the cache files never got to the disk.
 * After every start the cache began with old numbers: it tried thousands of file names that
 * were taken already, while the page was white, and did not find what it had stored.
 * (Reading had the same problem, see commitPage.) */
volatile ULONG g_mmWrite612[2] = {0, 0};        /* pages written: usual way, overlapped handle */
static BOOL g_mmExit622 = FALSE;               // the process ends, all maps are written back
static BOOL write612(HANDLE hFile, ULONG offset, LPVOID data, ULONG size);
/* Patch 622: often the browser ends without closing its cache; the crash mark is still set then
 * although everything is written back here. Write 2 for "written at the end of the process", which
 * cacheIndex616() (oslibdos.cpp) takes for good. */
static void indexEnd622(HANDLE hFile, ULONG offset, const ULONG *p, ULONG size)
{
  ULONG two = 2;
  if(g_mmExit622 && offset == 0 && size >= 64 && p[0] == 0xC103CAC3 && p[8] != 0)
      write612(hFile, 32, &two, sizeof(two));
}
static BOOL write612(HANDLE hFile, ULONG offset, LPVOID data, ULONG size)
{
  ULONG written = 0;

  if(offset == 0) index615("IDXWRITE615", (ULONG *)data, size);
  if(SetFilePointer(hFile, offset, NULL, FILE_BEGIN) == offset &&
     WriteFile(hFile, data, size, &written, NULL) && written == size) {
      __sync_fetch_and_add(&g_mmWrite612[0], 1);
      indexEnd622(hFile, offset, (ULONG *)data, size);
      return TRUE;
  }
  OVERLAPPED ov;
  memset(&ov, 0, sizeof(ov));
  ov.Offset = offset;
  written   = 0;
  if(WriteFile(hFile, data, size, &written, &ov) && written == size) {
      __sync_fetch_and_add(&g_mmWrite612[1], 1);
      indexEnd622(hFile, offset, (ULONG *)data, size);
      return TRUE;
  }
  OdinEvent348("MMAPWRITE612", offset, size, GetLastError());
  return FALSE;
}
BOOL Win32MemMap::flushView(ULONG viewaddr, ULONG offset, ULONG cbFlush)
{
  ULONG size, accessflags, oldProt;
  Win32MemMapView *view;
  int i;

  dprintf(("Win32MemMap::flushView: %x %x", (ULONG)pMapping+offset, cbFlush));

  if(image) //no flushing for image maps
      return TRUE;

  if(hMemFile == -1)
      goto success; //TODO: Return an error here?

  if(offset > mSize)
      goto parmfail;

  if(viewaddr != MMAP_FLUSHVIEW_ALL)
  {
      view = Win32MemMapView::findView(viewaddr);
      if(nrMappings == 0 || view == NULL) {
          DebugInt3(); //should never happen
          goto parmfail;
      }
      accessflags = view->getAccessFlags();
  }
  else {
      //force a flush to disk; only those pages marked dirty are flushed anyway
      accessflags = FILE_MAP_WRITE;
  }
  //If the view is readonly or copy on write, then the flush is ignored
  if(!(accessflags & MEMMAP_ACCESS_WRITE) || (accessflags & MEMMAP_ACCESS_COPYONWRITE))
  {
      dprintf(("Readonly or Copy-On-Write memory map -> ignore flush"));
      //this is not a failure; NT4 SP6 returns success
      goto success;
  }

  if(cbFlush == 0)
      cbFlush = mSize;

  if(offset + cbFlush > mSize) {
      cbFlush -= (offset + cbFlush - mSize);
  }

  //Check the write page bitmap for dirty pages and write them to disk
  while(cbFlush)
  {
      int startPage = offset >> PAGE_SHIFT;
      size = PAGE_SIZE;

      if(isDirtyPage(startPage))
      {
          if(size > cbFlush) {
              size = cbFlush;
          }
          dprintf(("Win32MemMap::flushView for offset %x, size %d", offset, size));

          //Patch 612: first make the page readonly and clean, then write it. The other way round
          //a change between the write and the protection was not noticed and never got to the
          //file; now it faults, and the page is dirty again.
          clearDirtyPages(startPage, 1);

          //We need to track future writes again; Set page to readonly (first memory map, then alias(es))
          if(VirtualProtect((LPVOID)((ULONG)pMapping + offset), size, PAGE_READONLY, &oldProt) == FALSE) {
              dprintf(("VirtualProtect %x %x PAGE_READWRITE failed with %d!!", (ULONG)pMapping + offset, size, GetLastError()));
              markDirtyPages(startPage, 1);
              goto fail;
          }
          updateViewPages(offset, size, PAGEVIEW_READONLY);

          if(!write612(hMemFile, offset, (LPSTR)((ULONG)pMapping + offset), size)) {
              dprintf(("Win32MemMap::flushView: WriteFile failed for %x", (ULONG)pMapping + offset));
              markDirtyPages(startPage, 1);
              goto fail;
          }
      }

      if(cbFlush < size)
          break;

      cbFlush -= size;
      offset  += size;
  }
success:
  SetLastError(ERROR_SUCCESS);
  return TRUE;

parmfail:
  SetLastError(ERROR_INVALID_PARAMETER);
  return FALSE;
fail:
  return FALSE;
}
//******************************************************************************
//******************************************************************************
Win32MemMap *Win32MemMap::findOwn538(LPSTR lpszName)
{
  DWORD pid = GetCurrentProcessId();

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMap *map = memmaps;
  while(map) {
      if(map->mProcessId == pid && map->lpszMapName && !strcmp(map->lpszMapName, lpszName))
          break;
      map = map->next;
  }
  if(map) map->AddRef();
  DosLeaveCriticalSection(&globalmapcritsect);
  return map;
}
//******************************************************************************
//******************************************************************************
Win32MemMap *Win32MemMap::findMap(LPSTR lpszName)
{
  if(lpszName == NULL)
    return NULL;

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMap *map = memmaps;

  if(map != NULL) {
    while(map) {
        if(map->lpszMapName && !strcmp(map->lpszMapName, lpszName))
            break;
        map = map->next;
    }
  }
  if(map) map->AddRef();

  DosLeaveCriticalSection(&globalmapcritsect);
  if(!map) dprintf(("Win32MemMap::findMap: couldn't find map %s", lpszName));
  return map;
}
//******************************************************************************
//******************************************************************************
//******************************************************************************
// WriteFile changed [offset, offset+size) of a file: every map of that file in
// this process must read these pages again (SQLite reads through a mapping and
// writes with WriteFile; stale pages corrupted Chromium's History database).
//******************************************************************************
void Win32MemMap::invalidateFileRange(HANDLE hFile, ULONG offset, ULONG size)
{
  DWORD processId = GetCurrentProcessId();
  char  szFileName[260];
  Win32MemMap *maps[16];
  int   n = 0, i;

  if(hFile == -1 || size == 0) return;
  {
    BOOL fAny = FALSE;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMap *m = memmaps; m; m = m->next) {
        if(m->mProcessId == processId && m->lpszFileName) { fAny = TRUE; break; }
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    if(!fAny) return;
  }
  if(HMGetFileNameFromHandle(hFile, szFileName, sizeof(szFileName)) == FALSE)
    return;

  DosEnterCriticalSection(&globalmapcritsect);
  for(Win32MemMap *m = memmaps; m && n < 16; m = m->next) {
      if(m->mProcessId == processId && m->lpszFileName &&
         !strcmp(m->lpszFileName, szFileName) && m->getFileHandle() != hFile) {
          m->AddRef();
          maps[n++] = m;
      }
  }
  DosLeaveCriticalSection(&globalmapcritsect);

  for(i = 0; i < n; i++) {
      maps[i]->invalidatePages(offset, size);
      maps[i]->Release();
  }
}
//******************************************************************************
//******************************************************************************
Win32MemMap *Win32MemMap::findMapByFile(HANDLE hFile)
{
  DWORD processId = GetCurrentProcessId();
  char  szFileName[260];

  if(hFile == -1)
    return NULL;

  //fast path: ReadFile/WriteFile call this for every access; skip the file
  //name lookup when no file backed mapping exists in this process
  {
    BOOL fAny = FALSE;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMap *m = memmaps; m; m = m->next) {
        if(m->mProcessId == processId && m->lpszFileName) { fAny = TRUE; break; }
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    if(!fAny) return NULL;
  }

  if(HMGetFileNameFromHandle(hFile, szFileName, sizeof(szFileName)) == FALSE)
    return NULL;

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMap *map = memmaps;

  if(map != NULL)
  {
    while(map) {
        //TODO: we currently don't support sharing file maps between processes
        if(map->mProcessId == processId && map->lpszFileName)
        {
            if(!strcmp(map->lpszFileName, szFileName) && map->getFileHandle() != hFile)
                break;
        }
        map = map->next;
    }
  }
  if(map) map->AddRef();
  DosLeaveCriticalSection(&globalmapcritsect);
  if(!map) dprintf2(("Win32MemMap::findMapByFile: couldn't find map with file handle %x", hFile));
  return map;
}
//******************************************************************************
//******************************************************************************
Win32MemMap *Win32MemMap::findMap(ULONG address)
{
  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMap *map = memmaps;

  if(map != NULL) {
    while(map) {
        if(map->pMapping && (ULONG)map->pMapping <= address &&
                   (ULONG)map->pMapping + map->mSize > address)
        {
            break;
        }
        map = map->next;
    }
  }
  if(map) map->AddRef();
  DosLeaveCriticalSection(&globalmapcritsect);
  return map;
}
//******************************************************************************
//******************************************************************************
void Win32MemMap::deleteAll()
{
 Win32MemMap *map, *nextmap;
 DWORD processId = GetCurrentProcessId();

  //delete all maps created by this process
  DosEnterCriticalSection(&globalmapcritsect);
  g_mmExit622 = TRUE;

startdeleteviews:
  map = memmaps;
  while(map) {
      map->AddRef(); //make sure it doesn't get deleted

      //delete all views created by this process for this map
      Win32MemMapView::deleteViews(map);

      nextmap = map->next;

      //map->Release can delete multiple objects (duplicate memory map), so make
      //sure our nextmap pointer remains valid by increasing the refcount
      if(nextmap) nextmap->AddRef();
      map->Release();

      if(nextmap && nextmap->Release() == 0) {
          //oops, nextmap was just deleted and is no longer valid
          //can't continue from here, so let's start again
          dprintf(("oops, nextmap is invalid -> start again (1)"));
          goto startdeleteviews;
      }

      map = nextmap;
  }
startdelete:
  map = memmaps;
  while(map) {
      nextmap = map->next;
      if(map->getProcessId() == processId)
      {
          //delete map can delete multiple objects (duplicate memory map), so make
          //sure our nextmap pointer remains valid by increasing the refcount
          if(nextmap) nextmap->AddRef();
          map->unlink443Locked(); // existing forced ExitProcess deletion only
          delete map;

          if(nextmap && nextmap->Release() == 0) {
              //oops, nextmap was just deleted and is no longer valid
              //can't continue from here, so let's start again
              dprintf(("oops, nextmap is invalid -> start again (2)"));
              goto startdelete;
          }
      }
      map = nextmap;
  }
  DosLeaveCriticalSection(&globalmapcritsect);
  if(g_mmWrite612[0] | g_mmWrite612[1]) OdinEvent348("MMAPFLUSH612", g_mmWrite612[0], g_mmWrite612[1], 0);
}
//******************************************************************************
// Win32MemMapView::markDirtyPages
//
// Mark pages as dirty (changed) in the write page bitmap
//
// Parameters:
//
//   int startpage              - start page
//   int nrpages                - number of pages
//
//
//******************************************************************************
void Win32MemMap::markDirtyPages(int startpage, int nrpages)
{
    if(pWriteBitmap == NULL) return; //can be NULL for non-file mappings

    for(int i=startpage;i<startpage+nrpages;i++) {
        set_bit(i, pWriteBitmap);
    }
}
//******************************************************************************
// Win32MemMapView::clearDirtyPages
//
// Mark pages as clean in the write page bitmap
//
// Parameters:
//
//   int startpage              - start page
//   int nrpages                - number of pages
//
//
//******************************************************************************
void Win32MemMap::clearDirtyPages(int startpage, int nrpages)
{
    if(pWriteBitmap == NULL) return; //can be NULL for non-file mappings

    for(int i=startpage;i<startpage+nrpages;i++) {
        clear_bit(i, pWriteBitmap);
    }
}
//******************************************************************************
//******************************************************************************
