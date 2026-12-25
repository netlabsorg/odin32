/* $Id: kobjects.cpp,v 1.16 2003-02-04 11:29:01 sandervl Exp $ */

/*
 * Project Odin Software License can be found in LICENSE.TXT
 * Win32 compatibility file functions for OS/2
 * Copyright 1998 Sander van Leeuven
 * Copyright 1998 Patrick Haller
 * Copyright 1998 Peter Fitzsimmons
 * Copyright 1998 Knut St. Osmundsen
 */


/*****************************************************************************
 * Includes                                                                  *
 *****************************************************************************/

#include <stdlib.h>
#include <stdio.h>       /* patch 531: before misc.h (dprintf) */
#include <string.h>
#include <odin.h>
#include <odinwrap.h>
#include <os2sel.h>

#include <os2win.h>
#include <misc.h>
#include "odintrace.h"
#include <unicode.h>
#include <handlemanager.h>
#include "hmhandle.h"      /* patch 531 */
#include <wprocess.h>
#include "oslibmisc.h"

#define DBG_LOCALLOG	DBG_kobjects
#include "dbglocal.h"
#include "odintrace.h"
#include "stall516.h"
extern "C" DWORD OdinOpenProcessPid(HANDLE h);       // process.cpp
extern "C" DWORD OdinChildProcessPid(HANDLE h);
extern "C" void OdinNoteChildProcess(HANDLE h, DWORD pid);


ODINDEBUGCHANNEL(KERNEL32-KOBJECTS)


/*****************************************************************************
 * Defines                                                                   *
 *****************************************************************************/

                /* this define enables certain less important debug messages */
//#define DEBUG_LOCAL 1







/*****************************************************************************
 * Name      : BOOL CreateMutexW
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in CreateMutexW
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API CreateMutexW(LPSECURITY_ATTRIBUTES arg1, BOOL arg2,
                             LPCWSTR arg3)
{
  HANDLE rc;
  char  *astring;

  if (arg3 != NULL) // support for unnamed mutexes
    astring = UnicodeToAsciiString((LPWSTR)arg3);
  else
    astring = NULL;

  rc = CreateMutexA(arg1,
                     arg2,
                     astring);

  if (astring != NULL)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      : BOOL WaitForSingleObject
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in WaitForSingleObject
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

extern "C" unsigned long OdinTask453Enabled(void);
extern "C" unsigned long OdinFlow453Begin(unsigned long,unsigned long,unsigned long,unsigned long,unsigned long);
extern "C" void OdinFlow453End(unsigned long,unsigned long);
static ULONG begin453(ULONG kind, ULONG obj, ULONG ms, ULONG caller)
{
    if(!ms || !OdinTask453Enabled()) return 0;
    DWORD e=GetLastError();
    TEB *teb=GetThreadTEB();
    ULONG token=teb?OdinFlow453Begin(kind,obj,ms,caller,teb->o.odin.threadId):0;
    SetLastError(e);
    return token;
}
extern "C" unsigned long long OdinUI331Begin(void);
extern "C" void OdinUI331End(unsigned long long start, unsigned long kind,
                              unsigned long requested);
extern "C" int OdinGUI25Enabled(void);
extern "C" ULONG OdinKey334WaitBegin(void);
extern "C" void OdinKey334WaitEnd(ULONG, unsigned long long);
extern "C" unsigned long OdinWait332Begin(unsigned long long, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG);
extern "C" int OdinWait333Target(void);
extern "C" void OdinWait332End(ULONG, ULONG);
extern "C" unsigned WIN32API HMQueryObjectType(HANDLE);
static ULONG wait333Type(HANDLE h) { DWORD e = GetLastError(); ULONG t = HMQueryObjectType(h); SetLastError(e); return t; }
static DWORD WaitForSingleObject331Inner(HANDLE hObject, DWORD timeout);
extern "C" void OdinCurWaitSet(ULONG kind, ULONG h, ULONG cnt, ULONG timeout, ULONG ra, const void *hs);
extern "C" void OdinCurWaitClear(void);
extern "C" ULONG OdinHandleType499(ULONG h) { return wait333Type((HANDLE)h); }
extern "C" ULONG OdinWait442Target(void);
extern "C" ULONG OdinWait442Enter(ULONG tid,ULONG handle,ULONG type,ULONG requested,ULONG pm);
extern "C" ULONG OdinWait442Mode(void);
extern "C" void OdinWait442Phase(ULONG tid,ULONG phase,ULONG slice);
extern "C" void OdinWait442StepEnd(ULONG tid,ULONG result);
extern "C" void OdinWait442Leave(ULONG tid,ULONG result);
/* 442: event/semaphore, wait-any of exactly one handle. Never consume a
 * successful wait twice, invent a signal, reset an event or release a
 * semaphore. Keep the existing short-wait path and the PM sent-message
 * policy. A 32 ms maximum wait bounds the time before rechecking the object
 * without busy polling. Use the actual wall-clock deadline, including PM
 * dispatch; don't count nominal slices as elapsed time. */
static DWORD Wait442Sliced(HANDLE hObject,DWORD timeout,TEB *teb,
                           BOOL pm,ULONG token,ULONG mode)
{
    const DWORD maximum=32;
    DWORD remaining=timeout, previous=GetTickCount();
    for(;;) {
        DWORD slice=remaining>maximum?maximum:remaining;
        OdinWait442Phase(token,mode==1?1:4,slice);
        DWORD ret=mode==1 ? HMWaitForMultipleObjects(1,&hObject,FALSE,slice)
                          : HMWaitForSingleObject(hObject,slice);
        DWORD err=GetLastError();
        OdinWait442StepEnd(token,ret);
        if(ret!=WAIT_TIMEOUT) { SetLastError(err); return ret; }
        DWORD now=GetTickCount(), elapsed=now-previous;
        BOOL progressed=elapsed!=0;
        previous=now;
        if(timeout!=INFINITE) {
            if(elapsed>=remaining) { SetLastError(err); return WAIT_TIMEOUT; }
            remaining-=elapsed;
        }
        /* The native wait timed out before the API deadline. Check the same
         * object once using the legacy zero-time path. If it is available,
         * this is the one real consuming wait, so return immediately. */
        OdinWait442Phase(token,2,0);
        ret=HMWaitForSingleObject(hObject,0);
        err=GetLastError();
        OdinWait442StepEnd(token,ret);
        if(ret!=WAIT_TIMEOUT) { SetLastError(err); return ret; }
        if(pm) {
            OdinWait442Phase(token,3,0);
            unsigned long long sentStart=OdinUI331Begin();
            int sent=OSLibWinDispatchSentMessagesIfAny(teb->o.odin.hab);
            if(sentStart) OdinUI331End(sentStart,sent?20:21,0);
            OdinWait442StepEnd(token,sent?1:0);
        }
        now=GetTickCount(); elapsed=now-previous; previous=now;
        progressed=progressed || elapsed!=0;
        if(timeout!=INFINITE) {
            if(elapsed>=remaining) { SetLastError(err); return WAIT_TIMEOUT; }
            remaining-=elapsed;
        }
        /* Guard against a prematurely returning native wait and a coarse
         * or stalled tick counter. This is not a new polling spin loop. */
        if(!progressed) {
            OdinWait442Phase(token,6,1);
            Sleep(1);
            OdinWait442StepEnd(token,0);
            now=GetTickCount(); elapsed=now-previous; previous=now;
            if(timeout!=INFINITE) {
                if(elapsed>=remaining) { SetLastError(err); return WAIT_TIMEOUT; }
                remaining-=elapsed;
            }
        }
    }
}
static DWORD WaitForSingleObject442Inner(HANDLE hObject,DWORD timeout)
{
    if(timeout<=12) return WaitForSingleObject331Inner(hObject,timeout);
    ULONG tid=OdinWait442Target();
    if(!tid) return WaitForSingleObject331Inner(hObject,timeout);
    ULONG type=wait333Type(hObject);
    // HMTYPE_EVENTSEM=7, HMTYPE_SEMAPHORE=9. No mutex, process, thread or pipe.
    if(type!=7 && type!=9) return WaitForSingleObject331Inner(hObject,timeout);
    TEB *teb=GetThreadTEB();
    BOOL pm=teb && teb->o.odin.hab && teb->o.odin.hmq && timeout>50;
    ULONG token=OdinWait442Enter(tid,(ULONG)hObject,type,timeout,pm?1:0);
    if(!token) return WaitForSingleObject331Inner(hObject,timeout);
    ULONG mode=OdinWait442Mode();
    DWORD ret;
    if(mode) ret=Wait442Sliced(hObject,timeout,teb,pm,token,mode);
    else {
        OdinWait442Phase(token,5,timeout);
        ret=WaitForSingleObject331Inner(hObject,timeout);
        DWORD err=GetLastError();
        OdinWait442StepEnd(token,ret); SetLastError(err);
    }
    DWORD err=GetLastError();
    OdinWait442Leave(token,ret); SetLastError(err);
    return ret;
}
extern "C" unsigned long OdinCurrentTid(void);      //hangdump.cpp (patch 357)
static LONG wfs357Count = 0;

DWORD WIN32API WaitForSingleObject(HANDLE hObject, DWORD timeout)
{
    Stall516 stall516(STALL_WAIT, (unsigned long)(hObject));
    //patch 357 (diagnostic): which handle does the main thread wait for without timeout?
    //Only with ODIN_TRACE, at most 3000 lines per process; the last line before a hang is the answer.
    if(timeout == 0xFFFFFFFF && OdinCurrentTid() == 1 && wfs357Count < 3000)
    {
        wfs357Count++;
        OdinTrace("WFS357-main", "", (DWORD)hObject, (DWORD)__builtin_return_address(0));
    }
    //patch 374: Windows terminates all other threads before ExitProcess calls
    //DLL_PROCESS_DETACH, so a join on another thread's handle returns at once.
    //Odin only lowers their priority; LibreOffice (sal3 osl_joinWithThread from a
    //static destructor) then waited forever after abort() and the desktop hung
    //(soff33: EXIT-2-detach-start, WFS357-main 825). ODIN_EXITJOIN=0 disables.
    if(fExitProcess && timeout != 0 && wait333Type(hObject) == 5 /*HMTYPE_THREAD*/) {
        static int mode374 = -1;
        if(mode374 < 0) { const char *e = getenv("ODIN_EXITJOIN"); mode374 = (e && e[0] == '0') ? 0 : 1; }
        TEB *teb374 = GetThreadTEB();
        if(mode374 && !(teb374 && teb374->o.odin.hThread == hObject)) {
            OdinTrace("EXJ374", "", (DWORD)hObject, (DWORD)__builtin_return_address(0));
            return WAIT_OBJECT_0;
        }
    }
    unsigned long long start = timeout ? OdinUI331Begin() : 0;
    ULONG active = start && OdinWait333Target() ? OdinWait332Begin(start, 1, (ULONG)hObject, 1, timeout, wait333Type(hObject), (ULONG)__builtin_return_address(0)) : 0;
    ULONG key334 = start ? OdinKey334WaitBegin() : 0;
    ULONG flowToken453=begin453(1,(ULONG)hObject,timeout,(ULONG)__builtin_return_address(0));
    OdinCurWaitSet(1,(ULONG)hObject,1,timeout,(ULONG)__builtin_return_address(0),NULL);
    DWORD ret = WaitForSingleObject442Inner(hObject, timeout);
    OdinCurWaitClear();
    if(flowToken453) { DWORD saved453=GetLastError(); OdinFlow453End(flowToken453,ret); SetLastError(saved453); }
  if(key334) OdinKey334WaitEnd(key334, start);
    if(active) OdinWait332End(active, ret);
    if(start) OdinUI331End(start, ret == WAIT_TIMEOUT ? 16 : 17, timeout);
    return ret;
}
static DWORD WaitForSingleObject331Inner(HANDLE hObject, DWORD timeout)
{
  TEB *teb = GetThreadTEB();

  //PM sends some messages (visible region/activation changes) synchronously
  //to windows owned by other threads. If this thread owns windows but is
  //blocked here, the sender (e.g. a worker thread showing a window) would
  //wait for us forever. Wait in slices and let PM dispatch sent messages.
  //Patch 316: every Odin thread has a message queue, so every thread waited in 25 ms
  //slices and asked PM each time (Supermium: about 40 threads, 1300 wake-ups and PM
  //calls a second while idle). The slice now grows up to 1 s while no sent message
  //comes in and falls back to 25 ms when one does.
  if(teb && teb->o.odin.hab && teb->o.odin.hmq && timeout > 50)
  {
      static unsigned short sliceOf[1024];      //per OS/2 thread id; 0 = 25 ms
      DWORD dwRemaining = timeout;
      DWORD dwRet;
      ULONG tid = OSLibCurrentTid();
      DWORD slice = (tid < 1024 && sliceOf[tid]) ? sliceOf[tid] : 25;
      const BOOL gui25 = (tid == 1 && OdinGUI25Enabled());
      DWORD began = gui25 && timeout != INFINITE ? GetTickCount() : 0;
      if(gui25) slice = 25;

      while(TRUE)
      {
          DWORD dwSlice = (dwRemaining > slice) ? slice : dwRemaining;

          dwRet = HMWaitForSingleObject(hObject, dwSlice);
          if(dwRet != WAIT_TIMEOUT) {
              if(tid < 1024) sliceOf[tid] = (unsigned short)slice;
              return dwRet;
          }

          unsigned long long sentStart = OdinUI331Begin();
          int sent = OSLibWinDispatchSentMessagesIfAny(teb->o.odin.hab);
          if(sentStart) OdinUI331End(sentStart, sent ? 20 : 21, 0);
          if(sent)
              slice = 25;
          else if(!gui25 && slice < 1000)
              slice = (slice * 2 > 1000) ? 1000 : slice * 2;
          if(tid < 1024) sliceOf[tid] = (unsigned short)slice;

          if(dwRemaining != INFINITE) {
              if(gui25) {
                  DWORD elapsed = GetTickCount() - began;
                  dwRemaining = elapsed >= timeout ? 0 : timeout - elapsed;
              } else dwRemaining -= dwSlice;
              if(dwRemaining == 0)
                  return WAIT_TIMEOUT;
          }
      }
  }
  return(HMWaitForSingleObject(hObject,
                               timeout));
}


/*****************************************************************************
 * Name      : DWORD WaitForSingleObjectEx
 * Purpose   : The WaitForSingleObjectEx function is an extended wait function
 *             that can be used to perform an alertable wait. This enables the
 *             function to return when the system queues an I/O completion
 *             routine to be executed by the calling thread. The function also
 *             returns when the specified object is in the signaled state or
 *             when the time-out interval elapses.
 * Parameters: HANDLE hObject     handle of object to wait for
 *             DWORD  dwTimeout   time-out interval in milliseconds
 *             BOOL   fAlertable  alertable wait flag
 * Variables :
 * Result    : 0xFFFFFFFF in case of error
 * Remark    : only really required for async I/O
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

DWORD WIN32API WaitForSingleObjectEx(HANDLE hObject, DWORD dwTimeout, BOOL fAlertable)
{
    Stall516 stall516(STALL_WAIT, (unsigned long)(hObject));
  dprintf(("Kernel32: WaitForSingleObjectEx(%08xh,%08xh,%08xh) not implemented correctly.\n",
           hObject,
           dwTimeout,
           fAlertable));

  unsigned long long start = dwTimeout ? OdinUI331Begin() : 0;
  ULONG active = start && OdinWait333Target() ? OdinWait332Begin(start, 2, (ULONG)hObject, 1, dwTimeout, wait333Type(hObject), (ULONG)__builtin_return_address(0)) : 0;
  ULONG key334 = start ? OdinKey334WaitBegin() : 0;
  ULONG flowToken453=begin453(2,(ULONG)hObject,dwTimeout,(ULONG)__builtin_return_address(0));
  OdinCurWaitSet(2,(ULONG)hObject,1,dwTimeout,(ULONG)__builtin_return_address(0),NULL);
  DWORD ret = HMWaitForSingleObjectEx(hObject, dwTimeout, fAlertable);
  OdinCurWaitClear();
  if(flowToken453) { DWORD saved453=GetLastError(); OdinFlow453End(flowToken453,ret); SetLastError(saved453); }
  if(key334) OdinKey334WaitEnd(key334, start);
  if(active) OdinWait332End(active, ret);
  if(start) OdinUI331End(start, ret == WAIT_TIMEOUT ? 16 : 17, dwTimeout);
  return ret;
}



/*****************************************************************************
 * Name      : UINT SetHandleCount
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in SetHandleCount
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

UINT WIN32API SetHandleCount(UINT cHandles)
{
  //SvL: Has no effect in NT; also ignore it
  return cHandles;
}


/*****************************************************************************
 * Name      : BOOL DuplicateHandle
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in DuplicateHandle
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

/*****************************************************************************
 * Patch 531: inventory only. Which handles go to another process (Chromium
 * multi process), of which kind, and what a child process costs in memory.
 * Written to Z:\ODINXPROC.LOG; nothing is written for a single process.
 *****************************************************************************/
extern "C" DWORD OdinMapInfo531(ULONG userData, const char **name, ULONG *prot);  // hmmmap.cpp
extern "C" ULONG OdinOpenSection533(const char *name, ULONG size, ULONG prot);    // hmmmap.cpp
extern "C" int   HMInstallSection533(ULONG value, ULONG userData);                // HandleManager.cpp
extern "C" const char *OdinPibArgs533(void);                                      // oslibdos.cpp
extern "C" ULONG OdinXbox533[];                                                   // globaldata.asm
extern "C" ULONG OdinXboxNext533;
static void xLine531(const char *line);
extern "C" int HMPipeInfo534(HANDLE h, ULONG *hfile, ULONG *flags, ULONG *access, ULONG *type);   // HandleManager.cpp
extern "C" int HMInstallPipe534(ULONG value, ULONG hfile, ULONG flags, ULONG access, ULONG type); // HandleManager.cpp
extern "C" void OdinPipeLog535(const char *tag, DWORD hfile, DWORD a, DWORD b, int peek);  // hmnpipe.cpp
extern "C" DWORD OdinSetInherit534(ULONG hfile, BOOL inherit);                                    // oslibdos.cpp
extern "C" ULONG OdinPipeAvail504(DWORD hPipe, ULONG *avail, ULONG *state);                       // oslibdos.cpp
#define XPIPE534 0x45504950UL   /* "PIPE" */
extern "C" int   OdinXpInfo540(ULONG h, char *name, ULONG *end);                 // xpipe540.h
extern "C" ULONG OdinXpOpenEnd540(const char *name, int end, BOOL create);       // xpipe540.h
extern "C" BOOL  OSLibDosClose(DWORD hFile);
#define XISPIPE540(name) (!strncmp(name, "ODINP_", 6))
static void xHolds538(ULONG *e, DWORD pid, ULONG value, HANDLE h);

#define XBOX533_ENTRIES 64
#define XBOX533_DWORDS  10      /* pid, handle, size, protect, name[24] */

static BOOL xOn533(void)
{
  const char *e = getenv("ODIN_XPROC");
  return e && !strcmp(e, "1");
}

/* parent: tell the child what an inherited handle stands for (size 0 = not a
 * section we can hand over, so the child need not wait for it) */
static void xPost533(DWORD pid, HANDLE h)
{
  PHMHANDLEDATA data = HMQueryHandleData(h);
  ULONG *e = &OdinXbox533[(__sync_fetch_and_add(&OdinXboxNext533, 1) % XBOX533_ENTRIES) * XBOX533_DWORDS];
  ULONG  size = 0, prot = 0;
  HANDLE hold = 0;
  const char *name = NULL;

  e[0] = 0;
  __sync_synchronize();
  memset(&e[4], 0, 24);
  ULONG hfile = 0, flags = 0, access = 0, type = 0;
  if (HMPipeInfo534(h, &hfile, &flags, &access, &type))
  {
    char  xname[32];
    ULONG end;
    if (OdinXpInfo540(hfile, xname, &end))
    {
      strcpy((char *)&e[4], xname);
      size = end + 1;
      if (!HMDuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &hold, 0, FALSE,
                             DUPLICATE_SAME_ACCESS)) hold = 0;
    }
    else
    {
      e[4] = XPIPE534;
      e[5] = access;
      e[6] = type;
      size = hfile;
    }
    prot = flags;
  }
  else if (data && data->dwInternalType == HMTYPE_MEMMAP)
  {
    size = OdinMapInfo531((ULONG)data->dwUserData, &name, &prot);
    if (name && !strncmp(name, "ODINX_", 6) && strlen(name) < 24)
      strcpy((char *)&e[4], name);
    else
      size = 0;
  }
  e[1] = (ULONG)h;
  e[2] = size;
  e[3] = prot;
  __sync_synchronize();
  e[0] = pid;
  if (hold) xHolds538(e, pid, (ULONG)h, hold);
}

/* child, at the end of kernel32 init: rebuild the inherited section handles
 * named on the command line, with the same handle values */
extern "C" ULONG OdinKinit541[12];      // initterm.cpp
extern "C" ULONG OdinLazy541[4];        // winimagepeldr.cpp
static void xTimes541(const char *what)
{
  char line[220];
  ULONG *k = OdinKinit541;
  sprintf(line, "TIME541 %s pid %08X ms %08X kinit %08X steps %u %u %u %u %u %u %u %u %u %u images %u ms %u faults %u mcyc %u\r\n",
          what, (unsigned)GetCurrentProcessId(), (unsigned)GetTickCount(), (unsigned)k[0],
          (unsigned)(k[1]-k[0]), (unsigned)(k[2]-k[0]), (unsigned)(k[3]-k[0]), (unsigned)(k[4]-k[0]),
          (unsigned)(k[5]-k[0]), (unsigned)(k[6]-k[0]), (unsigned)(k[8]-k[0]), (unsigned)(k[9]-k[0]),
          (unsigned)(k[10]-k[0]), (unsigned)(k[7]-k[0]),
          (unsigned)OdinLazy541[0], (unsigned)OdinLazy541[1], (unsigned)OdinLazy541[2], (unsigned)OdinLazy541[3]);
  xLine531(line);
}

/* patch 543: ODIN_TIME543=1 - where does the start of a program spend its time */
extern "C" DWORD OdinMain545[10];       // wprocess.cpp
extern "C" void OdinTime543(const char *what)
{
  const char *e = getenv("ODIN_TIME543");
  if (e && *e == '1')
  {
    char  line[200];
    DWORD *m = OdinMain545;
    xTimes541(what);
    sprintf(line, "MAIN545 pid %08X handle %u teb %u initthread %u (before ntdll %u ntdll %u) pdb %u time %u o32start %u rest %u\r\n",
            (unsigned)GetCurrentProcessId(), (unsigned)(m[1]-m[0]), (unsigned)(m[2]-m[1]), (unsigned)(m[3]-m[2]),
            (unsigned)(m[8]-m[2]), (unsigned)(m[9]-m[8]), (unsigned)(m[4]-m[3]), (unsigned)(m[5]-m[4]),
            (unsigned)(m[6]-m[5]), (unsigned)(m[7]-m[6]));
    xLine531(line);
  }
}

extern "C" void OdinXprocChild533(void)
{
  OdinTime543("start");
  if (xOn533()) xTimes541("init");
  static const char key[] = "handle=";
  DWORD me = GetCurrentProcessId(), start;
  const char *cmd, *p;

  if (!xOn533()) return;
  cmd = OdinPibArgs533();
  if (!strstr(cmd, "--type=")) return;

  start = GetTickCount();
  for (p = strstr(cmd, key); p; p = strstr(p, key))
  {
    ULONG value, *e = NULL;
    char  line[160], name[64];
    int   i, installed = 0;

    p += sizeof(key) - 1;
    if (*p < '0' || *p > '9') continue;
    value = strtoul(p, NULL, 10);

    while (!e)
    {
      for (i = 0; i < XBOX533_ENTRIES; i++)
      {
        ULONG *x = &OdinXbox533[i * XBOX533_DWORDS];
        if (x[0] == me && x[1] == value) { e = x; break; }
      }
      if (e || GetTickCount() - start > 5000) break;
      Sleep(10);
    }
    name[0] = 0;
    if (e && e[2] && e[4] == XPIPE534)
    {
      installed = HMInstallPipe534(value, e[2], e[3], e[5], e[6]);
      OdinPipeLog535("CHILD", e[2], value, e[3], 1);
      ULONG avail = 0, state = 0, rc = OdinPipeAvail504(e[2], &avail, &state);
      sprintf(name, "pipe h%u rc%u st%u f%08X", (unsigned)e[2], (unsigned)rc,
              (unsigned)state, (unsigned)e[3]);
    }
    else if (e && e[2])
    {
      ULONG map;
      memcpy(name, &e[4], 24);
      name[24] = 0;
      if (XISPIPE540(name))
      {
        map = OdinXpOpenEnd540(name, e[2] - 1, FALSE);
        if (map) installed = HMInstallPipe534(value, map, e[3], GENERIC_READ | GENERIC_WRITE, HMTYPE_PIPE);
        OdinPipeLog535("CHILD", map, value, e[3], 1);
      }
      else
      {
        map = OdinOpenSection533(name, e[2], e[3]);
        if (map) installed = HMInstallSection533(value, map);
      }
    }
    sprintf(line, "CHILD533 pid %08X handle %08X entry %u size %08X installed %u ms %u %.24s\r\n",
            (unsigned)me, (unsigned)value, e ? 1 : 0, e ? (unsigned)e[2] : 0,
            (unsigned)installed, (unsigned)(GetTickCount() - start), name);
    xLine531(line);
    if (e) e[0] = 0;
  }
}

static void xLine531(const char *line)
{
  DWORD  written;
  HANDLE f = INVALID_HANDLE_VALUE;
  /* 534: several processes write here - append and retry instead of losing lines */
  for (int i = 0; i < 40 && f == INVALID_HANDLE_VALUE; i++)
  {
    f = CreateFileA("C:\\VAR\\TEMP\\ODINXPROC.LOG", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE) Sleep(3);
  }
  if (f != INVALID_HANDLE_VALUE)
  {
    SetFilePointer(f, 0, NULL, FILE_END);
    WriteFile(f, line, strlen(line), &written, NULL);
    CloseHandle(f);
  }
}

static void xDesc531(HANDLE h, char *out)
{
  PHMHANDLEDATA data = HMQueryHandleData(h);

  if (h == (HANDLE)-1)      { strcpy(out, "type process-self"); return; }
  if (h == (HANDLE)-2)      { strcpy(out, "type thread-self"); return; }
  if (data == NULL)         { strcpy(out, "type not-in-table"); return; }
  if (data->dwInternalType == HMTYPE_MEMMAP)
  {
    const char *name = NULL;
    DWORD size = OdinMapInfo531((ULONG)data->dwUserData, &name, NULL);
    sprintf(out, "type 1 section size %08X name %.60s", size, name ? name : "-");
    return;
  }
  sprintf(out, "type %u filetype %u access %08X", (unsigned)data->dwInternalType,
          (unsigned)GetFileType(h), (unsigned)data->dwAccess);
}

static void xMem531(const char *what, DWORD pid)
{
  MEMORYSTATUS ms;
  char line[160];

  ms.dwLength = sizeof(ms);
  GlobalMemoryStatus(&ms);
  sprintf(line, "MEM531 %s pid %08X availPhys %08X availPage %08X\r\n", what,
          (unsigned)pid, (unsigned)ms.dwAvailPhys, (unsigned)ms.dwAvailPageFile);
  xLine531(line);
}

/* parent, around DosExecPgm: let the child inherit the OS/2 handle of the
 * Mojo pipe named on the command line */
extern "C" void OdinXprocInherit534(const char *cmd, BOOL inherit)
{
  static const char key[] = "--mojo-platform-channel-handle=";
  const char *p;
  ULONG hfile = 0, flags, access, type;
  DWORD err, rc;
  char  line[128];

  if (!xOn533() || !cmd || !(p = strstr(cmd, key))) return;
  err = GetLastError();
  if (HMPipeInfo534((HANDLE)strtoul(p + sizeof(key) - 1, NULL, 10), &hfile, &flags, &access, &type))
  {
    rc = OdinSetInherit534(hfile, inherit);
    OdinPipeLog535(inherit ? "LAUNCH-BEFORE" : "LAUNCH-AFTER", hfile, rc, flags, 1);
    sprintf(line, "PIPE534 pid %08X hfile %u inherit %u rc %u\r\n",
            (unsigned)GetCurrentProcessId(), (unsigned)hfile, (unsigned)inherit, (unsigned)rc);
    xLine531(line);
  }
  SetLastError(err);
}

/* from CreateProcess: the child's command line carries the inherited handles */
extern "C" void OdinXprocLaunch531(const char *cmd, BOOL inherit, DWORD pid)
{
  static const char key[] = "handle=";
  DWORD err = GetLastError();
  char  line[256], desc[128];
  const char *p, *end;

  if (cmd && strstr(cmd, "--type="))
  {
    sprintf(line, "LAUNCH531 parent %08X child %08X inherit %u\r\n",
            (unsigned)GetCurrentProcessId(), (unsigned)pid, (unsigned)inherit);
    xLine531(line);
    for (p = cmd, end = cmd + strlen(cmd); p < end; p += 200)
    {
      sprintf(line, "CMD531 %.200s\r\n", p);
      xLine531(line);
    }
    for (p = strstr(cmd, key); p; p = strstr(p, key))
    {
      const char *arg = p;
      p += sizeof(key) - 1;
      while (arg > cmd && arg[-1] != ' ') arg--;
      if (*p >= '0' && *p <= '9')
      {
        HANDLE h = (HANDLE)strtoul(p, NULL, 10);
        if (xOn533()) xPost533(pid, h);       /* before the log: the child waits */
        xDesc531(h, desc);
        sprintf(line, "INH531 %.60s value %08X %s\r\n", arg, (unsigned)h, desc);
        xLine531(line);
      }
    }
    xMem531("launch", pid);
  }
  SetLastError(err);
}

/* DuplicateHandle from or into another process */
static void xDup531(HANDLE srcprocess, HANDLE srchandle, HANDLE destprocess, DWORD options)
{
  static int count = 0;
  HANDLE self = GetCurrentProcess();
  DWORD  err, spid, dpid;
  char   line[256], desc[128];

  if ((srcprocess == self && destprocess == self) || count >= 300) return;
  err = GetLastError();
  count++;
  spid = srcprocess == self ? GetCurrentProcessId() : OdinOpenProcessPid(srcprocess);
  if (!spid) spid = OdinChildProcessPid(srcprocess);
  dpid = destprocess == self ? GetCurrentProcessId() : OdinOpenProcessPid(destprocess);
  if (!dpid) dpid = OdinChildProcessPid(destprocess);
  if (srcprocess == self) xDesc531(srchandle, desc);
  else strcpy(desc, "type remote");
  sprintf(line, "DUP531 pid %08X from %08X to %08X handle %08X opt %u %s\r\n",
          (unsigned)GetCurrentProcessId(), (unsigned)spid, (unsigned)dpid,
          (unsigned)srchandle, (unsigned)options, desc);
  xLine531(line);
  if (count % 50 == 1) xMem531("dup", GetCurrentProcessId());
  SetLastError(err);
}

/*****************************************************************************
 * Patch 538: section handles between running processes (ODIN_XPROC=1).
 * Chromium's broker process duplicates handles into and out of its children.
 *****************************************************************************/
extern "C" ULONG OdinDir538[];              // globaldata.asm, shared
extern "C" ULONG OdinMail538[];
extern "C" volatile ULONG OdinXval538;
extern "C" ULONG HMNewSection538(ULONG userData);              // HandleManager.cpp
extern "C" int   HMSlotUsed538(ULONG value);                   // HandleManager.cpp
extern "C" ULONG HMNewPipe540(ULONG hpipe, ULONG flags);       // HandleManager.cpp
extern "C" void  OdinReleaseSection538(ULONG userData);        // hmmmap.cpp
extern "C" int   OdinPidAlive(DWORD pid);

#define XDIR538    1024
#define XMAIL538   512
#define XVAL538    0x3000               /* also HandleManager.cpp */
#define XBUSY538   0xFFFFFFFFUL
#define XCLOSE538  0x80000000UL         /* protect: the owner shall close it */

typedef struct { ULONG value, size, prot; char name[28]; } XSec538;

/* patch 539: an open disk file goes over as path and mode, the receiver opens it */
extern "C" ULONG OdinFile539[];         // globaldata.asm, shared
extern "C" int   HMMoveHandle539(ULONG from, ULONG to);        // HandleManager.cpp
extern "C" int   HMFileInfo539(HANDLE h, char *path, ULONG cb, ULONG *access, ULONG *share, ULONG *flags);
#define XFILE539   64
#define XFILEDW539 72

extern "C" int OdinXprocOn538(void)
{
  static int on = -1;
  if (on < 0)
  {
    USHORT sel = RestoreOS2FS();
    const char *e = getenv("ODIN_XPROC");
    on = (e && !strcmp(e, "1"));
    SetFS(sel);
  }
  return on;
}

static void xSay538(const char *what, DWORD from, DWORD to, ULONG src, ULONG dst, const char *text)
{
  static volatile long count = 0;
  char line[256];

  /* 539: problems always, routine only at the start - every line costs time */
  if (!strcmp(what, "DUP538") || !strcmp(what, "TAKE538"))
  {
    if (__sync_fetch_and_add(&count, 1) >= 10) return;
  }
  DWORD err = GetLastError();
  sprintf(line, "%s pid %08X from %08X to %08X handle %08X new %08X %.80s\r\n", what,
          (unsigned)GetCurrentProcessId(), (unsigned)from, (unsigned)to,
          (unsigned)src, (unsigned)dst, text);
  xLine531(line);
  SetLastError(err);
}

static ULONG *xFind538(ULONG *table, int entries, DWORD pid, ULONG value)
{
  for (int i = 0; i < entries; i++, table += 10)
    if (table[0] == pid && table[1] == value) return table;
  return NULL;
}

static ULONG *xPut538(ULONG *table, int entries, DWORD pid, const XSec538 *s)
{
  int start = (pid * 31 + s->value) % entries;

  for (int pass = 0; pass < 2; pass++)
  {
    for (int i = 0; i < entries; i++)
    {
      ULONG *e = table + ((start + i) % entries) * 10;
      if (e[0] == 0 && __sync_bool_compare_and_swap(&e[0], 0UL, XBUSY538))
      {
        e[1] = s->value;
        e[2] = s->size;
        e[3] = s->prot;
        memset(&e[4], 0, 24);
        strncpy((char *)&e[4], s->name, 23);
        __sync_synchronize();
        e[0] = pid;
        return e;
      }
    }
    /* full: forget processes that are gone */
    for (int i = 0; i < entries; i++)
    {
      ULONG *e = table + i * 10, p = e[0];
      if (p && p != XBUSY538 && !OdinPidAlive(p))
        __sync_bool_compare_and_swap(&e[0], p, 0UL);
    }
  }
  return NULL;
}

static BOOL xGet538(ULONG *e, DWORD pid, XSec538 *s)
{
  if (!e) return FALSE;
  s->value = e[1];
  s->size  = e[2];
  s->prot  = e[3] & ~XCLOSE538;
  memcpy(s->name, &e[4], 24);
  s->name[24] = 0;
  __sync_synchronize();
  return e[0] == pid && s->size && s->name[0];
}

/* what a section object of this process is called */
static BOOL xOwn538(ULONG userData, XSec538 *s)
{
  const char *name = NULL;

  s->size = OdinMapInfo531(userData, &name, &s->prot);
  if (!s->size || !name || strncmp(name, "ODINX_", 6) || strlen(name) > 23) return FALSE;
  strcpy(s->name, name);
  return TRUE;
}

extern "C" void OdinDirDel538(ULONG value)
{
  if (!OdinXprocOn538()) return;
  DWORD  me = GetCurrentProcessId();
  ULONG *e  = xFind538(OdinDir538, XDIR538, me, value);
  if (e) __sync_bool_compare_and_swap(&e[0], me, 0UL);
}

/* close handles another process took over with DUPLICATE_CLOSE_SOURCE */
static void xClosing540(DWORD me)
{
  for (int i = 0; i < XDIR538; i++)
  {
    ULONG *e = &OdinDir538[i * 10];
    if (e[0] == me && (e[3] & XCLOSE538))
    {
      ULONG old = e[1];
      if (__sync_bool_compare_and_swap(&e[0], me, 0UL)) HMCloseHandle((HANDLE)old);
    }
  }
}

static void xDirAdd540(ULONG value, XSec538 *s)
{
  DWORD err = GetLastError(), me = GetCurrentProcessId();

  OdinDirDel538(value);
  s->value = value;
  if (!xPut538(OdinDir538, XDIR538, me, s))
    xSay538("DIRFULL538", me, me, value, 0, s->name);
  xClosing540(me);
  SetLastError(err);
}

extern "C" void OdinDirAdd538(ULONG value, ULONG userData)
{
  XSec538 s;

  if (OdinXprocOn538() && xOwn538(userData, &s)) xDirAdd540(value, &s);
}

static BOOL xPipe540(ULONG hpipe, ULONG flags, XSec538 *s)
{
  char  name[32];
  ULONG end;

  if (!OdinXpInfo540(hpipe, name, &end)) return FALSE;
  strcpy(s->name, name);
  s->size = end + 1;
  s->prot = flags & ~XCLOSE538;
  return TRUE;
}

extern "C" void OdinDirAddPipe540(ULONG value, ULONG hpipe, ULONG flags)
{
  XSec538 s;

  if (OdinXprocOn538() && xPipe540(hpipe, flags, &s)) xDirAdd540(value, &s);
}

/* now and then from the threads that wait for Mojo messages */
extern "C" void OdinXprocSweep540(void)
{
  static volatile ULONG last = 0;
  ULONG now = GetTickCount(), l = last;

  if (now - l < 200 || !__sync_bool_compare_and_swap(&last, l, now)) return;
  /* 541: once when the process waits for messages, once later */
  static int times = 0;
  if (times == 0 || (times == 1 && now - OdinKinit541[0] > 25000))
  {
    times++;
    xTimes541(times == 1 ? "idle" : "later");
  }
  xHolds538(NULL, 0, 0, 0);
  xClosing540(GetCurrentProcessId());
}

/* what s describes, opened as a new handle of this process; 0 = failed */
static HANDLE xOpen540(const XSec538 *s)
{
  ULONG h, obj;

  if (XISPIPE540(s->name))
  {
    if ((obj = OdinXpOpenEnd540(s->name, s->size - 1, FALSE)) == 0) return 0;
    if ((h = HMNewPipe540(obj, s->prot)) == 0) OSLibDosClose(obj);
    return (HANDLE)h;
  }
  if ((obj = OdinOpenSection533(s->name, s->size, s->prot)) == 0) return 0;
  if ((h = HMNewSection538(obj)) == 0) OdinReleaseSection538(obj);
  return (HANDLE)h;
}

static ULONG *xFindFile539(DWORD pid, ULONG value)
{
  ULONG *e = OdinFile539;
  for (int i = 0; i < XFILE539; i++, e += XFILEDW539)
    if (e[0] == pid && e[1] == value) return e;
  return NULL;
}

/* offer file h to process pid under the given handle value */
static ULONG *xPutFile539(DWORD pid, ULONG value, HANDLE h, char *text, BOOL *temporary)
{
  char  path[256];
  ULONG access, share, flags;
  LONG  high = 0;

  if (!HMFileInfo539(h, path, sizeof(path), &access, &share, &flags) || strlen(path) > 250) return NULL;
  sprintf(text, "file %.70s", path);
  *temporary = (flags & FILE_FLAG_DELETE_ON_CLOSE) != 0;
  for (int pass = 0; pass < 2; pass++)
  {
    ULONG *e = OdinFile539;
    for (int i = 0; i < XFILE539; i++, e += XFILEDW539)
    {
      if (pass && e[0] && e[0] != XBUSY538)
      {
        ULONG p = e[0];
        if (!OdinPidAlive(p)) __sync_bool_compare_and_swap(&e[0], p, 0UL);
      }
      if (e[0] == 0 && __sync_bool_compare_and_swap(&e[0], 0UL, XBUSY538))
      {
        e[1] = value;
        e[2] = access;
        e[3] = share;
        e[4] = flags;
        e[5] = SetFilePointer(h, 0, &high, FILE_CURRENT);
        e[6] = (ULONG)high;
        strcpy((char *)&e[8], path);
        __sync_synchronize();
        e[0] = pid;
        return e;
      }
    }
  }
  return NULL;
}

static int xTakeFile539(ULONG *e, DWORD me, ULONG value)
{
  char   path[256], text[128];
  LONG   high;
  DWORD  low, rc = 0;
  int    ok = 0;
  HANDLE h;

  memcpy(path, &e[8], sizeof(path));
  path[255] = 0;
  low  = e[5];
  high = (LONG)e[6];
  h = CreateFileA(path, e[2], FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  OPEN_EXISTING, e[4], 0);
  if (h == INVALID_HANDLE_VALUE)
    rc = GetLastError();
  else
  {
    if (low != 0xFFFFFFFFUL && (low || high)) SetFilePointer(h, (LONG)low, &high, FILE_BEGIN);
    ok = HMMoveHandle539((ULONG)h, value);
    if (!ok) CloseHandle(h);
  }
  sprintf(text, "rc %u share %X flags %X %.60s", (unsigned)rc, (unsigned)e[3], (unsigned)e[4], path);
  xSay538(ok ? "TAKEFILE539" : "TAKEFAIL538", me, me, value, e[2], text);
  __sync_bool_compare_and_swap(&e[0], me, 0UL);
  return ok;
}

/* the handle manager met an unknown handle value >= XVAL538: 1 = it exists now */
extern "C" int OdinXprocFetch538(ULONG value)
{
  static volatile long lock = 0;
  XSec538 s;
  int     ok;

  if (!OdinXprocOn538()) return 0;
  while (__sync_lock_test_and_set(&lock, 1)) Sleep(1);
  ok = HMSlotUsed538(value);
  if (!ok)
  {
    DWORD  err = GetLastError(), me = GetCurrentProcessId();
    ULONG *e   = xFind538(OdinMail538, XMAIL538, me, value);
    if (e && xGet538(e, me, &s))
    {
      ULONG map;
      if (XISPIPE540(s.name))
      {
        if ((map = OdinXpOpenEnd540(s.name, s.size - 1, FALSE)) != 0)
        {
          ok = HMInstallPipe534(value, map, s.prot, GENERIC_READ | GENERIC_WRITE, HMTYPE_PIPE);
          if (!ok) OSLibDosClose(map);
        }
      }
      else if ((map = OdinOpenSection533(s.name, s.size, s.prot)) != 0)
      {
        ok = HMInstallSection533(value, map);
        if (!ok) OdinReleaseSection538(map);
      }
      __sync_bool_compare_and_swap(&e[0], me, 0UL);
      xSay538(ok ? "TAKE538" : "TAKEFAIL538", me, me, value, s.size, s.name);
    }
    else if ((e = xFindFile539(me, value)) != NULL)
      ok = xTakeFile539(e, me, value);
    SetLastError(err);
  }
  __sync_lock_release(&lock);
  return ok;
}

/* sections given away stay open here until the receiver has opened them */
static struct { ULONG *e; DWORD pid; ULONG value; HANDLE h; } xHold538[256];
static volatile long xHoldLock538 = 0;

static void xHolds538(ULONG *e, DWORD pid, ULONG value, HANDLE h)
{
  HANDLE done[256];
  int    i, n = 0;

  while (__sync_lock_test_and_set(&xHoldLock538, 1)) Sleep(1);
  for (i = 0; i < 256; i++)
    if (xHold538[i].h && (xHold538[i].e[0] != xHold538[i].pid || xHold538[i].e[1] != xHold538[i].value ||
                          !OdinPidAlive(xHold538[i].pid)))
    {
      done[n++] = xHold538[i].h;
      xHold538[i].h = 0;
    }
  for (i = 0; h && i < 256; i++)
    if (!xHold538[i].h)
    {
      xHold538[i].e     = e;
      xHold538[i].pid   = pid;
      xHold538[i].value = value;
      xHold538[i].h     = h;
      break;
    }
  __sync_lock_release(&xHoldLock538);
  while (n) HMCloseHandle(done[--n]);
}

/* a handle value that nobody uses in process pid */
static ULONG xValue538(DWORD pid)
{
  for (int i = 0; i < 0x1000; i++)
  {
    ULONG v = XVAL538 + (__sync_fetch_and_add(&OdinXval538, 1) & 0xFFF);
    if (!xFind538(OdinDir538, XDIR538, pid, v) && !xFind538(OdinMail538, XMAIL538, pid, v) &&
        !xFindFile539(pid, v)) return v;
  }
  return 0;
}

static DWORD xPid538(HANDLE process)
{
  if (process == GetCurrentProcess()) return GetCurrentProcessId();
  DWORD pid = OdinOpenProcessPid(process);
  return pid ? pid : OdinChildProcessPid(process);
}

/* TRUE: done here (another process is involved) */
static BOOL xDuplicate538(HANDLE srcprocess, HANDLE srchandle, HANDLE destprocess,
                          PHANDLE desthandle, DWORD options)
{
  XSec538 s;
  DWORD   me, from, to;
  BOOL    known = FALSE;
  HANDLE  local = 0;
  ULONG  *mail = NULL, *dir = NULL, value = 0;
  char    text[128];

  if (!OdinXprocOn538()) return FALSE;
  me   = GetCurrentProcessId();
  from = xPid538(srcprocess);
  to   = desthandle ? xPid538(destprocess) : me;
  if (!from || !to || (from == me && to == me)) return FALSE;

  if (from == me)
  {
    PHMHANDLEDATA data = HMQueryHandleData(srchandle);
    ULONG hfile, flags, access, type;
    if (data && data->dwInternalType == HMTYPE_MEMMAP) known = xOwn538((ULONG)data->dwUserData, &s);
    else if (HMPipeInfo534(srchandle, &hfile, &flags, &access, &type)) known = xPipe540(hfile, flags, &s);
    if (!known) xDesc531(srchandle, text);
  }
  else
  {
    dir = xFind538(OdinDir538, XDIR538, from, (ULONG)srchandle);
    known = xGet538(dir, from, &s);
    if (!known)
    {
      dir  = NULL;
      mail = xFind538(OdinMail538, XMAIL538, from, (ULONG)srchandle);
      known = xGet538(mail, from, &s);
      if (!known) mail = NULL;
    }
    strcpy(text, "remote handle is no known section");
  }

  if (desthandle)
  {
    *desthandle = 0;
    if (known)
    {
      /* a handle of this process first: the result or what keeps it alive */
      if (from != me)
      {
        local = xOpen540(&s);
      }
      else if (options & DUPLICATE_CLOSE_SOURCE)
        local = srchandle;
      else if (!HMDuplicateHandle(GetCurrentProcess(), srchandle, GetCurrentProcess(), &local, 0, FALSE,
                                  DUPLICATE_SAME_ACCESS))
        local = 0;

      if (local && to == me)
        value = (ULONG)local;
      else if (local && (value = xValue538(to)) != 0)
      {
        s.value = value;
        ULONG *e = xPut538(OdinMail538, XMAIL538, to, &s);
        if (!e) value = 0;
        xHolds538(e, to, value, e ? local : 0);
        if (!e) HMCloseHandle(local);
      }
      strcpy(text, s.name);
    }
    /* not a section: hand out a value that is certainly invalid over there,
     * never one that means something else in the other process */
    if (!value)
    {
      ULONG *e;
      BOOL   temporary = FALSE;
      value = xValue538(to);
      known = FALSE;
      if (from == me && value && (e = xPutFile539(to, value, srchandle, text, &temporary)) != NULL)
      {
        known = TRUE;
        /* closing the last handle would delete it: stay open until fetched */
        if (temporary)
        {
          if (options & DUPLICATE_CLOSE_SOURCE) local = srchandle;
          else if (!HMDuplicateHandle(GetCurrentProcess(), srchandle, GetCurrentProcess(), &local, 0, FALSE,
                                      DUPLICATE_SAME_ACCESS)) local = 0;
          if (local) xHolds538(e, to, value, local);
        }
      }
    }
    *desthandle = (HANDLE)value;
  }

  if (options & DUPLICATE_CLOSE_SOURCE)
  {
    if (from == me)
    {
      if (!known || local != srchandle) CloseHandle(srchandle);
    }
    else if (dir && dir[0] == from && dir[1] == (ULONG)srchandle)
      dir[3] |= XCLOSE538;
    else if (mail)
      __sync_bool_compare_and_swap(&mail[0], from, 0UL);
  }
  xSay538(known ? "DUP538" : "DUPBAD538", from, to, (ULONG)srchandle, value, text);
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WIN32API DuplicateHandle(HANDLE srcprocess, HANDLE srchandle,
                              HANDLE destprocess, PHANDLE desthandle,
                              DWORD arg5, BOOL arg6, DWORD arg7)
{
  BOOL  rc;
  DWORD pid;

  if (xDuplicate538(srcprocess, srchandle, destprocess, desthandle, arg7)) return TRUE;
  xDup531(srcprocess, srchandle, destprocess, arg7);   /* patch 531 */

  //Duplicating a process handle (Chromium: base::Process::Current().Duplicate()):
  //Open32 hands out a handle it can neither close nor map to a process id.
  //Open the process again instead, so the new handle is tracked by
  //OpenProcess/CloseHandle/GetProcessId like every other process handle.
  pid = OdinOpenProcessPid(srchandle);
  if (pid && srcprocess == GetCurrentProcess() && destprocess == GetCurrentProcess() && desthandle)
  {
    HANDLE h = OpenProcess((arg7 & DUPLICATE_SAME_ACCESS) ? PROCESS_ALL_ACCESS : arg5, arg6, pid);
    OdinTrace("DuplicateHandle-process", NULL, (DWORD)srchandle, (DWORD)h);
    if (h)
    {
      if ((arg7 & DUPLICATE_CLOSE_SOURCE) && srchandle != GetCurrentProcess())
        CloseHandle(srchandle);
      *desthandle = h;
      return TRUE;
    }
  }

  DWORD child = OdinChildProcessPid(srchandle);   /* patch 530 */

  rc = HMDuplicateHandle(srcprocess,
                         srchandle,
                         destprocess,
                         desthandle,
                         arg5,
                         arg6,
                         arg7);
  //@@@PH: (temporary) fix for non-HandleManager handles
  if (rc == FALSE)
    rc = O32_DuplicateHandle(srcprocess,
                             srchandle,
                             destprocess,
                             desthandle,
                             arg5,
                             arg6,
                             arg7);

  //The handle of the current thread may already have been closed by the
  //creator (HotSpot does this while the thread still runs); Windows returns
  //an always valid pseudo handle here. Hand out a signalled event instead
  //so the caller can keep and close it.
  if (rc == FALSE && srcprocess == GetCurrentProcess() &&
      srchandle == GetCurrentThread() && desthandle != NULL)
  {
    HANDLE hEvent = CreateEventA(NULL, TRUE, TRUE, NULL);
    if (hEvent)
    {
      *desthandle = hEvent;
      SetLastError(ERROR_SUCCESS);
      rc = TRUE;
    }
  }

  /* patch 530: a copy of a CreateProcess handle keeps its process id */
  if (rc && child && desthandle && destprocess == GetCurrentProcess())
    OdinNoteChildProcess(*desthandle, child);

  OdinTrace(rc ? "DuplicateHandle" : "DuplicateHandle-fail", NULL, (DWORD)srchandle, rc ? (desthandle ? (DWORD)*desthandle : 0) : GetLastError());
  return(rc);
}



/*****************************************************************************
 * Name      : BOOL CreateSemaphoreW
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in CreateSemaphoreW
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API CreateSemaphoreW(LPSECURITY_ATTRIBUTES arg1, LONG arg2,
                                 LONG arg3, LPCWSTR arg4)
{
  HANDLE rc;
  char   *astring;

  if (arg4 != NULL) // support for unnamed semaphores
    astring = UnicodeToAsciiString((LPWSTR)arg4);
  else
    astring = NULL;

  rc = CreateSemaphoreA(arg1,
                         arg2,
                         arg3,
                         astring);

  if (astring != NULL)
    FreeAsciiString(astring);
  return(rc);
}


/*****************************************************************************
 * Name      : BOOL
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in OpenEventW
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API  OpenEventW(DWORD dwDesiredAccess, BOOL bInheritHandle,
                            LPCWSTR lpName)
{
  char  *asciiname;
  HANDLE rc;

  asciiname = UnicodeToAsciiString((LPWSTR)lpName);

  rc = OpenEventA(dwDesiredAccess,
                   bInheritHandle,
                   asciiname);
  FreeAsciiString(asciiname);
  return(rc);
}


/*****************************************************************************
 * Name      : BOOL OpenMutexW
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in OpenMutexW
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API OpenMutexW(DWORD dwDesiredAccess, BOOL bInheritHandle,
                           LPCWSTR lpName)
{
  char  *asciiname;
  HANDLE rc;

  asciiname = UnicodeToAsciiString((LPWSTR)lpName);

  rc = OpenMutexA(dwDesiredAccess,
                   bInheritHandle,
                   asciiname);
  FreeAsciiString(asciiname);
  return(rc);
}


/*****************************************************************************
 * Name      : BOOL OpenSemaphoreW
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in OpenSemaphoreW
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API OpenSemaphoreW(DWORD dwDesiredAccess, BOOL bInheritHandle,
                               LPCWSTR lpName)
{
  char  *asciiname;
  HANDLE rc;

  asciiname = UnicodeToAsciiString((LPWSTR)lpName);

  rc = OpenSemaphoreA(dwDesiredAccess,
                       bInheritHandle,
                       asciiname);
  FreeAsciiString(asciiname);
  return(rc);
}



/*****************************************************************************
 * Name      : BOOL WaitForMultipleObjects
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in WaitForMultipleObjects
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

extern "C" DWORD OdinAudioWait608(HANDLE hEvent, DWORD ms);     /* hmnpipe.cpp */
DWORD WIN32API WaitForMultipleObjects(DWORD arg1, const HANDLE * arg2,
                                      BOOL arg3, DWORD arg4)
{
    if(arg1 == 2 && !arg3 && arg4 && arg4 < 100 && arg2) arg4 = OdinAudioWait608(arg2[0], arg4);
    Stall516 stall516(STALL_WAIT, (unsigned long)(arg2));
  unsigned long long start = arg4 ? OdinUI331Begin() : 0;
  ULONG active = start && OdinWait333Target() ? OdinWait332Begin(start, 3, (ULONG)arg2, arg1, arg4, (ULONG)arg3, (ULONG)__builtin_return_address(0)) : 0;
  ULONG key334 = start ? OdinKey334WaitBegin() : 0;
  ULONG flowToken453=begin453(3,0,arg4,(ULONG)__builtin_return_address(0));
  OdinCurWaitSet(3,0,arg1,arg4,(ULONG)__builtin_return_address(0),arg2);
  DWORD ret = HMWaitForMultipleObjects(arg1, (PHANDLE)arg2, arg3, arg4);
  OdinCurWaitClear();
  if(flowToken453) { DWORD saved453=GetLastError(); OdinFlow453End(flowToken453,ret); SetLastError(saved453); }
  if(key334) OdinKey334WaitEnd(key334, start);
  if(active) OdinWait332End(active, ret);
  if(start) OdinUI331End(start, ret == WAIT_TIMEOUT ? 18 : 19, arg4);
  return ret;
}


/*****************************************************************************
 * Name      : DWORD OS2WaitForMultipleObjectsEx
 * Purpose   : The WaitForMultipleObjectsEx function is an extended wait
 *             function that can be used to perform an alertable wait. This
 *             enables the function to return when the system queues an I/O
 *             completion routine to be executed by the calling thread. The
 *             function also returns either when any one or when all of the
 *             specified objects are in the signaled state, or when the
 *             time-out interval elapses.
 * Parameters: DWORD  cObjects    number of handles in handle array
 *             HANDLE *lphObjects address of object-handle array
 *             BOOL   fWaitAll    wait flag
 *             DWORD  dwTimeout   time-out interval in milliseconds
 *             BOOL   fAlertable  alertable wait flag
 * Variables :
 * Result    : 0xFFFFFFFF in case of error
 * Remark    : only really required for async I/O
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

DWORD WIN32API WaitForMultipleObjectsEx(DWORD cObjects, CONST HANDLE *lphObjects,
                                        BOOL fWaitAll, DWORD dwTimeout,
                                        BOOL fAlertable)
{
    Stall516 stall516(STALL_WAIT, (unsigned long)(lphObjects));
  unsigned long long start = dwTimeout ? OdinUI331Begin() : 0;
  ULONG active = start && OdinWait333Target() ? OdinWait332Begin(start, 4, (ULONG)lphObjects, cObjects, dwTimeout, (ULONG)fWaitAll, (ULONG)__builtin_return_address(0)) : 0;
  ULONG key334 = start ? OdinKey334WaitBegin() : 0;
  ULONG flowToken453=begin453(4,0,dwTimeout,(ULONG)__builtin_return_address(0));
  OdinCurWaitSet(4,0,cObjects,dwTimeout,(ULONG)__builtin_return_address(0),lphObjects);
  DWORD ret = HMWaitForMultipleObjectsEx(cObjects, (PHANDLE)lphObjects,
                                        fWaitAll, dwTimeout, fAlertable);
  OdinCurWaitClear();
  if(flowToken453) { DWORD saved453=GetLastError(); OdinFlow453End(flowToken453,ret); SetLastError(saved453); }
  if(key334) OdinKey334WaitEnd(key334, start);
  if(active) OdinWait332End(active, ret);
  if(start) OdinUI331End(start, ret == WAIT_TIMEOUT ? 18 : 19, dwTimeout);
  return ret;
}


/*****************************************************************************
 * Name      : HANDLE ConvertToGlobalHandle
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in ConvertToGlobalHandle
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

HANDLE WIN32API ConvertToGlobalHandle(HANDLE hHandle)

//ODINFUNCTION2(HANDLE ConvertToGlobalHandle,
//              HANDLE hHandle,
//              BOOL   fInherit)
{
  return (hHandle);
}

//******************************************************************************
//******************************************************************************
