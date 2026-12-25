/* GDI trace (ODIN_TRACE): bitmap/palette calls, for programs whose pictures come out wrong.
   Every call site logs only its first few calls. */
#ifndef GDTRACE_H
#define GDTRACE_H
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
#define GD_XY(a,b) ((((DWORD)(a)) << 16) | (((DWORD)(b)) & 0xFFFF))
#define GD_TRACE_FIRST(n) static int gdcnt_ = 0; if(gdcnt_ < (n) && ++gdcnt_)
#endif
