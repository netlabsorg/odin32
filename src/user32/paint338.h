
#ifndef ODIN_PAINT338_H
#define ODIN_PAINT338_H
#ifdef ODIN_PAINT338_OS2_TYPES
extern "C" DWORD WIN32API GetEnvironmentVariableA(LPCSTR, LPSTR, DWORD);
extern "C" BOOL WIN32API QueryPerformanceCounter(LARGE_INTEGER *);
extern "C" BOOL WIN32API QueryPerformanceFrequency(LARGE_INTEGER *);
#endif
extern "C" VOID WIN32API OdinTraceExt(const char *, DWORD, DWORD);
static DWORD paint338Area(long long w, long long h)
{
    if(w < 0) w = -w;
    if(h < 0) h = -h;
    unsigned long long a = (unsigned long long)w * (unsigned long long)h;
    a = a / 1000 + ((a % 1000) != 0);
    return a > 0xffffffffULL ? 0xffffffffUL : (DWORD)a;
}
class Paint338Scope {
    LARGE_INTEGER start;
    BOOL active;
    const char *tag;
    DWORD area;
    static long long val(const LARGE_INTEGER &v) {
        #ifdef ODIN_PAINT338_OS2_TYPES
        return (long long)v.u.HighPart * 4294967296LL + v.u.LowPart;
#else
        return (long long)v.HighPart * 4294967296LL + v.LowPart;
#endif
    }
public:
    Paint338Scope(const char *t, DWORD a = 0) : active(FALSE), tag(t), area(a) {
        static volatile LONG enabled = -1;
        DWORD e = GetLastError();
        if(enabled < 0) {
            char v[8];
            DWORD n = GetEnvironmentVariableA("ODIN_UISTAT", v, sizeof(v));
            enabled = ((n == 0 && GetLastError() == 203 /* ERROR_ENVVAR_NOT_FOUND */) || (n == 1 && v[0] == '1')) ? 1 : 0;
        }
        if(enabled == 1) active = QueryPerformanceCounter(&start);
        SetLastError(e);
    }
    ~Paint338Scope() {
        if(!active) return;
        DWORD e = GetLastError();
        LARGE_INTEGER end, freq;
        if(QueryPerformanceCounter(&end) && QueryPerformanceFrequency(&freq)) {
            long long d = val(end) - val(start), f = val(freq);
            if(d >= 0 && f > 0) {
                unsigned long long ms = (unsigned long long)(d/f)*1000ULL + (unsigned long long)(d%f)*1000ULL/f;
                OdinTraceExt(tag, ms > 0xffffffffULL ? 0xffffffffUL : (DWORD)ms, area);
            }
        }
        SetLastError(e);
    }
};
#endif
