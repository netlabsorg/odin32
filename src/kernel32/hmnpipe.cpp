/* $Id: hmnpipe.cpp,v 1.11 2003-06-02 16:25:18 sandervl Exp $ */
/*
 * Project Odin Software License can be found in LICENSE.TXT
 *
 * Win32 Named Pipes device access class
 *
 * Copyright 2000 Przemyslaw Dobrowolski <dobrawka@asua.org.pl>
 *
 * TODO: OVERLAPPED results!!!!
 *
 * PD: All my work for Odin I dedicate to my deceased mother.
 *
 */
#include <stdio.h>      /* 535: before the Odin headers (dprintf) */
#include <stdio.h>
#include <odin.h>
#include <os2win.h>
#include <misc.h>
#include "HMDevice.h"
#include "HMFile.h"
#include "HMNPipe.h"
#include "odintrace.h"
#include "oslibdos.h"
#include "odintrace.h"
#include <string.h>
#include <stdlib.h>
#include <os2sel.h>

#define DBG_LOCALLOG	DBG_hmnpipe
#include "dbglocal.h"

#undef DEBUG_LOCAL
//#define DEBUG_LOCAL

#ifdef DEBUG_LOCAL
#  define dprintfl(a) dprintf(a)
#else
inline void ignore_dprintf(...){}
#  define dprintfl(a) ignore_dprintf(a)
#endif

/*****************************************************************************
 Register PIPE device class
 *****************************************************************************/
// PIPE421: use the per-handle private field, copied by HMDuplicateHandle.
// Other named pipes (including Mojo) keep the original Odin path.
char OdinSyncPipe421Marker;
// patch 534: Mojo pipes while ODIN_XPROC=1 (two processes talk over them, so
// a read must not block the calling thread)
char OdinMojoPipe534Marker;
extern "C" LPVOID OdinMojoMarker534(void) { return &OdinMojoPipe534Marker; }
static BOOL mojoName534(LPCSTR name)
{
    // 537: Chromium 150 builds \\.\pipe [\LOCAL] \mojo.<pid>...
    static const char prefix[]  = "\\\\.\\PIPE\\mojo.";
    static const char prefix2[] = "\\\\.\\PIPE\\LOCAL\\mojo.";
    static int f = -1;
    if(f < 0) {
        USHORT sel = RestoreOS2FS();
        const char *e = getenv("ODIN_XPROC");
        f = (e && *e == '1');
        SetFS(sel);
    }
    return f && name && (lstrncmpiA(name, prefix, sizeof(prefix)-1) == 0 ||
                         lstrncmpiA(name, prefix2, sizeof(prefix2)-1) == 0);
}
// patch 535: diagnosis of the Mojo pipes (only with ODIN_XPROC=1), Z:\ODINPIPE.LOG
extern "C" ULONG OdinPipeAvail504(DWORD hPipe, ULONG *avail, ULONG *state);
extern "C" void OdinPipeLog535(const char *tag, DWORD hfile, DWORD a, DWORD b, int peek)
{
    static volatile long lines = 0;
    /* 539: only the start of each process, then only what looks like trouble:
     * failed or empty transfers, cancelled reads and closed pipes */
    long n539 = __sync_fetch_and_add(&lines, 1);
    BOOL bad = !strcmp(tag, "CANCEL") || !strcmp(tag, "CLOSE") || !strcmp(tag, "CHILD") ||
               !strcmp(tag, "DISCONNECT") || !strncmp(tag, "WRITE-SHORT", 11) ||
               ((!strcmp(tag, "READ-DONE") || !strcmp(tag, "READ-OUT") || !strcmp(tag, "WRITE-OUT")) && (b || !a));
    if(n539 >= 12 && !bad) return;

    DWORD err = GetLastError();
    ULONG avail = 0, state = 0, rc = 0;
    if(peek) rc = OdinPipeAvail504(hfile, &avail, &state);

    char line[200];
    sprintf(line, "%08X pid %04X tid %08X %s h %u a %08X b %08X peek %d rc %u st %u avail %u\r\n",
              GetTickCount(), GetCurrentProcessId(), GetCurrentThreadId(), tag, hfile, a, b,
              peek, rc, state, avail);
    HANDLE f = INVALID_HANDLE_VALUE;
    for(int i = 0; i < 40 && f == INVALID_HANDLE_VALUE; i++) {
        f = CreateFileA("C:\\VAR\\TEMP\\ODINPIPE.LOG", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
        if(f == INVALID_HANDLE_VALUE) Sleep(3);
    }
    if(f != INVALID_HANDLE_VALUE) {
        DWORD written;
        SetFilePointer(f, 0, NULL, FILE_END);
        WriteFile(f, line, lstrlenA(line), &written, NULL);
        CloseHandle(f);
    }
    SetLastError(err);
}
extern "C" ULONG OdinXpCreate540(const char *winname);          // xpipe540.h
extern "C" ULONG OdinXpClient540(const char *winname);
extern "C" int   OdinXpWait540(ULONG h, ULONG ms);
extern "C" void  OdinXpWake540(ULONG h);
extern "C" void  OdinDirAddPipe540(ULONG value, ULONG hpipe, ULONG flags);   // kobjects.cpp
extern "C" void  OdinDirDel538(ULONG value);
extern "C" void  OdinXprocSweep540(void);
static BOOL f537()
{
    return mojoName534("\\\\.\\PIPE\\mojo.");       //TRUE while ODIN_XPROC=1
}
static BOOL ourPipe534(PHMHANDLEDATA h)
{
    return h->lpHandlerData == &OdinSyncPipe421Marker ||
           h->lpHandlerData == &OdinMojoPipe534Marker;
}
static void markSyncPipe421(PHMHANDLEDATA h, LPCSTR name)
{
    static const char prefix[] = "\\\\.\\PIPE\\chrome.sync.";
    h->lpHandlerData = NULL;
    if(mojoName534(name))
        h->lpHandlerData = &OdinMojoPipe534Marker;
    if(name && lstrncmpiA(name, prefix, sizeof(prefix)-1) == 0) {
        h->lpHandlerData = &OdinSyncPipe421Marker;
        DWORD err = GetLastError();
        OdinTrace("PIPE421-SYNC", NULL, h->hHMHandle, h->dwFlags);
        SetLastError(err);
    }
}

// PIPE504: cancelable overlapped reads on chrome.sync pipes.
// Odin has no overlapped pipe I/O: DosRead blocks and Chromium's CancelableSyncSocket
// never sees its cancel event, so AudioOutputDevice can not be stopped. A read that
// would block is handed to a helper thread per pipe handle; the caller gets
// ERROR_IO_PENDING and completes/cancels through the OVERLAPPED. ODIN_PIPEASYNC=0 disables.
extern "C" BOOL  OdinPipe421IO(DWORD, LPVOID, DWORD, DWORD *, BOOL);
extern "C" ULONG OdinPipeAvail504(DWORD hPipe, ULONG *avail, ULONG *state);
extern "C" BOOL WIN32API OdinIocpComplete(HANDLE hFile, LPOVERLAPPED ov, DWORD bytes, DWORD status);

#define PA_MAX            128
#define PA_BIG534         0x10000
#define PA_STATUS_PENDING 0x00000103
#define PA_STATUS_CANCEL  0xC0000120
#define PA_STATUS_BROKEN  0xC000014B
#define PA_PIPE_CONNECTED 3

struct PipeAsync504 {
    int          used;
    DWORD        key;          //OS/2 handle used for lookup (0 = unlinked)
    DWORD        h;            //OS/2 handle (constant while used)
    HANDLE       hWin32;
    HANDLE       hReq;
    volatile int state;        //0 idle, 1 pending, 2 cancelled (helper still inside DosRead), 3 being completed (540)
    int          closing;
    int          helperCloses;
    LPOVERLAPPED ol;
    LPVOID       user;
    DWORD        size;
    int          mojo;         //534: any size, completion through the IOCP
    BYTE        *big;          //534: read buffer of a Mojo pipe
    DWORD        t0;           //608: start of the request
};
static PipeAsync504 pa504[PA_MAX];
static volatile int paLock504;
static void paEnter504() { for(int i = 0; __sync_lock_test_and_set(&paLock504, 1); i++) Sleep(i < 4 ? 0 : 1); }     // 558
static void paLeave504() { __sync_lock_release(&paLock504); }
static int  paTraceN504;
/* 608, for ODINVIZ.LOG (run589.h): reads given up, taken over by the next read, answers thrown away,
 * reads that had to block because the helper was still busy, answers after more than 22 ms */
volatile ULONG g_pipe608[5] = {0, 0, 0, 0, 0};
static void paTrace504(const char *what, DWORD a, DWORD b)
{
    if(__sync_fetch_and_add(&paTraceN504, 1) < 48)
        OdinTrace(what, NULL, a, b);
}
static BOOL paEnabled504()
{
    static int f = -1;
    if(f < 0) {
        USHORT sel = RestoreOS2FS();
        const char *e = getenv("ODIN_PIPEASYNC");
        f = !(e && *e == '0');
        SetFS(sel);
    }
    return f;
}
static HANDLE paEvent504(LPOVERLAPPED ol)
{
    return (HANDLE)((DWORD)ol->hEvent & ~1);
}
static PipeAsync504 *paFind504(DWORD h)         //caller holds the lock
{
    for(int i = 0; i < PA_MAX; i++)
        if(pa504[i].used && pa504[i].key == h)
            return &pa504[i];
    return NULL;
}

static DWORD WIN32API paThread504(LPVOID arg)
{
    PipeAsync504 *e = (PipeAsync504 *)arg;

    for(;;) {
        WaitForSingleObject(e->hReq, INFINITE);
        paEnter504();
        int st = e->state, cl = e->closing;
        paLeave504();
        if(st != 1) {
            if(cl) break;
            continue;
        }

        BYTE  small534[16];
        BYTE *buf = e->mojo ? e->big : small534;
        DWORD want = e->size;
        if(e->mojo && want > PA_BIG534) want = PA_BIG534;
        DWORD got = 0;
        BOOL  ok = FALSE;
        if(e->mojo) {
            /* 540: take data out of the pipe only for a request that still stands */
            int r = 0;
            while(e->state == 1 && (r = OdinXpWait540(e->h, 250)) == 0)
                OdinXprocSweep540();
            paEnter504();
            if(e->state == 1) {
                if(r > 0) ok = OdinPipe421IO(e->h, buf, want, &got, FALSE);
                e->state = 3;
            }
            paLeave504();
        }
        else
            ok = OdinPipe421IO(e->h, buf, want, &got, FALSE);
        if(e->mojo) OdinPipeLog535("READ-DONE", e->h, got, ok ? 0 : GetLastError(), 0);

        paEnter504();
        LPOVERLAPPED ol = NULL;
        HANDLE       hEv = NULL;
        DWORD        raw = 0;
        if(e->state == 1 || e->state == 3) {
            ol  = e->ol;
            raw = (DWORD)ol->hEvent;
            hEv = paEvent504(ol);
            if(ok && got) {
                if(!e->mojo && GetTickCount() - e->t0 > 22) __sync_fetch_and_add(&g_pipe608[4], 1);
                memcpy(e->user, buf, got);
                ol->InternalHigh = got;
                ol->Internal     = 0;
            }
            else {
                ol->InternalHigh = 0;
                ol->Internal     = PA_STATUS_BROKEN;
            }
        }
        e->state = 0;
        cl = e->closing;
        paLeave504();

        if(ol) {
            paTrace504("PIPE504-DONE", ok, got);
            if(!(raw & 1))
                OdinIocpComplete(e->hWin32, ol, got,
                                 (e->mojo && !(ok && got)) ? ERROR_BROKEN_PIPE : 0);
            if(hEv) SetEvent(hEv);
        }
        else {
            if(!e->mojo && ok && got) __sync_fetch_and_add(&g_pipe608[2], 1);
            paTrace504("PIPE504-DONE-CANCELLED", ok, got);
        }
        if(cl) break;
    }
    if(e->helperCloses)
        OSLibDosClose(e->h);
    CloseHandle(e->hReq);
    if(e->big) free(e->big);
    paEnter504();
    e->used = 0;
    paLeave504();
    return 0;
}

//1 = request is pending now (caller returns FALSE/ERROR_IO_PENDING), 0 = use the old synchronous path
static int paStart504(PHMHANDLEDATA pHMHandleData, LPVOID lpBuffer, DWORD nBytes, LPOVERLAPPED ol)
{
    int mojo = pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker;

    if(!paEnabled504() || !ol || ol->hEvent == INVALID_HANDLE_VALUE || (!mojo && !ol->hEvent))
        return 0;

    DWORD h = pHMHandleData->hHMHandle;
    ULONG avail = 0, st = 0;
    /* Patch 608: Chromium asks the page for the next piece of sound and waits 20 ms for "ready". When
     * that was late the read was cancelled, but the helper is still inside DosRead (it cannot be
     * stopped): it took the late answer and threw it away, and the next read had no time limit any
     * more, because the helper was busy. Let the waiting helper work for the new read instead. */
    if(!mojo) {
        paEnter504();
        PipeAsync504 *r = paFind504(h);
        if(r && r->state == 2 && !r->closing && r->size == nBytes) {
            r->ol   = ol;
            r->user = (LPVOID)lpBuffer;
            r->t0   = GetTickCount();
            ol->Internal     = PA_STATUS_PENDING;
            ol->InternalHigh = 0;
            if(paEvent504(ol)) ResetEvent(paEvent504(ol));
            r->state = 1;
            HANDLE hReq608 = r->hReq;
            SetEvent(hReq608);                  /* it may not have started to read at all */
            paLeave504();
            __sync_fetch_and_add(&g_pipe608[1], 1);
            SetLastError(ERROR_IO_PENDING);
            return 1;
        }
        paLeave504();
    }
    if(OdinPipeAvail504(h, &avail, &st) != 0 || avail != 0 || st != PA_PIPE_CONNECTED)
        return 0;                               //data (or an error/close) is there: DosRead returns at once

    paEnter504();
    PipeAsync504 *e = paFind504(h);
    /* 540: a cancelled read is about to leave the helper - wait for it */
    for(int i = 0; mojo && e && e->state != 0 && !e->closing && i < 1000; i++) {
        paLeave504();
        Sleep(1);
        paEnter504();
        e = paFind504(h);
    }
    if(e && (e->state != 0 || e->closing)) {
        if(!mojo) __sync_fetch_and_add(&g_pipe608[3], 1);
        paLeave504();
        return 0;
    }
    if(!e) {
        for(int i = 0; i < PA_MAX; i++)
            if(!pa504[i].used) { e = &pa504[i]; break; }
        if(!e) {
            paLeave504();
            return 0;
        }
        memset(e, 0, sizeof(*e));
        e->used = 1;
        e->key  = h;
        e->h    = h;
        e->hWin32 = pHMHandleData->hWin32Handle;
        e->mojo = mojo;
        if(mojo) {
            e->big = (BYTE *)malloc(PA_BIG534);
            if(!e->big) {
                e->used = 0;
                paLeave504();
                return 0;
            }
        }
        e->hReq = CreateEventA(NULL, FALSE, FALSE, NULL);
        DWORD tid = 0;
        HANDLE ht = e->hReq ? CreateThread(NULL, 0x8000, paThread504, e, 0, &tid) : NULL;
        if(!ht) {
            if(e->hReq) CloseHandle(e->hReq);
            if(e->big) free(e->big);
            e->used = 0;
            paLeave504();
            return 0;
        }
        /* 608: it passes on the signals of Chromium's sound threads, so it gets their priority */
        if(!mojo) SetThreadPriority(ht, THREAD_PRIORITY_TIME_CRITICAL);
        CloseHandle(ht);
        paTrace504("PIPE504-HELPER", h, tid);
    }
    e->ol   = ol;
    e->user = (LPVOID)lpBuffer;
    e->size = nBytes;
    e->t0   = GetTickCount();
    ol->Internal     = PA_STATUS_PENDING;
    ol->InternalHigh = 0;
    if(paEvent504(ol)) ResetEvent(paEvent504(ol));
    e->state = 1;
    paLeave504();
    paTrace504("PIPE504-PENDING", h, nBytes);
    if(mojo) OdinPipeLog535("READ-PEND", h, nBytes, 0, 0);
    SetEvent(e->hReq);
    SetLastError(ERROR_IO_PENDING);
    return 1;
}

/* Patch 608: called for every short wait for two objects (kobjects.cpp). If the first one is the
 * event of a pending read on a sound pipe, wait longer: the sound output still has 85 ms in its
 * queue, but Chromium gives up after about 20 ms and plays 43 ms of silence instead.
 * ODIN_AUDIOWAIT=<ms>, 0 = off, default 75. */
extern "C" DWORD OdinAudioWait608(HANDLE hEvent, DWORD ms)
{
    static int most = -1;
    if(most < 0) {
        USHORT sel = RestoreOS2FS();
        const char *e = getenv("ODIN_AUDIOWAIT");
        int v = e ? atoi(e) : 75;
        most = v < 0 || v > 500 ? 75 : v;
        SetFS(sel);
    }
    if((int)ms >= most || !hEvent) return ms;
    paEnter504();
    for(int i = 0; i < PA_MAX; i++)
        if(pa504[i].used && !pa504[i].mojo && pa504[i].state == 1 && paEvent504(pa504[i].ol) == hEvent) { ms = most; break; }
    paLeave504();
    return ms;
}

BOOL HMDeviceNamedPipeClass::CancelIo(PHMHANDLEDATA pHMHandleData)
{
    if(!ourPipe534(pHMHandleData) || !paEnabled504())
        return HMDeviceFileClass::CancelIo(pHMHandleData);

    HANDLE hEv = NULL;
    LPOVERLAPPED post537 = NULL;
    paEnter504();
    PipeAsync504 *e = paFind504(pHMHandleData->hHMHandle);
    if(e && e->state == 1) {
        LPOVERLAPPED ol = e->ol;
        if(e->mojo && !((DWORD)ol->hEvent & 1)) post537 = ol;
        hEv = paEvent504(ol);
        ol->InternalHigh = 0;
        ol->Internal     = PA_STATUS_CANCEL;
        e->state = 2;
    }
    paLeave504();
    if(hEv) {
        if(!post537) __sync_fetch_and_add(&g_pipe608[0], 1);
        paTrace504("PIPE504-CANCEL", pHMHandleData->hHMHandle, 0);
        SetEvent(hEv);
    }
    if(post537) {
        OdinXpWake540(pHMHandleData->hHMHandle);
        OdinPipeLog535("CANCEL", pHMHandleData->hHMHandle, 0, 0, 0);
        OdinIocpComplete(pHMHandleData->hWin32Handle, post537, 0, ERROR_OPERATION_ABORTED);
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

HMDeviceNamedPipeClass::HMDeviceNamedPipeClass(LPCSTR lpDeviceName) : HMDeviceFileClass(lpDeviceName)
{
    HMDeviceRegisterEx("\\\\.\\PIPE", this, NULL);
}
/*****************************************************************************
 * Name      : HMDeviceNamedPipeClass::FindDevice
 * Purpose   : Checks if lpDeviceName belongs to this device class
 * Parameters: LPCSTR lpClassDevName
 *             LPCSTR lpDeviceName
 *             int namelength
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL HMDeviceNamedPipeClass::FindDevice(LPCSTR lpClassDevName, LPCSTR lpDeviceName, int namelength)
{
    if(lstrncmpiA("\\\\.\\PIPE\\", lpDeviceName, 9) == 0) {
        return TRUE;
    }
    return FALSE;
}
//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::PeekNamedPipe(PHMHANDLEDATA pHMHandleData,
                                      LPVOID lpvBuffer,
                                      DWORD   cbBuffer,
                                      LPDWORD lpcbRead,
                                      LPDWORD lpcbAvail,
                                      LPDWORD lpcbMessage)
{
  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::PeekNamedPipe %s(%08x)\n",
           lpHMDeviceName, pHMHandleData));

  return OSLibDosPeekNamedPipe(pHMHandleData->hHMHandle,
                            lpvBuffer,
                            cbBuffer,
                            lpcbRead,
                            lpcbAvail,
                            lpcbMessage);
}

//******************************************************************************
//******************************************************************************
DWORD HMDeviceNamedPipeClass::CreateNamedPipe(PHMHANDLEDATA pHMHandleData,
                                         LPCTSTR lpName, 
                                         DWORD  dwOpenMode, 
                                         DWORD  dwPipeMode,
                                         DWORD  nMaxInstances, 
                                         DWORD  nOutBufferSize,
                                         DWORD  nInBufferSize,  
                                         DWORD  nDefaultTimeOut,
                                         LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{ 
  pHMHandleData->dwInternalType = HMTYPE_PIPE;
  pHMHandleData->lpHandlerData  = (LPVOID)strdup((const char *)lpName);   //kept for GetFileInformationByHandleEx(FileNameInfo) and handle inheritance

  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::CreateNamedPipe %s\n",
           lpName));


  if(mojoName534(lpName)) {
      /* 540: in shared memory */
      ULONG h540 = OdinXpCreate540(lpName);
      pHMHandleData->hHMHandle = h540 ? h540 : (HANDLE)-1;
      pHMHandleData->dwAccess  = GENERIC_READ | GENERIC_WRITE;
  }
  else
  pHMHandleData->hHMHandle = OSLibDosCreateNamedPipe( lpName,
                                                  dwOpenMode,
                                                  dwPipeMode, 
                                                  nMaxInstances,
                                                  nOutBufferSize,
                                                  nInBufferSize,
                                                  nDefaultTimeOut,
                                                  lpSecurityAttributes );


  if(pHMHandleData->hHMHandle != (HANDLE)-1)
      markSyncPipe421(pHMHandleData, lpName);
  if(pHMHandleData->hHMHandle != (HANDLE)-1 && mojoName534(lpName)) {
      /* 537: ReadFile looks here to decide about asynchronous reads */
      pHMHandleData->dwFlags |= dwOpenMode & FILE_FLAG_OVERLAPPED;
      OdinDirAddPipe540(pHMHandleData->hWin32Handle, pHMHandleData->hHMHandle, pHMHandleData->dwFlags);
      OdinPipeLog535("CREATE", pHMHandleData->hHMHandle, dwOpenMode, dwPipeMode, 1);
  }
  else if(f537() && lpName) {
      static volatile long n537 = 0;
      if(__sync_fetch_and_add(&n537, 1) < 40) {
          char tag[64];
          lstrcpynA(tag, lpName, sizeof(tag));
          OdinPipeLog535(tag, pHMHandleData->hHMHandle, dwOpenMode, dwPipeMode, 0);
      }
  }
  return (pHMHandleData->hHMHandle);
}
/*****************************************************************************
 * Name      : DWORD HMDeviceNamedPipeClass::CreateFile
 * Purpose   : this is called from the handle manager if a CreateFile() is
 *             performed on a handle
 * Parameters: LPCSTR        lpFileName            name of the file / device
 *             PHMHANDLEDATA pHMHandleData         data of the NEW handle
 *             PVOID         lpSecurityAttributes  ignored
 *             PHMHANDLEDATA pHMHandleDataTemplate data of the template handle
 * Variables :
 * Result    :
 * Remark    : 
 * Status    : NO_ERROR - API succeeded
 *             other    - what is to be set in SetLastError
 *
 * Author    : SvL
 *****************************************************************************/

DWORD HMDeviceNamedPipeClass::CreateFile (LPCSTR        lpFileName,
                                          PHMHANDLEDATA pHMHandleData,
                                          PVOID         lpSecurityAttributes,
                                          PHMHANDLEDATA pHMHandleDataTemplate)
{
   if(mojoName534(lpFileName)) {
       ULONG h540 = OdinXpClient540(lpFileName);
       pHMHandleData->hHMHandle = h540 ? h540 : (HANDLE)-1;
       if(h540) {
           pHMHandleData->dwInternalType = HMTYPE_PIPE;
           OdinDirAddPipe540(pHMHandleData->hWin32Handle, h540, pHMHandleData->dwFlags);
       }
   }
   else
   pHMHandleData->hHMHandle = OSLibDosOpenPipe(lpFileName, 
                                               pHMHandleData->dwAccess,
                                               pHMHandleData->dwShare,
                                               (LPSECURITY_ATTRIBUTES)lpSecurityAttributes,
                                               pHMHandleData->dwCreation,
                                               pHMHandleData->dwFlags);
   if(pHMHandleData->hHMHandle == -1) {
      return GetLastError();
   }
   markSyncPipe421(pHMHandleData, lpFileName);
   if(pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker)
       OdinPipeLog535("OPEN", pHMHandleData->hHMHandle, pHMHandleData->dwFlags, pHMHandleData->dwAccess, 1);
   return ERROR_SUCCESS;
}

/*****************************************************************************
 * Name      : DWORD HMDeviceFileClass::GetFileType
 * Purpose   : determine the handle type
 * Parameters: PHMHANDLEDATA pHMHandleData
 * Variables :
 * Result    : API returncode
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/

DWORD HMDeviceNamedPipeClass::GetFileType(PHMHANDLEDATA pHMHandleData)
{
  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::GetFileType %s(%08x)\n",
           lpHMDeviceName,
           pHMHandleData));

  return FILE_TYPE_PIPE;
}

/*****************************************************************************
 * Name      : DWORD HMDeviceNamedPipeClass::CloseHandle
 * Purpose   : close the handle
 * Parameters: PHMHANDLEDATA pHMHandleData
 * Variables :
 * Result    : API returncode
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/

BOOL HMDeviceNamedPipeClass::CloseHandle(PHMHANDLEDATA pHMHandleData)
{
  OdinTrace("CLOSENP", NULL, (DWORD)pHMHandleData->hWin32Handle, 0);
  BOOL dwFlags = 0;

  dprintf(("KERNEL32: HMDeviceNamedPipeClass::CloseHandle(%08x)", pHMHandleData->hHMHandle));

  if(pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker) {
    DWORD info = 0;
    GetHandleInformation(pHMHandleData->hWin32Handle, &info);
    OdinPipeLog535("CLOSE", pHMHandleData->hHMHandle, info, (DWORD)pHMHandleData->hWin32Handle, 1);
    OdinDirDel538(pHMHandleData->hWin32Handle);
  }
  if(ourPipe534(pHMHandleData)) {
    HANDLE hReq = NULL;
    BOOL   busy = FALSE;
    paEnter504();
    PipeAsync504 *e = paFind504(pHMHandleData->hHMHandle);
    if(e) {
      e->closing = 1;
      e->key     = 0;                       //unlinked: a reused handle number gets a new entry
      /* 540: closing a Mojo pipe ends the helper's wait, nothing to leave to it */
      busy = (e->state != 0) && !e->mojo;
      e->helperCloses = busy;
      hReq = e->hReq;
    }
    paLeave504();
    if(e) {
      paTrace504("PIPE504-CLOSE", pHMHandleData->hHMHandle, busy);
      SetEvent(hReq);
      if(busy)
        return TRUE;                          //the helper is still inside DosRead and closes the handle itself
    }
  }

  GetHandleInformation(pHMHandleData->hWin32Handle, &dwFlags);
  //Only disconnect if this handle can't be inherited. A child proces can
  //still be using it
  if(!(dwFlags & HANDLE_FLAG_INHERIT) &&
     pHMHandleData->lpHandlerData != &OdinMojoPipe534Marker) {
  OSLibDosDisconnectNamedPipe(pHMHandleData->hHMHandle);
  }
  return OSLibDosClose(pHMHandleData->hHMHandle);
}
//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::ConnectNamedPipe( PHMHANDLEDATA pHMHandleData, 
                                               LPOVERLAPPED lpOverlapped)
{
  OdinPipeLog535("CONNECT", pHMHandleData->hHMHandle, 0, 0, 1);
  OdinTrace("CONNECTNP", NULL, (DWORD)pHMHandleData->hWin32Handle, lpOverlapped ? 1 : 0);
  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::ConnectNamedPipe %s(%08x) [%08x]\n",
           lpHMDeviceName, pHMHandleData,lpOverlapped));

  return OSLibDosConnectNamedPipe(pHMHandleData->hHMHandle,lpOverlapped);
}

//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::DisconnectNamedPipe(PHMHANDLEDATA pHMHandleData)
{
  OdinPipeLog535("DISCONNECT", pHMHandleData->hHMHandle, 0, 0, 1);
  OdinTrace("DISCONNECTNP", NULL, (DWORD)pHMHandleData->hWin32Handle, 0);
  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::DisconnectNamedPipe %s(%08x)\n",
           lpHMDeviceName, pHMHandleData));
  
  return OSLibDosDisconnectNamedPipe(pHMHandleData->hHMHandle);
}

//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::GetNamedPipeHandleState(PHMHANDLEDATA pHMHandleData,
                                                LPDWORD lpState,
                                                LPDWORD lpCurInstances,
                                                LPDWORD lpMaxCollectionCount,
                                                LPDWORD lpCollectDataTimeout,
                                                LPTSTR  lpUserName,
                                                DWORD   nMaxUserNameSize)
{
  dprintf(("KERNEL32: HMDeviceNamedPipeClass::GetNamedPipeHandleStateA (%s) (%08xh,%08xh,%08xh,%08xh,%08xh,%08xh) NIY\n",
           lpHMDeviceName,
           lpState,
           lpCurInstances,
           lpMaxCollectionCount,
           lpCollectDataTimeout,
           lpUserName,
           nMaxUserNameSize));

  return (FALSE);
}

//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::GetNamedPipeInfo(PHMHANDLEDATA pHMHandleData,
                                LPDWORD lpFlags,
                                LPDWORD lpOutBufferSize,
                                LPDWORD lpInBufferSize,
                                LPDWORD lpMaxInstances)
{

  dprintf(("KERNEL32: HMDeviceNamedPipeClass::GetNamedPipeInfo (%s) (%08xh,%08xh,%08xh,%08xh) NIY\n",
           lpHMDeviceName,
           lpFlags,
           lpOutBufferSize,
           lpInBufferSize,
           lpMaxInstances));

  return (FALSE);
}
//******************************************************************************
//******************************************************************************
DWORD HMDeviceNamedPipeClass::TransactNamedPipe(PHMHANDLEDATA pHMHandleData,
                                           LPVOID        lpvWriteBuf,
                                           DWORD         cbWriteBuf,
                                           LPVOID        lpvReadBuf,
                                           DWORD         cbReadBuf,
                                           LPDWORD       lpcbRead,
                                           LPOVERLAPPED  lpo)
{
  OdinTrace("TRANSACT", NULL, cbWriteBuf, cbReadBuf);

  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::TransactNamedPipe %s(%08x) - [%08x,%08x,%08x,%08x,%08x,%08x]\n",
            lpHMDeviceName, pHMHandleData,lpvWriteBuf,cbWriteBuf,lpvReadBuf,cbReadBuf,lpcbRead,lpo));

  return(OSLibDosTransactNamedPipe( pHMHandleData->hHMHandle,
                                    lpvWriteBuf,
                                    cbWriteBuf,
                                    lpvReadBuf,
                                    cbReadBuf,
                                    lpcbRead,
                                    lpo));
}
//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::SetNamedPipeHandleState(PHMHANDLEDATA pHMHandleData,
                                                LPDWORD lpdwMode,
                                                LPDWORD lpcbMaxCollect,
                                                LPDWORD lpdwCollectDataTimeout)
{
  BOOL ret;

  dprintf(("KERNEL32: HMDeviceNamedPipeClass::SetNamedPipeInfo (%s) (%08xh,%08xh,%08xh)",
           lpdwMode,lpcbMaxCollect,lpdwCollectDataTimeout));

  if(lpdwMode) {
     ret = OSLibSetNamedPipeState(pHMHandleData->hHMHandle, *lpdwMode);
  }
  if(lpcbMaxCollect || lpdwCollectDataTimeout) {
     dprintf(("WARNING: Not supported -> lpcbMaxCollect & lpdwCollectDataTimeout"));
  }
  return ret;
}
//******************************************************************************
//******************************************************************************
BOOL HMDeviceNamedPipeClass::GetOverlappedResult(PHMHANDLEDATA pHMHandleData,
                                                 LPOVERLAPPED  arg2,
                                                 LPDWORD       arg3,
                                                 BOOL          arg4)
{
   if(!ourPipe534(pHMHandleData) || !paEnabled504() || !arg2)
       return (FALSE);

   for(;;) {
       DWORD st = (DWORD)*(volatile ULONG *)&arg2->Internal;
       if(st == PA_STATUS_PENDING) {
           if(!arg4) {
               SetLastError(ERROR_IO_INCOMPLETE);
               return FALSE;
           }
           if(paEvent504(arg2))
               WaitForSingleObject(paEvent504(arg2), 20);
           else
               Sleep(2);                 /* 534: Mojo waits through the IOCP */
           continue;
       }
       if(st == 0) {
           if(arg3) *arg3 = arg2->InternalHigh;
           SetLastError(ERROR_SUCCESS);
           return TRUE;
       }
       if(arg3) *arg3 = 0;
       SetLastError(st == PA_STATUS_CANCEL ? ERROR_OPERATION_ABORTED :
                    st == 0xC0000011       ? ERROR_HANDLE_EOF : ERROR_BROKEN_PIPE);
       return FALSE;
   }
}
/*****************************************************************************
 * Name      : BOOL HMDeviceNamedPipeClass::ReadFile
 * Purpose   : read data from handle / device
 * Parameters: PHMHANDLEDATA pHMHandleData,
 *             LPCVOID       lpBuffer,
 *             DWORD         nNumberOfBytesToRead,
 *             LPDWORD       lpNumberOfBytesRead,
 *             LPOVERLAPPED  lpOverlapped
 * Variables :
 * Result    : Boolean
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/

BOOL HMDeviceNamedPipeClass::ReadFile(PHMHANDLEDATA pHMHandleData,
                                      LPCVOID       lpBuffer,
                                      DWORD         nNumberOfBytesToRead,
                                      LPDWORD       lpNumberOfBytesRead,
                                      LPOVERLAPPED  lpOverlapped,
                                      LPOVERLAPPED_COMPLETION_ROUTINE  lpCompletionRoutine)
{
  DWORD        bytesread;
  BOOL         bRC;

  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::ReadFile %s(%08x,%08x,%08x,%08x,%08x) - stub?\n",
           lpHMDeviceName,
           pHMHandleData,
           lpBuffer,
           nNumberOfBytesToRead,
           lpNumberOfBytesRead,
           lpOverlapped));

  //This pointer can to be NULL
  if(lpNumberOfBytesRead)
    *lpNumberOfBytesRead = 0;
  else
    lpNumberOfBytesRead = &bytesread;

  if((pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) && !lpOverlapped) {
    dprintf(("FILE_FLAG_OVERLAPPED flag set, but lpOverlapped NULL!!"));
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if(!(pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) && lpOverlapped) {
    dprintf(("Warning: lpOverlapped != NULL & !FILE_FLAG_OVERLAPPED; sync operation"));
  }
  if(lpCompletionRoutine) {
      dprintf(("!WARNING!: lpCompletionRoutine not supported -> fall back to sync IO"));
  }

  if(pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) {
    dprintf(("ERROR: Overlapped IO not yet implememented!!"));
  }

  if(lpOverlapped && !lpCompletionRoutine && (pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) &&
     nNumberOfBytesToRead > 0 &&
     (pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker ||
      (pHMHandleData->lpHandlerData == &OdinSyncPipe421Marker && nNumberOfBytesToRead <= 16)))
  {
    if(paStart504(pHMHandleData, lpBuffer, nNumberOfBytesToRead, lpOverlapped))
      return FALSE;                          //ERROR_IO_PENDING
  }

  const BOOL log535 = (pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker);
  if(log535) OdinPipeLog535("READ-IN", pHMHandleData->hHMHandle, nNumberOfBytesToRead, lpOverlapped != NULL, 1);
  bRC = HMDeviceFileClass::ReadFile(pHMHandleData,
                                    lpBuffer,
                                    nNumberOfBytesToRead,
                                    lpNumberOfBytesRead,
                                    lpOverlapped, lpCompletionRoutine);
  if(log535) OdinPipeLog535("READ-OUT", pHMHandleData->hHMHandle, *lpNumberOfBytesRead, bRC ? 0 : GetLastError(), 0);

  dprintf(("KERNEL32: HMDeviceNamedPipeClass::ReadFile returned %08xh; bytes read %d",
           bRC, *lpNumberOfBytesRead));

  return bRC;
}


/*****************************************************************************
 * Name      : BOOL HMDeviceNamedPipeClass::WriteFile
 * Purpose   : write data to handle / device
 * Parameters: PHMHANDLEDATA pHMHandleData,
 *             LPCVOID       lpBuffer,
 *             DWORD         nNumberOfBytesToWrite,
 *             LPDWORD       lpNumberOfBytesWritten,
 *             LPOVERLAPPED  lpOverlapped
 * Variables :
 * Result    : Boolean
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/

BOOL HMDeviceNamedPipeClass::WriteFile(PHMHANDLEDATA pHMHandleData,
                                       LPCVOID       lpBuffer,
                                       DWORD         nNumberOfBytesToWrite,
                                       LPDWORD       lpNumberOfBytesWritten,
                                       LPOVERLAPPED  lpOverlapped,
                                       LPOVERLAPPED_COMPLETION_ROUTINE  lpCompletionRoutine)
{
  DWORD        byteswritten;
  BOOL         bRC;

  dprintfl(("KERNEL32: HMDeviceNamedPipeClass::WriteFile %s(%08x,%08x,%08x,%08x,%08x) - stub?\n",
           lpHMDeviceName,
           pHMHandleData,
           lpBuffer,
           nNumberOfBytesToWrite,
           lpNumberOfBytesWritten,
           lpOverlapped));

  //This pointer can to be NULL
  if(lpNumberOfBytesWritten)
    *lpNumberOfBytesWritten = 0;
  else
    lpNumberOfBytesWritten = &byteswritten;

  if((pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) && !lpOverlapped) {
    dprintf(("FILE_FLAG_OVERLAPPED flag set, but lpOverlapped NULL!!"));
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if(!(pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) && lpOverlapped) {
    dprintf(("Warning: lpOverlapped != NULL & !FILE_FLAG_OVERLAPPED; sync operation"));
  }

  if(pHMHandleData->dwFlags & FILE_FLAG_OVERLAPPED) {
    dprintf(("ERROR: Overlapped IO not yet implememented!!"));
  }
  const BOOL log535 = (pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker);
  if(log535) OdinPipeLog535("WRITE-IN", pHMHandleData->hHMHandle, nNumberOfBytesToWrite, lpOverlapped != NULL, 0);
  bRC = HMDeviceFileClass::WriteFile(pHMHandleData,
                                     lpBuffer,
                                     nNumberOfBytesToWrite,
                                     lpNumberOfBytesWritten,
                                     lpOverlapped, lpCompletionRoutine);
  if(log535 && bRC && *lpNumberOfBytesWritten < nNumberOfBytesToWrite)
      OdinPipeLog535("WRITE-SHORT", pHMHandleData->hHMHandle, nNumberOfBytesToWrite, *lpNumberOfBytesWritten, 1);
  if(log535) OdinPipeLog535("WRITE-OUT", pHMHandleData->hHMHandle, *lpNumberOfBytesWritten, bRC ? 0 : GetLastError(), 0);

  dprintf(("KERNEL32: HMDeviceNamedPipeClass::WriteFile returned %08xh; bytes written %d",
           bRC, *lpNumberOfBytesWritten));

  return bRC;
}
/*****************************************************************************
 * Name      : HMDeviceNamedPipeClass::DuplicateHandle
 * Purpose   :
 * Parameters:
 *             various parameters as required
 * Variables :
 * Result    :
 * Remark    : DUPLICATE_CLOSE_SOURCE flag handled in HMDuplicateHandle
 *
 * Status    : partially implemented
 *
 * Author    : SvL
 *****************************************************************************/
BOOL HMDeviceNamedPipeClass::DuplicateHandle(HANDLE srchandle, PHMHANDLEDATA pHMHandleData, HANDLE  srcprocess,
                                             PHMHANDLEDATA pHMSrcHandle,
                                             HANDLE  destprocess,
                                             DWORD   fdwAccess,
                                             BOOL    fInherit,
                                             DWORD   fdwOptions,
                                             DWORD   fdwOdinOptions)
{
    DWORD rc;

    dprintf(("KERNEL32:HMDeviceNamedPipeClass::DuplicateHandle (%08x,%08x,%08x,%08x)",
              pHMHandleData, srcprocess, pHMSrcHandle->hHMHandle, destprocess));

    if(destprocess != srcprocess)
    {
       //TODO:!!!!
       dprintf(("ERROR: DuplicateHandle; different processes not yet supported!!"));
       return FALSE;
    }

    if(!(fdwOptions & DUPLICATE_SAME_ACCESS) && fdwAccess != pHMSrcHandle->dwAccess) {
         dprintf(("WARNING: DuplicateHandle; app wants different access permission; Not supported!! (%x, %x)", fdwAccess, pHMSrcHandle->dwAccess));
    }

    pHMHandleData->hHMHandle = 0;
    rc = OSLibDosDupHandle(pHMSrcHandle->hHMHandle, &pHMHandleData->hHMHandle);
    if (rc)
    {
         dprintf(("ERROR: DuplicateHandle: OSLibDosDupHandle(%x) failed = %u",
                  pHMSrcHandle->hHMHandle, rc));
         SetLastError(rc);
         return FALSE;   // ERROR
    }
    else {
         SetHandleInformation(pHMHandleData, HANDLE_FLAG_INHERIT, (fInherit) ? HANDLE_FLAG_INHERIT : 0);
         if(pHMHandleData->lpHandlerData == &OdinMojoPipe534Marker)
             OdinDirAddPipe540(pHMHandleData->hWin32Handle, pHMHandleData->hHMHandle, pHMHandleData->dwFlags);

         SetLastError(ERROR_SUCCESS);
         return TRUE;    // OK
    }
}
//******************************************************************************
//******************************************************************************
