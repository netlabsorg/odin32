/*
 * Patch 636: settings per program, without SET commands.
 *
 * All switches of Odin are environment variables (ODIN_SCALE=150 ...). That needs a command file for every
 * program and does not work for programs started from an icon. ODINCFG.INI holds them instead:
 *
 *      [*]                     all programs
 *      ODIN_SCALE=150
 *      [soffice]               soffice.exe and soffice.bin (file name without path and extension)
 *      ODIN_SCALE=125
 *
 * They are put into the environment of this process before anything else of Odin asks for a switch. Order:
 * a SET of the user wins, then the section of the program, then [*]. Only names starting with ODIN_ count.
 * The file is ODIN_CFG, else %UNIXROOT%\var\lib\odin\ODINCFG.INI, without UNIXROOT the same folder on the
 * drive of KERNEL32.DLL. It is written by ODINCFG.EXE (tools\odincfg) or by hand; without it nothing changes.
 */
#define INCL_BASE
#define INCL_DOSPROCESS
#define INCL_DOSMISC
#define INCL_DOSMODULEMGR
#define INCL_DOSPROFILE         /* DosQuerySysState (patch 655) */
#include <os2wrap.h>
#include <os2sel.h>
#include <stdlib.h>
#include <string.h>
#include "progcfg636.h"

static char g_cfgPath636[CCHMAXPATH] = "";
static char g_dllDir636[CCHMAXPATH]  = "";
static char g_program636[64]         = "";
static char g_pool636[4096];            /* putenv keeps the pointers */
static int  g_used636  = 0;
static int  g_count636 = 0;

static void apply636(void *, const char *name, int nameLen, const char *value, int valueLen)
{
    char *s = g_pool636 + g_used636;
    const char *old;

    if(g_used636 + nameLen + valueLen + 2 > (int)sizeof(g_pool636)) return;
    memcpy(s, name, nameLen);
    s[nameLen] = 0;
    old = getenv(s);
    if(old && *old) return;             /* SET by the user, or already set by the section of the program */
    s[nameLen] = '=';
    memcpy(s + nameLen + 1, value, valueLen);
    s[nameLen + 1 + valueLen] = 0;
    if(putenv(s) == 0) {
        g_used636 += nameLen + valueLen + 2;
        g_count636++;
    }
}

/* list of the running programs, see OdinRunEnter650 */
#define RUN650_ENTRIES 64
struct RUN650 { volatile ULONG pid; char path[CCHMAXPATH]; };
extern "C" RUN650 OdinRun650[];         /* globaldata.asm, 66 DWORDs each */

/* Patch 706: a program started by another one gets the size (ODIN_SCALE) that is set for that one, for example
 * javaw.exe of eclipse.exe or msiexec.exe of setup.exe. Its own section and a SET come first, [*] comes last. */
static void applyScale706(void *user, const char *name, int nameLen, const char *value, int valueLen)
{
    if(nameLen == 10 && !memcmp(name, "ODIN_SCALE", 10)) apply636(user, name, nameLen, value, valueLen);
}

static void parentScale706(const char *txt, int len, ULONG ppid)
{
    char path[CCHMAXPATH], name[64];
    int  i, k;

    if(!ppid) return;
    for(i = 0; i < RUN650_ENTRIES; i++) if(OdinRun650[i].pid == ppid) break;
    if(i == RUN650_ENTRIES) return;
    for(k = 0; k < CCHMAXPATH - 1 && OdinRun650[i].path[k]; k++) path[k] = OdinRun650[i].path[k];
    baseName636(path, k, name, sizeof(name));
    if(name[0]) readSection636(txt, len, name, applyScale706, NULL);
}

/* first call of the kernel32 initialization: no Win32 context yet, OS/2 calls only */
void OdinProgramSettings636(ULONG hModule)
{
    static int done = 0;
    PTIB  ptib;
    PPIB  ppib = NULL;
    const char *e;
    char *slash, *txt = NULL;
    HFILE hf;
    ULONG act, cb = 0;
    FILESTATUS3 fs;

    if(done) return;
    done = 1;
    if(DosQueryModuleName(hModule, sizeof(g_dllDir636), g_dllDir636) == 0) {
        slash = strrchr(g_dllDir636, '\\');
        if(slash) *slash = 0;
    }
    e = getenv("ODIN_CFG");
    if(e && *e && strlen(e) < sizeof(g_cfgPath636)) strcpy(g_cfgPath636, e);
    else {
        e = getenv("UNIXROOT");
        if(e && e[0] && e[1] == ':' && strlen(e) < sizeof(g_cfgPath636) - 40) strcpy(g_cfgPath636, e);
        else {
            g_cfgPath636[0] = g_dllDir636[0] ? g_dllDir636[0] : 'C';
            g_cfgPath636[1] = ':';
            g_cfgPath636[2] = 0;
        }
        cb = strlen(g_cfgPath636);
        while(cb > 2 && (g_cfgPath636[cb - 1] == '\\' || g_cfgPath636[cb - 1] == '/')) g_cfgPath636[--cb] = 0;
        strcat(g_cfgPath636, "\\var\\lib\\odin\\ODINCFG.INI");
    }
    if(DosGetInfoBlocks(&ptib, &ppib) == 0 && ppib) programName636(ppib->pib_pchcmd, g_program636, sizeof(g_program636));

    if(DosOpen((PSZ)g_cfgPath636, &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_FAIL_IF_NEW,
               OPEN_ACCESS_READONLY | OPEN_SHARE_DENYNONE | OPEN_FLAGS_NOINHERIT, NULL)) return;
    if(DosQueryFileInfo(hf, FIL_STANDARD, &fs, sizeof(fs)) == 0 && fs.cbFile > 0 && fs.cbFile < 256 * 1024 &&
       DosAllocMem((PPVOID)&txt, fs.cbFile, PAG_READ | PAG_WRITE | PAG_COMMIT) == 0)
    {
        cb = 0;
        if(DosRead(hf, txt, fs.cbFile, &cb) == 0 && cb) {
            if(g_program636[0]) readSection636(txt, cb, g_program636, apply636, NULL);
            if(ppib) parentScale706(txt, cb, ppib->pib_ulppid);         /* patch 706 */
            readSection636(txt, cb, "*", apply636, NULL);
        }
        DosFreeMem(txt);
    }
    DosClose(hf);
}

/* Patch 650: the running programs, so that ODINCFG.EXE can offer them. Every program notes its path in shared
 * memory when it is loaded. An entry is free if its process does not exist any more, so nothing has to be
 * cleaned up after a crash. */

static BOOL runs650(ULONG pid) { return pid && DosVerifyPidTid((PID)pid, 1) == 0; }

/* called by CreateWin32PeLdrExe */
void OdinRunEnter650(const char *exe)
{
    PTIB  ptib;
    PPIB  ppib;
    char  full[CCHMAXPATH];
    int   i, k;

    if(!exe || DosGetInfoBlocks(&ptib, &ppib)) return;
    if(DosQueryPathInfo((PSZ)exe, FIL_QUERYFULLNAME, full, sizeof(full))) return;
    for(i = 0; i < RUN650_ENTRIES; i++) {
        RUN650 *r = &OdinRun650[i];
        ULONG   old = r->pid;
        if(old != ppib->pib_ulpid && runs650(old)) continue;
        if(!__sync_bool_compare_and_swap(&r->pid, old, ppib->pib_ulpid)) continue;     /* another one was faster */
        r->path[0] = 0;                 /* the first character last: a reader sees nothing or the whole path */
        for(k = 1; k < CCHMAXPATH && full[k - 1]; k++) r->path[k] = full[k];
        __sync_synchronize();
        r->path[0] = full[0];
        return;
    }
}

/* Path of entry n; 0 = free, not running any more or the caller itself */
static ULONG runPath650(ULONG n, char *buf, ULONG size)
{
    PTIB  ptib;
    PPIB  ppib;
    ULONG k;
    const RUN650 *r = &OdinRun650[n];

    if(DosGetInfoBlocks(&ptib, &ppib) || r->pid == ppib->pib_ulpid || !runs650(r->pid)) return 0;
    for(k = 0; k < CCHMAXPATH && r->path[k]; k++) if(k + 1 < size) buf[k] = r->path[k];
    if(!k || k >= CCHMAXPATH || k >= size) return 0;
    buf[k] = 0;
    return k;
}

/* Patch 655: list of all pe.exe/pec.exe processes for ODINCFG.EXE, also of those that hang and of those that never got
 * as far as OdinRunEnter650. Records of DosQuerySysState(QS_PROCESS) as in hangdump.cpp; the next process follows the
 * threads of the previous one. */
typedef struct { ULONG RecType; USHORT tid, slot; ULONG sleepid, priority, systime, usertime;
                 UCHAR state, pad; USHORT pad2; } THREAD655;
typedef struct { ULONG RecType; THREAD655 *pThrdRec; USHORT pid, ppid; ULONG type, stat, sgid;
                 USHORT hMte, cTCB; } PROC655;
typedef struct { PVOID pGlobalRec; PROC655 *pProcRec; } PTRREC655;
#define PROC655_MAX 128
#define BUF655      (512 * 1024)
static USHORT g_pid655[PROC655_MAX];
static ULONG  g_pids655 = 0;

static void listPe655(void)
{
    char *b = NULL;
    char  name[CCHMAXPATH], base[16];
    PTIB  ptib;
    PPIB  ppib;

    g_pids655 = 0;
    if(DosGetInfoBlocks(&ptib, &ppib)) return;
    /* low memory and zeroed: the list ends at the first record that is not a process */
    if(DosAllocMem((PPVOID)&b, BUF655, PAG_COMMIT | PAG_READ | PAG_WRITE)) return;
    if(DosQuerySysState(0x01 /*QS_PROCESS*/, 0, 0, 0, b, BUF655) == 0) {
        PROC655 *p = ((PTRREC655 *)b)->pProcRec;
        while((ULONG)p >= (ULONG)b && (ULONG)p <= (ULONG)b + BUF655 - sizeof(PROC655) && p->RecType == 1) {
            if(p->pid != ppib->pib_ulpid && g_pids655 < PROC655_MAX && runs650(p->pid) &&
               !DosQueryModuleName(p->hMte, sizeof(name), name)) {
                baseName636(name, strlen(name), base, sizeof(base));
                if(!strcmp(base, "pe") || !strcmp(base, "pec")) g_pid655[g_pids655++] = p->pid;
            }
            if((ULONG)p->pThrdRec <= (ULONG)p) break;
            p = (PROC655 *)(p->pThrdRec + p->cTCB);
        }
    }
    DosFreeMem(b);
}

/* "<pid, 8 hex digits> <path>", the path is empty if it is not known. n = 0 reads the list again */
static ULONG peProcess655(ULONG n, char *buf, ULONG size)
{
    ULONG i, k = 0, pid;

    if(n == 0) listPe655();
    if(n >= g_pids655 || size < 10) return 0;
    pid = g_pid655[n];
    for(i = 0; i < 8; i++) buf[i] = "0123456789ABCDEF"[(pid >> (28 - 4 * i)) & 15];
    buf[8] = ' ';
    for(i = 0; i < RUN650_ENTRIES; i++) if(OdinRun650[i].pid == pid) break;
    if(i < RUN650_ENTRIES) for(; k < CCHMAXPATH - 1 && 10 + k < size && OdinRun650[i].path[k]; k++) buf[9 + k] = OdinRun650[i].path[k];
    buf[9 + k] = 0;
    return 9 + k;
}

/* Ends a process, but only one of the list above */
static ULONG killPe655(ULONG pid)
{
    ULONG i;
    listPe655();                        /* the number may belong to another program by now */
    for(i = 0; i < g_pids655; i++) if(g_pid655[i] == pid) return DosKillProcess(DKP_PROCESS, (PID)pid) == 0;
    return 0;
}

/* For ODINCFG.EXE. what: 0 = settings file, 1 = folder of Odin's DLLs, 2 = registry file, 0x100-0x13F = path of a
 * running program (patch 650). Patch 655: 0x1F0 = 1 if the following exist, 0x200 + n = process n, see peProcess655,
 * 0x300 = end process number "size", 1 = done.
 * Returns the length, 0 = unknown or buffer too small. */
extern "C" ULONG __stdcall OdinConfigInfo636(ULONG what, char *buf, ULONG size)
{
    char reg[CCHMAXPATH];
    const char *s = NULL;
    USHORT sel = RestoreOS2FS();
    ULONG boot = 3, n;

    if(what >= 0x100) {
        n = 0;
        if(what == 0x1F0) n = 1;
        else if(what == 0x300) n = killPe655(size);
        else if(buf && size) {
            if(what < 0x100 + RUN650_ENTRIES) n = runPath650(what - 0x100, buf, size);
            else if(what >= 0x200 && what < 0x200 + PROC655_MAX) n = peProcess655(what - 0x200, buf, size);
        }
        SetFS(sel);
        return n;
    }
    if(what == 0) s = g_cfgPath636;
    if(what == 1) s = g_dllDir636;
    if(what == 2) {                     /* same rule as StorePath in regstore_os2.cpp */
        const char *e = getenv("ODIN_REGSTORE_FILE");
        if(e && *e && strlen(e) < sizeof(reg)) strcpy(reg, e);
        else {
            DosQuerySysInfo(QSV_BOOT_DRIVE, QSV_BOOT_DRIVE, &boot, sizeof(boot));
            if(boot < 1 || boot > 26) boot = 3;
            strcpy(reg, "C:\\OS2\\SYSTEM\\ODINREG.DAT");
            reg[0] = (char)('A' + boot - 1);
        }
        s = reg;
    }
    SetFS(sel);
    n = s ? strlen(s) : 0;
    if(!buf || !n || n >= size) return 0;
    memcpy(buf, s, n + 1);
    return n;
}
