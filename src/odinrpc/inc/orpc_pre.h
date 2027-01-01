/* always included first (-include) */
#define _RPCRT4_
#define COBJMACROS
#define CINTERFACE
#define _WIN32_WINNT 0x0600
#define DECLSPEC_HIDDEN

#include <windows.h>
#include <ole2.h>
#include <rpcproxy.h>
#ifndef DECLSPEC_HIDDEN
#define DECLSPEC_HIDDEN
#endif
typedef IPSFactoryBuffer *LPPSFACTORYBUFFER;
typedef IRpcProxyBuffer  *LPRPCPROXYBUFFER;
typedef IRpcStubBuffer   *LPRPCSTUBBUFFER;
typedef IRpcChannelBuffer *LPRPCCHANNELBUFFER;
#define __WINE_ALLOC_SIZE(x)
#define __WINE_DEALLOC(...)
#define __WINE_MALLOC
#define __ms_va_list va_list
#define __ms_va_start va_start
#define __ms_va_end va_end
#define CDECL __cdecl
#define __ASM_STDCALL(n,a) "_" n "@" #a
#define __ASM_NAME(n) "_" n
#define __ASM_CFI(x)
#define __ASM_DEFINE_FUNC(name,suffix,code) asm(".text\n\t.align 4\n\t.globl _" #name suffix "\n_" #name suffix ":\n\t" code);
#define __ASM_GLOBAL_FUNC(name,code) __ASM_DEFINE_FUNC(name,"",code)
