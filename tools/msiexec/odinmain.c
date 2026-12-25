/* Odin native build of Wine's msiexec (LX executable in Odin's BIN folder).
 * Same pattern as Odin's regedit: the OS/2 main() registers the Win32 entry
 * with RegisterLxExe; Wine's main() reads its arguments via GetCommandLineW.
 *
 * Patch 223: Odin's GetCommandLine for LX programs joins the OS/2 arguments with
 * blanks WITHOUT quotes, so a path with blanks ("S:\PSP\Paint Shop Pro.msi")
 * falls apart into several arguments. The command line is built here from the
 * OS/2 argv[] with proper quoting instead. Trace points MSX223-* show what
 * happens (ODIN_TRACE).
 */
#include <windows.h>
#include <stdlib.h>
#include <string.h>

VOID WIN32API OdinTraceStrExt(const char *tag, const char *str, DWORD a, DWORD b);

static WCHAR *g_cmdlineW;
static const WCHAR *odin_GetCommandLineW(void) { return g_cmdlineW; }

#define GetCommandLineW odin_GetCommandLineW
#define main wine_msiexec_main
#include "msiexec.c"
#undef main
#undef GetCommandLineW

#include <odinlx.h>

static int g_argc;
static char **g_argv;

static void build_cmdline(void)
{
    char  *a;
    int    i, n = 1;
    size_t cch;

    for (i = 0; i < g_argc; i++)
        n += (int)strlen(g_argv[i]) + 3;
    a = (char *)malloc(n);
    a[0] = 0;
    for (i = 0; i < g_argc; i++) {
        BOOL quote = g_argv[i][0] == 0 || strchr(g_argv[i], ' ') || strchr(g_argv[i], '\t');
        if (i) strcat(a, " ");
        if (quote) strcat(a, "\"");
        strcat(a, g_argv[i]);
        if (quote) strcat(a, "\"");
    }
    cch = strlen(a) + 1;
    g_cmdlineW = (WCHAR *)malloc(cch * sizeof(WCHAR));
    MultiByteToWideChar(CP_ACP, 0, a, -1, g_cmdlineW, (int)cch);
    OdinTraceStrExt("MSX223-cmdline", a, (DWORD)g_argc, 0);
    free(a);
}

static int WIN32API msiexec_winmain(HINSTANCE instance, HINSTANCE prev, LPSTR args, int show)
{
    int rc;
    (void)instance; (void)prev; (void)show;
    OdinTraceStrExt("MSX223-winmain", args ? args : "(null)", 0, 0);
    build_cmdline();
    rc = wine_msiexec_main(0, NULL);
    OdinTraceStrExt("MSX223-exit", NULL, (DWORD)rc, 0);
    return rc;
}

int main(int argc, char **argv)
{
    g_argc = argc;
    g_argv = argv;
    OdinTraceStrExt("MSX223-main", argc > 0 ? argv[0] : "(none)", (DWORD)argc, 0);
#ifdef ODIN_FORCE_WIN32_TIB
    ForceWin32TIB();
#endif
    RegisterLxExe(msiexec_winmain, NULL);
    OdinTraceStrExt("MSX223-after-register", NULL, 0, 0);
    return 0;
}
