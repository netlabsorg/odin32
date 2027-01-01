/* __TRY/__EXCEPT for a 32 bit PE DLL built with gcc: one frame in the fs:[0] chain, left with a jump */
#ifndef ORPC_EXCEPTION_H
#define ORPC_EXCEPTION_H
#include <windows.h>
typedef LONG (CALLBACK *ORPC_FILTER)(PEXCEPTION_POINTERS);
typedef struct _ORPC_FRAME {
    struct _ORPC_FRAME *prev;
    void *handler;
    ORPC_FILTER filter;          /* NULL: every exception */
    int   pagefault;
    DWORD code;
    void *jmp[5];
} ORPC_FRAME;
void OrpcPush(ORPC_FRAME *f);
void OrpcPop(ORPC_FRAME *f);
#define ORPC_TRY_BEGIN do { ORPC_FRAME __f; __f.filter = NULL; __f.pagefault = 0;
#define __TRY ORPC_TRY_BEGIN int __first = 1; for (;;) if (!__first) { do {
#define ORPC_EXC(flt, pf) } while(0); OrpcPop(&__f); break; } else { __f.filter = (flt); __f.pagefault = (pf); \
    if (__builtin_setjmp(__f.jmp)) { do {
#define __EXCEPT(func)      ORPC_EXC(func, 0)
#define __EXCEPT_PAGE_FAULT ORPC_EXC(NULL, 1)
#define __EXCEPT_ALL        ORPC_EXC(NULL, 0)
#define __ENDTRY } while (0); break; } OrpcPush(&__f); __first = 0; } } while (0);
#undef GetExceptionCode
#define GetExceptionCode() (__f.code)
#endif
