/* $Id: thread.cpp,v 1.55 2004-05-24 08:56:07 sandervl Exp $ */

/*
 * Win32 Thread API functions
 *
 * TODO: Initialize threadInfo structure during thread creation
 *
 * Copyright 1998 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

/*****************************************************************************
 * Includes                                                                  *
 *****************************************************************************/
#include <odin.h>
#include <odinwrap.h>
#include <os2sel.h>

#include <os2win.h>
#include "odintrace.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "thread.h"
#include <misc.h>
#include <cpuhlp.h>
#include <wprocess.h>
#include "windllbase.h"
#include "winexebase.h"
#include "exceptutil.h"
#include "oslibmisc.h"
#include "oslibdos.h"
#include "oslibmem.h"
#include "oslibthread.h"
#include <handlemanager.h>
#include <codepage.h>
#include <heapstring.h>

#include "hmhandle.h"
#include "hmthread.h"
#include <kbdhook.h>

#include <FastInfoBlocks.h>
#include <custombuild.h>

#define DBG_LOCALLOG    DBG_thread
#include "dbglocal.h"

ODINDEBUGCHANNEL(KERNEL32-THREAD)

extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
static ULONG priorityclass = NORMAL_PRIORITY_CLASS;

#define MQP_INSTANCE_PERMQ              0x00000001 // from os2im.h

// borrowed from ntddk.h
void WINAPI RtlUnwind(
	PEXCEPTION_FRAME,
	LPVOID,
	PEXCEPTION_RECORD,DWORD);

/* Patch 350: opt-in, ODIN-owned canaries. Do not move unknown PE callbacks.
 * These two Win32 threads exercise the real O32/TEB/TLS/PM lifecycle with a
 * 64 KiB native stack, a 1 MiB VirtualAlloc stack and an explicit ExitThread.
 * No global change to the native stack size or the PM wrappers. */
#define HS350_SIZE 0x100000UL
#define HS350_ROUNDS 8
#define HS350_EXCEPTION 0xE3500001UL
#define HS350_PASS(mode) (0x35001000UL | (mode))
#define HS350_FAIL 0x3500F000UL

extern "C" ULONG Odin350NativeTib(volatile ULONG **chain, volatile ULONG **low,
                                  volatile ULONG **top);
extern "C" ULONG Odin350NativeReg(void *frame, int install);
extern "C" ULONG Odin350NativePM(ULONG hab, ULONG *hmq);
extern "C" DWORD odin350StackCall(DWORD top, DWORD (*fn)(void *), void *arg,
                                  DWORD *saveEsp);
extern "C" void odin350StackExit(DWORD nativeEsp, DWORD code) __attribute__((noreturn));
/* Same cdecl/GCC assembler naming convention as fiber.cpp. The saved stack
 * contains only callee-saved registers and the original return address.
 * EBX is preserved by the called C function. A zero EBP starts a new frame
 * chain rather than accidentally walking into the suspended other stack. */
asm(".text\n"
    ".globl _odin350StackCall\n"
    "_odin350StackCall:\n"
    "    pushl %ebp\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    movl 20(%esp), %eax\n"
    "    movl 24(%esp), %edx\n"
    "    movl 28(%esp), %ecx\n"
    "    movl 32(%esp), %edi\n"
    "    movl %esp, (%edi)\n"
    "    movl %esp, %ebx\n"
    "    movl %eax, %esp\n"
    "    andl $-16, %esp\n"
    "    subl $12, %esp\n"
    "    pushl %ecx\n"
    "    xorl %ebp, %ebp\n"
    "    call *%edx\n"
    "    movl %ebx, %esp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    popl %ebp\n"
    "    ret\n"
    ".globl _odin350StackExit\n"
    "_odin350StackExit:\n"
    "    movl 4(%esp), %edx\n"
    "    movl 8(%esp), %eax\n"
    "    movl %edx, %esp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    popl %ebp\n"
    "    ret\n");

/* One persistent slot for each controlled worker. Never expose a pointer to a
 * freed stack to other threads (including concurrent ordinary ExitThread). */
struct Odin350State {
    volatile LONG active;
    TEB *teb;
    volatile ULONG *nativeChain, *nativeLow, *nativeTop;
    ULONG oldNativeChain, oldNativeLow, oldNativeTop;
    PVOID oldWinChain, oldWinLow, oldWinTop;
    ULONG oldFrame;
    ULONG highBase, highTop;
    ULONG highNativeChain, highFrame;
    PVOID highWinChain;
    DWORD nativeEsp;
    USHORT entryFS, winFS;
    DWORD mode, tid, errors, rounds;
    ULONG highAddr, lowAddr, deepAddr, highHandler, lowHandler;
    ULONG highExc, lowExc, unwindCount, checksum, width;
    ULONG setRC, unsetRC, explicitExit, restoreOK;
    BOOL registered;
};
static Odin350State hs350[2];
/* 352: one real PE callback, opt-in. Keep its full native stack for this
 * compatibility test. No global worker selection or stack-size changes. */
static Odin350State hs352;
static volatile int hs352Claimed=0;
static ULONG hs352Callback;
static LPVOID hs352Arg;
static ULONG hs352Bridges;
/* 353: crash breadcrumbs only, no native API or file I/O on high stack. */
static volatile ULONG hs353Phase, hs353Address;
extern "C" void Odin353Snapshot(ULONG *out)
{
    out[0]=hs353Phase; out[1]=hs353Address;
    out[2]=hs352.tid; out[3]=hs352.highBase; out[4]=hs352.highTop;
    out[5]=hs352.nativeEsp; out[6]=hs352Bridges; out[7]=hs352.active;
}
static inline void Odin353Mark(ULONG phase, ULONG addr)
{
    hs353Address=addr;
    __asm__ __volatile__("" ::: "memory");
    hs353Phase=phase;
}
/* 355: never enter the legacy native file logger on the experimental
 * high stack. Record its last event in memory instead. The stack address
 * uniquely identifies the owner without FS changes or any OS call. */
static volatile ULONG hs355Events, hs355Tag[2], hs355Args[3];
extern "C" int Odin355CaptureEvent(const char *tag, ULONG a, ULONG b, ULONG c)
{
    volatile ULONG marker=0;
    ULONG sp=(ULONG)&marker;
    if(!hs352.active || sp<hs352.highBase || sp>=hs352.highTop) return 0;
    ULONG words[2]={0,0};
    for(unsigned i=0;i<8 && tag[i];++i)
        words[i/4] |= ((ULONG)(unsigned char)tag[i]) << ((i%4)*8);
    hs355Tag[0]=words[0]; hs355Tag[1]=words[1];
    hs355Args[0]=a; hs355Args[1]=b; hs355Args[2]=c;
    __asm__ __volatile__("" ::: "memory");
    ++hs355Events;
    return 1;
}
extern "C" void Odin355EventSnapshot(ULONG *out)
{
    out[0]=hs355Events; out[1]=hs355Tag[0]; out[2]=hs355Tag[1];
    out[3]=hs355Args[0]; out[4]=hs355Args[1]; out[5]=hs355Args[2];
}
extern "C" ULONG Odin352NativePMCall(ULONG hab,ULONG which);

static volatile int hs350Started = 0;

static BOOL Odin350InHigh(const Odin350State *s, ULONG address)
{
    return address >= s->highBase && address < s->highTop;
}
static BOOL Odin350InLow(const Odin350State *s, ULONG address)
{
    return address >= s->oldNativeLow && address < s->oldNativeTop;
}
static BOOL Odin350CheckFS(Odin350State *s)
{
    ULONG self, tls, top, low;
    if(GetFS() != s->winFS || GetThreadTEB() != s->teb) return FALSE;
    __asm__ __volatile__("movl %%fs:0x18,%0" : "=r"(self));
    __asm__ __volatile__("movl %%fs:0x2c,%0" : "=r"(tls));
    __asm__ __volatile__("movl %%fs:4,%0" : "=r"(top));
    __asm__ __volatile__("movl %%fs:8,%0" : "=r"(low));
    return self == (ULONG)s->teb && tls == (ULONG)s->teb->tls_ptr &&
           top == (ULONG)s->teb->stack_top && low == (ULONG)s->teb->stack_low;
}

/* These context changes contain no OS calls. There is still a small,
 * experimental asynchronous-exception window around the actual ESP swap. */
static inline void Odin350UseLow(Odin350State *s)
{
    *s->nativeLow = s->oldNativeLow;
    *s->nativeTop = s->oldNativeTop;
    *s->nativeChain = s->oldNativeChain;
    s->teb->stack_low = s->oldWinLow;
    s->teb->stack_top = s->oldWinTop;
    s->teb->except = s->oldWinChain;
    s->teb->o.odin.exceptFrame = s->oldFrame;
    __asm__ __volatile__("" ::: "memory");
}
static inline void Odin350UseHigh(Odin350State *s)
{
    *s->nativeLow = s->highBase;
    *s->nativeTop = s->highTop;
    *s->nativeChain = s->highNativeChain;
    s->teb->stack_low = (PVOID)s->highBase;
    s->teb->stack_top = (PVOID)s->highTop;
    s->teb->except = s->highWinChain;
    s->teb->o.odin.exceptFrame = s->highFrame;
    __asm__ __volatile__("" ::: "memory");
}
static BOOL Odin350LowRestored(const Odin350State *s)
{
    return *s->nativeLow == s->oldNativeLow && *s->nativeTop == s->oldNativeTop &&
           *s->nativeChain == s->oldNativeChain && s->teb->stack_low == s->oldWinLow &&
           s->teb->stack_top == s->oldWinTop && s->teb->except == s->oldWinChain &&
           s->teb->o.odin.exceptFrame == s->oldFrame;
}
static Odin350State *Odin350Current(void)
{
    TEB *teb = GetThreadTEB();
    for(int i=0; i<2; ++i)
        if(hs350[i].active && hs350[i].teb == teb) return &hs350[i];
    if(hs352.active && hs352.teb==teb) return &hs352;
    return NULL;
}

/* Real Win32 SEH dispatcher (RaiseException and RtlUnwind), not a direct call
 * of the handler. EH_UNWINDING / EH_EXIT_UNWIND are bits 2 and 4. */
static DWORD CALLBACK Odin350WinHandler(PEXCEPTION_RECORD rec, PEXCEPTION_FRAME frame,
                                       PCONTEXT ctx, LPVOID dispatcher)
{
    volatile ULONG marker = 0;
    Odin350State *s = Odin350Current();
    if(!s) return 1;                   // ExceptionContinueSearch
    if(rec->ExceptionFlags & 6) {
        if(Odin350InHigh(s, (ULONG)&marker)) ++s->unwindCount;
        return 1;
    }
    if(rec->ExceptionCode != HS350_EXCEPTION) return 1;
    if(Odin350InHigh(s, (ULONG)&marker)) {
        s->highHandler = (ULONG)&marker;
        ++s->highExc;
    } else if(Odin350InLow(s, (ULONG)&marker)) {
        s->lowHandler = (ULONG)&marker;
        ++s->lowExc;
    } else s->errors |= 0x08;
    return 0;                         // ExceptionContinueExecution
}

static ULONG __attribute__((noinline)) Odin350Deep(Odin350State *s, unsigned depth)
{
    volatile BYTE pad[4096];
    ULONG sum = 0;
    unsigned i;
    for(i=0; i<sizeof(pad); ++i) pad[i]=(BYTE)i;
    if(depth) sum=Odin350Deep(s, depth-1);
    else s->deepAddr=(ULONG)&pad[0];
    for(i=0; i<sizeof(pad); ++i) sum+=pad[i];
    return sum;
}

static DWORD Odin350LowBody(void *arg)
{
    Odin350State *s=(Odin350State *)arg;
    volatile ULONG marker=0;
    ULONG hmq=0;
    EXCEPTION_FRAME rec;
    Odin350UseLow(s);
    s->lowAddr=(ULONG)&marker;
    if(!Odin350InLow(s, s->lowAddr) || !Odin350LowRestored(s) ||
       !Odin350CheckFS(s)) s->errors |= 0x10;
    if(!(s->errors & 0x10)) {
        s->width=Odin350NativePM(s->teb->o.odin.hab, &hmq);
        if(!s->width || !hmq || hmq != s->teb->o.odin.hmq) s->errors |= 0x10;
        rec.Prev=(PEXCEPTION_FRAME)s->teb->except;
        rec.Handler=(PEXCEPTION_HANDLER)Odin350WinHandler;
        s->teb->except=&rec;
        RaiseException(HS350_EXCEPTION, 0, 0, NULL);
        if(s->teb->except != &rec) s->errors |= 0x08;
        s->teb->except=rec.Prev;
        if(!Odin350LowRestored(s) || !Odin350CheckFS(s)) s->errors |= 0x10;
    }
    OdinEvent348("HS350_LOW", s->mode, s->lowAddr, s->width);
    Odin350UseHigh(s);
    return 0;
}

/* Test callback executed via the actual AsmCallThreadHandler path. Leave a
 * live Win32 frame across each native bridge. Mode 2 calls the actual
 * exported ExitThread with that same frame still registered. */
static DWORD CALLBACK Odin350ProbeCallback(LPVOID arg)
{
    Odin350State *s=Odin350Current();
    volatile ULONG marker=0;
    EXCEPTION_FRAME rec;
    DWORD scratch=0;
    if(!s || (ULONG)arg != s->mode) return HS350_FAIL | 0x200;
    s->highAddr=(ULONG)&marker;
    if(!Odin350InHigh(s, s->highAddr) || !Odin350CheckFS(s) ||
       GetCurrentThreadId()!=s->tid) s->errors |= 0x01;
    if(OSLibGetTIB(TIB_STACKLOW)!=s->highBase ||
       OSLibGetTIB(TIB_STACKTOP)!=s->highTop) s->errors |= 0x02;
    if(s->errors) return HS350_FAIL | s->errors;
    /* Read the real TLS slot without allocating or modifying a global index. */
    if(TlsGetValue(0) != s->teb->tls_array[0]) s->errors |= 0x20;
    SetLastError(0x3500A55AUL);
    if(GetLastError()!=0x3500A55AUL) s->errors |= 0x20;
    s->checksum=Odin350Deep(s,31);
    if(s->checksum!=32UL*522240UL || !Odin350InHigh(s,s->deepAddr) ||
       s->highAddr < s->deepAddr || s->highAddr-s->deepAddr < 0x10000)
        s->errors |= 0x40;
    if(s->errors) return HS350_FAIL | s->errors;
    rec.Prev=(PEXCEPTION_FRAME)s->teb->except;
    rec.Handler=(PEXCEPTION_HANDLER)Odin350WinHandler;
    s->teb->except=&rec;
    for(unsigned i=0; i<HS350_ROUNDS && !s->errors; ++i) {
        RaiseException(HS350_EXCEPTION, 0, 0, NULL);
        if(s->teb->except!=&rec || s->highExc!=2*i+1) {
            s->errors |= 0x08; break;
        }
        s->highNativeChain=*s->nativeChain;
        s->highWinChain=s->teb->except;
        s->highFrame=s->teb->o.odin.exceptFrame;
        if(s->nativeEsp < s->oldNativeLow+0x4000 || s->nativeEsp >= s->oldNativeTop) {
            s->errors |= 0x10; break;
        }
        odin350StackCall(s->nativeEsp-256, Odin350LowBody, s, &scratch);
        if(*s->nativeChain!=s->highNativeChain || s->teb->except!=&rec ||
           *s->nativeLow!=s->highBase || *s->nativeTop!=s->highTop ||
           !Odin350CheckFS(s) || s->lowExc!=i+1) s->errors |= 0x08;
        RaiseException(HS350_EXCEPTION, 0, 0, NULL);
        if(s->teb->except!=&rec) s->errors |= 0x08;
        /* Two high raises per round; keep counts cumulative. */
        if(s->highExc!=2*(i+1)) s->errors |= 0x08;
        ++s->rounds;
    }
    if(!s->errors && s->mode==2) {
        ExitThread(HS350_PASS(2));       // real RtlUnwind, then native trampoline
        s->errors |= 0x100;             // must never return
    }
    s->teb->except=rec.Prev;
    return s->errors ? HS350_FAIL | s->errors : HS350_PASS(s->mode);
}
extern "C" BOOL Odin350IsProbeCallback(ULONG addr)
{
    return addr==(ULONG)Odin350ProbeCallback;
}

static void Odin350FinishHigh(Odin350State *s)
{
    if(s->registered && *s->nativeChain==s->highFrame) {
        s->unsetRC=Odin350NativeReg((void *)s->highFrame, 0);
        if(s->unsetRC || *s->nativeChain!=0xffffffffUL) s->errors |= 0x04;
        else s->registered=FALSE;
    } else if(s->registered || *s->nativeChain!=0xffffffffUL) {
        s->registered=TRUE;             // uncertain registration: do not free
        s->errors |= 0x04;
    }
    if(s->teb->except!=(PVOID)-1) s->errors |= 0x08;
    Odin350UseLow(s);
}

static DWORD Odin350HighBody(void *arg)
{
    Odin350State *s=(Odin350State *)arg;
    EXCEPTION_FRAME nativeFrame;
    DWORD rc;
    nativeFrame.Prev=NULL;
    nativeFrame.Handler=((EXCEPTION_FRAME *)s->oldFrame)->Handler;
    s->highFrame=(ULONG)&nativeFrame;
    s->highNativeChain=0xffffffffUL;
    s->highWinChain=(PVOID)-1;
    if(s->mode==3) Odin353Mark(3,(ULONG)&nativeFrame);
    Odin350UseHigh(s);
    if(s->mode==3) Odin353Mark(4,(ULONG)&nativeFrame);
    s->setRC=Odin350NativeReg(&nativeFrame, 1);
    if(s->mode==3) Odin353Mark(5,s->setRC);
    s->registered=(s->setRC==0 || *s->nativeChain!=0xffffffffUL);
    if(s->setRC || *s->nativeChain!=(ULONG)&nativeFrame) {
        s->errors |= 0x04;
        Odin350FinishHigh(s);
        return HS350_FAIL | s->errors;
    }
    if(s->mode==3) {
        volatile ULONG marker=0;
        Odin353Mark(6,(ULONG)&marker);
        rc=AsmCallThreadHandler(TRUE,hs352Callback,hs352Arg);
        Odin353Mark(7,rc);
    } else
        rc=AsmCallThreadHandler(FALSE,(ULONG)Odin350ProbeCallback,(LPVOID)s->mode);
    RtlUnwind(NULL,0,0,0);
    Odin350FinishHigh(s);
    return rc;
}

/* Called only AFTER the existing ExitThread RtlUnwind. This branch is solely
 * for our controlled callback; no general ExitThread behaviour is changed.
 * Return via the saved native ESP, not by freeing the currently used stack. */
static void Odin350ExitIfProbe(DWORD code)
{
    volatile ULONG marker=0;
    if(!hs350[0].active && !hs350[1].active && !hs352.active) return;
    Odin350State *s=Odin350Current();
    if(!s || !Odin350InHigh(s,(ULONG)&marker)) return;
    s->explicitExit=1;
    if(s->mode!=3 && (s->mode!=2 || s->unwindCount!=1)) s->errors |= 0x100;
    if(s->mode==3) Odin353Mark(12,code);
    Odin350FinishHigh(s);
    odin350StackExit(s->nativeEsp,code);
}

static DWORD Odin350RunProbe(TEB *teb, DWORD mode)
{
    if(mode<1 || mode>2) return HS350_FAIL | 0x200;
    Odin350State *s=&hs350[mode-1];
    DWORD rc=HS350_FAIL | 0x200, oldError=GetLastError();
    ULONG nr;
    memset(s,0,sizeof(*s));
    s->mode=mode;
    s->teb=teb;
    s->tid=GetCurrentThreadId();
    s->entryFS=GetFS();
    s->oldWinLow=teb->stack_low;
    s->oldWinTop=teb->stack_top;
    s->oldWinChain=teb->except;
    s->oldFrame=teb->o.odin.exceptFrame;
    s->setRC=s->unsetRC=0xffffffffUL;
    nr=Odin350NativeTib(&s->nativeChain,&s->nativeLow,&s->nativeTop);
    if(nr || !s->oldFrame) {
        OdinEvent348("HS350_SETUPFAIL",mode,nr,s->oldFrame);
        SetLastError(oldError);
        return rc;
    }
    s->oldNativeChain=*s->nativeChain;
    s->oldNativeLow=*s->nativeLow;
    s->oldNativeTop=*s->nativeTop;
    if(s->oldNativeTop<=s->oldNativeLow || s->oldNativeTop>=0x20000000UL ||
       !Odin350InLow(s,s->oldFrame) ||
       !Odin350InLow(s,s->oldNativeChain)) {
        OdinEvent348("HS350_SETUPFAIL",mode,s->oldNativeLow,s->oldNativeTop);
        SetLastError(oldError);
        return rc;
    }
    OdinEvent348("HS350_NATIVE",mode,s->oldNativeLow,s->oldNativeTop);
    s->highBase=(ULONG)VirtualAlloc(NULL,HS350_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    s->highTop=s->highBase+HS350_SIZE;
    OdinEvent348("HS350_ALLOC",mode,s->highBase,HS350_SIZE);
    if(s->highBase<0x20000000UL || (s->highBase&0xffff) || s->highTop<=s->highBase) {
        if(s->highBase) VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
        OdinEvent348("HS350_SETUPFAIL",mode,s->highBase,GetLastError());
        SetLastError(oldError);
        return rc;
    }
    DWORD cb=HS350_SIZE, fl=0;
    DWORD memrc=OSLibDosQueryMem((PVOID)s->highBase,&cb,&fl);
    if(memrc || cb<HS350_SIZE ||
       (fl&(PAG_COMMIT|PAG_READ|PAG_WRITE))!=(PAG_COMMIT|PAG_READ|PAG_WRITE)) {
        OdinEvent348("HS350_MEMFAIL",mode,memrc,fl);
        VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
        SetLastError(oldError);
        return rc;
    }
    /* Internal LX callback, but explicitly exercise the PE/Win32 FS selector. */
    SetWin32TIB(TIB_SWITCH_FORCE_WIN32);
    s->winFS=GetFS();
    if(s->winFS!=teb->teb_sel || !Odin350CheckFS(s)) {
        OdinEvent348("HS350_SETUPFAIL",mode,s->winFS,teb->teb_sel);
        SetFS(s->entryFS);
        VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
        SetLastError(oldError);
        return rc;
    }
    OdinEvent348("HS350_ENTER",mode,s->oldFrame,s->winFS);
    __sync_synchronize();
    s->active=1;
    rc=odin350StackCall(s->highTop,Odin350HighBody,s,&s->nativeEsp);
    s->active=0;
    __sync_synchronize();
    s->restoreOK=Odin350LowRestored(s) && Odin350CheckFS(s);
    if(!s->restoreOK) {
        s->errors |= 0x80;
        Odin350UseLow(s);               // best-effort recovery before low cleanup
    }
    SetFS(s->entryFS);
    if(s->rounds!=HS350_ROUNDS || s->highExc!=2*HS350_ROUNDS || s->lowExc!=HS350_ROUNDS)
        s->errors |= 0x08;
    if((mode==2 && (!s->explicitExit || s->unwindCount!=1)) ||
       (mode==1 && (s->explicitExit || s->unwindCount))) s->errors |= 0x100;
    OdinEvent348("HS350_HIGH",mode,s->highAddr,s->deepAddr);
    OdinEvent348("HS350_DEEP",mode,s->checksum,s->rounds);
    OdinEvent348("HS350_EXCADDR",mode,s->highHandler,s->lowHandler);
    OdinEvent348("HS350_SEH",mode,s->highExc,s->lowExc);
    OdinEvent348("HS350_UNWIND",mode,s->explicitExit,s->unwindCount);
    OdinEvent348("HS350_REG",mode,s->setRC,s->unsetRC);
    OdinEvent348("HS350_RESTORE",mode,s->restoreOK,s->errors);
    /* Never release if a native exception registration may still refer to it. */
    BOOL freed=FALSE;
    if(s->restoreOK && !s->registered)
        freed=VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
    if(!freed) s->errors |= 0x80;
    OdinEvent348("HS350_FREE",mode,s->highBase,freed);
    if(rc!=HS350_PASS(mode) && !s->errors) s->errors |= 0x200;
    rc=s->errors ? HS350_FAIL | s->errors : HS350_PASS(mode);
    OdinEvent348("HS350_RESULT",mode,rc,s->errors);
    SetLastError(oldError);
    return rc;
}

/* HS363: single-owner in-memory bridge history. No OS calls here. */
static ULONG hs363Ring[64][10], hs363Frozen[64][10];
static ULONG hs363Seq, hs363FrozenCount, hs363FrozenSeq, hs363FrozenPhase;
static ULONG hs363Check(BOOL high)
{
    volatile ULONG local=0;
    Odin350State *s=&hs352;
    ULONG bad=0;
    if(GetFS()!=s->winFS) bad|=1;
    if(high ? !Odin350InHigh(s,(ULONG)&local) : !Odin350InLow(s,(ULONG)&local)) bad|=2;
    if(*s->nativeLow!=(high?s->highBase:s->oldNativeLow) ||
       *s->nativeTop!=(high?s->highTop:s->oldNativeTop)) bad|=4;
    if(s->teb->stack_low!=(high?(PVOID)s->highBase:s->oldWinLow) ||
       s->teb->stack_top!=(high?(PVOID)s->highTop:s->oldWinTop)) bad|=8;
    if(high && (*s->nativeChain!=s->highNativeChain || s->teb->except!=s->highWinChain ||
       s->teb->o.odin.exceptFrame!=s->highFrame)) bad|=16;
    return bad;
}
static void hs363Record(ULONG stage,ULONG fn,ULONG tag,ULONG rc,BOOL high)
{
    ULONG seq=++hs363Seq;
    ULONG *r=hs363Ring[(seq-1)&63];
    r[0]=seq; r[1]=hs352Bridges; r[2]=stage; r[3]=fn; r[4]=tag;
    r[5]=rc; r[6]=GetFS(); r[7]=hs363Check(high);
    r[8]=*hs352.nativeChain; r[9]=(ULONG)hs352.teb->except;
}
extern "C" ULONG Odin363Freeze(void)
{
    volatile ULONG local=0;
    if(!hs352.active || (!Odin350InHigh(&hs352,(ULONG)&local) &&
       !Odin350InLow(&hs352,(ULONG)&local))) return 0;
    hs363FrozenSeq=hs363Seq; hs363FrozenPhase=hs353Phase;
    hs363FrozenCount=hs363Seq<64?hs363Seq:64;
    for(ULONG i=0;i<hs363FrozenCount;++i) {
        ULONG slot=(hs363Seq-hs363FrozenCount+i)&63;
        for(ULONG j=0;j<10;++j) hs363Frozen[i][j]=hs363Ring[slot][j];
    }
    return 1;
}
extern "C" ULONG Odin363Frozen(ULONG index,ULONG *out)
{
    if(index>=hs363FrozenCount) return 0;
    for(ULONG j=0;j<10;++j) out[j]=hs363Frozen[index][j];
    return 1;
}
extern "C" void Odin363Header(ULONG *out)
{ out[0]=hs363FrozenSeq; out[1]=hs363FrozenPhase; out[2]=hs363FrozenCount; }

/* Only the two kernel32 PM sent-message helpers use this bridge. Other
 * PM/legacy entry points remain unmodified. Nested calls already on the
 * low stack take the native path without resetting its exception chain. */
struct Odin352PMArgs { ULONG hab,which; };
static DWORD Odin352LowPM(void *arg)
{
    Odin352PMArgs *a=(Odin352PMArgs *)arg;
    Odin350UseLow(&hs352);
    Odin353Mark(9,a->which);
    hs363Record(2,0,a->which,0,FALSE);
    DWORD rc=Odin352NativePMCall(a->hab,a->which);
    Odin353Mark(10,rc);
    hs363Record(3,0,a->which,rc,FALSE);
    Odin350UseHigh(&hs352);
    return rc;
}
extern "C" int Odin352TryPM(ULONG hab,ULONG which,ULONG *result)
{
    volatile ULONG marker=0;
    if(!hs352.active || !Odin350InHigh(&hs352,(ULONG)&marker)) return 0;
    if(GetThreadTEB()!=hs352.teb || hs352.nativeEsp < hs352.oldNativeLow+0x4000 ||
       hs352.nativeEsp>=hs352.oldNativeTop) return 0;
    Odin352PMArgs a;
    DWORD scratch=0;
    a.hab=hab; a.which=which;
    hs352.highNativeChain=*hs352.nativeChain;
    hs352.highWinChain=hs352.teb->except;
    hs352.highFrame=hs352.teb->o.odin.exceptFrame;
    ++hs352Bridges;
    Odin353Mark(8,which);
    hs363Record(1,0,which,0,TRUE);
    *result=odin350StackCall(hs352.nativeEsp-256,Odin352LowPM,&a,&scratch);
    Odin353Mark(11,*result);
    hs363Record(4,0,which,*result,TRUE);
    return 1;
}

/* HS356: use the existing native bridge for filesystem calls. */
struct Odin356Args { DWORD (*fn)(void *); void *arg; ULONG tag; };
static DWORD Odin356Low(void *arg)
{
    Odin356Args *a=(Odin356Args *)arg;
    Odin350UseLow(&hs352);
    Odin353Mark(15,1);
    hs363Record(2,(ULONG)a->fn,a->tag,0,FALSE);
    DWORD rc=a->fn(a->arg);
    Odin353Mark(16,rc);
    hs363Record(3,(ULONG)a->fn,a->tag,rc,FALSE);
    Odin350UseHigh(&hs352);
    return rc;
}
extern "C" int Odin363TryLow(DWORD (*fn)(void *),void *arg,DWORD *result,ULONG tag)
{
    volatile ULONG marker=0;
    if(!hs352.active || !Odin350InHigh(&hs352,(ULONG)&marker)) return 0;
    if(GetThreadTEB()!=hs352.teb || hs352.nativeEsp < hs352.oldNativeLow+0x4000 ||
       hs352.nativeEsp>=hs352.oldNativeTop) return 0;
    Odin356Args a; DWORD scratch=0;
    a.fn=fn; a.arg=arg; a.tag=tag;
    hs352.highNativeChain=*hs352.nativeChain;
    hs352.highWinChain=hs352.teb->except;
    hs352.highFrame=hs352.teb->o.odin.exceptFrame;
    ++hs352Bridges;
    Odin353Mark(14,1);
    hs363Record(1,(ULONG)fn,tag,0,TRUE);
    *result=odin350StackCall(hs352.nativeEsp-256,Odin356Low,&a,&scratch);
    Odin353Mark(17,*result);
    hs363Record(4,(ULONG)fn,tag,*result,TRUE);
    return 1;
}
extern "C" int Odin356TryLow(DWORD (*fn)(void *),void *arg,DWORD *result)
{ return Odin363TryLow(fn,arg,result,0); }

/* Return FALSE only before running application code; caller retains the
 * original native-stack path. Once entered, never run callback twice. */
static BOOL Odin352Run(TEB *teb, ULONG callback, LPVOID arg, DWORD *result)
{
    const char *e=getenv("ODIN_HISTACK_TID");
    if(!e || !*e || hs352Claimed || callback!=0x2242F480UL) return FALSE;
    char *end=NULL;
    ULONG wanted=strtoul(e,&end,16);
    if(!wanted || !end || *end || (GetCurrentThreadId()&0xffffUL)!=wanted) return FALSE;
    if(__sync_lock_test_and_set(&hs352Claimed,1)) return FALSE;
    DWORD oldError=GetLastError();
    Odin350State *s=&hs352;
    memset(s,0,sizeof(*s));
    s->mode=3; s->teb=teb; s->tid=GetCurrentThreadId();
    Odin353Mark(1,callback);
    s->entryFS=GetFS(); s->winFS=s->entryFS;
    s->oldWinLow=teb->stack_low; s->oldWinTop=teb->stack_top;
    s->oldWinChain=teb->except; s->oldFrame=teb->o.odin.exceptFrame;
    s->setRC=s->unsetRC=0xffffffffUL;
    ULONG nr=Odin350NativeTib(&s->nativeChain,&s->nativeLow,&s->nativeTop);
    if(nr || !s->oldFrame || s->winFS!=teb->teb_sel || !Odin350CheckFS(s)) {
        OdinEvent348("HS352_SKIP",callback,nr,1); SetLastError(oldError); return FALSE;
    }
    s->oldNativeChain=*s->nativeChain; s->oldNativeLow=*s->nativeLow; s->oldNativeTop=*s->nativeTop;
    if(s->oldNativeTop<=s->oldNativeLow || s->oldNativeTop>=0x20000000UL ||
       !Odin350InLow(s,s->oldFrame) || !Odin350InLow(s,s->oldNativeChain)) {
        OdinEvent348("HS352_SKIP",callback,s->oldNativeLow,2); SetLastError(oldError); return FALSE;
    }
    s->highBase=(ULONG)VirtualAlloc(NULL,HS350_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    s->highTop=s->highBase+HS350_SIZE;
    DWORD cb=HS350_SIZE,fl=0;
    if(s->highBase<0x20000000UL || (s->highBase&0xffff) || s->highTop<=s->highBase ||
       OSLibDosQueryMem((PVOID)s->highBase,&cb,&fl) || cb<HS350_SIZE ||
       (fl&(PAG_COMMIT|PAG_READ|PAG_WRITE))!=(PAG_COMMIT|PAG_READ|PAG_WRITE)) {
        if(s->highBase) VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
        OdinEvent348("HS352_SKIP",callback,s->highBase,3); SetLastError(oldError); return FALSE;
    }
    hs352Callback=callback; hs352Arg=arg; hs352Bridges=0;
    OdinEvent348("HS353_ENTER",callback,s->highBase,s->oldNativeTop-s->oldNativeLow);
    SetLastError(oldError);
    Odin353Mark(2,s->highBase);
    __sync_synchronize(); s->active=1;
    *result=odin350StackCall(s->highTop,Odin350HighBody,s,&s->nativeEsp);
    Odin353Mark(13,*result);
    s->active=0; __sync_synchronize();
    DWORD callbackError=GetLastError();
    s->restoreOK=Odin350LowRestored(s) && Odin350CheckFS(s);
    if(!s->restoreOK) { s->errors|=0x80; Odin350UseLow(s); }
    SetFS(s->entryFS);
    BOOL freed=FALSE;
    if(s->restoreOK && !s->registered) freed=VirtualFree((PVOID)s->highBase,0,MEM_RELEASE);
    OdinEvent348("HS353_DONE",*result,s->errors,hs352Bridges);
    OdinEvent348("HS353_FREE",s->highBase,freed,s->restoreOK);
    SetLastError(callbackError);
    return TRUE;
}

static void Odin350StartProbes(void)
{
    if(hs350Started || fExitProcess) return;
    if(__sync_lock_test_and_set(&hs350Started,1)) return;
    const char *e=getenv("ODIN_HISTACK");
    if(!e || strcmp(e,"1")) return;
    DWORD oldError=GetLastError();
    ULONG passed=0;
    OdinEvent348("HS350_BEGIN",2,0x10000,HS350_SIZE);
    for(DWORD mode=1; mode<=2 && !fExitProcess; ++mode) {
        DWORD tid=0, ec=STILL_ACTIVE, resume, start;
        HANDLE h=CreateThread(NULL,0x10000,Odin350ProbeCallback,(LPVOID)mode,
                              CREATE_SUSPENDED|STACK_SIZE_PARAM_IS_A_RESERVATION,&tid);
        OdinEvent348("HS350_CREATE",mode,(ULONG)h,tid);
        if(!h) break;
        resume=ResumeThread(h);
        OdinEvent348("HS350_RESUME",mode,resume,0);
        if(resume==0xffffffffUL) break; // don't kill/free an unconfirmed live thread
        start=GetTickCount();
        BOOL got=FALSE;
        unsigned polls=0;
        do {
            got=GetExitCodeThread(h,&ec);
            if(!got || ec!=STILL_ACTIVE || fExitProcess) break;
            Sleep(10);
        } while(++polls<1000 && (DWORD)(GetTickCount()-start)<10000UL);
        OdinEvent348("HS350_JOIN",mode,ec,got);
        if(!got || ec==STILL_ACTIVE) break; // timeout: handle stays valid until process exit
        BOOL closed=CloseHandle(h);
        OdinEvent348("HS350_CLOSE",mode,closed,0);
        if(ec!=HS350_PASS(mode) || !closed) break;
        ++passed;
    }
    OdinEvent348("HS350_SUM",passed,2,passed==2);
    SetLastError(oldError);
}

//******************************************************************************
//******************************************************************************
HANDLE WIN32API CreateThread(LPSECURITY_ATTRIBUTES  lpsa,
                             DWORD                  cbStack,
                             LPTHREAD_START_ROUTINE lpStartAddr,
                             LPVOID                 lpvThreadParm,
                             DWORD                  fdwCreate,
                             LPDWORD                lpIDThread)
{
    // patch 350 (diagnostic): why does LibreOffice's _beginthreadex fail?
    OdinTrace("CT350-in", "", (DWORD)lpStartAddr, cbStack);
    OdinTrace("CT350-fl", "", fdwCreate, (DWORD)lpIDThread);
    HANDLE hRet = HMCreateThread(lpsa, cbStack, lpStartAddr, lpvThreadParm, fdwCreate, lpIDThread);
    OdinTrace("CT350-out", "", (DWORD)hRet, hRet ? 0 : GetLastError());
    return hRet;
}
/*****************************************************************************
 * Name      : HMCreateThread
 * Purpose   : router function for CreateThread
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
HANDLE HMCreateThread(LPSECURITY_ATTRIBUTES  lpsa,
                      DWORD                  cbStack,
                      LPTHREAD_START_ROUTINE lpStartAddr,
                      LPVOID                 lpvThreadParm,
                      DWORD                  fdwCreate,
                      LPDWORD                lpIDThread,
                      BOOL                   fRegisterThread)
{
  HMDeviceHandler *pDeviceHandler;         /* device handler for this handle */
  PHMHANDLE       pHandle;
  HANDLE          rc;                                     /* API return code */

  SetLastError(ERROR_SUCCESS);

  pHandle = HMHandleGetFreePtr(HMTYPE_THREAD);                         /* get free handle */
  if (pHandle == NULL)                            /* oops, no free handles ! */
  {
    OdinTrace("CT350-nohandle", "", 0, 0);
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);      /* use this as error message */
    return 0; //according to MSDN
  }

  /* call the device handler */
  rc = pHandle->pDeviceHandler->CreateThread(&pHandle->hmHandleData,
                                    lpsa,  cbStack, lpStartAddr,
                                    lpvThreadParm, fdwCreate, lpIDThread, fRegisterThread);

  if (rc == 0)     /* oops, creation failed within the device handler */
  {
      HMHandleFree(pHandle->hmHandleData.hWin32Handle);
      return 0;                                           /* signal error */
  }

  return pHandle->hmHandleData.hWin32Handle;
}
/*****************************************************************************
 *****************************************************************************/
HANDLE WIN32API OpenThread(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwThreadId)
{
    dprintf(("KERNEL32: OpenThread(%08xh, %08xh, %08xh) not implemented\n",
             dwDesiredAccess, bInheritHandle, dwThreadId));
    return NULL;
}
/*****************************************************************************
 * Name      : HMGetThreadPriority
 * Purpose   : router function for GetThreadPriority
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
INT WIN32API GetThreadPriority(HANDLE hThread)
{
  INT       lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return -1; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->GetThreadPriority(hThread, &pHMHandle->hmHandleData);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMSuspendThread
 * Purpose   : router function for SuspendThread
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
DWORD WIN32API SuspendThread(HANDLE hThread)
{
  HANDLE    lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                         /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return -1; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->SuspendThread(hThread, &pHMHandle->hmHandleData);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMSetThreadPriority
 * Purpose   : router function for SetThreadPriority
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API SetThreadPriority(HANDLE hThread, int priority)
{
  BOOL      lpResult;                   /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }
  lpResult = pHMHandle->pDeviceHandler->SetThreadPriority(hThread, &pHMHandle->hmHandleData, priority);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMGetThreadContext
 * Purpose   : router function for GetThreadContext
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API GetThreadContext(HANDLE hThread, CONTEXT *lpContext)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->GetThreadContext(hThread, &pHMHandle->hmHandleData, lpContext);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMSetThreadContext
 * Purpose   : router function for SetThreadContext
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API SetThreadContext(HANDLE hThread, const CONTEXT *lpContext)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }
  lpResult = pHMHandle->pDeviceHandler->SetThreadContext(hThread, &pHMHandle->hmHandleData, lpContext);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMGetThreadTimes
 * Purpose   : router function for HMGetThreadTimes
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API GetThreadTimes(HANDLE hThread, LPFILETIME lpCreationTime,
                      LPFILETIME lpExitTime, LPFILETIME lpKernelTime,
                      LPFILETIME lpUserTime)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->GetThreadTimes(hThread, &pHMHandle->hmHandleData,
                                                       lpCreationTime, lpExitTime,
                                                       lpKernelTime, lpUserTime);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMTerminateThread
 * Purpose   : router function for TerminateThread
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API TerminateThread(HANDLE hThread, DWORD exitcode)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->TerminateThread(hThread, &pHMHandle->hmHandleData, exitcode);

  return (lpResult);                                  /* deliver return code */
}
/*****************************************************************************
 * Name      : HMResumeThread
 * Purpose   : router function for ResumeThread
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
DWORD WIN32API ResumeThread(HANDLE hThread)
{
  DWORD     lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                 /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    //Not a handle manager handle: could be the main thread handle that
    //CreateProcess returned (created with CREATE_SUSPENDED). Those are plain
    //Open32 handles, so pass the call on to Open32.
    lpResult = O32_ResumeThread(hThread);
    OdinTrace("RES283-o32", "", (DWORD)hThread, lpResult);
    if(lpResult != -1) {
        SetLastError(ERROR_SUCCESS);
        return lpResult;
    }
    SetLastError(ERROR_INVALID_HANDLE);
    return -1;
  }

  lpResult = pHMHandle->pDeviceHandler->ResumeThread(hThread, &pHMHandle->hmHandleData);
  OdinTrace("RES283-hm", "", (DWORD)hThread, lpResult);

  return (lpResult);                                  /* deliver return code */
}

/*****************************************************************************
 * Name      : HMGetExitCodeThread
 * Purpose   : router function for GetExitCodeThread
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
BOOL WIN32API GetExitCodeThread(HANDLE hThread, LPDWORD lpExitCode)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }

  lpResult = pHMHandle->pDeviceHandler->GetExitCodeThread(hThread, &pHMHandle->hmHandleData, lpExitCode);

  return (lpResult);                                  /* deliver return code */
}

/*****************************************************************************
 * Name      : HMSetThreadTerminated
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
void HMSetThreadExitCode672(HANDLE hThread, DWORD exitcode);   //hmthread.cpp

BOOL HMSetThreadTerminated(HANDLE hThread)
{
  BOOL      lpResult;                /* result from the device handler's API */
  PHMHANDLE pHMHandle;       /* pointer to the handle structure in the table */

  SetLastError(ERROR_SUCCESS);
                                                          /* validate handle */
  pHMHandle = HMHandleQueryPtr(hThread);              /* get the index */
  if (pHMHandle == NULL)                                     /* error ? */
  {
    return FALSE; //last error set by HMHandleQueryPtr (ERROR_INVALID_HANDLE)
  }
  lpResult = pHMHandle->pDeviceHandler->SetThreadTerminated(hThread, &pHMHandle->hmHandleData);

  return (lpResult);                                  /* deliver return code */
}

//******************************************************************************
//******************************************************************************
DWORD WIN32API GetCurrentThreadId()
{
    // check cached identifier
    TEB *teb = GetThreadTEB();
    if(teb != NULL && teb->o.odin.threadId != 0xFFFFFFFF)
    {
        // this is set in InitializeTIB() already.
        return teb->o.odin.threadId;
    }

////  dprintf(("GetCurrentThreadId\n"));
    return MAKE_THREADID(O32_GetCurrentProcessId(), O32_GetCurrentThreadId());
}
//******************************************************************************
//******************************************************************************
HANDLE WIN32API GetCurrentThread()
{
    TEB *teb;

    teb = GetThreadTEB();
    if(teb == 0) {
        DebugInt3();
        SetLastError(ERROR_INVALID_HANDLE); //todo
        return 0;
    }
    return teb->o.odin.hThread;
}
//******************************************************************************
// these two debugging functions allow access to a
// calldepth counter inside the TEB block of each thread
//******************************************************************************
ULONG WIN32API dbg_GetThreadCallDepth()
{
#ifdef DEBUG
  TEB *teb;

  teb = GetThreadTEB();
  if(teb == NULL)
    return 0;
  else
    return teb->o.odin.dbgCallDepth;
#else
  return 0;
#endif
}
//******************************************************************************
//******************************************************************************
void WIN32API dbg_IncThreadCallDepth()
{
#ifdef DEBUG
  TEB *teb;

  teb = GetThreadTEB();
  if(teb != NULL)
    teb->o.odin.dbgCallDepth++;
#endif
}
//******************************************************************************
#define MAX_CALLSTACK_SIZE 128
#ifdef DEBUG
static const char *pszLastCaller = NULL;
#endif
//******************************************************************************
void WIN32API dbg_ThreadPushCall(const char *pszCaller)
{
#ifdef DEBUG
  TEB *teb;

  // embedded dbg_IncThreadCallDepth
  teb = GetThreadTEB();
  if(teb == NULL)
    return;

  // add caller name to call stack trace
  int iIndex = teb->o.odin.dbgCallDepth;

  // allocate callstack on demand
  if (teb->o.odin.arrstrCallStack == NULL)
    teb->o.odin.arrstrCallStack = (PVOID*)malloc( sizeof(LPSTR) * MAX_CALLSTACK_SIZE);

  // insert entry
  if (iIndex < MAX_CALLSTACK_SIZE)
    teb->o.odin.arrstrCallStack[iIndex] = (PVOID)pszCaller;

  teb->o.odin.dbgCallDepth++;

  pszLastCaller = pszCaller;
#endif
}
//******************************************************************************
//******************************************************************************
void WIN32API dbg_DecThreadCallDepth()
{
#ifdef DEBUG
  TEB *teb;

  teb = GetThreadTEB();
  if(teb != NULL)
    --(teb->o.odin.dbgCallDepth);
#endif
}
//******************************************************************************
//******************************************************************************
void WIN32API dbg_ThreadPopCall()
{
#ifdef DEBUG
  TEB *teb;

  // embedded dbg_DecThreadCallDepth
  teb = GetThreadTEB();
  if(teb == NULL)
    return;

  --(teb->o.odin.dbgCallDepth);

  // add caller name to call stack trace
  int iIndex = teb->o.odin.dbgCallDepth;

  // insert entry
  if (teb->o.odin.arrstrCallStack)
    if (iIndex < MAX_CALLSTACK_SIZE)
      teb->o.odin.arrstrCallStack[iIndex] = NULL;
#endif
}
//******************************************************************************
//******************************************************************************
char* WIN32API dbg_GetLastCallerName()
{
#ifdef DEBUG
  // retrieve last caller name from stack
  TEB *teb;

  // embedded dbg_DecThreadCallDepth
  teb = GetThreadTEB();
  if(teb != NULL)
  {
    int iIndex = teb->o.odin.dbgCallDepth - 1;
    if ( (iIndex > 0) &&
         (iIndex < MAX_CALLSTACK_SIZE) )
    {
      return (char*)teb->o.odin.arrstrCallStack[iIndex];
    }
  }
#endif

  return NULL;
}
//******************************************************************************
//******************************************************************************
VOID WIN32API ExitThread(DWORD exitcode)
{
    EXCEPTION_FRAME *exceptFrame;
    TEB             *teb;

    OdinTrace("ExitThread", NULL, exitcode, (DWORD)__builtin_return_address(0));
    dprintf(("ExitThread %x (%x)", GetCurrentThread(), exitcode));

    // make sure the Win32 exception stack (if there is still any) is unwound
    // before we destroy internal structures including the Win32 TIB
    RtlUnwind(NULL, 0, 0, 0);

    Odin350ExitIfProbe(exitcode);
    OdinEvent348("HS351_EXIT", (DWORD)__builtin_return_address(0), exitcode, 0);

    teb = GetThreadTEB();
    if(teb != 0) {
         exceptFrame = (EXCEPTION_FRAME *)teb->o.odin.exceptFrame;
    }
    else DebugInt3();

    HMSetThreadExitCode672(GetCurrentThread(), exitcode);
    HMSetThreadTerminated(GetCurrentThread());
    Win32DllBase::detachThreadFromAllDlls();    //send DLL_THREAD_DETACH message to all dlls
    Win32DllBase::tlsDetachThreadFromAllDlls(); //destroy TLS structures of all dlls
    if(WinExe)  WinExe->tlsDetachThread();      //destroy TLS structure of main exe

    if(teb) DestroyTEB(teb);

    if(exceptFrame) OS2UnsetExceptionHandler((void *)exceptFrame);

    O32_ExitThread(exitcode);
}
/*****************************************************************************
 * Name      : DWORD SetThreadAffinityMask
 * Purpose   : The SetThreadAffinityMask function sets a processor affinity
 *             mask for a specified thread.
 *             A thread affinity mask is a bit vector in which each bit
 *             represents the processors that a thread is allowed to run on.
 *             A thread affinity mask must be a proper subset of the process
 *             affinity mask for the containing process of a thread. A thread
 *             is only allowed to run on the processors its process is allowed to run on.
 * Parameters: HANDLE hThread              handle to the thread of interest
 *             DWORD  dwThreadAffinityMask a thread affinity mask
 * Variables :
 * Result    : TRUE / FALSE
 * Remark    :
 * Status    : Fully functional
 *
 * Author    : SvL
 *****************************************************************************/

DWORD WIN32API SetThreadAffinityMask(HANDLE hThread,
                                     DWORD  dwThreadAffinityMask)
{
    dprintf(("KERNEL32: SetThreadAffinityMask(%08xh,%08xh)", hThread, dwThreadAffinityMask));

    if(hThread != GetCurrentThread()) {
        dprintf(("WARNING: Setting the affinity mask for another thread than the current one is not supported!!"));
        return FALSE;
    }
    {
        BOOL  r;
        DWORD sysMask = 0;
        OSLibDosQueryAffinity(MASK_SYSTEM, &sysMask);
        OdinTrace("SetThreadAffinityMask", NULL, dwThreadAffinityMask, sysMask);
        /* only processors that exist: a mask with others (or none of them) is ignored,
           as Windows fails it, instead of handing it to the kernel */
        if(sysMask && (dwThreadAffinityMask & sysMask) == 0) {
            OdinTrace("SetThreadAffinityMask-skip", NULL, dwThreadAffinityMask, sysMask);
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        if(sysMask) dwThreadAffinityMask &= sysMask;
        /* OS/2 (seen on ArcaOS in VirtualBox with 2 CPUs) hangs for good inside
         * DosSetThreadAffinity when the mask leaves out processor 0, e.g. 2 = only CPU 1:
         * the thread stays in the kernel and the process cannot even be killed.
         * Monster Truck Madness pins itself to each CPU in turn at start (1, then 2).
         * Such masks are accepted but not handed to the kernel; the thread keeps
         * running where it may (for a program this is no visible difference). */
        if(!(dwThreadAffinityMask & 1)) {
            OdinTrace("SetThreadAffinityMask-emulated", NULL, dwThreadAffinityMask, sysMask);
            SetLastError(ERROR_SUCCESS);
            return TRUE;
        }
        r = OSLibDosSetThreadAffinity(dwThreadAffinityMask);
        OdinTrace("SetThreadAffinityMask-done", NULL, dwThreadAffinityMask, r);
        return r;
    }
}
//******************************************************************************
//******************************************************************************
extern "C" unsigned long long OdinStWaitBegin(unsigned long ms);                 /* hangdump.cpp (patch 314) */
extern "C" void OdinStWaitEnd(unsigned long long t0, unsigned long ms, int kind, int timedOut);
extern "C" int  OdinHrtSleep(unsigned long ms);
VOID WIN32API Sleep(DWORD mSecs)
{
    unsigned long long t0;
    dprintf2(("KERNEL32: Sleep %d", mSecs));
    t0 = OdinStWaitBegin(mSecs);
    if(!OdinHrtSleep(mSecs))            //1..30 ms with TIMER0 (patch 317)
        OSLibDosSleep(mSecs);
    OdinStWaitEnd(t0, mSecs, 1, 1);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetPriorityClass(HANDLE hProcess)
{
    dprintf(("KERNEL32: GetPriorityClass %x", hProcess));
    return priorityclass;
//    return O32_GetPriorityClass(hProcess);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API SetPriorityClass(HANDLE hProcess, DWORD dwPriority)
{
    dprintf(("KERNEL32: SetPriorityClass %x %x", hProcess, dwPriority));
    priorityclass = dwPriority;
    return TRUE;
//    return O32_SetPriorityClass(hProcess, dwPriority);
}
//******************************************************************************
//******************************************************************************
/*****************************************************************************
 * Name      : BOOL SetThreadPriorityBoost
 * Purpose   : The SetThreadPriorityBoost function disables or enables
 *             the ability of the system to temporarily boost the priority
 *             of a thread.
 * Parameters: Unknown (wrong)
 * Variables :
 * Result    : Unknown
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1999/06/08 21:44]
 *****************************************************************************/

BOOL WIN32API SetThreadPriorityBoost(HANDLE hThread,
                                     BOOL DisablePriorityBoost)
{
  dprintf(("KERNEL32: SetThreadPriorityBoost(%08xh, %08xh) not implemented\n",
           hThread,DisablePriorityBoost));

  return FALSE;
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API QueueUserAPC(PAPCFUNC func, HANDLE hthread, ULONG_PTR data)
{
    dprintf(("KERNEL32: QueueUserAPC(%08xh, %08xh, %08xh) not implemented\n",
             func, hthread, data));
    return 0;
}

//******************************************************************************
//******************************************************************************
Win32Thread::Win32Thread(LPTHREAD_START_ROUTINE pUserCallback, LPVOID lpData, DWORD dwFlags, HANDLE hThread, DWORD cbCommitStack)
{
    lpUserData = lpData;
    pCallback  = pUserCallback;
    this->dwFlags = dwFlags;
    this->hThread = hThread;
    this->cbCommitStack = cbCommitStack;

    teb = CreateTEB(hThread, 0xFFFFFFFF);
    if(teb == NULL) {
        DebugInt3();
    }
}
//******************************************************************************
//******************************************************************************
DWORD OPEN32API Win32Thread::Win32ThreadProc(LPVOID lpData)
{
    EXCEPTION_FRAME  exceptFrame;
    Win32Thread     *me = (Win32Thread *)lpData;
    ULONG            threadCallback = (ULONG)me->pCallback;
    DWORD            rc;
    TEB             *winteb    = (TEB *)me->teb;

    OdinTrace("THR-1-entry", NULL, threadCallback, 0);
    if(InitializeThread(winteb) == FALSE) {
        dprintf(("Win32ThreadProc: InitializeTIB failed!!"));
        DebugInt3();
        delete me;
        return 0;
    }
    dprintf(("Win32ThreadProc: Thread handle 0x%x, thread id %d", GetCurrentThread(), GetCurrentThreadId()));

    winteb->flags = me->dwFlags;
    OdinTrace("THR-2-inited", NULL, threadCallback, 0);

    winteb->entry_point = (void *)threadCallback;
    winteb->entry_arg   = (void *)me->lpUserData;

    winteb->o.odin.hab = OSLibWinInitialize();
    dprintf(("Thread HAB %x", winteb->o.odin.hab));
    winteb->o.odin.hmq = OSLibWinQueryMsgQueue(winteb->o.odin.hab);
    dprintf(("Thread HMQ %x", winteb->o.odin.hmq));
    rc = OSLibWinSetCp(winteb->o.odin.hmq, GetDisplayCodepage());
    dprintf(("WinSetCP(%d) was %sOK", GetDisplayCodepage(), rc ? "" : "not "));
    hookInit(winteb->o.odin.hab);
    OdinTrace("THR-3-hooked", NULL, threadCallback, 0);

    // 351: child TID, entry point, creation flags, native PM queue.
    OdinEvent348("HS351_ENTRY", threadCallback, me->dwFlags, winteb->o.odin.hmq);
    OdinEvent348("STACK", (ULONG)winteb->stack_low, (ULONG)winteb->stack_top,
                 (ULONG)winteb->stack_top - (ULONG)winteb->stack_low);
    dprintf(("Stack top 0x%x, stack end 0x%x", winteb->stack_top, winteb->stack_low));

    //Patch 327: commit the whole stack now (no memory is used until a page is touched).
    //Chromium grows its stack with probes that move ESP first and touch the page
    //afterwards: the guard page fault then came with ESP already below the guard page,
    //OS/2 had no committed stack left to deliver the exception and killed the process
    //(SYS3171 80000001 at the same Chromium address, YouTube).
    {
        ULONG lowp = ((ULONG)winteb->stack_low + 0xFFF) & ~0xFFF;
        ULONG top  = (ULONG)winteb->stack_top;
        ULONG a    = lowp + 0x1000;            //keep the lowest page as overflow trap
        while(a < top) {
            DWORD cb = top - a, fl = 0;
            if(OSLibDosQueryMem((LPVOID)a, &cb, &fl) || cb == 0) break;
            cb = (cb + 0xFFF) & ~0xFFF;
            if(cb > top - a) cb = top - a;
            if(!(fl & PAG_COMMIT))
                OSLibDosSetMem((LPVOID)a, cb, PAG_COMMIT | PAG_READ | PAG_WRITE);
            else if(fl & PAG_GUARD)
                OSLibDosSetMem((LPVOID)a, cb, PAG_READ | PAG_WRITE);
            else
                break;                          //the committed part: done
            a += cb;
        }
    }

    if (me->cbCommitStack) {
        // pre-commit part of the stack
        dprintf(("Pre-commit 0x%x bytes of stack", me->cbCommitStack));
        PBYTE stack = ((PBYTE) (winteb->stack_top)) - 1;
        for (int i = 0; i < (me->cbCommitStack + 0xFFF) / 0x1000; i++) {
            BYTE unused = *stack;
            unused = unused;
            stack -= 0x1000;
        }
    }

    if( IsDBCSEnv())
        /* IM instace is created per message queue, that is, thread */
        OSLibImSetMsgQueueProperty( winteb->o.odin.hmq, MQP_INSTANCE_PERMQ );

    //Note: The Win32 exception structure referenced by FS:[0] is the same
    //      in OS/2
    OdinTrace("THR-4-stack", NULL, (DWORD)winteb->stack_top, (DWORD)winteb->stack_low);
    OS2SetExceptionHandler((void *)&exceptFrame);
    winteb->o.odin.exceptFrame = (ULONG)&exceptFrame;

    //Determine if thread callback is inside a PE dll; if true, then force
    //switch to win32 TIB (FS selector)
    //(necessary for Opera when loading win32 plugins that create threads)
    Win32DllBase *dll;
    dll = Win32DllBase::findModuleByAddr(threadCallback);
    if(dll && dll->isPEImage()) {
         dprintf(("Win32ThreadProc: Force win32 TIB switch"));
         SetWin32TIB(TIB_SWITCH_FORCE_WIN32);
    }
    else SetWin32TIB(TIB_SWITCH_DEFAULT); //executable type determines whether or not FS is changed

    DWORD dwProcessAffinityMask, dwSystemAffinityMask;

    //Change the affinity mask of this thread to the mask for the whole process
    if(GetProcessAffinityMask(GetCurrentProcess(), &dwProcessAffinityMask, &dwSystemAffinityMask) == TRUE) {
        SetThreadAffinityMask(GetCurrentThread(), dwProcessAffinityMask);
    }

    if(WinExe) WinExe->tlsAttachThread();       //setup TLS structure of main exe
    Win32DllBase::tlsAttachThreadToAllDlls(); //setup TLS structures of all dlls
    Win32DllBase::attachThreadToAllDlls();    //send DLL_THREAD_ATTACH message to all dlls

    BOOL fAlignStack = ((ULONG)winteb->stack_top - (ULONG)winteb->stack_low) >= 128*1024;
    OdinTrace("THR-5-run", NULL, threadCallback, (DWORD)fAlignStack);

    //Set FPU control word to 0x27F (same as in NT)
    CONTROL87(0x27F, 0xFFF);
    if(Odin350IsProbeCallback(threadCallback)) {
        rc = Odin350RunProbe(winteb,(DWORD)me->lpUserData);
    } else {
        Odin350StartProbes();
        if(!Odin352Run(winteb,threadCallback,me->lpUserData,&rc))
            rc = AsmCallThreadHandler(fAlignStack, threadCallback, me->lpUserData);
        OdinEvent348("HS351_RETURN", threadCallback, rc, 0);
    }

    // make sure the Win32 exception stack (if there is still any) is unwound
    // before we destroy internal structures including the Win32 TIB
    RtlUnwind(NULL, 0, 0, 0);

    if(fExitProcess) {
        OSLibDosExitThread(rc);
    }
    else {
        hookKill(winteb->o.odin.hab);
        HMSetThreadExitCode672(GetCurrentThread(), rc);
        HMSetThreadTerminated(GetCurrentThread());
        winteb->o.odin.exceptFrame = 0;
        Win32DllBase::detachThreadFromAllDlls();  //send DLL_THREAD_DETACH message to all dlls
        Win32DllBase::tlsDetachThreadFromAllDlls(); //destroy TLS structures of all dlls
        if(WinExe) WinExe->tlsDetachThread();         //destroy TLS structure of main exe
        DestroyTEB(winteb);  //destroys TIB and restores FS
        OS2UnsetExceptionHandler((void *)&exceptFrame);
    }

    if(Odin350IsProbeCallback(threadCallback))
        OdinEvent348("HS350_CLEANUP",(DWORD)me->lpUserData,rc,1);
    delete me;
    return rc;
}
//******************************************************************************
//******************************************************************************

/**
 * Enter odin context with this thread.
 *
 * Is called when an OS/2 process is calling into an Odin32 DLL.
 * This may be called also in a nested fashion and supports that.
 * The conterpart of ODIN_ThreadLeaveOdinContext().
 *
 * @returns The old FS selector.
 * @returns 0 if TEB creation failed.
 * @param   pExceptionRegRec    OS/2 Exception Registration Record (2 ULONGs)
 *                              must be located on the callers stack.
 * @param   fForceFSSwitch      If set we will force switching to Odin32 FS selector.
 *                              If clear it depends on defaults.
 * @deprecated
 */
USHORT WIN32API ODIN_ThreadEnterOdinContext(void *pExceptionRegRec, BOOL fForceFSSwitch)
{
    USHORT  selFSOld = 0;

    /*
     * Get TEB pointer, create it if necessary.
     * @todo    Check if this really is the thread which the TEB was created
     *          for. If not create the TEB.
     */
    TEB *pTeb = GetThreadTEB();
    if (!pTeb)
    {
        HANDLE hThreadMain = HMCreateThread(NULL, 0, 0, 0, 0, 0, TRUE);
        pTeb = CreateTEB(hThreadMain, ODIN_GetCurrentThreadId());
        if (!pTeb || InitializeThread(pTeb, fibGetTid() == 1) == FALSE)
        {
            dprintf(("ODIN_ThreadEnterOdinContext: Failed to create TEB!"));
        }
    }

    /*
     * Install the Odin32 exception handler.
     * Note: The Win32 exception structure referenced by FS:[0] is the same in OS/2
     */
    if (pExceptionRegRec)
        OS2SetExceptionHandler(pExceptionRegRec);
    if (    pTeb
        &&  !pTeb->o.odin.exceptFrame)  /* if allready present, we'll keep the first one. */
        pTeb->o.odin.exceptFrame = (ULONG)pExceptionRegRec;

    /*
     * Switch Selector if TIB was created.
     */
    if (pTeb)
        selFSOld = SetWin32TIB(fForceFSSwitch ? TIB_SWITCH_FORCE_WIN32 : TIB_SWITCH_DEFAULT);

    return selFSOld;
}


/**
 * Leave odin context with this thread.
 *
 * Is called when an OS/2 process is returning from an Odin32 DLL.
 * This may be called also in a nested fashion and supports that.
 * The conterpart of ODIN_ThreadEnterOdinContext().
 *
 * @returns The old FS selector.
 * @returns 0 if TEB creation failed.
 * @param   pExceptionRegRec    OS/2 Exception Registration Record (2 ULONGs)
 *                              must be located on the callers stack.
 * @param   fForceFSSwitch      If set we will force switching to Odin32 FS selector.
 *                              If clear it depends on defaults.
 * @deprecated
 */
void   WIN32API ODIN_ThreadLeaveOdinContext(void *pExceptionRegRec, USHORT selFSOld)
{
    /*
     * Install the Odin32 exception handler.
     * Note: The Win32 exception structure referenced by FS:[0] is the same in OS/2
     */
    if (pExceptionRegRec)
        OS2UnsetExceptionHandler(pExceptionRegRec);
    TEB *pTeb = GetThreadTEB();
    if (    pTeb
        &&  pTeb->o.odin.exceptFrame == (ULONG)pExceptionRegRec)
        pTeb->o.odin.exceptFrame = 0;

    /*
     * Switch Back FS Selector.
     */
    if (selFSOld)
        SetFS(selFSOld);
}


/**
 * Leave odin context to call back into OS/2 code.
 *
 * Is called when and Odin32 Dll/Exe calls back into the OS/2 code.
 * The conterpart of ODIN_ThreadEnterOdinContextNested().
 *
 * @returns The old FS selector.
 * @returns 0 on failure.
 * @param   pExceptionRegRec    New OS/2 exception handler frame which are to be registered
 *                              before the Odin handler in the chain.
 *                              Must be located on the callers stack.
 * @param   fRemoveOdinExcpt    Remove the odin exception handler.
 * @deprecated
 */
USHORT WIN32API ODIN_ThreadLeaveOdinContextNested(void *pExceptionRegRec, BOOL fRemoveOdinExcpt)
{
    /*
     * Set OS/2 FS Selector.
     */
    USHORT  selFSOld = RestoreOS2FS();

    /*
     * Remove the Odin exception handler (if requested).
     */
    if (fRemoveOdinExcpt)
    {
        TEB *pTeb = GetThreadTEB();
        if (pTeb)
            OS2UnsetExceptionHandler((void*)pTeb->o.odin.exceptFrame);
        /* else: no TEB created propbably no exception handler to remove. */
    }

    /*
     * Change exception handler if required.
     */
    if (pExceptionRegRec)
    {
        extern unsigned long _System DosSetExceptionHandler(void *);
        DosSetExceptionHandler(pExceptionRegRec);
    }

    return selFSOld;
}


/**
 * Re-enter Odin context after being back in OS/2 code.
 *
 * Is called when returning to Odin from OS/2 code.
 * The conterpart of ODIN_ThreadLeaveOdinContextNested().
 *
 * @param   pExceptionRegRec    The exception registration record for the OS/2
 *                              exception handler used with Nested Leave. NULL
 *                              if not used.
 * @param   fRestoreOdinExcpt   Restore the Odin exception handler.
 *                              This flag must not be set unless fRemoveOdinExcpt
 *                              was set when leaving the Odin context!
 * @param   selFSOld            The Odin FS selector returned by the Nested Leave api.
 *
 * @deprecated
 */
void   WIN32API ODIN_ThreadEnterOdinContextNested(void *pExceptionRegRec, BOOL fRestoreOdinExcpt, USHORT selFSOld)
{
    /*
     * Remove the exception handler registered in ODIN_ThreadLeaveOdinContextNested
     */
    if (pExceptionRegRec)
        OS2UnsetExceptionHandler(pExceptionRegRec);

    /*
     * Restore Odin exception handler (if requested).
     */
    if (fRestoreOdinExcpt)
    {
        TEB *pTeb = GetThreadTEB();
        if (pTeb)
            OS2SetExceptionHandler((void*)pTeb->o.odin.exceptFrame);
    }

    /*
     * Switch Back FS Selector.
     */
    if (selFSOld)
        SetFS(selFSOld);
}


/** Save thread context and/or load other thread context.
 * @param   pCtx    Where to save the current thread context.
 * @param   fFlags  Flags telling what to do.
 * @todo Need to do special handling of NESTED flag?
 */
void    WIN32API ODIN_ThreadContextSave(PODINTHREADCTX pCtx, unsigned fFlags)
{
    TEB *pTeb = NULL;

    /*
     * Do requested saves.
     */
    if (pCtx)
    {
        memset(pCtx, 0, sizeof(*pCtx));
        pCtx->fFlags = fFlags;
        if (fFlags & OTCTXF_SAVE_FPU)
            pCtx->cw = _control87(0, 0);
        if (fFlags & OTCTXF_SAVE_FS)
            pCtx->fs = GetFS();
    }

    /*
     * Get Odin32 TEB.
     */
    if (fFlags & (OTCTXF_LOAD_FS_ODIN32 | OTCTXF_LOAD_XCPT_ODIN32))
    {
        /*
         * Get TEB pointer, create it if necessary.
         * @todo    Check if this really is the thread which the TEB was created
         *          for. If not create the TEB. This is rather unlikely..
         */
        pTeb = GetThreadTEB();
        if (!pTeb)
        {
            HANDLE hThreadMain = HMCreateThread(NULL, 0, 0, 0, 0, 0, TRUE);
            dprintf(("Setup external thread %x!", hThreadMain));
            pTeb = CreateTEB(hThreadMain, ODIN_GetCurrentThreadId());
            if (!pTeb ||  !InitializeThread(pTeb, fibGetTid() == 1))
            {
                dprintf(("ODIN_ThreadContextSave: Failed to create TEB!"));
                DebugInt3();
            }
        }
    }

    /*
     * Install exception handler if requested.
     */
    if (fFlags & OTCTXF_LOAD_XCPT_ODIN32)
    {
        OS2UnsetExceptionHandler(&pCtx->XctpRegRec);
        if (    pTeb
            &&  !pTeb->o.odin.exceptFrame)  /* if allready present, we'll keep the first one. */
            pTeb->o.odin.exceptFrame = (ULONG)&pCtx->XctpRegRec;
    }

    /*
     * Do requested loads.
     */
    if (fFlags & OTCTXF_LOAD_FPU_ODIN32)
        CONTROL87(0x27F, 0xFFFF);   //Set FPU control word to 0x27F (same as in NT)
    if (fFlags & OTCTXF_LOAD_FPU_OS2)
        CONTROL87(0x37F, 0xFFFF);   //Set FPU control word to 0x37F as that's most common on OS/2.
    if ((fFlags & OTCTXF_LOAD_FS_ODIN32) && pTeb)
        SetFS(pTeb->teb_sel);
}


/** Restore saved thread context and/or do additional loads.
 * @param   pCtx    Where to save the current thread context.
 * @param   fFlags  Flags telling extra stuff to load.
 *                  Only CTCTXF_LOAD_* flags will be evaluated.
 * @todo Need to do special handling of NESTED flag?
 */
void    WIN32API ODIN_ThreadContextRestore(PODINTHREADCTX pCtx, unsigned fFlags)
{
    /*
     * Restore context.
     */
    if (pCtx)
    {
        if (pCtx->fFlags & OTCTXF_SAVE_FPU)
            CONTROL87(pCtx->cw, 0xffff);
        if (pCtx->fFlags & OTCTXF_SAVE_FS)
            SetFS(pCtx->fs);
        if (pCtx->fFlags & OTCTXF_LOAD_XCPT_ODIN32)
        {
            TEB *pTeb = GetThreadTEB();
            if (pTeb && pTeb->o.odin.exceptFrame == (ULONG)&pCtx->XctpRegRec)
                pTeb->o.odin.exceptFrame = 0;
            OS2UnsetExceptionHandler(&pCtx->XctpRegRec);
        }
        memset(pCtx, 0, sizeof(*pCtx));
    }

    /*
     * Do requested loads.
     */
    if (fFlags & OTCTXF_LOAD_FPU_ODIN32)
        CONTROL87(0x27F, 0xFFFF);   //Set FPU control word to 0x27F (same as in NT)
    if (fFlags & OTCTXF_LOAD_FPU_OS2)
        CONTROL87(0x37F, 0xFFFF);   //Set FPU control word to 0x37F as that's most common on OS/2.
    if ((fFlags & OTCTXF_LOAD_FS_ODIN32))
    {
        /*
         * Get TEB pointer, create it if necessary.
         * @todo    Check if this really is the thread which the TEB was created
         *          for. If not create the TEB. This is rather unlikely..
         */
        TEB *pTeb = GetThreadTEB();
        if (!pTeb)
        {
            HANDLE hThreadMain = HMCreateThread(NULL, 0, 0, 0, 0, 0, TRUE);
            pTeb = CreateTEB(hThreadMain, ODIN_GetCurrentThreadId());
            if (    !pTeb
                ||  !InitializeThread(pTeb, fibGetTid() == 1))
            {
                dprintf(("ODIN_ThreadContextRestore: Failed to create TEB!"));
                DebugInt3();
            }
        }
        if (pTeb)
            SetFS(pTeb->teb_sel);
    }
}

