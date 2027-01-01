#ifndef ORPC_DEBUG_H
#define ORPC_DEBUG_H
#include <windows.h>
void OrpcLog(const char *fmt, ...);
extern int orpcDebug;
#define WINE_DEFAULT_DEBUG_CHANNEL(x) static const char orpc_channel[] __attribute__((unused)) = #x
#define WINE_DECLARE_DEBUG_CHANNEL(x)
#define TRACE(...) do { if(orpcDebug > 1) OrpcLog(__VA_ARGS__); } while(0)
#define WARN(...)  do { if(orpcDebug > 1) OrpcLog(__VA_ARGS__); } while(0)
#define TRACE_ON(x) (orpcDebug > 1)
#define FIXME(...) do { if(orpcDebug) OrpcLog(__VA_ARGS__); } while(0)
#define ERR(...)   do { if(orpcDebug) OrpcLog(__VA_ARGS__); } while(0)
const char *debugstr_guid(const GUID *g);
const char *debugstr_w(const WCHAR *w);
#define debugstr_a(s) (s)
#define wine_dbgstr_guid debugstr_guid
#endif
