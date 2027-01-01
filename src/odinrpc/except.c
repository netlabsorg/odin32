/* exception frames for __TRY/__EXCEPT and the few RpcXxx functions the NDR code needs */
#include "wine/debug.h"
#include "wine/exception.h"
#include <stdio.h>

typedef struct { DWORD flags; } dummy;
extern void WINAPI RtlUnwind(PVOID, PVOID, PEXCEPTION_RECORD, PVOID);
#define EH_UNWIND 6          /* EH_UNWINDING | EH_EXIT_UNWIND */

static void unwindTo(void *frame, EXCEPTION_RECORD *rec)
{
    /* RtlUnwind does not keep ebx, esi, edi */
    __asm__ __volatile__("pushl %%ebx\n\tpushl %%esi\n\tpushl %%edi\n\tpushl %%ebp\n\t"
                         "pushl $0\n\tpushl %1\n\tpushl $1f\n\tpushl %0\n\tcall _RtlUnwind@16\n1:\n\t"
                         "popl %%ebp\n\tpopl %%edi\n\tpopl %%esi\n\tpopl %%ebx"
                         : : "a"(frame), "d"(rec) : "ecx", "memory", "cc");
}
void OrpcPop(ORPC_FRAME *f) { void *p = f->prev; __asm__ __volatile__("movl %0,%%fs:0" : : "r"(p) : "memory"); }

static void __attribute__((noreturn, noinline)) leave(ORPC_FRAME *f) { __builtin_longjmp(f->jmp, 1); }

static EXCEPTION_DISPOSITION __cdecl handler(EXCEPTION_RECORD *rec, void *frame, CONTEXT *ctx, void *disp)
{
    ORPC_FRAME *f = frame;
    EXCEPTION_POINTERS ep;
    LONG r = EXCEPTION_EXECUTE_HANDLER;

    if(rec->ExceptionFlags & EH_UNWIND) return ExceptionContinueSearch;
    if(f->pagefault && rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return ExceptionContinueSearch;
    if(f->filter) { ep.ExceptionRecord = rec; ep.ContextRecord = ctx; r = f->filter(&ep); }
    if(r == EXCEPTION_CONTINUE_SEARCH) return ExceptionContinueSearch;
    if(r == EXCEPTION_CONTINUE_EXECUTION) return ExceptionContinueExecution;
    f->code = rec->ExceptionCode;
    if(orpcDebug) OrpcLog("exception %08lx at %p caught\n", rec->ExceptionCode, rec->ExceptionAddress);
    unwindTo(frame, rec);
    OrpcPop(f);
    leave(f);
}
void OrpcPush(ORPC_FRAME *f)
{
    void *p;
    f->handler = handler;
    __asm__ __volatile__("movl %%fs:0,%0" : "=r"(p));
    f->prev = p;
    __asm__ __volatile__("movl %0,%%fs:0" : : "r"(f) : "memory");
}

/* The interfaces here go through IRpcChannelBuffer, never through an RPC binding. */
RPC_STATUS WINAPI I_RpcGetBuffer(RPC_MESSAGE *m) { return RPC_S_CANNOT_SUPPORT; }
RPC_STATUS WINAPI I_RpcFreeBuffer(RPC_MESSAGE *m) { return RPC_S_OK; }
RPC_STATUS WINAPI I_RpcSendReceive(RPC_MESSAGE *m) { return RPC_S_CANNOT_SUPPORT; }
RPC_STATUS WINAPI I_RpcSend(RPC_MESSAGE *m) { return RPC_S_CANNOT_SUPPORT; }
RPC_STATUS WINAPI I_RpcReceive(RPC_MESSAGE *m, unsigned int n) { return RPC_S_CANNOT_SUPPORT; }
RPC_STATUS WINAPI I_RpcAsyncSetHandle(RPC_MESSAGE *m, struct _RPC_ASYNC_STATE *a) { return RPC_S_CANNOT_SUPPORT; }
RPC_BINDING_HANDLE WINAPI I_RpcGetCurrentCallHandle(void) { return 0; }
void * WINAPI I_RpcAllocate(unsigned int n) { return HeapAlloc(GetProcessHeap(), 0, n); }
void WINAPI I_RpcFree(void *p) { HeapFree(GetProcessHeap(), 0, p); }
void WINAPI RpcRaiseException(RPC_STATUS e) { RaiseException(e, 0, 0, NULL); }

const char *debugstr_guid(const GUID *g)
{
    static char buf[8][42];
    static LONG n;
    char *b = buf[InterlockedIncrement(&n) & 7];
    if(!g) return "(null)";
    wsprintfA(b, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1],
              g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
    return b;
}
const char *debugstr_w(const WCHAR *w)
{
    static char b[128];
    if(!w) return "(null)";
    b[0] = 0;
    WideCharToMultiByte(CP_ACP, 0, w, -1, b, sizeof(b), NULL, NULL);
    b[127] = 0;
    return b;
}

/* context handles are only for real RPC servers */
#define NOCTX(x) { RpcRaiseException(RPC_X_SS_CONTEXT_MISMATCH); x; }
RPC_BINDING_HANDLE WINAPI NDRCContextBinding(NDR_CCONTEXT c) NOCTX(return 0)
void WINAPI NDRCContextMarshall(NDR_CCONTEXT c, void *b) NOCTX(return)
void WINAPI NDRCContextUnmarshall(NDR_CCONTEXT *c, RPC_BINDING_HANDLE b, void *p, ULONG d) NOCTX(return)
void WINAPI NDRSContextMarshall2(RPC_BINDING_HANDLE b, NDR_SCONTEXT c, void *p, NDR_RUNDOWN r, void *g, ULONG f) NOCTX(return)
NDR_SCONTEXT WINAPI NDRSContextUnmarshall2(RPC_BINDING_HANDLE b, void *p, ULONG d, void *g, ULONG f) NOCTX(return 0)
const char *debugstr_an(const char *s, int n) { return s ? s : "(null)"; }
const char *debugstr_wn(const WCHAR *s, int n) { return debugstr_w(s); }
const char *wine_dbg_sprintf(const char *f, ...) { return f; }
const char *wine_dbgstr_longlong(ULONGLONG l) { return "(64 bit)"; }
