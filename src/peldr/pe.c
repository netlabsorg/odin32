/*
 * PELDR main exe loader code
 *
 * Copyright 1998-2001 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 2012 Dmitriy Kuminov
 *
 * Command line options:
 *   /OPT:[x1=y,x2=z,..]
 *   x = CURDIR    -> set current directory to y
 *   (not other options available at this time)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */

/* Safe wrappers depend on LIBC heap, avoid it since we need -nostdlib */
#define NO_INCL_SAFE_HIMEM_WRAPPERS

#define INCL_DOSFILEMGR          /* File Manager values      */
#define INCL_DOSERRORS           /* DOS Error values         */
#define INCL_DOSPROCESS          /* DOS Process values       */
#define INCL_DOSMISC             /* DOS Miscellanous values  */
#define INCL_DOSMODULEMGR
#define INCL_DOSSESMGR
#define INCL_WIN
#include <os2.h>
#include <bseord.h>
#include <win32type.h>
#include <misc.h>
#include <wprocess.h>
#include <win/peexe.h>
#include <odinpe.h>
#include "pe.h"

#include "helpers.h"

char INFO_BANNER[]      = "Usage: PE winexe commandline";
char szErrorTitle[]     = "Odin";
char szLoadErrorMsg[]   = "Can't load executable %s";
char szFileNotFound[]   = "File not found: %s";
char szFileErrorMsg[]   = "File IO error";
char szPEErrorMsg[]     = "Not a valid win32 exe. (perhaps 16 bits windows)";
char szCPUErrorMsg[]    = "%s doesn't run on x86 machines";
char szExeErrorMsg[]    = "%s isn't an executable";
char szInteralErrorMsg[]= "Internal Error while loading %s";
char szInteralErrorMsg1[]= "Internal Error";
char szNoKernel32Msg[]  = "Can't load/find kernel32.dll (rc=%d, module %s)";
char szBadKernel32Msg[] = "Invalid or outdated kernel32.dll";
char szErrorExports[]   = "Unable to process exports of %s";
char szErrorMemory[]    = "Memory allocation failure while loading %s";
char szErrorImports[]   = "Failure to load \"%s\" due to bad or missing %s";

char szErrDosStartSession[] = "%s is a 16 bit Windows program. Odin runs only 32 bit Windows programs (starting it with %s failed, rc=%d).";
char szAllocReason[300]  = "";   /* why AllocateExeMem failed (shown instead of szErrorMemory) */

char fullpath[CCHMAXPATH];

typedef HAB  (* APIENTRY WININITIALIZEPROC)(ULONG flOptions);
typedef BOOL (* APIENTRY WINTERMINATEPROC)(HAB hab);
typedef HMQ  (* APIENTRY WINCREATEMSGQUEUEPROC) (HAB hab, LONG cmsg);
typedef BOOL (* APIENTRY WINDESTROYMSGQUEUEPROC) (HMQ hmq);
typedef ULONG (* APIENTRY WINMESSAGEBOXPROC) (HWND hwndParent,
                                              HWND hwndOwner,
                                              PCSZ  pszText,
                                              PCSZ  pszCaption,
                                              ULONG idWindow,
                                              ULONG flStyle);
typedef void (* KRNL32EXCEPTPROC) (void *exceptframe);

WININITIALIZEPROC      MyWinInitialize      = 0;
WINTERMINATEPROC       MyWinTerminate       = 0;
WINCREATEMSGQUEUEPROC  MyWinCreateMsgQueue  = 0;
WINDESTROYMSGQUEUEPROC MyWinDestroyMsgQueue = 0;
WINMESSAGEBOXPROC      MyWinMessageBox      = 0;
KRNL32EXCEPTPROC       Krnl32SetExceptionHandler = 0;
KRNL32EXCEPTPROC       Krnl32UnsetExceptionHandler = 0;


WIN32CTOR   CreateWin32Exe       = 0;
ULONG       reservedMemory       = 0;
BOOL        fConsoleApp          = FALSE;

BOOL AllocateExeMem(char *filename, BOOL *fNEExe);

#ifdef DEBUG
void print(const char *fmt, ...)
{
    static char buf[1024];
    char *s, *e;
    ULONG dummy;
    int len;
    va_list args;
    va_start(args, fmt);
    len = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    s = buf;
    while (*s)
    {
        e = (char *)str_find_char(s, '\n');
        DosWrite((HFILE)1, s, e - s, &dummy);
        if (*e == '\n')
        {
            DosWrite((HFILE)1, "\n\r", 2, &dummy);
            e++;
        }
        s = e;
    }
}
#define DBG(a) do { print a; } while (0)
#else
#define DBG(a) do {} while (0)
#endif


//******************************************************************************
// Microsoft ACME setup bootstrapper (16 bit SETUP.EXE next to a SETUP.LST)
//
// Many Win95 era setups start with a small 16 bit SETUP.EXE that only copies
// the files listed in SETUP.LST into a temporary directory and then runs the
// 32 bit setup (ACMSETUP.EXE) with the command line from SETUP.LST. Odin can't
// run the 16 bit part, so do its work here and load the 32 bit setup instead.
//******************************************************************************
static char acmeExe[CCHMAXPATH];
static char acmeCmd[1024];
static char acmeLst[16384];

static int ci_eq(char a, char b)
{
    if (a >= 'a' && a <= 'z') a -= 32;
    if (b >= 'a' && b <= 'z') b -= 32;
    return a == b;
}

static BOOL __attribute__((noinline)) IsNEFile(const char *name)
{
    HFILE  hf = 0;
    ULONG  action, cb, off;
    APIRET rc;
    USHORT sig = 0;
    UCHAR  hdr[64];

    rc = DosOpen((PSZ)name, &hf, &action, 0, FILE_READONLY,
                 OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_FAIL_IF_NEW,
                 OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY, NULL);
    if (rc)
        return FALSE;
    rc = DosRead(hf, hdr, sizeof(hdr), &cb);
    if (rc == 0 && cb == sizeof(hdr) && hdr[0] == 'M' && hdr[1] == 'Z')
    {
        off = *(ULONG *)&hdr[0x3c];
        if (DosSetFilePtr(hf, off, FILE_BEGIN, &cb) == 0)
            DosRead(hf, &sig, 2, &cb);
    }
    DosClose(hf);
    return sig == 0x454e;   // "NE"
}

// find "[section]" (case insensitive), return the start of its first line
static const char *LstSection(const char *buf, const char *name)
{
    const char *p = buf;
    while (*p)
    {
        const char *l = str_skip_char(str_skip_char(p, ' '), '\t');
        if (*l == '[')
        {
            const char *n = name;
            l++;
            while (*n && *l && ci_eq(*l, *n)) { l++; n++; }
            if (*n == 0 && *l == ']')
            {
                p = str_find_char(l, '\n');
                return *p ? p + 1 : p;
            }
        }
        p = str_find_char(p, '\n');
        if (*p) p++;
    }
    return NULL;
}

// next "key = value" line of a section; FALSE at the end of the section
static BOOL LstNextLine(const char **pp, char *key, int cbKey, char *val, int cbVal)
{
    const char *p = *pp;
    while (p && *p)
    {
        const char *e = str_find_char(p, '\n');
        const char *l = p;
        const char *eq;
        int n;

        while (*l == ' ' || *l == '\t') l++;
        if (*l == '[')
            return FALSE;
        *pp = *e ? e + 1 : e;
        eq = l;
        while (eq < e && *eq != '=') eq++;
        if (eq < e && l < eq)
        {
            const char *ke = eq, *vs = eq + 1, *ve = e;
            while (ke > l && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
            while (vs < ve && (*vs == ' ' || *vs == '\t')) vs++;
            while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r')) ve--;
            n = ke - l;  if (n >= cbKey) n = cbKey - 1;
            memcpy(key, l, n);  key[n] = 0;
            n = ve - vs; if (n >= cbVal) n = cbVal - 1;
            memcpy(val, vs, n); val[n] = 0;
            return TRUE;
        }
        p = *pp;
    }
    return FALSE;
}

static void ClearReadOnly(const char *name)
{
    FILESTATUS3 fs;
    if (DosQueryPathInfo((PSZ)name, FIL_STANDARD, &fs, sizeof(fs)) == 0 &&
        (fs.attrFile & (FILE_READONLY | FILE_HIDDEN | FILE_SYSTEM)))
    {
        fs.attrFile &= ~(FILE_READONLY | FILE_HIDDEN | FILE_SYSTEM);
        DosSetPathInfo((PSZ)name, FIL_STANDARD, &fs, sizeof(fs), 0);
    }
}

static BOOL KeyIs(const char *key, const char *name)
{
    while (*key && *name && ci_eq(*key, *name)) { key++; name++; }
    return *key == 0 && *name == 0;
}

// returns TRUE and replaces exeName/cmdline if this is an ACME bootstrapper
static BOOL __attribute__((noinline)) AcmeBootstrap(char *exeName, char **pCmdline, char *errMsg, int cbErr)
{
    static const char *sections[][2] = {
        { "Windows 95 Params",   "Windows 95 Files"   },
        { "NT3.51 Intel Params", "NT3.51 Intel Files" },
        { "Win32 Params",        "Win32 Files"        },
        { "Params",              "Files"              } };
    // static: pe.exe is built without stack probes (__chkstk_ms), keep the frame small
    static char full[CCHMAXPATH], srcDir[CCHMAXPATH], lst[CCHMAXPATH], tmpDir[CCHMAXPATH];
    static char key[64], val[512], src[CCHMAXPATH], dst[CCHMAXPATH];
    static char tmpName[64], cmdTmpl[512];
    const char *params = NULL, *files = NULL, *p;
    PSZ    env = NULL;
    HFILE  hf = 0;
    ULONG  action, cb;
    APIRET rc;
    char  *d;
    int    i;

    tmpName[0] = 0;
    cmdTmpl[0] = 0;
    if (DosQueryPathInfo((PSZ)exeName, FIL_QUERYFULLNAME, full, sizeof(full)))
        return FALSE;
    if (!IsNEFile(full))
        return FALSE;
    strcpy(srcDir, full);
    d = (char *)str_find_last_char(srcDir, '\\');
    if (*d != '\\')
        return FALSE;
    d[1] = 0;                                   // "S:\" or "S:\DIR\"
    strcpy(lst, srcDir);
    strcat(lst, "setup.lst");

    rc = DosOpen(lst, &hf, &action, 0, FILE_READONLY,
                 OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_FAIL_IF_NEW,
                 OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY, NULL);
    if (rc)
        return FALSE;                           // not an ACME setup
    cb = 0;
    DosRead(hf, acmeLst, sizeof(acmeLst) - 1, &cb);
    DosClose(hf);
    acmeLst[cb] = 0;

    for (i = 0; i < 4 && !params; i++)
    {
        params = LstSection(acmeLst, sections[i][0]);
        files  = LstSection(acmeLst, sections[i][1]);
        if (!files) params = NULL;
    }
    if (!params)
        return FALSE;

    p = params;
    while (LstNextLine(&p, key, sizeof(key), val, sizeof(val)))
    {
        if (KeyIs(key, "TmpDirName")) strcpy(tmpName, val);
        else if (KeyIs(key, "CmdLine")) strcpy(cmdTmpl, val);
    }
    if (!tmpName[0] || !cmdTmpl[0])
        return FALSE;

    // temporary directory: %TEMP%, %TMP% or the root of the boot drive
    if (DosScanEnv((PSZ)"TEMP", &env) && DosScanEnv((PSZ)"TMP", &env))
        env = NULL;
    if (env && *env)
        strcpy(tmpDir, env);
    else
        strcpy(tmpDir, "C:\\");
    if (tmpDir[strlen(tmpDir) - 1] != '\\')
        strcat(tmpDir, "\\");
    strcat(tmpDir, tmpName);
    DosCreateDir((PSZ)tmpDir, NULL);            // may exist already

    // copy the files of the bootstrapper
    p = files;
    while (LstNextLine(&p, key, sizeof(key), val, sizeof(val)))
    {
        strcpy(src, srcDir);
        strcat(src, key);
        strcpy(dst, tmpDir);
        strcat(dst, "\\");
        strcat(dst, val);
        // files from a CD are read-only, and so are their copies: a second
        // run could not overwrite them (rc=5). Clear the attribute before
        // and after copying.
        ClearReadOnly(dst);
        rc = DosCopy((PSZ)src, (PSZ)dst, DCPY_EXISTING);
        if (rc == 0)
            ClearReadOnly(dst);
        DBG(("PE: ACME: copy %s -> %s rc=%d\n", src, dst, rc));
        if (rc)
        {
            snprintf(errMsg, cbErr, "Setup: cannot copy %s to %s (rc=%d)", src, dst, (int)rc);
            return FALSE;
        }
    }

    // build the command line: first %s = source directory, second %s = our arguments
    {
        static char srcArg[CCHMAXPATH + 2];
        const char *t = cmdTmpl;
        int   nArg = 0;
        char *o = acmeCmd;

        strcpy(srcArg, srcDir);
        if (strlen(srcArg) > 3)                 // "S:\DIR\" -> "S:\DIR"
            srcArg[strlen(srcArg) - 1] = 0;
        if (*str_find_char(srcArg, ' '))
        {
            static char q[CCHMAXPATH + 2];
            strcpy(q, "\"");
            strcat(q, srcArg);
            strcat(q, "\"");
            strcpy(srcArg, q);
        }
        // the program name: first word of CmdLine
        t = str_skip_char(t, ' ');
        strcpy(acmeExe, tmpDir);
        strcat(acmeExe, "\\");
        d = acmeExe + strlen(acmeExe);
        while (*t && *t != ' ' && d < acmeExe + sizeof(acmeExe) - 5)
            *d++ = *t++;
        *d = 0;
        if (*str_find_char(str_find_last_char(acmeExe, '\\'), '.') == 0)
            strcat(acmeExe, ".exe");
        t = str_skip_char(t, ' ');
        while (*t && o < acmeCmd + sizeof(acmeCmd) - CCHMAXPATH - 2)
        {
            if (t[0] == '%' && t[1] == 's')
            {
                const char *a = (nArg++ == 0) ? srcArg : (*pCmdline ? *pCmdline : "");
                strcpy(o, a);
                o += strlen(o);
                t += 2;
            }
            else
                *o++ = *t++;
        }
        *o = 0;
    }

    // the 32 bit setup runs in its temporary directory, like on Windows
    if (tmpDir[1] == ':')
        DosSetDefaultDisk((ULONG)((tmpDir[0] | 0x20) - 'a' + 1));
    DosSetCurrentDir((PSZ)tmpDir);

    DBG(("PE: ACME: running '%s' with '%s'\n", acmeExe, acmeCmd));
    strcpy(exeName, acmeExe);
    *pCmdline = acmeCmd;
    return TRUE;
}
//******************************************************************************
// InstallShield 3 launcher (16 bit SETUP.EXE with _INST32I.EX_ and SETUP.INS)
//
// The 16 bit launcher unpacks the 32 bit engine from _INST32I.EX_ (PKWARE DCL
// imploded files) into %TEMP%\_ISTMP0.DIR and runs it as
// "_INS0432._MP -f<source dir>\SETUP.INS". Odin can't run the 16 bit part,
// so do its work here and load the 32 bit engine (C&C Red Alert SETUP95).
//******************************************************************************
#include "isblast.c"

static int IsWriteFile(void *how, unsigned char *buf, unsigned len)
{
    ULONG cb = 0;
    return DosWrite((HFILE)how, buf, len, &cb) != 0 || cb != len;
}

static BOOL FileExists(const char *name)
{
    FILESTATUS3 fs;
    return DosQueryPathInfo((PSZ)name, FIL_STANDARD, &fs, sizeof(fs)) == 0;
}

static BOOL __attribute__((noinline)) IS3Bootstrap(char *exeName, char **pCmdline, char *errMsg, int cbErr)
{
    // static: pe.exe is built without stack probes (__chkstk_ms), keep the frame small
    static char full[CCHMAXPATH], srcDir[CCHMAXPATH], arc[CCHMAXPATH], ins[CCHMAXPATH];
    static char tmpDir[CCHMAXPATH], dst[CCHMAXPATH], name[CCHMAXPATH], tmpName[CCHMAXPATH];
    static char tmpBase[CCHMAXPATH];
    BOOL   fIS5 = FALSE;
    FILESTATUS3    fs;
    unsigned char *data = NULL, *p, *end;
    PSZ    env = NULL;
    HFILE  hf = 0;
    ULONG  action, cb, cbFile, count, i;
    APIRET rc;
    char  *d;
    BOOL   fRet = FALSE;

    acmeExe[0] = 0;
    if (DosQueryPathInfo((PSZ)exeName, FIL_QUERYFULLNAME, full, sizeof(full)))
        return FALSE;
    if (!IsNEFile(full))
        return FALSE;
    strcpy(srcDir, full);
    d = (char *)str_find_last_char(srcDir, '\\');
    if (*d != '\\')
        return FALSE;
    d[1] = 0;                                   // "S:\" or "S:\DIR\"

    // the script: <launcher name>.INS, else SETUP.INS
    strcpy(ins, full);
    d = (char *)str_find_last_char(ins, '.');
    if (*d == '.' && d > (char *)str_find_last_char(ins, '\\'))
        *d = 0;
    strcat(ins, ".INS");
    if (!FileExists(ins))
    {
        strcpy(ins, srcDir);
        strcat(ins, "SETUP.INS");
        if (!FileExists(ins))
            return FALSE;
    }
    strcpy(arc, srcDir);
    strcat(arc, "_INST32I.EX_");

    rc = DosOpen(arc, &hf, &action, 0, FILE_NORMAL,
                 OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_FAIL_IF_NEW,
                 OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY, NULL);
    if (rc)
        return FALSE;                           // not an InstallShield 3 setup
    if (DosQueryFileInfo(hf, FIL_STANDARD, &fs, sizeof(fs)) || fs.cbFile < 0x60 ||
        DosAllocMem((PPVOID)&data, fs.cbFile, PAG_COMMIT | PAG_READ | PAG_WRITE))
    {
        DosClose(hf);
        return FALSE;
    }
    cbFile = fs.cbFile;
    cb = 0;
    rc = DosRead(hf, data, cbFile, &cb);
    DosClose(hf);
    if (rc || cb != cbFile ||
        data[0] != 0x2A || data[1] != 0xAB || data[2] != 0x79 || data[3] != 0xD8)
        goto done;                              // not a Stirling/InstallShield archive

    // temporary directory: %TEMP%, %TMP% or the root of the boot drive
    if (DosScanEnv((PSZ)"TEMP", &env) && DosScanEnv((PSZ)"TMP", &env))
        env = NULL;
    if (env && *env)
        strcpy(tmpDir, env);
    else
        strcpy(tmpDir, "C:\\");
    if (tmpDir[strlen(tmpDir) - 1] != '\\')
        strcat(tmpDir, "\\");
    // InstallShield 5 (LAYOUT.BIN next to the script): its 16 bit SETUP.EXE puts
    // the engine straight into %TEMP% and runs it with
    //   -f<script> -z1 -cx -x<%TEMP%\>
    // Without -x the engine takes its own directory as the source and looks
    // there for LAYOUT.BIN (Acrobat 4: ends at once with exit code 4).
    strcpy(dst, srcDir);
    strcat(dst, "LAYOUT.BIN");
    fIS5 = FileExists(dst);
    if (fIS5)
        strcpy(tmpBase, tmpDir);                // "C:\VAR\TEMP\"
    if (fIS5)
        tmpDir[strlen(tmpDir) - 1] = 0;         // engine directly in %TEMP%
    else
    {
        strcat(tmpDir, "_ISTMP0.DIR");
        DosCreateDir((PSZ)tmpDir, NULL);        // may exist already
    }

    // header: magic, version, copyright, file count at 0x4E, entries at 0x52
    // entry: offset, packed size, size, 8 bytes date/attributes,
    //        WORD length + name, WORD length + name in the temporary directory
    count = *(ULONG *)(data + 0x4E);
    p     = data + 0x52;
    end   = data + cbFile;
    if (count == 0 || count > 64)
        goto done;
    for (i = 0; i < count; i++)
    {
        ULONG off, csize, usize;
        int   len;

        if (p + 22 > end)
            goto done;
        off   = *(ULONG *)(p + 0);
        csize = *(ULONG *)(p + 4);
        usize = *(ULONG *)(p + 8);
        p += 20;
        len = *(USHORT *)p; p += 2;
        if (len <= 0 || len >= 64 || p + len + 2 > end)
            goto done;
        memcpy(name, p, len); name[len] = 0; p += len;
        len = *(USHORT *)p; p += 2;
        if (len <= 0 || len >= 64 || p + len > end)
            goto done;
        memcpy(tmpName, p, len); tmpName[len] = 0; p += len;
        if (off >= cbFile || csize > cbFile - off)
            goto done;

        strcpy(dst, tmpDir);
        strcat(dst, "\\");
        strcat(dst, tmpName);
        ClearReadOnly(dst);
        rc = DosOpen(dst, &hf, &action, 0, FILE_NORMAL,
                     OPEN_ACTION_CREATE_IF_NEW | OPEN_ACTION_REPLACE_IF_EXISTS,
                     OPEN_SHARE_DENYWRITE | OPEN_ACCESS_WRITEONLY, NULL);
        if (rc)
        {
            snprintf(errMsg, cbErr, "Setup: cannot create %s (rc=%d)", dst, (int)rc);
            goto done;
        }
        rc = blast_mem(data + off, csize, IsWriteFile, (void *)hf);
        DosClose(hf);
        DBG(("PE: IS3: %s -> %s (%d bytes) rc=%d\n", name, dst, (int)usize, (int)rc));
        if (rc)
        {
            snprintf(errMsg, cbErr, "Setup: cannot unpack %s from %s (rc=%d)", name, arc, (int)rc);
            goto done;
        }
        if (KeyIs(name, "INSTALL.EXE"))
            strcpy(acmeExe, dst);
    }
    if (!acmeExe[0])
        goto done;

    // InstallShield 5: the engine reads LAYOUT.BIN, _SETUP.DLL, _SYS1.CAB etc.
    // from its own directory; the 16 bit SETUP.EXE copies all setup files
    // there except the DATA*.CAB archives (Acrobat 4: exit code 4 otherwise)
    if (fIS5)
    {
        static const char *is5Files[] = { "LAYOUT.BIN", "_SETUP.DLL", "OS.DAT", "LANG.DAT",
                                          "_SYS1.CAB", "_SYS1.HDR", "_USER1.CAB", "_USER1.HDR",
                                          "_ISDEL.EXE", "SETUP.INS", "SETUP.INI", "SETUP.LID",
                                          "DATA.TAG", "SETUP.BMP" };
        for (i = 0; i < sizeof(is5Files) / sizeof(is5Files[0]); i++)
        {
            strcpy(name, srcDir);
            strcat(name, is5Files[i]);
            if (!FileExists(name))
                continue;
            strcpy(dst, tmpDir);
            strcat(dst, "\\");
            strcat(dst, is5Files[i]);
            ClearReadOnly(dst);
            rc = DosCopy((PSZ)name, (PSZ)dst, DCPY_EXISTING);
            DBG(("PE: IS5: copy %s -> %s rc=%d\n", name, dst, (int)rc));
            ClearReadOnly(dst);
        }
    }

    // command line: -f<script> and our arguments
    strcpy(acmeCmd, "-f");
    if (*str_find_char(ins, ' '))
    {
        strcat(acmeCmd, "\"");
        strcat(acmeCmd, ins);
        strcat(acmeCmd, "\"");
    }
    else
        strcat(acmeCmd, ins);
    if (fIS5 && strlen(acmeCmd) + strlen(tmpBase) + 20 < sizeof(acmeCmd))
    {
        strcat(acmeCmd, " -z1 -cx -x");
        strcat(acmeCmd, tmpBase);
        // -x1"<source directory\>": where the engine finds DATA1.HDR/.CAB
        // (SETUP.EXE of Acrobat 4 builds exactly this; without it the copy
        // step ends with error -132)
        if (strlen(acmeCmd) + strlen(srcDir) + 8 < sizeof(acmeCmd))
        {
            strcat(acmeCmd, " -x1\"");
            strcat(acmeCmd, srcDir);
            strcat(acmeCmd, "\"");
        }
    }
    if (*pCmdline && **pCmdline && strlen(acmeCmd) + strlen(*pCmdline) + 2 < sizeof(acmeCmd))
    {
        strcat(acmeCmd, " ");
        strcat(acmeCmd, *pCmdline);
    }

    // the 32 bit engine runs in its temporary directory, like on Windows
    if (tmpDir[1] == ':')
        DosSetDefaultDisk((ULONG)((tmpDir[0] | 0x20) - 'a' + 1));
    DosSetCurrentDir((PSZ)tmpDir);

    DBG(("PE: IS3: running '%s' with '%s'\n", acmeExe, acmeCmd));
    strcpy(exeName, acmeExe);
    *pCmdline = acmeCmd;
    fRet = TRUE;
done:
    DosFreeMem(data);
    return fRet;
}
//******************************************************************************
// A .msi file is not an executable: start Odin's native MSIEXEC.EXE (same
// directory as PE.EXE) with "/i <msi> <rest>", like Windows does for the "open"
// verb of .msi files (and .msp: "/p").
// Returns TRUE if the file was handled (*pRc = exit code or error rc).
//******************************************************************************
static BOOL IsMsiExt(const char *name, int *pIsPatch)
{
    int len = strlen(name);
    const char *e;

    if (len < 5)
        return FALSE;
    e = name + len - 4;
    if (e[0] != '.')
        return FALSE;
    if ((e[1] | 0x20) == 'm' && (e[2] | 0x20) == 's' && (e[3] | 0x20) == 'i')
    {
        *pIsPatch = 0;
        return TRUE;
    }
    if ((e[1] | 0x20) == 'm' && (e[2] | 0x20) == 's' && (e[3] | 0x20) == 'p')
    {
        *pIsPatch = 1;
        return TRUE;
    }
    return FALSE;
}

static BOOL RunMsiExec(const char *msiFile, const char *rest, int fPatch,
                       char *errMsg, int cbErr, ULONG *pRc)
{
    PTIB   ptib;
    PPIB   ppib;
    char   pgm[CCHMAXPATH];
    char   full[CCHMAXPATH];
    char   args[CCHMAXPATH * 2 + 512];
    char   fail[CCHMAXPATH];
    RESULTCODES res;
    char  *p;
    int    n;
    APIRET rc;

    /* full path of the msi file (the child may change directories) */
    if (DosQueryPathInfo((PSZ)msiFile, FIL_QUERYFULLNAME, full, sizeof(full)) != NO_ERROR)
        strcpy(full, msiFile);

    /* MSIEXEC.EXE next to PE.EXE, else let DosExecPgm search the PATH */
    strcpy(pgm, "msiexec.exe");
    pgm[0] = 0;
    if (DosGetInfoBlocks(&ptib, &ppib) == 0 &&
        DosQueryModuleName(ppib->pib_hmte, sizeof(pgm), pgm) == 0)
    {
        p = pgm + strlen(pgm) - 1;
        while (p >= pgm && *p != '\\' && *p != '/')
            --p;
        if (p >= pgm)
        {
            p[1] = 0;
            strcat(pgm, "msiexec.exe");
            FILESTATUS3 fs;
            if (DosQueryPathInfo(pgm, FIL_STANDARD, &fs, sizeof(fs)) != NO_ERROR)
                strcpy(pgm, "msiexec.exe");
        }
        else
            strcpy(pgm, "msiexec.exe");
    }
    else
        strcpy(pgm, "msiexec.exe");

    /* argument block: program name \0 arguments \0 \0 */
    n = 0;
    strcpy(args, "msiexec.exe");
    n = strlen(args) + 1;
    strcpy(args + n, fPatch ? "/p \"" : "/i \"");
    strcat(args + n, full);
    strcat(args + n, "\"");
    if (rest && *rest)
    {
        strcat(args + n, " ");
        strcat(args + n, rest);
    }
    n += strlen(args + n) + 1;
    args[n] = 0;

    DBG(("PE: MSI: %s %s\n", pgm, args + strlen(args) + 1));

    res.codeTerminate = 0;
    res.codeResult = 0;
    rc = DosExecPgm(fail, sizeof(fail), EXEC_SYNC, (PSZ)args, NULL, &res, (PSZ)pgm);
    if (rc)
    {
        snprintf(errMsg, cbErr, "Can't start %s for %s (rc=%d)", pgm, msiFile, (int)rc);
        return FALSE;
    }
    *pRc = res.codeResult;
    return TRUE;
}
//******************************************************************************
//******************************************************************************
int simple_main()
{
    DBG(("PE: BEGIN (DEBUG mode)\n"));

    HAB    hab = 0;                             /* PM anchor block handle       */
    HMQ    hmq = 0;                             /* Message queue handle         */
    char   exeName[CCHMAXPATH];
    char   fullpath[CCHMAXPATH * 2];
    char   errorMod[CCHMAXPATH];
    char   szErrorMsg[512];
    char  *pszErrorMsg = NULL;
    APIRET  rc;
    HMODULE hmodPMWin = 0, hmodKernel32 = 0;
    PTIB   ptib;
    PPIB   ppib;
    char  *cmdline, *win32cmdline, *peoptions;
    BOOL   fVioConsole, fIsNEExe;

    char *pszTemp, *pszTemp2;

    DosGetInfoBlocks(&ptib, &ppib);

#ifdef COMMAND_LINE_VERSION
    if(DosGetInfoBlocks(&ptib, &ppib) == 0)
    {
        //switch process type to PM so the command line app can create PM
        //windows
        ppib->pib_ultype = 3;
    }
#endif

    fullpath[0] = 0;
    DosQueryModuleName(ppib->pib_hmte, sizeof(fullpath), fullpath);

    pszTemp = fullpath + strlen(fullpath) - 1;
    while (pszTemp >= fullpath && (*pszTemp != '\\' && *pszTemp != '/'))
        --pszTemp;
    if (pszTemp >= fullpath)
    {
        *pszTemp = 0;
        strcat(fullpath, ";%BeginLIBPATH%");
        DosSetExtLIBPATH(fullpath, BEGIN_LIBPATH);
        DBG(("PE: Added '%s' to BEGINLIBPATH\n", fullpath));
    }

    cmdline = ppib->pib_pchcmd;
    if (cmdline)
    {
        cmdline += strlen(cmdline) + 1; // skip executable name
        if (!*cmdline)
            cmdline = NULL;
    }

    if (cmdline)
    {
        DBG(("PE: Full command line:  '%s'\n", cmdline));

        pszTemp = (char *)str_skip_char(cmdline, ' ');

        // get PE options
        if (str_starts_with(pszTemp, "/OPT:["))
        {
            const char *end = str_find_char(pszTemp , ']');
            if (*end)
                pszTemp = (char *)str_skip_char(end + 1, ' ');
            else
                peoptions = NULL;
        }

        // get Win32 executable name
        int delim = ' ';
        if (*pszTemp == '"')
        {
            pszTemp++;
            delim = '"';
        }
        pszTemp2 = exeName;
        while (*pszTemp && *pszTemp != delim &&
               (pszTemp2 - exeName) < CCHMAXPATH - 1)
        {
            *pszTemp2++ = *pszTemp++;
        }
        *pszTemp2 = '\0';
        if (delim == '"')
            pszTemp++;
        pszTemp = (char *)str_skip_char(pszTemp, ' ');

        // get Win32 command line
        win32cmdline = pszTemp;

        // get the filename component
        pszTemp = exeName + strlen(exeName) - 1;
        while (pszTemp >= exeName && (*pszTemp != '\\' && *pszTemp != '/'))
            --pszTemp;
        ++pszTemp;

        // add the .EXE extension if missing (only if there's no extension already)
        if (*str_find_char(pszTemp, '.') == '\0')
        {
            int i = strlen(exeName);
            if (i + 4 < CCHMAXPATH)
                strcat(exeName, ".exe");
        }

        // try to locate the executable
        if (pszTemp == exeName)
        {
            // no path information, perform a search

            char newExeName[CCHMAXPATH];

            if(DosSearchPath( SEARCH_CUR_DIRECTORY | SEARCH_ENVIRONMENT | SEARCH_IGNORENETERRS
                              , "WINDOWSPATH"           /* environment value */
                              , exeName                 /* Name of file to look for */
                              , newExeName              /* Result of the search     */
                              , sizeof(newExeName)      /* Length of search buffer  */
                              ) == NO_ERROR)
            {
                strcpy(exeName, newExeName);
            }
            /* patch 317: like Windows, also search PATH (pe msiexec.exe) */
            else if(DosSearchPath( SEARCH_ENVIRONMENT | SEARCH_IGNORENETERRS
                              , "PATH", exeName, newExeName, sizeof(newExeName)) == NO_ERROR)
            {
                strcpy(exeName, newExeName);
            }
        }

        DBG(("PE: Win32 EXE:          '%s'\n", exeName));
        DBG(("PE: Win32 command line: '%s'\n", win32cmdline));

        FILESTATUS3 fstat3;
        if (DosQueryPathInfo(exeName, FIL_STANDARD, (PVOID)&fstat3, sizeof(fstat3)) != NO_ERROR)
        {
            snprintf(szErrorMsg, sizeof(szErrorMsg), szFileNotFound, exeName);
            pszErrorMsg = szErrorMsg;
        }
    }
    else
    {
        // No command line, show the usage message
        pszErrorMsg = INFO_BANNER;
    }

    // a .msi / .msp package: hand it to MSIEXEC.EXE
    if (!pszErrorMsg)
    {
        int fPatch = 0;
        if (IsMsiExt(exeName, &fPatch))
        {
            ULONG msiRc = 0;
            szErrorMsg[0] = 0;
            if (RunMsiExec(exeName, win32cmdline, fPatch, szErrorMsg, sizeof(szErrorMsg), &msiRc))
            {
                DBG(("PE: END (msiexec returned %d)\n", (int)msiRc));
                return (int)msiRc;
            }
            pszErrorMsg = szErrorMsg;
        }
    }

    // a 16 bit ACME setup bootstrapper? Do its work and run the 32 bit setup
    if (!pszErrorMsg)
    {
        szErrorMsg[0] = 0;
        if (!AcmeBootstrap(exeName, &win32cmdline, szErrorMsg, sizeof(szErrorMsg)))
        {
            if (szErrorMsg[0])
                pszErrorMsg = szErrorMsg;
            // a 16 bit InstallShield 3 launcher? Unpack and run the 32 bit engine
            else if (!IS3Bootstrap(exeName, &win32cmdline, szErrorMsg, sizeof(szErrorMsg)) && szErrorMsg[0])
                pszErrorMsg = szErrorMsg;
        }
    }

    if (!pszErrorMsg)
    {
        fIsNEExe = FALSE;
        if (AllocateExeMem(exeName, &fIsNEExe) || fIsNEExe)
        {
            if (fIsNEExe)
            {
                STARTDATA sdata = {0};
                ULONG idSession;
                PID   pid;

                sdata.Length    = sizeof(sdata);
                sdata.PgmName   = (PSZ)"w16odin.exe";
                strcpy(fullpath, exeName);
                strcat(fullpath, " ");
                strcat(fullpath, win32cmdline);
                sdata.PgmInputs = fullpath;
                sdata.FgBg      = SSF_FGBG_FORE;
                sdata.SessionType = SSF_TYPE_WINDOWEDVDM;
                rc = DosStartSession(&sdata, &idSession, &pid);
                if (rc)
                {
                    snprintf(szErrorMsg, sizeof(szErrorMsg), szErrDosStartSession, exeName, sdata.PgmName, rc);
                    pszErrorMsg = szErrorMsg;
                }
                else
                {
                    // we don't need to do anything else, return shortly
                    DBG(("PE: END (returning 0)\n"));
                    return 0;
                }
            }
        }
        else
        {
            if (szAllocReason[0])
                snprintf(szErrorMsg, sizeof(szErrorMsg), "%s: %s", exeName, szAllocReason);
            else
                snprintf(szErrorMsg, sizeof(szErrorMsg), szErrorMemory, exeName);
            pszErrorMsg = szErrorMsg;
        }
    }

    // Resolve PM functions (needed to show the pszErrorMsg box too)
    rc = DosLoadModule(exeName, sizeof(exeName), "PMWIN", &hmodPMWin);
    rc = DosQueryProcAddr(hmodPMWin, ORD_WIN32INITIALIZE, NULL, (PFN *)&MyWinInitialize);
    rc = DosQueryProcAddr(hmodPMWin, ORD_WIN32TERMINATE, NULL, (PFN *)&MyWinTerminate);
    rc = DosQueryProcAddr(hmodPMWin, ORD_WIN32CREATEMSGQUEUE, NULL, (PFN *)&MyWinCreateMsgQueue);
    rc = DosQueryProcAddr(hmodPMWin, ORD_WIN32DESTROYMSGQUEUE, NULL, (PFN *)&MyWinDestroyMsgQueue);
    rc = DosQueryProcAddr(hmodPMWin, ORD_WIN32MESSAGEBOX, NULL, (PFN *)&MyWinMessageBox);

    if ((hab = MyWinInitialize(0)) &&
        (hmq = MyWinCreateMsgQueue(hab, 0)))
    {
        if (!pszErrorMsg)
        {
            errorMod[0] = 0;
            rc = DosLoadModule(errorMod, sizeof(errorMod), "KERNEL32", &hmodKernel32);
            if (rc)
            {
                snprintf(szErrorMsg, sizeof(szErrorMsg), szNoKernel32Msg, rc, errorMod);
                pszErrorMsg = szErrorMsg;
            }
            else
            {
                rc = DosQueryProcAddr(hmodKernel32, 0, "_CreateWin32PeLdrExe@36", (PFN *)&CreateWin32Exe);
                if (rc)
                {
                    snprintf(szErrorMsg, sizeof(szErrorMsg), szBadKernel32Msg);
                    pszErrorMsg = szErrorMsg;
                }
            }

            if (!pszErrorMsg)
            {
#ifdef COMMAND_LINE_VERSION
                fVioConsole = TRUE;
#else
                fVioConsole = FALSE;
#endif
                DBG(("PE: fVioConsole: %d\n", fVioConsole));

                rc = CreateWin32Exe(exeName, win32cmdline, peoptions, reservedMemory, 0,
                                    fConsoleApp, fVioConsole, errorMod, sizeof(errorMod));
                if (rc != LDRERROR_SUCCESS)
                {
                    switch (rc)
                    {
                    case LDRERROR_INVALID_MODULE:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szLoadErrorMsg, exeName);
                        break;
                    case LDRERROR_INVALID_CPU:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szCPUErrorMsg, exeName);
                        break;
                    case LDRERROR_FILE_SYSTEM:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szExeErrorMsg, exeName);
                        break;
                    case LDRERROR_MEMORY:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szErrorMemory, exeName);
                        break;
                    case LDRERROR_EXPORTS:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szErrorExports, exeName);
                        break;
                    case LDRERROR_IMPORTS:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szErrorImports, exeName, errorMod);
                        break;
                    case LDRERROR_INVALID_SECTION:
                    default:
                        snprintf(szErrorMsg, sizeof(szErrorMsg), szInteralErrorMsg, exeName);
                        break;
                    }

                    pszErrorMsg = szErrorMsg;
                }
            }
        }

        if (pszErrorMsg)
            MyWinMessageBox(HWND_DESKTOP, NULLHANDLE, pszErrorMsg, szErrorTitle,
                            0, MB_OK | MB_ERROR | MB_MOVEABLE);
    }
    else
    {
        DBG(("PE: WinInitialize/WinCreateMsgQueue failed!\n"));
    }

    if(hmodKernel32)
        DosFreeModule(hmodKernel32);

    if (hmq)
        MyWinDestroyMsgQueue(hmq);
    if (hab)
        MyWinTerminate(hab);

    if(hmodPMWin)
        DosFreeModule(hmodPMWin);

#ifdef DEBUG
    if (pszErrorMsg)
        DBG(("PE: Error: '%s'\n", pszErrorMsg));
#endif

    DBG(("PE: END (returning %d)\n", pszErrorMsg ? 1 : 0));
    return pszErrorMsg ? 1 : 0;
}

//******************************************************************************
//SvL: Reserve memory for win32 exes without fixups
//     This is done before any Odin or PMWIN dll is loaded, so we'll get
//     a very low virtual address. (which is exactly what we want)
//******************************************************************************
BOOL AllocateExeMem(char *filename, BOOL *fNEExe)
{
    HFILE  dllfile = 0;
    char   *tmp;
    ULONG  action, ulRead, signature;
    APIRET rc;
    IMAGE_DOS_HEADER doshdr;
    IMAGE_OPTIONAL_HEADER oh;
    IMAGE_FILE_HEADER     fh;
    ULONG  address = 0;
    ULONG  alloccnt = 0;
    ULONG  diff, i, baseAddress;
    ULONG  ulSysinfo, flAllocMem = 0;
    BOOL   ret = FALSE;
    ULONG  allocSize = FALLOC_SIZE;

    // Reserve enough space to store 4096 pointers to 1MB memory chunks +
    // 16 pointers to 64K memory chunks (1MB) for the extra loop (see below)
    static ULONG memallocs[4096 + 16];

    *fNEExe = FALSE;

    rc = DosOpen(filename, &dllfile, &action, 0, FILE_READONLY, OPEN_ACTION_OPEN_IF_EXISTS|OPEN_ACTION_FAIL_IF_NEW, OPEN_SHARE_DENYNONE|OPEN_ACCESS_READONLY, NULL);
    if(rc) {
        dllfile = 0;
        snprintf(szAllocReason, sizeof(szAllocReason), "cannot open the file (rc=%lu)", rc);
        goto end; //oops
    }

    //read dos header
    if(DosRead(dllfile, (LPVOID)&doshdr, sizeof(doshdr), &ulRead)) {
        goto end;
    }
    if(DosSetFilePtr(dllfile, doshdr.e_lfanew, FILE_BEGIN, &ulRead)) {
        goto end;
    }
    //read signature dword
    if(DosRead(dllfile, (LPVOID)&signature, sizeof(signature), &ulRead)) {
        goto end;
    }
    //read pe header
    if(DosRead(dllfile, (LPVOID)&fh, sizeof(fh), &ulRead)) {
        goto end;
    }
    //read optional header
    if(DosRead(dllfile, (LPVOID)&oh, sizeof(oh), &ulRead)) {
        goto end;
    }
    if(doshdr.e_magic != IMAGE_DOS_SIGNATURE || signature != IMAGE_NT_SIGNATURE) {
        if(doshdr.e_magic == IMAGE_DOS_SIGNATURE && LOWORD(signature) == IMAGE_OS2_SIGNATURE) {
            *fNEExe = TRUE;
            snprintf(szAllocReason, sizeof(szAllocReason),
                     "16 bit Windows program. Odin runs only 32 bit Windows programs.");
        }
        else if(doshdr.e_magic == IMAGE_DOS_SIGNATURE)
            snprintf(szAllocReason, sizeof(szAllocReason),
                     "DOS program (or other non-Win32 format), not a 32 bit Windows program.");
        else
            snprintf(szAllocReason, sizeof(szAllocReason), "not an executable file.");
        goto end;
    }
    fConsoleApp = (oh.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI);

    DBG(("PE: AllocateExeMem: oh.Subsystem: %d\n", oh.Subsystem));
    DBG(("PE: AllocateExeMem: oh.ImageBase: 0x%08X\n", oh.ImageBase));
    DBG(("PE: AllocateExeMem: oh.SizeOfImage: 0x%08X\n", oh.SizeOfImage));

    // check for high memory support
    rc = DosQuerySysInfo(QSV_VIRTUALADDRESSLIMIT, QSV_VIRTUALADDRESSLIMIT, &ulSysinfo, sizeof(ulSysinfo));
    if (rc == 0 && ulSysinfo > 512)   //VirtualAddresslimit is in MB
    {
        flAllocMem = PAG_ANY;      // high memory support. Let's use it!
    }

    DBG(("PE: AllocateExeMem: VIRTUALADDRESSLIMIT: %d (rc %d)\n", ulSysinfo, rc));

    if(oh.ImageBase < 512*1024*1024) {
        flAllocMem = 0;
    }
    else {
        if(flAllocMem == 0) {
            snprintf(szAllocReason, sizeof(szAllocReason),
                     "image base 0x%08lX is above 512 MB, but high memory is not available "
                     "(VIRTUALADDRESSLIMIT in CONFIG.SYS)", oh.ImageBase);
            goto end; //no support for > 512 MB
        }
    }
    while(TRUE) {
        rc = DosAllocMem((PPVOID)&address, allocSize, PAG_READ | flAllocMem);
        if(rc) break;

        if(address + allocSize >= oh.ImageBase) {
            if(address > oh.ImageBase) {//we've passed it!
                DosFreeMem((PVOID)address);
                break;
            }
            //found the right address
            DosFreeMem((PVOID)address);

            diff = oh.ImageBase - address;
            if(diff) {
                rc = DosAllocMem((PPVOID)&address, diff, PAG_READ | flAllocMem);
                if(rc) break;
            }
            rc = DosAllocMem((PPVOID)&baseAddress, oh.SizeOfImage, PAG_READ | PAG_WRITE | flAllocMem);
            if(rc) break;

            // Sometimes it's possible that a smaller block of memory enough to
            // fit SizeOfImage is available below the target base address which
            // will be skipped by the loop allocating memory in FALLOC_SIZE
            // chunks when FALLOC_SIZE is greater than SizeOfImage. Continue
            // allocation in smaller chunks in this case to get a perfect match.
            if (baseAddress != oh.ImageBase) {
                // save already allocated blocks for further release
                memallocs[alloccnt++] = diff;
                memallocs[alloccnt++] = baseAddress;
                // set the exact chunk size
                allocSize = oh.SizeOfImage;
                continue;
            }

            if(diff) DosFreeMem((PVOID)address);

            reservedMemory = baseAddress;
            break;
        }
        memallocs[alloccnt++] = address;
    }
    for(i=0;i<alloccnt;i++) {
        DosFreeMem((PVOID)memallocs[i]);
    }
    ret = rc == 0;
    if(!ret)
        snprintf(szAllocReason, sizeof(szAllocReason),
                 "cannot reserve memory at the image base 0x%08lX, size 0x%08lX (rc=%lu, "
                 "address space below it already used)", oh.ImageBase, oh.SizeOfImage, rc);
end:
    if(dllfile) DosClose(dllfile);
    DBG(("PE: AllocateExeMem: reservedMemory: 0x%08X\n", reservedMemory));
    DBG(("PE: AllocateExeMem: returning %d\n", ret));
    return ret;
}
//******************************************************************************
//******************************************************************************
