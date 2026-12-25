/*
 * Win32 fibers for Odin32
 *
 * The current fiber is kept in TEB+0x10 (NT_TIB.FiberData, Odin field
 * selman_list, otherwise unused) like on NT, so inline GetCurrentFiber() /
 * GetFiberData() of programs work. A fiber switch saves the callee-saved
 * registers on the old stack, swaps ESP and updates the Win32 TEB stack
 * bounds and SEH chain. The OS/2 TIB stack bounds are widened to cover the
 * fiber stacks (OS/2 exception registration records must lie on the stack).
 *
 * Needed by Supermium/Chromium chrome.exe, which runs its main function on
 * a fiber with a bigger stack.
 */
#include <os2win.h>
#include <string.h>
#include "odintrace.h"
#include <misc.h>
#include <wprocess.h>
#include "oslibmisc.h"

#ifndef ERROR_ALREADY_FIBER
#define ERROR_ALREADY_FIBER   1280
#endif
#ifndef ERROR_ALREADY_THREAD
#define ERROR_ALREADY_THREAD  1281
#endif

typedef VOID (WINAPI *ODIN_FIBER_START)(LPVOID lpParameter);

typedef struct _ODINFIBER
{
    LPVOID           param;        /* 00 must be first: GetFiberData() = *(fs:[0x10]) */
    void            *except;       /* Win32 SEH chain while switched out */
    void            *stack_top;
    void            *stack_low;
    ULONG            stack_mem;    /* own stack (0 for a converted thread) */
    DWORD            esp;          /* saved ESP while switched out */
    ODIN_FIBER_START start;
    DWORD            flags;
    DWORD            isThread;
} ODINFIBER;

/* odinFiberSwap(&old->esp, new->esp): save EBP/EBX/ESI/EDI on the current
 * stack, store ESP, load the new ESP, restore its registers and return there */
extern "C" void odinFiberSwap(DWORD *saveEsp, DWORD newEsp);
asm(".text\n"
    ".globl _odinFiberSwap\n"
    "_odinFiberSwap:\n"
    "    movl 4(%esp), %eax\n"
    "    movl 8(%esp), %edx\n"
    "    pushl %ebp\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    movl %esp, (%eax)\n"
    "    movl %edx, %esp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    popl %ebp\n"
    "    ret\n");

/* first code run on a new fiber (entered through the 'ret' of odinFiberSwap,
 * stack looks like a normal cdecl call with one argument) */
extern "C" void odinFiberStart(ODINFIBER *fiber)
{
    OdinTrace("Fiber-start", NULL, (DWORD)fiber, (DWORD)fiber->start);
    fiber->start(fiber->param);
    /* a fiber function must not return: Windows ends the thread */
    ExitThread(0);
}

/* fiber stacks, for the stack watch in hangdump.cpp */
#define MAX_FIBERSTACKS 16
static ULONG fiberStackLow[MAX_FIBERSTACKS], fiberStackTop[MAX_FIBERSTACKS];

static void fiberStackNote(ULONG low, ULONG top, BOOL add)
{
    int i;
    for(i = 0; i < MAX_FIBERSTACKS; i++) {
        if(add && fiberStackLow[i] == 0) { fiberStackTop[i] = top; fiberStackLow[i] = low; return; }
        if(!add && fiberStackLow[i] == low) { fiberStackLow[i] = 0; fiberStackTop[i] = 0; return; }
    }
}

extern "C" int OdinFiberStackOf(unsigned long esp, unsigned long *low, unsigned long *top)
{
    int i;
    for(i = 0; i < MAX_FIBERSTACKS; i++) {
        ULONG l = fiberStackLow[i], t = fiberStackTop[i];
        if(l && esp >= l && esp < t) {
            *low = l;
            *top = t;
            return 1;
        }
    }
    return 0;
}

static ODINFIBER *curFiber(TEB *teb)
{
    return teb ? (ODINFIBER *)teb->selman_list : NULL;
}

BOOL WINAPI IsThreadAFiber(void)
{
    return curFiber(GetThreadTEB()) != NULL;
}

LPVOID WINAPI ConvertThreadToFiberEx(LPVOID lpParameter, DWORD dwFlags)
{
    TEB       *teb = GetThreadTEB();
    ODINFIBER *f;

    if(!teb) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if(curFiber(teb)) {
        SetLastError(ERROR_ALREADY_FIBER);
        return NULL;
    }
    f = (ODINFIBER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ODINFIBER));
    if(!f) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    f->param     = lpParameter;
    f->flags     = dwFlags;
    f->isThread  = 1;
    f->except    = teb->except;
    f->stack_top = teb->stack_top;
    f->stack_low = teb->stack_low;
    teb->selman_list = (DWORD)f;
    OdinTrace("ConvertThreadToFiber", NULL, (DWORD)f, dwFlags);
    return f;
}

LPVOID WINAPI ConvertThreadToFiber(LPVOID lpParameter)
{
    return ConvertThreadToFiberEx(lpParameter, 0);
}

BOOL WINAPI ConvertFiberToThread(void)
{
    TEB       *teb = GetThreadTEB();
    ODINFIBER *f   = curFiber(teb);

    if(!f) {
        SetLastError(ERROR_ALREADY_THREAD);
        return FALSE;
    }
    teb->selman_list = 0;
    if(f->isThread) HeapFree(GetProcessHeap(), 0, f);
    OdinTrace("ConvertFiberToThread", NULL, (DWORD)f, 0);
    return TRUE;
}

LPVOID WINAPI CreateFiberEx(DWORD dwStackCommitSize, DWORD dwStackReserveSize,
                            DWORD dwFlags, ODIN_FIBER_START lpStartAddress,
                            LPVOID lpParameter)
{
    ODINFIBER *f;
    ULONG      size = dwStackReserveSize;
    DWORD     *sp;

    if(size < dwStackCommitSize) size = dwStackCommitSize;
    if(size == 0)                size = 1024*1024;
    if(size < 64*1024)           size = 64*1024;
    size = (size + 0xFFFF) & ~0xFFFF;

    if(!lpStartAddress) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    f = (ODINFIBER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ODINFIBER));
    if(!f) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    f->stack_mem = OSLibFiberStackAlloc(size);
    if(!f->stack_mem) {
        HeapFree(GetProcessHeap(), 0, f);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        OdinTrace("CreateFiber-nomem", NULL, size, 0);
        return NULL;
    }
    f->param     = lpParameter;
    f->start     = lpStartAddress;
    f->flags     = dwFlags;
    f->except    = (void *)-1;
    f->stack_low = (void *)f->stack_mem;
    f->stack_top = (void *)(f->stack_mem + size);

    /* initial stack for odinFiberSwap: edi esi ebx ebp ret(odinFiberStart) fake-ret arg */
    sp = (DWORD *)(f->stack_mem + size - 16);
    *--sp = (DWORD)f;                    /* argument */
    *--sp = 0;                           /* fake return address of odinFiberStart */
    *--sp = (DWORD)odinFiberStart;       /* 'ret' of odinFiberSwap */
    *--sp = 0;                           /* ebp: end of frame chain */
    *--sp = 0;                           /* ebx */
    *--sp = 0;                           /* esi */
    *--sp = 0;                           /* edi */
    f->esp = (DWORD)sp;

    fiberStackNote(f->stack_mem, f->stack_mem + size, TRUE);
    OdinTrace("CreateFiber", NULL, (DWORD)f, size);
    return f;
}

LPVOID WINAPI CreateFiber(DWORD dwStackSize, ODIN_FIBER_START lpStartAddress,
                          LPVOID lpParameter)
{
    return CreateFiberEx(0, dwStackSize, 0, lpStartAddress, lpParameter);
}

VOID WINAPI SwitchToFiber(LPVOID lpFiber)
{
    TEB       *teb = GetThreadTEB();
    ODINFIBER *cur = curFiber(teb);
    ODINFIBER *nf  = (ODINFIBER *)lpFiber;

    if(!teb || !cur || !nf || cur == nf) {
        OdinTrace("SwitchToFiber-ignored", NULL, (DWORD)cur, (DWORD)nf);
        return;
    }
    cur->except    = teb->except;
    cur->stack_top = teb->stack_top;
    cur->stack_low = teb->stack_low;

    if(nf->stack_mem)
        OSLibTIBExtendStack((ULONG)nf->stack_low, (ULONG)nf->stack_top);

    teb->except      = nf->except;
    teb->stack_top   = nf->stack_top;
    teb->stack_low   = nf->stack_low;
    teb->selman_list = (DWORD)nf;

    odinFiberSwap(&cur->esp, nf->esp);
    /* back here when someone switches to 'cur' again; the switcher has
     * already restored our TEB fields */
}

VOID WINAPI DeleteFiber(LPVOID lpFiber)
{
    TEB       *teb = GetThreadTEB();
    ODINFIBER *f   = (ODINFIBER *)lpFiber;

    if(!f) return;
    OdinTrace("DeleteFiber", NULL, (DWORD)f, (DWORD)curFiber(teb));
    if(f == curFiber(teb)) {
        /* deleting the running fiber ends the thread (as on Windows) */
        ExitThread(1);
        return;
    }
    if(f->stack_mem) {
        fiberStackNote(f->stack_mem, 0, FALSE);
        OSLibFiberStackFree(f->stack_mem);
    }
    HeapFree(GetProcessHeap(), 0, f);
}
