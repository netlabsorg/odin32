/* $Id: wprocess.cpp,v 1.194 2004-02-24 11:46:10 sandervl Exp $ */

/*
 * Win32 process functions
 *
 * Copyright 1998-2000 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 2000 knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 * Copyright 2003 Innotek Systemberatung GmbH (sandervl@innotek.de)
 *
 *
 * NOTE: Even though Odin32 OS/2 apps don't switch FS selectors,
 *       we still allocate a TEB to store misc information.
 *
 * TODO: What happens when a dll is first loaded as LOAD_LIBRARY_AS_DATAFILE
 *       and then for real? (first one not freed of course)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <odin.h>
#include <odinwrap.h>
#include <os2win.h>
#include "odintrace.h"
extern "C" void OdinNoteChildProcess(HANDLE h, DWORD pid);   // process.cpp
extern "C" void OdinNoteDetached637(HANDLE h);               // process.cpp
extern "C" void OdinXprocLaunch531(const char *cmd, BOOL inherit, DWORD pid);   // kobjects.cpp
extern "C" void OdinXprocInherit534(const char *cmd, BOOL inherit);             // kobjects.cpp
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __KLIBC__
#include <klibc/startup.h>
#endif

#include <unicode.h>
#include "windllbase.h"
#include "winexebase.h"
#include "windllpeldr.h"
#include "winexepeldr.h"
#include "windlllx.h"
#include <vmutex.h>
#include <handlemanager.h>
#include <odinpe.h>

#include "odin32validate.h"
#include "exceptutil.h"
#include "asmutil.h"
#include "oslibdos.h"
#include "oslibmisc.h"
#include "oslibdebug.h"
#include "hmcomm.h"

#include "console.h"
#include "wincon.h"
#include "versionos2.h"    /*PLF Wed  98-03-18 02:36:51*/
#include <wprocess.h>
#include "mmap.h"
#include "initterm.h"
#include "directory.h"
#include "shellapi.h"

#include <win/ntddk.h>
#include <win/psapi.h>
#include <win/options.h>

#include <custombuild.h>

#define DBG_LOCALLOG    DBG_wprocess
#include "dbglocal.h"

#ifdef PROFILE
#include <perfview.h>
#include <profiler.h>
#endif /* PROFILE */


ODINDEBUGCHANNEL(KERNEL32-WPROCESS)


//environ.cpp
char *CreateNewEnvironment(char *lpEnvironment);

/*******************************************************************************
*   Global Variables                                                           *
*******************************************************************************/
BOOL    fIsOS2Image = FALSE;            /* TRUE  -> Odin32 OS/2 application (not converted!) */
                                        /* FALSE -> otherwise */
BOOL    fSwitchTIBSel = FALSE;          // TRUE  -> switch TIB selectors
                                        // FALSE -> don't
BOOL    fForceWin32TIB = FALSE;         // TRUE  -> force TIB switch
                                        // FALSE -> not enabled
BOOL    fExitProcess = FALSE;

//Commandlines
PCSTR   pszCmdLineA;                    /* ASCII/ANSII commandline. */
PCWSTR  pszCmdLineW;                    /* Unicode commandline. */
char    **__argvA = NULL;               /* command line arguments in ANSI */
int     __argcA = 0;                    /* number of arguments in __argcA */

//Process database
PDB          ProcessPDB = {0};
ENVDB        ProcessENVDB = {0};
CONCTRLDATA  ProcessConCtrlData = {0};
STARTUPINFOA StartupInfo = {0};
/* The TEB's "PEB" is the Win9x PDB; NT programs find RTL_USER_PROCESS_PARAMETERS
 * through PEB+0x10. Laid out as on NT (Flags = 1: normalized), filled in
 * OdinFillProcessParameters() once the EXE path is known. */
DWORD        unknownPDBData[0x2A0/4] = {0x2A0, 0x2A0, 1};
/* NT reads PEB+0xA0 as LoaderLock (RTL_CRITICAL_SECTION*): chrome_elf checks
 * LoaderLock->OwningThread == own thread id. Never held: OwningThread = 0. */
static DWORD pdbLoaderLock[6] = {0, (DWORD)-1, 0, 0, 0, 0};
static WCHAR ppImagePath[MAX_PATH], ppCurDir[MAX_PATH + 1];

static void ppSetString(int off, WCHAR *str)
{
    int len = str ? lstrlenW(str) * 2 : 0;
    unknownPDBData[off/4]     = len | ((len + 2) << 16);     /* Length, MaximumLength */
    unknownPDBData[off/4 + 1] = (DWORD)str;
}

extern "C" void OdinFillProcessParameters(const char *exepath)
{
    static WCHAR empty[1] = {0};
    int n;

    if (exepath)
        MultiByteToWideChar(CP_ACP, 0, exepath, -1, ppImagePath, MAX_PATH);
    n = GetCurrentDirectoryW(MAX_PATH, ppCurDir);
    if (n > 0 && n < MAX_PATH && ppCurDir[n-1] != '\\') { ppCurDir[n] = '\\'; ppCurDir[n+1] = 0; }

    unknownPDBData[0x18/4] = (DWORD)GetStdHandle(STD_INPUT_HANDLE);
    unknownPDBData[0x1C/4] = (DWORD)GetStdHandle(STD_OUTPUT_HANDLE);
    unknownPDBData[0x20/4] = (DWORD)GetStdHandle(STD_ERROR_HANDLE);
    ppSetString(0x24, ppCurDir);                 /* CurrentDirectory.DosPath */
    ppSetString(0x30, empty);                    /* DllPath */
    ppSetString(0x38, ppImagePath);              /* ImagePathName */
    ppSetString(0x40, (WCHAR *)pszCmdLineW);     /* CommandLine */
    unknownPDBData[0x48/4] = (DWORD)GetEnvironmentStringsW();   /* Environment */
    ppSetString(0x70, ppImagePath);              /* WindowTitle */
    ppSetString(0x78, empty);                    /* DesktopInfo */
    ppSetString(0x80, empty);                    /* ShellInfo */
    ppSetString(0x88, empty);                    /* RuntimeData */
}
USHORT       ProcessTIBSel = 0;
DWORD       *TIBFlatPtr    = 0;

//list of thread database structures
static TEB      *threadList = 0;
static VMutex    threadListMutex;

/**
 * LoadLibraryExA callback for LX Dlls, it's call only on the initial load.
 * Maintained by ODIN_SetLxDllLoadCallback().
 * Note! Because of some hacks it may also be called from Win32LxDll::Release().
 */
PFNLXDLLLOAD pfnLxDllLoadCallback = NULL;

extern "C" {

//******************************************************************************
//******************************************************************************
VOID WIN32API ForceWin32TIB()
{
    if(!fForceWin32TIB) {
        ODIN_SetTIBSwitch(TRUE);
        fForceWin32TIB = TRUE;
    }
    return;
}
//******************************************************************************
//******************************************************************************
TEB *WIN32API GetThreadTEB()
{
    if(TIBFlatPtr == NULL) {
        return 0;
    }
    return (TEB *)*TIBFlatPtr;
}
//******************************************************************************
//******************************************************************************
TEB *WIN32API GetTEBFromThreadId(ULONG threadId)
{
 TEB *teb = threadList;

    threadListMutex.enter();
    while(teb) {
        if(teb->o.odin.threadId == threadId) {
            break;
        }
        teb = teb->o.odin.next;
    }
    threadListMutex.leave();
    return teb;
}
//******************************************************************************
//******************************************************************************
/* Patch 609 (only with ODIN_STKPROF=1, prof604.h): the last two words of the free area in the thread block
 * take the place of the last indirect call of Chromium in this thread and its frame pointer. */
#define PROF609_WORD 637                /* of pad6[639] */
extern "C" ULONG OdinProf609Offset(void)        /* 0: no room */
{
    TEB *teb = (TEB *)0x10000;
    if(sizeof(teb->o.odin) > PROF609_WORD * sizeof(DWORD)) return 0;
    return (ULONG)&teb->o.pad6[PROF609_WORD] - 0x10000;
}
/* that place and its callers; under the list lock, so the thread cannot go away meanwhile */
extern "C" int OdinProf609Walk(ULONG tid, ULONG *out, int most)
{
    int n = 0;
    threadListMutex.enter();
    for(TEB *teb = threadList; teb; teb = teb->o.odin.next) {
        if((teb->o.odin.threadId & 0xFFFF) != tid) continue;
        ULONG hi = (ULONG)teb->stack_top, lo = (ULONG)teb->stack_low;
        ULONG bp = teb->o.pad6[PROF609_WORD + 1];
        if(lo > hi) { ULONG x = lo; lo = hi; hi = x; }
        if(!teb->o.pad6[PROF609_WORD]) break;
        out[n++] = teb->o.pad6[PROF609_WORD];
        while(n < most && !(bp & 3) && bp >= lo && bp < hi && hi - bp >= 8) {    /* 661: bp + 8 wrapped around for FFFFFFFC */
            ULONG next = ((volatile ULONG *)bp)[0];
            out[n++] = ((volatile ULONG *)bp)[1];
            if(next <= bp) break;
            bp = next;
        }
        break;
    }
    threadListMutex.leave();
    return n;
}
TEB *WIN32API GetTEBFromThreadHandle(HANDLE hThread)
{
 TEB *teb = threadList;

    threadListMutex.enter();
    while(teb) {
        if(teb->o.odin.hThread == hThread) {
            break;
        }
        teb = teb->o.odin.next;
    }
    threadListMutex.leave();
    return teb;
}
//******************************************************************************
//Allocate TEB structure for new thread
//******************************************************************************
TEB *WIN32API CreateTEB(HANDLE hThread, DWORD dwThreadId)
{
    USHORT tibsel;
    TEB   *winteb;

    if(OSLibAllocSel(sizeof(TEB), &tibsel) == FALSE)
    {
        dprintf(("InitializeTIB: selector alloc failed!!"));
        DebugInt3();
        return NULL;
    }
    winteb = (TEB *)OSLibSelToFlat(tibsel);
    if(winteb == NULL)
    {
        dprintf(("InitializeTIB: DosSelToFlat failed!!"));
        DebugInt3();
        return NULL;
    }
    memset(winteb, 0, sizeof(TEB));
    dprintf(("TIB selector %x; linaddr 0x%x", tibsel, winteb));

    threadListMutex.enter();
    TEB *teblast   = threadList;
    if(!teblast) {
        threadList = winteb;
        winteb->o.odin.next = NULL;
    }
    else {
        while(teblast->o.odin.next) {
            teblast = teblast->o.odin.next;
        }
        teblast->o.odin.next = winteb;
    }
    threadListMutex.leave();

    winteb->except      = (PVOID)-1;               /* 00 Head of exception handling chain */
    winteb->htask16     = (USHORT)OSLibGetPIB(PIB_TASKHNDL); /* 0c Win16 task handle */
    winteb->stack_sel   = getSS();                 /* 0e 16-bit stack selector */
    winteb->self        = winteb;                  /* 18 Pointer to this structure */
    winteb->flags       = TEBF_WIN32;              /* 1c Flags */
    winteb->queue       = 0;                       /* 28 Message queue */
    winteb->tls_ptr     = &winteb->tls_array[0];   /* 2c Pointer to TLS array */
    winteb->process     = &ProcessPDB;             /* 30 owning process (used by NT3.51 applets)*/
    winteb->delta_priority  = THREAD_PRIORITY_NORMAL;
    winteb->process     = &ProcessPDB;

    //store selector of new TEB
    winteb->teb_sel = tibsel;

    winteb->o.odin.hThread  = hThread;
    winteb->o.odin.threadId = dwThreadId;
    /* NT ClientId at TEB+0x20/0x24: chrome_elf compares TEB+0x24 with LoaderLock->OwningThread */
    winteb->pid = (void *)GetCurrentProcessId();
    winteb->tid = (void *)dwThreadId;

    // Event semaphore (auto-reset) to signal message post to MsgWaitForMultipleObjects
    winteb->o.odin.hPostMsgEvent = CreateEventA(NULL, FALSE, FALSE, NULL);

    return winteb;
}
//******************************************************************************
// Set up the TIB selector and memory for the main thread
//******************************************************************************
// patch 545: when (ms) the steps in here were reached, written by kobjects.cpp
extern "C" DWORD OdinMain545[10];
DWORD OdinMain545[10] = {0};
#define MT545(n) (OdinMain545[n] = GetTickCount())

TEB *WIN32API InitializeMainThread()
{
    HANDLE hThreadMain;
    TEB   *teb;

    //Allocate one dword to store the flat address of our TEB
    dprintf(("InitializeMainThread Process handle %x, id %x", GetCurrentProcess(), GetCurrentProcessId()));

    MT545(0);
    TIBFlatPtr = (DWORD *)OSLibAllocThreadLocalMemory(1);
    if(TIBFlatPtr == 0) {
        dprintf(("InitializeTIB: local thread memory alloc failed!!"));
        DebugInt3();
        return NULL;
    }
    //SvL: This doesn't really create a thread, but only sets up the
    //     handle of thread 0
    hThreadMain = HMCreateThread(NULL, 0, 0, 0, 0, 0, TRUE);

    MT545(1);
    //create and initialize TEB
    teb = CreateTEB(hThreadMain, GetCurrentThreadId());
    MT545(2);
    if(teb == NULL || InitializeThread(teb, TRUE) == FALSE) {
        DebugInt3();
        return NULL;
    }

    MT545(3);
    ProcessTIBSel              = teb->teb_sel;

    //todo initialize PDB during process creation
    //todo: initialize TLS array if required
    //TLS in executable always TLS index 0?
////        ProcessPDB.exit_code       = 0x103; /* STILL_ACTIVE */
    ProcessPDB.threads         = 1;
    ProcessPDB.running_threads = 1;
    ProcessPDB.ring0_threads   = 1;
    ProcessPDB.system_heap     = GetProcessHeap();
    ProcessPDB.parent          = 0;
    ProcessPDB.group           = &ProcessPDB;
    ProcessPDB.priority        = (DWORD)&pdbLoaderLock[0];  /* PEB+0xA0 = NT LoaderLock (field unused by Odin) */
    {   /* the TEB's "PEB" pointer is this PDB: NT programs read OSMajorVersion/OSMinorVersion/OSBuildNumber
         * at PEB offsets 0xA4/0xA8/0xAC (unused PDB fields here) */
        DWORD ver = GetVersion();
        ProcessPDB.heap_list    = (HANDLE)(ver & 0xFF);
        ProcessPDB.heap_handles = (void *)((ver >> 8) & 0xFF);
        ProcessPDB.unknown6     = (ver >> 16) & 0x3FFF;
    }
    ProcessPDB.heap            = ProcessPDB.system_heap;  /* will be changed later on */
    ProcessPDB.next            = NULL;
    ProcessPDB.winver          = 0xffff; /* to be determined */
    ProcessPDB.server_pid      = (void *)GetCurrentProcessId();
    ProcessPDB.tls_bits[0]     = 0; //all tls slots are free
    ProcessPDB.tls_bits[1]     = 0;

    MT545(4);
    GetSystemTime(&ProcessPDB.creationTime);

    /* Initialize the critical section */
    InitializeCriticalSection(&ProcessPDB.crit_section );

    //initialize the environment db entry.
    ProcessPDB.env_db          = &ProcessENVDB;
    ProcessENVDB.startup_info  = &StartupInfo;
    ProcessENVDB.environ       = GetEnvironmentStringsA();
    ProcessENVDB.cmd_line      = (CHAR*)(void*)pszCmdLineA;
    ProcessENVDB.cmd_lineW     = (WCHAR*)(void*)pszCmdLineW;
    ProcessENVDB.break_handlers = &ProcessConCtrlData;
    ProcessConCtrlData.fIgnoreCtrlC = FALSE; /* TODO! Should be inherited from parent. */
    ProcessConCtrlData.pHead = ProcessConCtrlData.pTail = (PCONCTRL)malloc(sizeof(CONCTRL));
    ProcessConCtrlData.pHead->pfnHandler = (void*)DefaultConsoleCtrlHandler;
    ProcessConCtrlData.pHead->pNext = ProcessConCtrlData.pHead->pPrev = NULL;
    ProcessConCtrlData.pHead->flFlags = ODIN32_CONCTRL_FLAGS_INIT;
    InitializeCriticalSection(&ProcessENVDB.section);

    ProcessPDB.unknown10       = (PVOID)&unknownPDBData[0];
    //initialize the startup info part of the db entry.
    MT545(5);
    O32_GetStartupInfo(&StartupInfo);
    MT545(6);
    StartupInfo.cb             = sizeof(StartupInfo);
    /* Set some defaults as GetStartupInfo() used to set... */
    if (!(StartupInfo.dwFlags & STARTF_USESHOWWINDOW))
        StartupInfo.wShowWindow= SW_NORMAL;
    /* must be NULL for VC runtime */
    StartupInfo.lpReserved     = NULL;
    StartupInfo.cbReserved2     = NULL;
    if (!StartupInfo.lpDesktop)
        StartupInfo.lpDesktop  = (LPSTR)"Desktop";
    if (!StartupInfo.lpTitle)
        StartupInfo.lpTitle    = (LPSTR)"Title";
    ProcessENVDB.hStdin  = StartupInfo.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    ProcessENVDB.hStdout = StartupInfo.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    ProcessENVDB.hStderr = StartupInfo.hStdError  = GetStdHandle(STD_ERROR_HANDLE);

    MT545(7);
    return teb;
}
//******************************************************************************
// Set up the TEB structure of the CURRENT (!) thread
//******************************************************************************
BOOL WIN32API InitializeThread(TEB *winteb, BOOL fMainThread)
{
    //store TEB address in thread locale memory for easy retrieval
    *TIBFlatPtr = (DWORD)winteb;

////    winteb->exit_code       = 0x103; /* STILL_ACTIVE */

    winteb->stack_top              = (PVOID)OSLibGetTIB(TIB_STACKTOP); /* 04 Top of thread stack */
    winteb->stack_top              = (PVOID)(((ULONG)winteb->stack_top + 0xFFF) & ~0xFFF);
    //round to next page (OS/2 doesn't return a nice rounded value)
    winteb->stack_low              = (PVOID)OSLibGetTIB(TIB_STACKLOW); /* 08 Stack low-water mark */
    //round to page boundary (OS/2 doesn't return a nice rounded value)
    winteb->stack_low              = (PVOID)((ULONG)winteb->stack_low & ~0xFFF);

    winteb->o.odin.OrgTIBSel       = GetFS();
    winteb->o.odin.pWsockData      = NULL;
#ifdef DEBUG
    winteb->o.odin.dbgCallDepth    = 0;
#endif
    winteb->o.odin.pMessageBuffer  = NULL;
    winteb->o.odin.lcid            = GetUserDefaultLCID();

    if(OSLibGetPIB(PIB_TASKTYPE) == TASKTYPE_PM)
    {
         winteb->flags      = 0;  //todo gui
    }
    else winteb->flags      = 0;  //todo textmode

    //Initialize thread security objects (TODO: Not complete)
    SID_IDENTIFIER_AUTHORITY sidIdAuth = {0};
    winteb->o.odin.threadinfo.dwType = SECTYPE_PROCESS | SECTYPE_INITIALIZED;

    if(fMainThread) MT545(8);
    RtlAllocateAndInitializeSid(&sidIdAuth, 1, 0, 0, 0, 0, 0, 0, 0, 0, &winteb->o.odin.threadinfo.SidUser.User.Sid);

    if(fMainThread) MT545(9);
    winteb->o.odin.threadinfo.SidUser.User.Attributes = 0; //?????????

    winteb->o.odin.threadinfo.pTokenGroups = (TOKEN_GROUPS*)malloc(sizeof(TOKEN_GROUPS));
    winteb->o.odin.threadinfo.pTokenGroups->GroupCount = 1;

    RtlAllocateAndInitializeSid(&sidIdAuth, 1, 0, 0, 0, 0, 0, 0, 0, 0, &winteb->o.odin.threadinfo.PrimaryGroup.PrimaryGroup);

    winteb->o.odin.threadinfo.pTokenGroups->Groups[0].Sid = winteb->o.odin.threadinfo.PrimaryGroup.PrimaryGroup;
    winteb->o.odin.threadinfo.pTokenGroups->Groups[0].Attributes = 0; //????
//        pPrivilegeSet   = NULL;
//        pTokenPrivileges= NULL;
//        TokenOwner      = {0};
//        DefaultDACL     = {0};
//        TokenSource     = {0};
    winteb->o.odin.threadinfo.TokenType = TokenPrimary;

    dprintf(("InitializeTIB setup TEB with selector %x", winteb->teb_sel));
    dprintf(("InitializeTIB: FS(%x):[0] = %x", GetFS(), QueryExceptionChain()));
    return TRUE;
}
//******************************************************************************
// Destroy the TIB selector and memory for the current thread
//******************************************************************************
void WIN32API DestroyTEB(TEB *winteb)
{
    SHORT orgtibsel;

    dprintf(("DestroyTIB: FS     = %x", GetFS()));
    dprintf(("DestroyTIB: FS:[0] = %x", QueryExceptionChain()));

    orgtibsel = winteb->o.odin.OrgTIBSel;

    dprintf(("DestroyTIB: OSLibFreeSel %x", winteb->teb_sel));

    threadListMutex.enter();
    TEB *curteb        = threadList;
    if(curteb == winteb) {
        threadList = winteb->o.odin.next;
    }
    else {
        while(curteb->o.odin.next != winteb) {
            curteb = curteb->o.odin.next;
            if(curteb == NULL) {
                dprintf(("DestroyTIB: couldn't find teb %x", winteb));
                DebugInt3();
                break;
            }
        }
        if(curteb) {
            curteb->o.odin.next = winteb->o.odin.next;
        }
    }
    threadListMutex.leave();

    // free allocated memory for security structures
    free( winteb->o.odin.threadinfo.pTokenGroups );

    // free PostMessage event semaphore
    if(winteb->o.odin.hPostMsgEvent) {
        CloseHandle(winteb->o.odin.hPostMsgEvent);
    }

    // free shared memory for WM_COPYDATA
    if (winteb->o.odin.pWM_COPYDATA)
    {
        dprintf(("DestroyTEB: freeing WM_COPYDATA: %#p", winteb->o.odin.pWM_COPYDATA));
        _sfree(winteb->o.odin.pWM_COPYDATA);
    }

#ifdef DEBUG
    if (winteb->o.odin.arrstrCallStack != NULL)
        free( winteb->o.odin.arrstrCallStack );
#endif

    //Restore our original FS selector
    SetFS(orgtibsel);

    //And free our own
    OSLibFreeSel(winteb->teb_sel);

    *TIBFlatPtr = 0;

    dprintf(("DestroyTIB: FS(%x):[0] = %x", GetFS(), QueryExceptionChain()));
    return;
}
//******************************************************************************
//******************************************************************************
ULONG WIN32API GetProcessTIBSel()
{
    if(fExitProcess) {
        return 0;
    }
    return ProcessTIBSel;
}
/******************************************************************************/
/******************************************************************************/
void SetPDBInstance(HINSTANCE hInstance)
{
    ProcessPDB.hInstance = hInstance;
}
/******************************************************************************/
/******************************************************************************/
void WIN32API RestoreOS2TIB()
{
 SHORT  orgtibsel;
 TEB   *winteb;

    //If we're running an Odin32 OS/2 application (not converted!), then we
    //we don't switch FS selectors
    if(!fSwitchTIBSel) {
        return;
    }

    winteb = (TEB *)*TIBFlatPtr;
    if(winteb) {
        orgtibsel = winteb->o.odin.OrgTIBSel;

        //Restore our original FS selector
        SetFS(orgtibsel);
    }
}
/******************************************************************************/
//Switch to WIN32 TIB (FS selector)
//NOTE: This is not done for Odin32 applications (LX), unless
//      fForceSwitch is TRUE)
/******************************************************************************/
USHORT WIN32API SetWin32TIB(BOOL fForceSwitch)
{
    SHORT  win32tibsel;
    TEB   *winteb;

    //If we're running an Odin32 OS/2 application (not converted!), then we
    //we don't switch FS selectors
    if(!fSwitchTIBSel && !fForceSwitch) {
        return GetFS();
    }

    winteb = (TEB *)*TIBFlatPtr;
    if(winteb) {
        win32tibsel = winteb->teb_sel;

        //Window procedures are entered from PM with FS = OS/2 TIB, and some paths run
        //application code before FS has been switched.  Win32 code reading fs:[0x2c]
        //(the TLS pointer; MSVC thread-safe statics) would then read 0 and crash.
        //Offset 0x2c is inside the OS/2 TIB selector's limit (0x30) and unused by OS/2,
        //so publish THIS thread's TLS pointer there (must be done on the thread itself).
        {
            USHORT selCur = GetFS();
            DWORD  tlsptr = (DWORD)winteb->tls_ptr, cur;
            RestoreOS2FS();
            __asm__ __volatile__("movl %%fs:0x2c, %0" : "=r"(cur));
            if(cur != tlsptr) {
                __asm__ __volatile__("movl %0, %%fs:0x2c" : : "r"(tlsptr) : "memory");
            }
            SetFS(selCur);
        }

        //Restore our win32 FS selector
        return SetReturnFS(win32tibsel);
    }
    else {
        return GetFS();
    }
    // nested calls are OK, OS2ToWinCallback for instance
    //else DebugInt3();

    return GetFS();
}
//******************************************************************************
// ODIN_SetTIBSwitch: override TIB switching
//
// Parameters:
//      BOOL fSwitchTIB
//              FALSE  -> no TIB selector switching
//              TRUE   -> force TIB selector switching
//
//******************************************************************************
void WIN32API ODIN_SetTIBSwitch(BOOL fSwitchTIB)
{
    dprintf(("ODIN_SetTIBSwitch %d", fSwitchTIB));
    if (!fForceWin32TIB) {
        fSwitchTIBSel = fSwitchTIB;
        if(fSwitchTIBSel) {
             SetWin32TIB();
        }
        else RestoreOS2TIB();
    } else {
        dprintf(("ODIN_SetTIBSwitch: ignored due to fForceWin32TIB = TRUE"));
    }
}
//******************************************************************************
//******************************************************************************
//#define DEBUG_HEAPSTATE
#ifdef DEBUG_HEAPSTATE
char *pszHeapDump      = NULL;
char *pszHeapDumpStart = NULL;

int _LNK_CONV callback_function(const void *pentry, size_t sz, int useflag, int status,
                                const char *filename, size_t line)
{
    if (_HEAPOK != status) {
//       dprintf(("status is not _HEAPOK."));
       return 1;
    }
    if (_USEDENTRY == useflag && sz && filename && line && pszHeapDump) {
       sprintf(pszHeapDump, "allocated  %08x %u at %s %d\n", pentry, sz, filename, line);
       pszHeapDump += strlen(pszHeapDump);
    }

    return 0;
}
//******************************************************************************
//******************************************************************************
#endif
extern "C" void __stdcall OdinExitWatchdog(unsigned long reason);    //hangdump.cpp

extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
// patch 546: the OS/2 thread that ends the process, see exceptions.cpp
extern "C" unsigned long OdinCurrentTid(void);      // hangdump.cpp
extern "C" volatile unsigned long OdinExitTid546;
volatile unsigned long OdinExitTid546 = 0;
extern "C" void OdinMarkFlush553(void);              // patch 553, oslibdos.cpp

VOID WIN32API ExitProcess(DWORD exitcode)
{
    HANDLE hThread = GetCurrentThread();
    TEB   *teb;

    OdinEvent348("EXIT", exitcode, (DWORD)__builtin_return_address(0), 0);
    OdinMarkFlush553();
    OdinTrace("ExitProcess", NULL, exitcode, (DWORD)__builtin_return_address(0));
    //Patch 353 (diagnostic): exit code 3 is abort() of the C runtime. Show who
    //called it: every stack value that points into the code of a loaded module
    //(LibreOffice ends with abort() without a C++ exception, soff17.log).
    if(exitcode == 3 && getenv("ODIN_TRACE")) {
        DWORD *stk = (DWORD *)&hThread;
        int    found = 0, i;
        for(i = 0; i < 2048 && found < 32; i++) {
            if(IsBadReadPtr(stk + i, 4)) break;
            DWORD v = stk[i];
            if(v < 0x00400000 || v >= 0xC0000000) continue;
            Win32ImageBase *img = Win32DllBase::findModuleByAddr(v);
            if(img == NULL && WinExe && WinExe->insideModule(v)) img = WinExe;
            if(img == NULL || !img->insideModuleCode(v)) continue;
            OdinTrace("ABRT353-ra", img->getModuleName(), v - (DWORD)img->getInstanceHandle(), (DWORD)(stk + i));
            found++;
        }
    }
    OdinExitWatchdog(2);        //hangdump.cpp: asks the user if a DirectX program hangs while ending
    dprintf(("KERNEL32:  ExitProcess %d (time %x)", exitcode, GetCurrentTime()));
    dprintf(("KERNEL32:  ExitProcess FS = %x\n", GetFS()));

    // make sure the Win32 exception stack (if there is still any) is unwound
    // before we destroy internal structures including the Win32 TIB
    RtlUnwind(NULL, 0, 0, 0);

    OdinExitTid546 = OdinCurrentTid();
    fExitProcess = TRUE;

    // Lower priority of all threads to minimize the chance that they're scheduled
    // during ExitProcess. Can't kill them as that's possibly dangerous (deadlocks
    // in WGSS for instance)
    threadListMutex.enter();
    teb = threadList;
    while(teb) {
        if(teb->o.odin.hThread != hThread) {
            dprintf(("Active thread id %d, handle %x", LOWORD(teb->o.odin.threadId), teb->o.odin.hThread));
            SetThreadPriority(teb->o.odin.hThread, THREAD_PRIORITY_LOWEST);
        }
        teb = teb->o.odin.next;
    }
    threadListMutex.leave();

    OdinTrace("EXIT-1-threads-lowered", NULL, 0, 0);
    HMDeviceCommClass::CloseOverlappedIOHandlers();

    //detach all dlls (LIFO order) before really unloading them; this
    //should take care of circular dependencies (crash while accessing
    //memory of a dll that has just been freed)
    dprintf(("********************************************"));
    dprintf(("**** Detach process from all dlls -- START"));
    OdinTrace("EXIT-2-detach-start", NULL, 0, 0);
    Win32DllBase::detachProcessFromAllDlls();
    OdinTrace("EXIT-3-detach-done", NULL, 0, 0);
    dprintf(("**** Detach process from all dlls -- END"));
    dprintf(("********************************************"));

    if(WinExe) {
        delete(WinExe);
        WinExe = NULL;
    }

    OdinTrace("EXIT-4-winexe-deleted", NULL, 0, 0);
    //Note: Needs to be done after deleting WinExe (destruction of exe + dll objects)
    //Flush and delete all open memory mapped files
    Win32MemMap::deleteAll();

    OdinTrace("EXIT-5-memmaps-deleted", NULL, 0, 0);
    //SvL: We must make sure no threads are still suspended (with SuspendThread)
    //     OS/2 seems to be unable to terminate the process otherwise (exitlist hang)
    threadListMutex.enter();
    teb = threadList;
    while(teb) {
        dprintf(("Active thread id %d, handle %x", LOWORD(teb->o.odin.threadId), teb->o.odin.hThread));
        if(teb->o.odin.hThread != hThread) {
            if(teb->o.odin.dwSuspend > 0) {
                //kill any threads that are suspended; dangerous, but so is calling
                //SuspendThread; we assume the app knew what it was doing
                TerminateThread(teb->o.odin.hThread, 0);
                ResumeThread(teb->o.odin.hThread);
            }
            else SetThreadPriority(teb->o.odin.hThread, THREAD_PRIORITY_LOWEST);
        }
        teb = teb->o.odin.next;
    }
    threadListMutex.leave();

#ifdef DEBUG_HEAPSTATE
    pszHeapDumpStart = pszHeapDump = (char *)malloc(10*1024*1024);
    _heap_walk(callback_function);
    dprintf((pszHeapDumpStart));
    free(pszHeapDumpStart);
#endif

#ifdef PROFILE
    // Note: after this point we do not expect any more Win32-API calls,
    // so this is probably the best time to dump the gathered profiling
    // information
    PerfView_Write();
    ProfilerWrite();
    ProfilerTerminate();
#endif /* PROFILE */

    OdinTrace("EXIT-6-before-destroyteb", NULL, 0, 0);
    //Restore original OS/2 TIB selector
    teb = GetThreadTEB();
    if(teb) DestroyTEB(teb);

    //avoid crashes since win32 & OS/2 exception handler aren't identical
    //(terminate process generates two exceptions)
    /* @@@PH 1998/02/12 Added Console Support */
    if (iConsoleIsActive())
        iConsoleWaitClose();

    dprintf(("KERNEL32:  ExitProcess done (time %x)", GetCurrentTime()));
#ifndef DEBUG
    OSLibDisablePopups();
#endif
    OdinTrace("EXIT-7-before-O32_ExitProcess", NULL, 0, 0);
    O32_ExitProcess(exitcode);
}
//******************************************************************************
//******************************************************************************
static void procCacheClearModule(HMODULE hMod);
static BOOL odinFreeLibrary(HINSTANCE hinstance);
static void llCacheClearModule(HINSTANCE hInst);

BOOL WIN32API FreeLibrary(HINSTANCE hinstance)
{
    BOOL  rc  = odinFreeLibrary(hinstance);
    DWORD err = GetLastError();
    if(Win32DllBase::findModule(hinstance) == NULL) {
        procCacheClearModule((HMODULE)hinstance);
        llCacheClearModule(hinstance);
    }
    SetLastError(err);
    return rc;
}

static BOOL odinFreeLibrary(HINSTANCE hinstance)
{
 Win32DllBase *winmod;
 BOOL rc;

    SetLastError(ERROR_SUCCESS);
    //Ignore FreeLibary for executable
    if(WinExe && hinstance == WinExe->getInstanceHandle()) {
        return TRUE;
    }

    winmod = Win32DllBase::findModule(hinstance);
    if(winmod) {
        dprintf(("FreeLibrary %s", winmod->getName()));
        //Only free it when the nrDynamicLibRef != 0
        //This prevent problems after ExitProcess:
        //i.e. dll A is referenced by our exe and loaded with LoadLibrary by dll B
        //     During ExitProcess it's unloaded once (before dll B), dll B calls
        //     FreeLibrary, but our exe also has a reference -> unloaded too many times
        if(winmod->isDynamicLib()) {
            winmod->decDynamicLib();
            winmod->Release();
        }
        else {
            dprintf(("Skipping dynamic unload as nrDynamicLibRef == 0"));
        }
        return(TRUE);
    }
    dprintf(("WARNING: KERNEL32: FreeLibrary %s %x NOT FOUND!", OSLibGetDllName(hinstance), hinstance));
    return(TRUE);
}
/*****************************************************************************
 * Name      : VOID WIN32API FreeLibraryAndExitThread
 * Purpose   : The FreeLibraryAndExitThread function decrements the reference
 *             count of a loaded dynamic-link library (DLL) by one, and then
 *             calls ExitThread to terminate the calling thread.
 *             The function does not return.
 *
 *             The FreeLibraryAndExitThread function gives threads that are
 *             created and executed within a dynamic-link library an opportunity
 *             to safely unload the DLL and terminate themselves.
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 *****************************************************************************/
VOID WIN32API FreeLibraryAndExitThread( HMODULE hLibModule, DWORD dwExitCode)
{

  dprintf(("KERNEL32:  FreeLibraryAndExitThread(%08x,%08x)", hLibModule, dwExitCode));
  FreeLibrary(hLibModule);
  ExitThread(dwExitCode);
}
/******************************************************************************/
/******************************************************************************/
/**
 * LoadLibraryA can be used to map a DLL module into the calling process's
 * addressspace. It returns a handle that can be used with GetProcAddress to
 * get addresses of exported entry points (functions and variables).
 *
 * LoadLibraryA can also be used to map executable (.exe) modules into the
 * address to access resources in the module. However, LoadLibrary can't be
 * used to run an executable (.exe) module.
 *
 * @returns   Handle to the library which was loaded.
 * @param     lpszLibFile   Pointer to zero ASCII string giving the name of the
 *                  executable image (either a Dll or an Exe) which is to be
 *                  loaded.
 *
 *                  If no extention is specified the default .DLL extention is
 *                  appended to the name. End the filename with an '.' if the
 *                  file does not have an extention (and don't want the .DLL
 *                  appended).
 *
 *                  If no path is specified, this API will use the Odin32
 *                  standard search strategy to find the file. This strategy
 *                  is described in the method Win32ImageBase::findDLL.
 *
 *                  This API likes to have backslashes (\), but will probably
 *                  accept forward slashes too. Win32 SDK docs says that it
 *                  should not contain forward slashes.
 *
 *                  Win32 SDK docs adds:
 *                      "The name specified is the file name of the module and
 *                       is not related to the name stored in the library module
 *                       itself, as specified by the LIBRARY keyword in the
 *                       module-definition (.def) file."
 *
 * @sketch    Call LoadLibraryExA with flags set to 0.
 * @status    Odin32 Completely Implemented.
 * @author    Sander van Leeuwen (sandervl@xs4all.nl)
 *            knut st. osmundsen (knut.stange.osmundsen@pmsc.no)
 * @remark    Forwards to LoadLibraryExA.
 */
HINSTANCE WIN32API LoadLibraryA(LPCTSTR lpszLibFile)
{
    HINSTANCE hDll;

    dprintf(("KERNEL32: LoadLibraryA(%s) --> LoadLibraryExA(lpszLibFile, 0, 0)",
             lpszLibFile));
    hDll = LoadLibraryExA(lpszLibFile, 0, 0);
    OdinTrace("LoadLibraryA", (const char *)lpszLibFile, (DWORD)hDll, GetLastError());
    dprintf(("KERNEL32: LoadLibraryA(%s) returns 0x%x",
             lpszLibFile, hDll));
    return hDll;
}


/**
 * LoadLibraryW can be used to map a DLL module into the calling process's
 * addressspace. It returns a handle that can be used with GetProcAddress to
 * get addresses of exported entry points (functions and variables).
 *
 * LoadLibraryW can also be used to map executable (.exe) modules into the
 * address to access resources in the module. However, LoadLibrary can't be
 * used to run an executable (.exe) module.
 *
 * @returns   Handle to the library which was loaded.
 * @param     lpszLibFile   Pointer to Unicode string giving the name of
 *                  the executable image (either a Dll or an Exe) which is to
 *                  be loaded.
 *
 *                  If no extention is specified the default .DLL extention is
 *                  appended to the name. End the filename with an '.' if the
 *                  file does not have an extention (and don't want the .DLL
 *                  appended).
 *
 *                  If no path is specified, this API will use the Odin32
 *                  standard search strategy to find the file. This strategy
 *                  is described in the method Win32ImageBase::findDLL.
 *
 *                  This API likes to have backslashes (\), but will probably
 *                  accept forward slashes too. Win32 SDK docs says that it
 *                  should not contain forward slashes.
 *
 *                  Win32 SDK docs adds:
 *                      "The name specified is the file name of the module and
 *                       is not related to the name stored in the library module
 *                       itself, as specified by the LIBRARY keyword in the
 *                       module-definition (.def) file."
 *
 * @sketch    Convert Unicode name to ascii.
 *            Call LoadLibraryExA with flags set to 0.
 *            free ascii string.
 * @status    Odin32 Completely Implemented.
 * @author    Sander van Leeuwen (sandervl@xs4all.nl)
 *            knut st. osmundsen (knut.stange.osmundsen@pmsc.no)
 * @remark    Forwards to LoadLibraryExA.
 */
static int loader436Name(LPCWSTR wide, char *name);
static HINSTANCE loader436Fast(int index, const char *name, BOOL ex);

HINSTANCE WIN32API LoadLibraryW(LPCWSTR lpszLibFile)
{
    char hotName[11];
    int hot=loader436Name(lpszLibFile,hotName);
    if(hot>=0) return loader436Fast(hot,hotName,FALSE);
    char *      pszAsciiLibFile;
    HINSTANCE   hDll;

    pszAsciiLibFile = UnicodeToAsciiString(lpszLibFile);
    dprintf(("KERNEL32: LoadLibraryW(%s) --> LoadLibraryExA(lpszLibFile, 0, 0)",
             pszAsciiLibFile));
    hDll = LoadLibraryExA(pszAsciiLibFile, NULL, 0);
    OdinTrace("LoadLibraryW", pszAsciiLibFile, (DWORD)hDll, GetLastError());
    dprintf(("KERNEL32: LoadLibraryW(%s) returns 0x%x",
             pszAsciiLibFile, hDll));
    FreeAsciiString(pszAsciiLibFile);

    return hDll;
}

//******************************************************************************
//Custom build function to disable loading of LX dlls
static BOOL fDisableLXDllLoading = FALSE;
//******************************************************************************
void WIN32API ODIN_DisableLXDllLoading()
{
    fDisableLXDllLoading = TRUE;
}


/**
 * Custombuild API for registering a callback for LX Dll loading thru LoadLibrary*().
 * @returns Success indicator.
 * @param   pfn     Pointer to callback.
 *                  NULL if callback is deregistered.
 */
BOOL WIN32API ODIN_SetLxDllLoadCallback(PFNLXDLLLOAD pfn)
{
    pfnLxDllLoadCallback = pfn;
    return TRUE;
}


/**
 * LoadLibraryExA can be used to map a DLL module into the calling process's
 * addressspace. It returns a handle that can be used with GetProcAddress to
 * get addresses of exported entry points (functions and variables).
 *
 * LoadLibraryExA can also be used to map executable (.exe) modules into the
 * address to access resources in the module. However, LoadLibrary can't be
 * used to run an executable (.exe) module.
 *
 * @returns   Handle to the library which was loaded.
 * @param     lpszLibFile   Pointer to Unicode string giving the name of
 *                  the executable image (either a Dll or an Exe) which is to
 *                  be loaded.
 *
 *                  If no extention is specified the default .DLL extention is
 *                  appended to the name. End the filename with an '.' if the
 *                  file does not have an extention (and don't want the .DLL
 *                  appended).
 *
 *                  If no path is specified, this API will use the Odin32
 *                  standard search strategy to find the file. This strategy
 *                  is described in the method Win32ImageBase::findDLL.
 *                  This may be alterned by the LOAD_WITH_ALTERED_SEARCH_PATH
 *                  flag, see below.
 *
 *                  This API likes to have backslashes (\), but will probably
 *                  accept forward slashes too. Win32 SDK docs says that it
 *                  should not contain forward slashes.
 *
 *                  Win32 SDK docs adds:
 *                      "The name specified is the file name of the module and
 *                       is not related to the name stored in the library module
 *                       itself, as specified by the LIBRARY keyword in the
 *                       module-definition (.def) file."
 *
 * @param     hFile     Reserved. Must be 0.
 *
 * @param     dwFlags   Flags which specifies the taken when loading the module.
 *                  The value 0 makes it identical to LoadLibraryA/W.
 *
 *                  Flags:
 *
 *                  DONT_RESOLVE_DLL_REFERENCES
 *                      (WinNT/2K feature): Don't load imported modules and
 *                      hence don't resolve imported symbols.
 *                      DllMain isn't called either. (Which is obvious since
 *                      it may use one of the importe symbols.)
 *
 *                      On the other hand, if this flag is NOT set, the system
 *                      load imported modules, resolves imported symbols, calls
 *                      DllMain for process and thread init and term (if wished
 *                      by the module).
 *
 *
 *                  LOAD_LIBRARY_AS_DATAFILE
 *                      If this flag is set, the module is mapped into the
 *                      address space but is not prepared for execution. Though
 *                      it's preparted for resource API. Hence, you'll use this
 *                      flag when you want to load a DLL for extracting
 *                      messages or resources from it.
 *
 *                      The resulting handle can be used with any Odin32 API
 *                      which operates on resources.
 *                      (WinNt/2k supports all resource APIs while Win9x don't
 *                      support the specialized resource APIs: LoadBitmap,
 *                      LoadCursor, LoadIcon, LoadImage, LoadMenu.)
 *
 *
 *                  LOAD_WITH_ALTERED_SEARCH_PATH
 *                      If this flag is set and lpszLibFile specifies a path
 *                      we'll use an alternative file search strategy to find
 *                      imported modules. This stratgy is simply to use the
 *                      path of the module being loaded instead of the path
 *                      of the executable module as the first location
 *                      to search for imported modules.
 *
 *                      If this flag is clear, the standard Odin32 standard
 *                      search strategy. See Win32ImageBase::findDll for
 *                      further information.
 *
 *                  not implemented yet.
 *
 * @status    Open32 Partially Implemented.
 * @author    Sander van Leeuwen (sandervl@xs4all.nl)
 *            knut st. osmundsen (knut.stange.osmundsen@pmsc.no)
 * @remark    Forwards to LoadLibraryExA.
 */
/* Win32 loader lock: a LoadLibrary of a dll whose DLL_PROCESS_ATTACH is still
 * running on another thread must wait until that entry point has returned.
 * Supermium's P_*.DLL wrappers fill their function tables in DllMain; a second
 * thread that got the handle early called through an empty table entry (EIP 0).
 * The lock is recursive, so loads from inside a DllMain keep working. */
static VMutex loaderLockMutex;
static HINSTANCE odinLoadLibraryExA(LPCTSTR lpszLibFile, HFILE hFile, DWORD dwFlags);

/* Names a program loads again and again (Supermium: LoadLibrary("dwmapi.dll") for every
 * frame on the UI thread) went the whole way each time: module search, file search on disk,
 * PE check, DosLoadModule - all under the loader lock, which the other threads waited for.
 * The requested name (upper case, with extension) -> instance handle of the module it
 * loaded; a hit only takes the references the normal path takes for a loaded module.
 * Entries go when their module is unloaded (FreeLibrary). Used under the loader lock. */
#define LLCACHE_SIZE 32
static struct { char name[64]; HINSTANCE hInst; } llCache[LLCACHE_SIZE];
static int llCacheNext = 0;

static BOOL llCacheKey(LPCTSTR lpszLibFile, char *key)
{
    char *dot;
    const char *p = ODINHelperStripUNC((char*)lpszLibFile);
    if(!p || strlen(p) >= 60) return FALSE;
    strcpy(key, p);
    strupr(key);
    dot = strrchr(key, '.');
    if(dot == NULL || strchr(dot, '\\') || strchr(dot, '/')) strcat(key, DLL_EXTENSION);
    else if(dot[1] == 0) *dot = 0;
    return TRUE;
}

static HINSTANCE llCacheHit(const char *key)
{
    int i;
    for(i = 0; i < LLCACHE_SIZE; i++) {
        if(llCache[i].hInst && !strcmp(llCache[i].name, key)) {
            Win32DllBase *pModule = Win32DllBase::findModule(llCache[i].hInst);
            if(pModule == NULL) {
                //an OS/2 dll without a Win32 module object (odinLoadLibraryExA returned
                //the DosLoadModule handle): FreeLibrary does not count it, it stays loaded
                if(OSLibGetDllName(llCache[i].hInst) != NULL) return llCache[i].hInst;
                llCache[i].hInst = 0;
                return 0;
            }
            //the references odinLoadLibraryExA takes for a module that is already loaded
            if(pModule->isLxDll()) {
                if(fPeLoader) pModule->AddRef();
            }
            else pModule->AddRef();
            pModule->incDynamicLib();
            return pModule->getInstanceHandle();
        }
    }
    return 0;
}

static void llCacheStore(const char *key, HINSTANCE hInst)
{
    int i;
    if(WinExe && hInst == WinExe->getInstanceHandle()) return;
    if(Win32DllBase::findModule(hInst) == NULL && OSLibGetDllName(hInst) == NULL) return;
    for(i = 0; i < LLCACHE_SIZE; i++)
        if(llCache[i].hInst && !strcmp(llCache[i].name, key)) return;
    i = llCacheNext;
    llCacheNext = (llCacheNext + 1) % LLCACHE_SIZE;
    strcpy(llCache[i].name, key);
    llCache[i].hInst = hInst;
}

static void llCacheClearModule(HINSTANCE hInst)
{
    int i;
    loaderLockMutex.enter();
    for(i = 0; i < LLCACHE_SIZE; i++)
        if(llCache[i].hInst == hInst) llCache[i].hInst = 0;
    loaderLockMutex.leave();
}

/* 436: both ordinary ANSI calls and the two hot Unicode names enter
 * exactly the same locked loader/refcount path. Only the name preparation
 * differs. Optional timing is used for a small sample of the hot calls. */
extern "C" ULONG OdinMs553(void);                    // patch 553, oslibdos.cpp
extern "C" void  OdinMark553(const char *tag, const char *name, ULONG start, ULONG minms, ULONG a, ULONG b);
static HINSTANCE loader436Load(LPCTSTR lpszLibFile, HFILE hFile, DWORD dwFlags,
                              const char *key, DWORD *lockMs, BOOL *hit)
{
    HINSTANCE hDll;
    DWORD start=lockMs ? GetTickCount() : 0;
    loaderLockMutex.enter();
    if(lockMs) *lockMs=GetTickCount()-start;
    if(key && (hDll = llCacheHit(key)) != 0) {
        if(hit) *hit=TRUE;
        loaderLockMutex.leave();
        SetLastError(ERROR_SUCCESS);
        return hDll;
    }
    if(hit) *hit=FALSE;
    ULONG t556 = OdinMs553();
    if(t556 && VALID_PSZ(lpszLibFile)) OdinMark553("LL-in", (const char *)lpszLibFile, t556, 0, dwFlags, 0);
    hDll = odinLoadLibraryExA(lpszLibFile, hFile, dwFlags);
    if(t556 && VALID_PSZ(lpszLibFile)) OdinMark553("LL-out", (const char *)lpszLibFile, t556, 0, dwFlags, hDll != 0);
    DWORD err = GetLastError();
    if(key && hDll) llCacheStore(key, hDll);
    loaderLockMutex.leave();
    SetLastError(err);
    return hDll;
}

HINSTANCE WIN32API LoadLibraryExA(LPCTSTR lpszLibFile, HFILE hFile, DWORD dwFlags)
{
    char key[72];
    BOOL fKey = (dwFlags == 0 && hFile == 0 && VALID_PSZ(lpszLibFile) &&
                 llCacheKey(lpszLibFile, key));
    return loader436Load(lpszLibFile,hFile,dwFlags,fKey?key:NULL,NULL,NULL);
}

/* The Supermium titlebar calls these two bare names thousands of times.
 * Do not change any other names, path resolution, flags or reference counts.
 * Match one WCHAR at a time (never beyond a terminator); preserve input case
 * for the miss path, and use the exact same uppercase cache key as before. */
static volatile ULONG loader436Enabled=1;
static const char * const loader436Keys[2]={"DWMAPI.DLL","P_DWMA.DLL"};
/* calls, failures, samples, sampled hits, total sampled ms, max ms,
 * sampled lock wait ms, max lock wait ms, samples >= 20 ms */
static volatile ULONG loader436Stats[2][9];
extern "C" void OdinLoader436Configure(ULONG enabled)
{
    loader436Enabled=enabled ? 1 : 0;
}
extern "C" ULONG OdinLoader436Stats(ULONG *out)
{
    for(int i=0;i<2;++i)
        for(int j=0;j<9;++j) out[i*9+j]=loader436Stats[i][j];
    return loader436Enabled;
}
static int loader436Name(LPCWSTR wide, char *name)
{
    if(!loader436Enabled || !VALID_PTRSIZE(wide,sizeof(WCHAR))) return -1;
    WCHAR first=wide[0];
    int index=(first=='d'||first=='D')?0:((first=='p'||first=='P')?1:-1);
    if(index<0) return -1;
    const char *key=loader436Keys[index];
    for(int i=0;i<10;++i) {
        WCHAR c=wide[i];
        WCHAR upper=(c>='a'&&c<='z')?c-('a'-'A'):c;
        if(upper!=(WCHAR)key[i]) return -1;
        name[i]=(char)c;
    }
    if(wide[10]) return -1;
    name[10]=0;
    return index;
}
static void loader436Max(volatile ULONG *p, ULONG value)
{
    ULONG old=*p;
    while(value>old) {
        ULONG seen=__sync_val_compare_and_swap(p,old,value);
        if(seen==old) break;
        old=seen;
    }
}
static HINSTANCE loader436Fast(int index, const char *name, BOOL ex)
{
    volatile ULONG *v=loader436Stats[index];
    ULONG count=__sync_add_and_fetch(v,1);
    BOOL sample=(count<=8 || (count&63)==0);
    DWORD start=sample?GetTickCount():0, lockMs=0;
    BOOL hit=FALSE;
    HINSTANCE hDll=loader436Load(name,0,0,loader436Keys[index],
                                 sample?&lockMs:NULL,sample?&hit:NULL);
    DWORD err=GetLastError();
    if(sample) {
        DWORD elapsed=GetTickCount()-start;
        __sync_fetch_and_add(v+2,1);
        if(hit) __sync_fetch_and_add(v+3,1);
        __sync_fetch_and_add(v+4,elapsed);
        loader436Max(v+5,elapsed);
        __sync_fetch_and_add(v+6,lockMs);
        loader436Max(v+7,lockMs);
        if(elapsed>=20) __sync_fetch_and_add(v+8,1);
    }
    if(!hDll) __sync_fetch_and_add(v+1,1);
    /* Preserve all failures and first eight successes; thereafter one
     * trace per 256 calls. The watcher writes exact call counts separately.
     * No loader lock is taken by the watcher. */
    if(!hDll || count<=8)
        OdinTrace(ex?"LoadLibraryExW":"LoadLibraryW",name,(DWORD)hDll,ex?0:err);
    else if((count&255)==0)
        OdinTrace("LoadLibrary436-sample",name,(DWORD)hDll,count);
    SetLastError(err);
    return hDll;
}

/* Patch 704: the file name if the path is that of the system directory Odin reports, otherwise NULL */
static const char *SystemDirName704(const char *path)
{
    char  dir[CCHMAXPATH];
    UINT  len;
    const char *bs = strrchr(path, '\\');

    if (!bs) return NULL;
    len = GetSystemDirectoryA(dir, sizeof(dir));
    if (!len || len >= sizeof(dir) || (UINT)(bs - path) != len || strnicmp(path, dir, len) != 0) return NULL;
    return bs + 1;
}
/* Patch 704: a command line that starts msiexec.exe of the system directory (or without a path, which finds the same
 * file) gets Odin's own MSIEXEC.EXE from the PATH. An old one from Microsoft wants an installer service.
 * Returns a new command line (malloc) or NULL. */
static char *OwnMsiexec704(const char *cmd)
{
    char  name[CCHMAXPATH], file[CCHMAXPATH + 16];
    const char *s = cmd, *e, *p, *base, *rest;
    char *ret;
    DWORD c1, c2;
    int   n;

    while (*s == ' ') s++;
    if (*s == '"') {
        e = strchr(++s, '"');
        if (!e) return NULL;
        rest = e + 1;
    }
    else {
        for (e = s; *e && *e != ' '; e++) ;
        rest = e;
    }
    n = e - s;
    if (n <= 0 || n >= (int)sizeof(name)) return NULL;
    memcpy(name, s, n);
    name[n] = 0;
    base = strchr(name, '\\') ? SystemDirName704(name) : name;
    if (!base || (stricmp(base, "msiexec.exe") && stricmp(base, "msiexec"))) return NULL;

    for (p = getenv("PATH"); p && *p; p = *e ? e + 1 : e) {
        for (e = p; *e && *e != ';'; e++) ;
        n = e - p;
        if (n <= 0 || n >= CCHMAXPATH) continue;
        memcpy(file, p, n);
        if (file[n - 1] == '\\') n--;
        strcpy(file + n, "\\msiexec.exe");
        if (GetFileAttributesA(file) == INVALID_FILE_ATTRIBUTES) continue;
        if (Win32ImageBase::isPEImage(file, &c1, &c2) == ERROR_SUCCESS) continue;      //one for Windows
        ret = (char *)malloc(strlen(file) + strlen(rest) + 32);
        if (ret) {
            sprintf(ret, "\"%s\"%s", file, rest);
            OdinTrace("CP704-msiexec", ret, 0, 0);
        }
        return ret;
    }
    OdinTrace("CP704-notfound", cmd, 0, 0);
    return NULL;
}

static HINSTANCE odinLoadLibraryExA(LPCTSTR lpszLibFile, HFILE hFile, DWORD dwFlags)
{
    HINSTANCE       hDll;
    Win32DllBase *  pModule;
    char            szModname[CCHMAXPATH];
    BOOL            fPath;              /* Flags which is set if the    */
                                        /* lpszLibFile contains a path. */
    ULONG           fPE;                /* isPEImage return value. */
    DWORD           Characteristics;    //file header's Characteristics
    char           *dot;

    if(dwFlags) {
        static int cnt = 0;
        if(cnt++ < 100) OdinTrace("LoadLibraryExA-flags", lpszLibFile, dwFlags, (DWORD)hFile);
    }

    /** @sketch
     * Some parameter validations is probably useful.
     */
    if (!VALID_PSZ(lpszLibFile))
    {
        dprintf(("KERNEL32: LoadLibraryExA(0x%x, 0x%x, 0x%x): invalid pointer lpszLibFile = 0x%x\n",
                 lpszLibFile, hFile, dwFlags, lpszLibFile));
        SetLastError(ERROR_INVALID_PARAMETER); //or maybe ERROR_ACCESS_DENIED is more appropriate?
        return NULL;
    }
    if (!VALID_PSZMAXSIZE(lpszLibFile, CCHMAXPATH))
    {
        dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): lpszLibFile string too long, %d\n",
                 lpszLibFile, hFile, dwFlags, strlen(lpszLibFile)));
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    /* patch 374: the LOAD_LIBRARY_SEARCH_* flags (Windows 7 KB2533623 and later)
     * were rejected with ERROR_INVALID_PARAMETER. Python 3.11 loads every
     * extension module with LOAD_LIBRARY_SEARCH_DEFAULT_DIRS|DLL_LOAD_DIR
     * (0x1100); _socket.pyd failed, pyuno raised and LibreOffice aborted when
     * Writer started (soff33). Odin's normal search already covers the
     * application and system directories, so those flags are dropped;
     * DLL_LOAD_DIR with a path behaves like LOAD_WITH_ALTERED_SEARCH_PATH and the
     * image/exclusive data file flags like LOAD_LIBRARY_AS_DATAFILE.
     * ODIN_LLSEARCH=0 restores the old check. */
    {
        static int mode374 = -1;
        if(mode374 < 0) { const char *e = getenv("ODIN_LLSEARCH"); mode374 = (e && e[0] == '0') ? 0 : 1; }
        DWORD in374 = dwFlags;
        if(mode374 && (dwFlags & 0x3FF0)) {
            if((dwFlags & 0x100) && (strchr(lpszLibFile, '\\') || strchr(lpszLibFile, '/')))
                dwFlags |= LOAD_WITH_ALTERED_SEARCH_PATH;
            if(dwFlags & 0x60)  /* AS_IMAGE_RESOURCE, AS_DATAFILE_EXCLUSIVE */
                dwFlags |= LOAD_LIBRARY_AS_DATAFILE;
            dwFlags &= ~0x3FF0;
            static int cnt374 = 0;
            if(cnt374++ < 50) OdinTrace("LLS374", lpszLibFile, in374, dwFlags);
        }
    }
    if ((dwFlags & ~(DONT_RESOLVE_DLL_REFERENCES | LOAD_WITH_ALTERED_SEARCH_PATH | LOAD_LIBRARY_AS_DATAFILE)) != 0)
    {
        dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): dwFlags have invalid or unsupported flags\n",
                 lpszLibFile, hFile, dwFlags));
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    /** @sketch
     *  First we'll see if the module is allready loaded - either as the EXE or as DLL.
     *  IF Executable present AND libfile matches the modname of the executable THEN
     *      RETURN instance handle of executable.
     *  Endif
     *  IF allready loaded THEN
     *      IF it's a LX dll which isn't loaded and we're using the PeLoader THEN
     *          Set Load library.
     *      Endif
     *      Inc dynamic reference count.
     *      Inc reference count.
     *      RETURN instance handle.
     *  Endif
     */
    strcpy(szModname, ODINHelperStripUNC((char*)lpszLibFile));
    strupr(szModname);
    dot = strchr(szModname, '.');
    if(dot == NULL) {
        //if there's no extension or trainling dot, we
        //assume it's a dll (see Win32 SDK docs)
        strcat(szModname, DLL_EXTENSION);
    }
    else {
        if(dot[1] == 0) {
            //a trailing dot means the module has no extension (SDK docs)
            *dot = 0;
        }
    }
    /* odin: refuse to load Adobe Acrobat/Reader's InterTrust DRM plugin
     * DocBox.api. During its start-up ("Loading & Certifying") it crashes with
     * an access violation at DocBox.api+0x23F4B (write to address 4, NULL list
     * node; probably it walks a Windows structure Odin does not provide, e.g.
     * the loaded-module list - not verified) and takes the whole Reader down.
     * The plugin is only needed for InterTrust-protected e-books/documents
     * (those DRM servers are long gone); the Reader copes with a plugin that
     * fails to load and runs normally without it. */
    {
        const char *base = strrchr(szModname, '\\');
        const char *base2 = strrchr(szModname, '/');
        if (base2 > base) base = base2;
        base = base ? base + 1 : szModname;
        if (!strcmp(base, "DOCBOX.API"))
        {
            OdinTrace("LoadLibrary-skipped-DocBox", lpszLibFile, 0, 0);
            SetLastError(ERROR_MOD_NOT_FOUND);
            return NULL;
        }
    }

    /* Patch 704: the Windows Installer asked for with the path of the system directory. An old MSI.DLL there (Office 2000
     * and others leave a 1.0) won over Odin's own, and Office XP refused to install. MSIEXEC.EXE is only looked at
     * for its version (data file), which has to be the same as that of MSI.DLL. */
    {
        const char *name = SystemDirName704(szModname);
        if (name && (!strcmp(name, "MSI.DLL") || (!strcmp(name, "MSIEXEC.EXE") && (dwFlags & LOAD_LIBRARY_AS_DATAFILE))))
        {
            OdinTrace("LL704-msi", szModname, dwFlags, 0);
            strcpy(szModname, "MSI.DLL");
        }
    }

    if (WinExe != NULL && WinExe->matchModName(szModname))
        return WinExe->getInstanceHandle();

    pModule = Win32DllBase::findModule((LPSTR)szModname);
    if (pModule)
    {
        pModule->incDynamicLib();
        pModule->AddRef();
        dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): returns 0x%x. Dll found %s",
                 szModname, hFile, dwFlags, pModule->getInstanceHandle(), pModule->getFullPath()));
        return pModule->getInstanceHandle();
    }


    /** @sketch
     *  Test if lpszLibFile has a path or not.
     *  Copy the lpszLibFile to szModname, rename the dll and uppercase the name.
     *  IF it hasn't a path THEN
     *      Issue a findDll to find the dll/executable to be loaded.
     *      IF the Dll isn't found THEN
     *          Set last error and RETURN.
     *      Endif.
     *  Endif
     */
    fPath = strchr(szModname, '\\') || strchr(szModname, '/');

    /* Patch 219: programs build "<GetSystemDirectory>\\x.dll" (e.g. PuTTY's
     * load_system32_dll for ws2_32/wsock32). The reported system directory
     * (<windir>\\SYSTEM) is not Odin's DLL folder; if the file isn't there,
     * load it by name so findDll finds Odin's own DLL. */
    if (fPath)
    {
        char  szSysDir[CCHMAXPATH];
        char *bs = strrchr(szModname, '\\');
        UINT  len = GetSystemDirectoryA(szSysDir, sizeof(szSysDir));
        if (bs && len && len < sizeof(szSysDir) &&
            (UINT)(bs - szModname) == len &&
            strnicmp(szModname, szSysDir, len) == 0 &&
            GetFileAttributesA(szModname) == INVALID_FILE_ATTRIBUTES)
        {
            OdinTrace("LL219-sysdir", szModname, 0, 0);
            memmove(szModname, bs + 1, strlen(bs + 1) + 1);
            fPath = FALSE;
        }
    }
    {
        char szBefore295[CCHMAXPATH];
        strcpy(szBefore295, szModname);
        Win32DllBase::renameDll(szModname);
        /* 295: a Windows dll that Odin replaces by its own OS/2 dll (OLEAUT32 ->
         * OLAUTOS2, OLE32 -> OLE32OS2 ...) keeps the caller's directory, where the
         * OS/2 dll does not exist ("msiexec /y C:\...\SYSTEM\OLEAUT32.DLL" failed
         * with error 2, MSI error 1904). Load the replacement by name instead. */
        if (fPath && stricmp(szBefore295, szModname) != 0 &&
            GetFileAttributesA(szModname) == INVALID_FILE_ATTRIBUTES)
        {
            char *bs = strrchr(szModname, '\\');
            char *fs = strrchr(szModname, '/');
            if (fs > bs) bs = fs;
            if (bs)
            {
                OdinTrace("LL295-builtin", szModname, 0, 0);
                memmove(szModname, bs + 1, strlen(bs + 1) + 1);
                fPath = FALSE;
            }
        }
    }

    if (!fPath)
    {
        char szModName2[CCHMAXPATH];
        strcpy(szModName2, szModname);
        if (!Win32ImageBase::findDll(szModName2, szModname, sizeof(szModname)))
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): module wasn't found. returns NULL",
                     lpszLibFile, hFile, dwFlags));
            SetLastError(ERROR_FILE_NOT_FOUND);
            return NULL;
        }
    }

    //test if dll is in PE or LX format
    fPE = Win32ImageBase::isPEImage(szModname, &Characteristics, NULL);

    /** @sketch
     *  IF (fDisableLXDllLoading && (!fPeLoader || fPE == failure)) THEN
     *      Try load the executable using LoadLibrary
     *      IF successfully loaded THEN
     *          Try find registered/pe2lx object.
     *          IF callback Then
     *              If callback give green light Then
     *                  Find registered lx object.
     *              Else
     *                  Unload it if loaded.
     *              Endif
     *          Endif
     *          IF module object found Then
     *              IF LX dll and is using the PE Loader THEN
     *                  Set Load library.
     *                  Inc reference count.
     *              Endif
     *              Inc dynamic reference count.
     *              RETURN successfully.
     *          Else
     *              fail.
     *          Endif
     *      Endif
     *  Endif
     */
    //only call OS/2 if LX binary or win32k process
    if (!fDisableLXDllLoading && (!fPeLoader || fPE != ERROR_SUCCESS))
    {
        hDll = OSLibDosLoadModule(szModname);
        if (hDll)
        {
            /* OS/2 dll, system dll, converted dll or win32k took care of it. */
            pModule = Win32DllBase::findModuleByOS2Handle(hDll);
            /* Custombuild customizing may take care of it too. */
            if (pfnLxDllLoadCallback)
            {
                /* If callback says yes, continue load it, else fail. */
                if (pfnLxDllLoadCallback(hDll, pModule ? pModule->getInstanceHandle() : NULL))
                    pModule = Win32DllBase::findModuleByOS2Handle(hDll);
                else if (pModule)
                {
                    pModule->Release();
                    pModule = NULL;
                }
            }
            if (pModule)
            {
                if (pModule->isLxDll())
                {
                    ((Win32LxDll *)pModule)->setDllHandleOS2(hDll);
                    if (fPeLoader && pModule->AddRef() == -1)
                    {   //-1 -> load failed (attachProcess)
                        delete pModule;
                        SetLastError(ERROR_INVALID_EXE_SIGNATURE);
                        dprintf(("Dll %s refused to be loaded; aborting", szModname));
                        return 0;
                    }

                }
                pModule->incDynamicLib();
            }
            else if (fExeStarted && !fIsOS2Image) {
                OSLibDosFreeModule(hDll);
                SetLastError(ERROR_INVALID_EXE_SIGNATURE);
                dprintf(("Dll %s is not an Odin dll; unload & return failure", szModname));
                return 0;
            }
            else {
                /* bird 2001-07-10:
                 *  let's fail right away instead of hitting DebugInt3s and fail other places.
                 *  This is very annoying when running Opera on a debug build with netscape/2
                 *  plugins present. We'll make this conditional for the time being.
                 */
                static BOOL fFailIfUnregisteredLX = -1;
                if (fFailIfUnregisteredLX == -1)
                    fFailIfUnregisteredLX = getenv("ODIN32.FAIL_IF_UNREGISTEREDLX") != NULL;
                if (fExeStarted && fFailIfUnregisteredLX)
                {
                    dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): returns 0x%x. Loaded OS/2 dll %s using DosLoadModule. returns NULL.",
                             lpszLibFile, hFile, dwFlags, hDll, szModname));
                    SetLastError(ERROR_INVALID_EXE_SIGNATURE);
                    return NULL;
                }
                dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): returns 0x%x. Loaded OS/2 dll %s using DosLoadModule.",
                         lpszLibFile, hFile, dwFlags, hDll, szModname));
                return hDll; //happens when LoadLibrary is called in kernel32's initterm (nor harmful)
            }
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): returns 0x%x. Loaded %s using DosLoadModule.",
                     lpszLibFile, hFile, dwFlags, hDll, szModname));
            return pModule->getInstanceHandle();
        }
        dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): DosLoadModule (%s) failed. LastError=%d",
                 lpszLibFile, hFile, dwFlags, szModname, GetLastError()));
        // YD return now for OS/2 dll only
        if (fPE != ERROR_SUCCESS)
            return NULL;
    }
    else
        hDll = NULL;


    /** @sketch
     *  If PE image THEN
     *      IF LOAD_LIBRARY_AS_DATAFILE or Executable THEN
     *
     *
     *      Try load the file using the Win32PeLdrDll class.
     *      <sketch continued further down>
     *  Else
     *      Set last error.
     *      (hDll is NULL)
     *  Endif
     *  return hDll.
     */
    if(fPE == ERROR_SUCCESS)
    {
        Win32PeLdrDll *peldrDll;

        //SvL: If executable -> load as data file (only resources)
        if(!(Characteristics & IMAGE_FILE_DLL))
        {
            dwFlags |= (LOAD_LIBRARY_AS_DATAFILE | DONT_RESOLVE_DLL_REFERENCES);
        }

        peldrDll = new Win32PeLdrDll(szModname);
        if (peldrDll == NULL)
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): Failed to created instance of Win32PeLdrDll. returns NULL.",
                     lpszLibFile, hFile, dwFlags));
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }

        /** @sketch
         * Process dwFlags
         */
        if (dwFlags & LOAD_LIBRARY_AS_DATAFILE)
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): LOAD_LIBRARY_AS_DATAFILE",
                      lpszLibFile, hFile, dwFlags));
            peldrDll->setLoadAsDataFile();
            peldrDll->disableLibraryCalls();
        }
        if (dwFlags & DONT_RESOLVE_DLL_REFERENCES)
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): DONT_RESOLVE_DLL_REFERENCES",
                      lpszLibFile, hFile, dwFlags));
            peldrDll->disableLibraryCalls();
            peldrDll->disableImportHandling();
        }
        if (dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH)
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): Warning dwFlags LOAD_WITH_ALTERED_SEARCH_PATH is not implemented.",
                      lpszLibFile, hFile, dwFlags));
            //peldrDll->setLoadWithAlteredSearchPath();
        }

        /** @sketch
         *  Initiate the peldr DLL.
         *  IF successful init THEN
         *      Inc dynamic ref count.
         *      Inc ref count.
         *      Attach to process
         *      IF successful THEN
         *          hDLL <- instance handle.
         *      ELSE
         *          set last error
         *          delete Win32PeLdrDll instance.
         *      Endif
         *  ELSE
         *      set last error
         *      delete Win32PeLdrDll instance.
         *  Endif.
         */
        if(peldrDll->init(0) == LDRERROR_SUCCESS)
        {
            OdinTrace("LL269-init", szModname, dwFlags, (DWORD)peldrDll);   //patch 269
            peldrDll->AddRef();
            BOOL fAttach269 = peldrDll->attachProcess();
            OdinTrace("LL269-attach", NULL, fAttach269, (DWORD)peldrDll);
            if (fAttach269)
            {
                hDll = peldrDll->getInstanceHandle();
                //Must be called *after* attachprocess, since attachprocess may also
                //trigger LoadLibrary calls
                //Those dlls must not be put in front of this dll in the dynamic
                //dll list; or else the unload order is wrong:
                //i.e. RPAP3260 loads PNRS3260 in DLL_PROCESS_ATTACH
                //     this means that in ExitProcess, PNRS3260 needs to be removed
                //     first since RPAP3260 depends on it
                peldrDll->incDynamicLib();
                OdinTrace("LL269-done", NULL, (DWORD)hDll, 0);
            }
            else
            {
                dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): attachProcess call to Win32PeLdrDll instance failed. returns NULL.",
                         lpszLibFile, hFile, dwFlags));
                SetLastError(ERROR_DLL_INIT_FAILED);
                delete peldrDll;
                return NULL;
            }
        }
        else
        {
            dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x): Failed to init Win32PeLdrDll instance. error=%d returns NULL.",
                     lpszLibFile, hFile, dwFlags, peldrDll->getError()));
            SetLastError(ERROR_INVALID_EXE_SIGNATURE);
            delete peldrDll;
            return NULL;
        }
    }
    else
    {
        dprintf(("KERNEL32: LoadLibraryExA(%s, 0x%x, 0x%x) library wasn't found (%s) or isn't loadable; err %x",
                 lpszLibFile, hFile, dwFlags, szModname, fPE));
        SetLastError(fPE);
        return NULL;
    }

    return hDll;
}


/**
 * LoadLibraryExW can be used to map a DLL module into the calling process's
 * addressspace. It returns a handle that can be used with GetProcAddress to
 * get addresses of exported entry points (functions and variables).
 *
 * LoadLibraryExW can also be used to map executable (.exe) modules into the
 * address to access resources in the module. However, LoadLibrary can't be
 * used to run an executable (.exe) module.
 *
 * @returns   Handle to the library which was loaded.
 * @param     lpszLibFile   Pointer to Unicode string giving the name of
 *                  the executable image (either a Dll or an Exe) which is to
 *                  be loaded.
 *
 *                  If no extention is specified the default .DLL extention is
 *                  appended to the name. End the filename with an '.' if the
 *                  file does not have an extention (and don't want the .DLL
 *                  appended).
 *
 *                  If no path is specified, this API will use the Odin32
 *                  standard search strategy to find the file. This strategy
 *                  is described in the method Win32ImageBase::findDLL.
 *                  This may be alterned by the LOAD_WITH_ALTERED_SEARCH_PATH
 *                  flag, see below.
 *
 *                  This API likes to have backslashes (\), but will probably
 *                  accept forward slashes too. Win32 SDK docs says that it
 *                  should not contain forward slashes.
 *
 *                  Win32 SDK docs adds:
 *                      "The name specified is the file name of the module and
 *                       is not related to the name stored in the library module
 *                       itself, as specified by the LIBRARY keyword in the
 *                       module-definition (.def) file."
 *
 * @param     hFile     Reserved. Must be 0.
 *
 * @param     dwFlags   Flags which specifies the taken when loading the module.
 *                  The value 0 makes it identical to LoadLibraryA/W.
 *
 *                  Flags:
 *
 *                  DONT_RESOLVE_DLL_REFERENCES
 *                      (WinNT/2K feature): Don't load imported modules and
 *                      hence don't resolve imported symbols.
 *                      DllMain isn't called either. (Which is obvious since
 *                      it may use one of the importe symbols.)
 *
 *                      On the other hand, if this flag is NOT set, the system
 *                      load imported modules, resolves imported symbols, calls
 *                      DllMain for process and thread init and term (if wished
 *                      by the module).
 *
 *                  LOAD_LIBRARY_AS_DATAFILE
 *                      If this flag is set, the module is mapped into the
 *                      address space but is not prepared for execution. Though
 *                      it's preparted for resource API. Hence, you'll use this
 *                      flag when you want to load a DLL for extracting
 *                      messages or resources from it.
 *
 *                      The resulting handle can be used with any Odin32 API
 *                      which operates on resources.
 *                      (WinNt/2k supports all resource APIs while Win9x don't
 *                      support the specialized resource APIs: LoadBitmap,
 *                      LoadCursor, LoadIcon, LoadImage, LoadMenu.)
 *
 *                  LOAD_WITH_ALTERED_SEARCH_PATH
 *                      If this flag is set and lpszLibFile specifies a path
 *                      we'll use an alternative file search strategy to find
 *                      imported modules. This stratgy is simply to use the
 *                      path of the module being loaded instead of the path
 *                      of the executable module as the first location
 *                      to search for imported modules.
 *
 *                      If this flag is clear, the standard Odin32 standard
 *                      search strategy. See Win32ImageBase::findDll for
 *                      further information.
 *
 * @sketch    Convert Unicode name to ascii.
 *            Call LoadLibraryExA.
 *            Free ascii string.
 *            return handle from LoadLibraryExA.
 * @status    Open32 Partially Implemented.
 * @author    Sander van Leeuwen (sandervl@xs4all.nl)
 *            knut st. osmundsen (knut.stange.osmundsen@pmsc.no)
 * @remark    Forwards to LoadLibraryExA.
 */
HINSTANCE WIN32API LoadLibraryExW(LPCWSTR lpszLibFile, HFILE hFile, DWORD dwFlags)
{
    if(!hFile && !dwFlags) {
        char hotName[11];
        int hot=loader436Name(lpszLibFile,hotName);
        if(hot>=0) return loader436Fast(hot,hotName,TRUE);
    }
    char *      pszAsciiLibFile;
    HINSTANCE   hDll;

    pszAsciiLibFile = UnicodeToAsciiString(lpszLibFile);
    dprintf(("KERNEL32: LoadLibraryExW(%s, 0x%x, 0x%x) --> LoadLibraryExA",
             pszAsciiLibFile, hFile, dwFlags));
    hDll = LoadLibraryExA(pszAsciiLibFile, hFile, dwFlags);
    OdinTrace("LoadLibraryExW", pszAsciiLibFile, (DWORD)hDll, dwFlags);
    dprintf(("KERNEL32: LoadLibraryExW(%s, 0x%x, 0x%x) returns 0x%x",
             pszAsciiLibFile, hFile, dwFlags, hDll));
    FreeAsciiString(pszAsciiLibFile);

    return hDll;
}
//******************************************************************************
//******************************************************************************
HINSTANCE16 WIN32API LoadLibrary16(LPCTSTR lpszLibFile)
{
    dprintf(("ERROR: LoadLibrary16 %s, not implemented", lpszLibFile));
    return 0;
}
//******************************************************************************
//******************************************************************************
VOID WIN32API FreeLibrary16(HINSTANCE16 hinstance)
{
    dprintf(("ERROR: FreeLibrary16 %x, not implemented", hinstance));
}
//******************************************************************************
//******************************************************************************
FARPROC WIN32API GetProcAddress16(HMODULE hModule, LPCSTR lpszProc)
{
    dprintf(("ERROR: GetProcAddress16 %x %x, not implemented", hModule, lpszProc));
    return 0;
}


/*************************************************************************
 * CommandLineToArgvW (re-exported as [SHELL32.7])
 */
/*************************************************************************
*
* We must interpret the quotes in the command line to rebuild the argv
* array correctly:
* - arguments are separated by spaces or tabs
* - quotes serve as optional argument delimiters
*   '"a b"'   -> 'a b'
* - escaped quotes must be converted back to '"'
*   '\"'      -> '"'
* - an odd number of '\'s followed by '"' correspond to half that number
*   of '\' followed by a '"' (extension of the above)
*   '\\\"'    -> '\"'
*   '\\\\\"'  -> '\\"'
* - an even number of '\'s followed by a '"' correspond to half that number
*   of '\', plus a regular quote serving as an argument delimiter (which
*   means it does not appear in the result)
*   'a\\"b c"'   -> 'a\b c'
*   'a\\\\"b c"' -> 'a\\b c'
* - '\' that are not followed by a '"' are copied literally
*   'a\b'     -> 'a\b'
*   'a\\b'    -> 'a\\b'
*
* Note:
* '\t' == 0x0009
* ' '  == 0x0020
* '"'  == 0x0022
* '\\' == 0x005c
*/
LPWSTR* WINAPI CommandLineToArgvW(LPCWSTR lpCmdline, int* numargs)
{
  DWORD argc;
  HGLOBAL hargv;
  LPWSTR  *argv;
  LPCWSTR cs;
  LPWSTR arg,s,d;
  LPWSTR cmdline;
  int in_quotes,bcount;

  if (*lpCmdline==0) {
  /* Return the path to the executable */
    DWORD size;

    hargv=0;
    size=16;
    do {
      size*=2;
      hargv=GlobalReAlloc(hargv, size, 0);
      argv=(LPWSTR*)GlobalLock(hargv);
    } while (GetModuleFileNameW((HMODULE)0, (LPWSTR)(argv+1), size-sizeof(LPWSTR)) == 0);
    argv[0]=(LPWSTR)(argv+1);
    if (numargs)
      *numargs=2;

    return argv;
  }

  /* to get a writeable copy */
  argc=0;
  bcount=0;
  in_quotes=0;
  cs=lpCmdline;
  while (1) {
    if (*cs==0 || ((*cs==0x0009 || *cs==0x0020) && !in_quotes)) {
    /* space */
      argc++;
      /* skip the remaining spaces */
      while (*cs==0x0009 || *cs==0x0020) {
        cs++;
      }
      if (*cs==0)
        break;
      bcount=0;
      continue;
    } else if (*cs==0x005c) {
    /* '\', count them */
      bcount++;
    } else if ((*cs==0x0022) && ((bcount & 1)==0)) {
    /* unescaped '"' */
      in_quotes=!in_quotes;
      bcount=0;
    } else {
    /* a regular character */
      bcount=0;
    }
    cs++;
  }
  /* Allocate in a single lump, the string array, and the strings that go with it.
  * This way the caller can make a single GlobalFree call to free both, as per MSDN.
    */
    hargv=GlobalAlloc(0, argc*sizeof(LPWSTR)+(strlenW(lpCmdline)+1)*sizeof(WCHAR));
  argv=(LPWSTR*)GlobalLock(hargv);
  if (!argv)
    return NULL;
  cmdline=(LPWSTR)(argv+argc);
  strcpyW(cmdline, lpCmdline);

  argc=0;
  bcount=0;
  in_quotes=0;
  arg=d=s=cmdline;
  while (*s) {
    if ((*s==0x0009 || *s==0x0020) && !in_quotes) {
    /* Close the argument and copy it */
      *d=0;
      argv[argc++]=arg;

      /* skip the remaining spaces */
      do {
        s++;
      } while (*s==0x0009 || *s==0x0020);

      /* Start with a new argument */
      arg=d=s;
      bcount=0;
    } else if (*s==0x005c) {
    /* '\\' */
      *d++=*s++;
      bcount++;
    } else if (*s==0x0022) {
    /* '"' */
      if ((bcount & 1)==0) {
      /* Preceeded by an even number of '\', this is half that
        * number of '\', plus a quote which we erase.
          */
          d-=bcount/2;
        in_quotes=!in_quotes;
        s++;
      } else {
      /* Preceeded by an odd number of '\', this is half that
        * number of '\' followed by a '"'
          */
          d=d-bcount/2-1;
        *d++='"';
        s++;
      }
      bcount=0;
    } else {
    /* a regular character */
      *d++=*s++;
      bcount=0;
    }
  }
  if (*arg) {
    *d='\0';
    argv[argc++]=arg;
  }
  if (numargs)
    *numargs=argc;

  return argv;
}

/* PEB+0x10 is ProcessParameters (RTL_USER_PROCESS_PARAMETERS): programs and compatibility layers
 * (Supermium's pwrp_k32.dll) read ImagePathName (+0x38) and CommandLine (+0x40) there.  The PEB here
 * is the PDB, whose unknown10 field sits at that offset.  Called once the command line is known. */
extern "C" void OdinInitProcessParameters(const char *pszExePath)
{
    static BYTE  params[0x290];
    static WCHAR imagePath[MAX_PATH];
    static WCHAR curDir[MAX_PATH];
    static WCHAR emptyStr[2];
    USHORT n;

    imagePath[0] = 0;
    if(pszExePath)
        MultiByteToWideChar(CP_ACP, 0, pszExePath, -1, imagePath, MAX_PATH - 1);
    imagePath[MAX_PATH - 1] = 0;
    GetCurrentDirectoryW(MAX_PATH - 1, curDir);
    curDir[MAX_PATH - 1] = 0;
    memset(params, 0, sizeof(params));
    *(ULONG *)(params + 0x00) = sizeof(params);
    *(ULONG *)(params + 0x04) = sizeof(params);
    n = (USHORT)(lstrlenW(curDir) * 2);
    *(USHORT *)(params + 0x24) = n; *(USHORT *)(params + 0x26) = MAX_PATH * 2; *(PWSTR *)(params + 0x28) = curDir;
    n = (USHORT)(lstrlenW(imagePath) * 2);
    *(USHORT *)(params + 0x38) = n; *(USHORT *)(params + 0x3A) = MAX_PATH * 2; *(PWSTR *)(params + 0x3C) = imagePath;
    n = (USHORT)(pszCmdLineW ? lstrlenW(pszCmdLineW) * 2 : 0);
    *(USHORT *)(params + 0x40) = n; *(USHORT *)(params + 0x42) = n + 2;
    *(PWSTR *)(params + 0x44) = pszCmdLineW ? (PWSTR)pszCmdLineW : emptyStr;
    *(PWSTR *)(params + 0x34) = emptyStr;       /* DllPath.Buffer */
    *(PWSTR *)(params + 0x74) = emptyStr;       /* WindowTitle.Buffer */
    *(PWSTR *)(params + 0x7C) = emptyStr;       /* DesktopInfo.Buffer */
    *(PWSTR *)(params + 0x84) = emptyStr;       /* ShellInfo.Buffer */
    *(PWSTR *)(params + 0x8C) = emptyStr;       /* RuntimeData.Buffer */
    ProcessPDB.unknown10 = params;
}

/**
 * Internal function which gets the commandline (string) used to start the current process.
 * @returns     OS/2 / Windows return code
 *              On successful return (NO_ERROR) the global variables
 *              pszCmdLineA and pszCmdLineW are set.
 *
 * @param       pszPeExe    Pass in the name of the PE exe of this process. We'll
 *                          us this as exename and skip the first argument (ie. argv[1]).
 *                          If NULL we'll use the commandline from OS/2 as it is.
 * @status      Completely implemented and tested.
 * @author      knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 */
ULONG InitCommandLine(const char *pszPeExe)
{
    PCHAR   pib_pchcmd;                 /* PIB pointer to commandline. */
    CHAR    szFilename[CCHMAXPATH];     /* Filename buffer used to get the exe filename in. */
    ULONG   cch;                        /* Commandline string length. (including terminator) */
    PSZ     psz;                        /* Temporary string pointer. */
    PSZ     psz2;                       /* Temporary string pointer. */
    APIRET  rc;                         /* OS/2 return code. */
    BOOL    fQuotes;                    /* Flag used to remember if the exe filename should be in quotes. */
    BOOL    fKLIBC;
    LPWSTR *argvW;
    int     i;
    ULONG   cb;

    /** @sketch
     * Get commandline from the PIB.
     */
    pib_pchcmd = (PCHAR)OSLibGetPIB(PIB_PCHCMD);

    /** @sketch
     * Two methods of making the commandline:
     *  (1) The first argument is skipped and the second is used as exe filname.
     *      This applies to PE.EXE launched processes only.
     *  (2) No skipping. First argument is the exe filename.
     *      This applies to all but PE.EXE launched processes.
     *
     *  Note: We could do some code size optimization here. Much of the code for
     *        the two methods are nearly identical.
     *
     */
    if(pszPeExe)
    {
        /** @sketch
         * Allocate memory for the commandline.
         * Build commandline:
         *  Copy exe filename.
         *  Add arguments.
         */
        cch = strlen(pszPeExe)+1;

        // PH 2002-04-11
        // Note: intentional memory leak, pszCmdLineW will not be freed
        // or allocated after process startup
        pszCmdLineA = psz = (PSZ)malloc(cch);
        if (psz == NULL)
        {
            dprintf(("KERNEL32: InitCommandLine(%p): malloc(%d) failed\n", pszPeExe, cch));
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        strcpy((char *)pszCmdLineA, pszPeExe);

        rc = NO_ERROR;
    }
    else
    {
        /** @sketch Method (2):
         * First we'll have to determin the size of the commandline.
         *
         * As we don't assume that OS/2 allways puts a fully qualified EXE name
         * as the first string, we'll check if it's empty - and get the modulename
         * in that case - and allways get the fully qualified filename.
         */
        if (pib_pchcmd == NULL || pib_pchcmd[0] == '\0')
        {
            rc = OSLibDosQueryModuleName(OSLibGetPIB(PIB_HMTE), sizeof(szFilename), szFilename);
            if (rc != NO_ERROR)
            {
                dprintf(("KERNEL32: InitCommandLine(%p): OSLibQueryModuleName(0x%x,...) failed with rc=%d\n",
                         pszPeExe, OSLibGetPIB(PIB_HMTE), rc));
                return rc;
            }
        }
        else
        {
            rc = OSLibDosQueryPathInfo(pib_pchcmd, FIL_QUERYFULLNAME, szFilename, sizeof(szFilename));
            if (rc != NO_ERROR)
            {
                dprintf(("KERNEL32: InitCommandLine(%p): (info) OSLibDosQueryPathInfo failed with rc=%d\n", pszPeExe, rc));
                strcpy(szFilename, pib_pchcmd);
                rc = NO_ERROR;
            }
        }

        /** @sketch
         * We're still measuring the size of the commandline:
         *  Check if we have to quote the exe filename.
         *  Determin the length of the executable name including quotes and '\0'-terminator.
         *  Count the length of the arguments. (We here count's all argument strings.)
         */
        fQuotes = strchr(szFilename, ' ') != NULL;
        cch = strlen(szFilename) + fQuotes*2 + 1;
        if (pib_pchcmd != NULL)
        {
            psz2 = pib_pchcmd + strlen(pib_pchcmd) + 1;
#ifdef __KLIBC__
            /* kLIBC spawn() detects if the process it starts is a kLIBC process
             * and uses special hidden command line arguments to pass additional
             * info to it which are then removed before passing arguments to
             * main(). Since we don't have global argc/argv pointers in kLIBC,
             * we can't access them here and have to cut out these hidden args
             * Yes, it's implementation dependent -- needs to be changed when
             * kLIBC 0.7 (which contains glibal argc/argv) comes out.
             */
            fKLIBC = strcmp(psz2, __KLIBC_ARG_SIGNATURE) == 0;
            if (fKLIBC)
                psz2 += strlen(psz2) + 1;
#else
            fKLIBC = FALSE;
#endif
            while (*psz2 != '\0')
            {
                /* if the first byte is a kLIBC flag, skip it */
                if (fKLIBC)
                    psz2++;
                ULONG cchTmp = strlen(psz2);
                BOOL fArgQuotes = fKLIBC ? strchr(psz2, ' ') != NULL : FALSE;
                ULONG nSlashes = 0;
                if (fKLIBC)
                {
                    /* calculate quotes to escape them with '\' */
                    while (*psz2)
                        if (*psz2++ == '"')
                            ++nSlashes;
                    ++psz2;
                }
                else
                {
                    psz2 += cchTmp + 1;
                }
                cch += cchTmp + 1 /* space */ + (fArgQuotes ? 2 : 0) + nSlashes;
            }
            ++cch; /* terminating null */
        }

        /** @sketch
         * Allocate memory for the commandline.
         * Build commandline:
         *  Copy exe filename.
         *  Add arguments.
         */
        pszCmdLineA = psz = (PSZ)malloc(cch);
        if (psz == NULL)
        {
            dprintf(("KERNEL32: InitCommandLine(%p): malloc(%d) failed\n", pszPeExe, cch));
            return ERROR_NOT_ENOUGH_MEMORY;
        }

        if (fQuotes)
            *psz++ = '"';
        strcpy(psz, szFilename);
        psz += strlen(psz);
        if (fQuotes)
        {
            *psz++ = '"';
            *psz = '\0';
        }

        if (pib_pchcmd != NULL)
        {
            psz2 = pib_pchcmd + strlen(pib_pchcmd) + 1;
            /* See above */
            if (fKLIBC)
                psz2 += strlen(psz2) + 1;
            while (*psz2 != '\0')
            {
                /* if the first byte is a kLIBC flag, skip it */
                if (fKLIBC)
                    psz2++;
                ULONG cchTmp = strlen(psz2);
                BOOL fArgQuotes = fKLIBC ? strchr(psz2, ' ') != NULL : FALSE;
                *psz++ = ' ';           /* add space */
                if (fArgQuotes)
                    *psz++ = '"';
                if (fKLIBC)
                {
                    while (*psz2)
                    {
                        /* escape quotes with '\' */
                        if (*psz2 == '"')
                            *psz++ = '\\';
                        *psz++ = *psz2++;
                    }
                    psz2++;
                }
                else
                {
                    memcpy(psz, psz2, cchTmp);
                    psz += cchTmp;
                    psz2 += cchTmp + 1;
                }
                if (fArgQuotes)
                    *psz++ = '"';
            }
            *psz = '\0';
        }
    }

    /** @sketch
     * If successfully build ASCII commandline then convert it to UniCode.
     */
    if (rc == NO_ERROR)
    {
        // PH 2002-04-11
        // Note: intentional memory leak, pszCmdLineW will not be freed
        // or allocated after process startup
        cch = strlen(pszCmdLineA) + 1;

        pszCmdLineW = (WCHAR*)malloc(cch * 2);
        if (pszCmdLineW != NULL) {
            //Translate from OS/2 to Windows codepage & ascii to unicode
            MultiByteToWideChar(CP_OEMCP, 0, pszCmdLineA, -1, (LPWSTR)pszCmdLineW, cch-1);
            ((LPWSTR)pszCmdLineW)[cch-1] = 0;

            //ascii command line is still in OS/2 codepage, so convert it
            WideCharToMultiByte(CP_ACP, 0, pszCmdLineW, -1, (LPSTR)pszCmdLineA, cch-1, 0, NULL);
            ((LPSTR)pszCmdLineA)[cch-1] = 0;

            // now, initialize __argcA and __argvA. These global variables are for the convenience
            // of applications that want to access the ANSI version of command line arguments w/o
            // using the lpCommandLine parameter of WinMain and parsing it manually
            LPWSTR *argvW = CommandLineToArgvW(pszCmdLineW, &__argcA);
            if (argvW != NULL)
            {
                // Allocate space for both the argument array and the arguments
                // Note: intentional memory leak, pszCmdLineW will not be freed
                // or allocated after process startup
                cb = sizeof(char*) * (__argcA + 1) + cch + __argcA;
                __argvA = (char **)malloc(cb);
                if (__argvA != NULL)
                {
                    psz = ((char *)__argvA) + sizeof(char*) * __argcA;
                    cb -= sizeof(char*) * __argcA;
                    for (i = 0; i < __argcA; ++i)
                    {
                        cch = WideCharToMultiByte(CP_ACP, 0, argvW[i], -1, psz, cb, 0, NULL);
                        if (!cch)
                        {
                            DebugInt3();
                            dprintf(("KERNEL32: InitCommandLine(%p): WideCharToMultiByte() failed\n", pszPeExe));
                            rc = ERROR_NOT_ENOUGH_MEMORY;
                            break;
                        }
                        psz[cch++] = '\0';
                        __argvA[i] = psz;
                        psz += cch;
                        cb -= cch;
                    }
                    // argv[argc] must be NULL
                    __argvA[i] = NULL;
                }
                else
                {
                    DebugInt3();
                    dprintf(("KERNEL32: InitCommandLine(%p): malloc(%d) failed (3)\n", pszPeExe, cch));
                    rc = ERROR_NOT_ENOUGH_MEMORY;
                }
            }
            else
            {
                DebugInt3();
                dprintf(("KERNEL32: InitCommandLine(%p): CommandLineToArgvW() failed\n", pszPeExe));
                rc = ERROR_NOT_ENOUGH_MEMORY;
            }
        }
        else
        {
            DebugInt3();
            dprintf(("KERNEL32: InitCommandLine(%p): malloc(%d) failed (2)\n", pszPeExe, cch * 2));
            rc = ERROR_NOT_ENOUGH_MEMORY;
        }
    }

    return rc;
}

/**
 * Gets the command line of the current process.
 * @returns     On success:
 *                  Command line of the current process. One single string.
 *                  The first part of the command line string is the executable filename
 *                  of the current process. It might be in quotes if it contains spaces.
 *                  The rest of the string is arguments.
 *
 *              On error:
 *                  NULL. Last error set. (does Win32 set last error this?)
 * @sketch      IF not inited THEN
 *                  Init commandline assuming !PE.EXE
 *                  IF init failes THEN set last error.
 *              ENDIF
 *              return ASCII/ANSI commandline.
 * @status      Completely implemented and tested.
 * @author      knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 * @remark      The Ring-3 PeLdr is resposible for calling InitCommandLine before anyone
 *              is able to call this function.
 */
LPCSTR WIN32API GetCommandLineA(VOID)
{
    /*
     * Check if the commandline is initiated.
     * If not we'll have to do it.
     * ASSUMES that if not inited this isn't a PE.EXE lauched process.
     */
    if (pszCmdLineA == NULL)
    {
        APIRET rc;
        rc = InitCommandLine(NULL);
        if (rc != NULL)
            SetLastError(rc);
    }

    dprintf(("KERNEL32:  GetCommandLineA: %s\n", pszCmdLineA));
    return pszCmdLineA;
}


/**
 * Gets the command line of the current process.
 * @returns     On success:
 *                  Command line of the current process. One single string.
 *                  The first part of the command line string is the executable filename
 *                  of the current process. It might be in quotes if it contains spaces.
 *                  The rest of the string is arguments.
 *
 *              On error:
 *                  NULL. Last error set. (does Win32 set last error this?)
 * @sketch      IF not inited THEN
 *                  Init commandline assuming !PE.EXE
 *                  IF init failes THEN set last error.
 *              ENDIF
 *              return Unicode commandline.
 * @status      Completely implemented and tested.
 * @author      knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 * @remark      The Ring-3 PeLdr is resposible for calling InitCommandLine before anyone
 *              is able to call this function.
 */
LPCWSTR WIN32API GetCommandLineW(void)
{
    /*
     * Check if the commandline is initiated.
     * If not we'll have to do it.
     * ASSUMES that if not inited this isn't a PE.EXE lauched process.
     */
    if (pszCmdLineW == NULL)
    {
        APIRET rc;
        rc = InitCommandLine(NULL);
        if (rc != NULL)
            SetLastError(rc);
    }

    dprintf(("KERNEL32:  GetCommandLineW: %ls\n", pszCmdLineW));
    return pszCmdLineW;
}


/**
 * GetModuleFileName gets the full path and file name for the specified module.
 * @returns     Bytes written to the buffer (lpszPath). This count includes the
 *              terminating '\0'.
 *              On error 0 is returned. Last error is set.
 *
 *              2002-04-25 PH
 *              Q - Do we set ERROR_BUFFER_OVERFLOW when cch > cchPath?
 *              Q - Does NT really set the last error?
 *              A > Win2k does not set LastError here, remains OK
 *
 *              While GetModuleFileName does add a trailing termination zero
 *              if there is enough room, the returned number of characters
 *              *MUST NOT* include the zero character!
 *              (Notes R6 Installer on Win2kSP6, verified Testcase)
 *
 * @param       hModule     Handle to the module you like to get the file name to.
 * @param       lpszPath    Output buffer for full path and file name.
 * @param       cchPath     Size of the lpszPath buffer.
 * @sketch      Validate lpszPath.
 *              Find the module object using handle.
 *              If found Then
 *                  Get full path from module object.
 *                  If found path Then
 *                      Copy path to buffer and set the number of bytes written.
 *                  Else
 *                      IPE!
 *              Else
 *                  Call Open32 GetModuleFileName. (kernel32 initterm needs/needed this)
 *              Log result.
 *              Return number of bytes written to the buffer.
 *
 * @status      Completely implemented, Open32.
 * @author      knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 *              Sander van Leeuwen (sandervl@xs4all.nl)
 *              Patrick Haller     (patrick.haller@innotek.de)
 * @remark      - Do we still have to call Open32?
 */
DWORD WIN32API GetModuleFileNameA(HMODULE hModule, LPTSTR lpszPath, DWORD cchPath)
{
    Win32ImageBase *    pMod;           /* Pointer to the module object. */
    DWORD               cch = 0;        /* Length of the  */

    // PH 2002-04-24 Note:
    // WIN2k just crashes in NTDLL if lpszPath is invalid!
    if (!VALID_PSZ(lpszPath))
    {
        dprintf(("KERNEL32:  GetModuleFileNameA(0x%x, 0x%x, 0x%x): invalid pointer lpszLibFile = 0x%x\n",
                 hModule, lpszPath, cchPath, lpszPath));
        SetLastError(ERROR_INVALID_PARAMETER); //or maybe ERROR_ACCESS_DENIED is more appropriate?
        return 0;
    }

    pMod = Win32ImageBase::findModule(hModule);
    if (pMod != NULL)
    {
        const char *pszFn = pMod->getFullPath();
        if (pszFn)
        {
            cch = strlen(pszFn);
            if (cch >= cchPath)
              cch = cchPath;
            else
              // if there is sufficient room for the zero termination,
              // write it additionally, uncounted
              lpszPath[cch] = '\0';

            memcpy(lpszPath, pszFn, cch);
        }
        else
        {
            dprintf(("KERNEL32:  GetModuleFileNameA(%x,...): IPE - getFullPath returned NULL or empty string\n"));
            DebugInt3();
            SetLastError(ERROR_INVALID_HANDLE);
        }
    }
    else
    {
        SetLastError(ERROR_INVALID_HANDLE);
        //only needed for call inside kernel32's initterm (profile init)
        //(console init only it seems...)
        cch = OSLibDosGetModuleFileName(hModule, lpszPath, cchPath);
    }

    if (cch > 0)
        dprintf(("KERNEL32:  GetModuleFileNameA(%x %x): %s %d\n", hModule, lpszPath, lpszPath, cch));
    else
        dprintf(("KERNEL32:  WARNING: GetModuleFileNameA(%x,...) - not found!", hModule));

    return cch;
}


/**
 * GetModuleFileName gets the full path and file name for the specified module.
 * @returns     Bytes written to the buffer (lpszPath). This count includes the
 *              terminating '\0'.
 *              On error 0 is returned. Last error is set.
 * @param       hModule     Handle to the module you like to get the file name to.
 * @param       lpszPath    Output buffer for full path and file name.
 * @param       cchPath     Size of the lpszPath buffer.
 * @sketch      Find the module object using handle.
 *              If found Then
 *                  get full path from module object.
 *                  If found path Then
 *                      Determin path length.
 *                      Translate the path to into the buffer.
 *                  Else
 *                      IPE.
 *              else
 *                  SetLastError to invalid handle.
 *              Log result.
 *              return number of bytes written to the buffer.
 *
 * @status      Completely implemented.
 * @author      knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 * @remark      - We do _NOT_ call Open32.
 *              - Do we set ERROR_BUFFER_OVERFLOW when cch > cchPath?
 *              - Does NT really set the last error?
 */
DWORD WIN32API GetModuleFileNameW(HMODULE hModule, LPWSTR lpszPath, DWORD cchPath)
{
    Win32ImageBase *    pMod;
    DWORD               cch = 0;

    if (!VALID_PSZ(lpszPath))
    {
        dprintf(("KERNEL32:  GetModuleFileNameW(0x%x, 0x%x, 0x%x): invalid pointer lpszLibFile = 0x%x\n",
                 hModule, lpszPath, cchPath, lpszPath));
        SetLastError(ERROR_INVALID_PARAMETER); //or maybe ERROR_ACCESS_DENIED is more appropriate?
        return 0;
    }

    pMod = Win32ImageBase::findModule(hModule);
    if (pMod != NULL)
    {
        const char *pszFn = pMod->getFullPath();
        if (pszFn && *pszFn != '\0')
        {
            //Patch 339: Windows returns the number of characters WITHOUT the
            //terminating zero (see GetModuleFileNameA above). Odin returned
            //strlen+1, so LibreOffice's soffice.exe launcher, which replaces
            //the last three characters of the returned name by "bin", did not
            //find ".exe" at the end, left the name unchanged and started
            //itself again and again. A too small buffer gets the truncated,
            //zero terminated name, the full size is returned and the last
            //error is ERROR_INSUFFICIENT_BUFFER.
            //ODIN_MODFILENAMEW=0 restores the old result.
            static int fOld339 = -1;
            if (fOld339 < 0) {
                const char *env = getenv("ODIN_MODFILENAMEW");
                fOld339 = (env && env[0] == '0') ? 1 : 0;
            }
            if (fOld339)
            {
                cch = strlen(pszFn) + 1;
                if (cch > cchPath)
                    cch = cchPath;
                AsciiToUnicodeN(pszFn, lpszPath, cch);
            }
            else
            {
                DWORD len = strlen(pszFn);
                if (cchPath == 0)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                    cch = 0;
                }
                else if (len >= cchPath)
                {
                    AsciiToUnicodeN(pszFn, lpszPath, cchPath - 1);
                    lpszPath[cchPath - 1] = 0;
                    cch = cchPath;
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                }
                else
                {
                    AsciiToUnicodeN(pszFn, lpszPath, len + 1);
                    cch = len;
                    SetLastError(ERROR_SUCCESS);
                }
                if (!hModule)
                    OdinTrace("GMF339", pszFn, len, cchPath);
            }
        }
        else
        {
            dprintf(("KERNEL32:  GetModuleFileNameW(%x,...): IPE - getFullPath returned NULL or empty string\n"));
            DebugInt3();
            SetLastError(ERROR_INVALID_HANDLE);
        }
    }
    else
        SetLastError(ERROR_INVALID_HANDLE);

    if (cch > 0)
        dprintf(("KERNEL32:  GetModuleFileNameW(%x,...): %s %d\n", hModule, lpszPath, cch));
    else
        dprintf(("KERNEL32:  WARNING: GetModuleFileNameW(%x,...) - not found!", hModule));

    return cch;
}


//******************************************************************************
//NOTE: GetModuleHandleA does NOT support files with multiple dots (i.e.
//      very.weird.exe)
//
//      hinst = LoadLibrary("WINSPOOL.DRV");      -> succeeds
//      hinst2 = GetModuleHandle("WINSPOOL.DRV"); -> succeeds
//      hinst3 = GetModuleHandle("WINSPOOL.");    -> fails
//      hinst4 = GetModuleHandle("WINSPOOL");     -> fails
//      hinst = LoadLibrary("KERNEL32.DLL");      -> succeeds
//      hinst2 = GetModuleHandle("KERNEL32.DLL"); -> succeeds
//      hinst3 = GetModuleHandle("KERNEL32.");    -> fails
//      hinst4 = GetModuleHandle("KERNEL32");     -> succeeds
//      Same behaviour as observed in NT4, SP6
//******************************************************************************
HANDLE WIN32API GetModuleHandleA(LPCTSTR lpszModule)
{
 HANDLE    hMod = 0;
 Win32DllBase *windll;
 char      szModule[CCHMAXPATH];
 char     *dot;

    if(lpszModule == NULL)
    {
        if(WinExe)
                hMod = WinExe->getInstanceHandle();
        else
        {
          // // Just fail this API
          // hMod = 0;
          // SetLastError(ERROR_INVALID_HANDLE);
          // Wrong: in an ODIN32-LX environment, just
          // assume a fake handle
          hMod = -1;
        }
    }
    else
    {
        strcpy(szModule, OSLibStripPath((char *)lpszModule));
        strupr(szModule);
        dot = strchr(szModule, '.');
        if(dot == NULL) {
            //if no extension -> add .DLL (see SDK docs)
            strcat(szModule, DLL_EXTENSION);
        }
        else {
            if(dot[1] == 0) {
                //a trailing dot means the module has no extension (SDK docs)
                *dot = 0;
            }
        }
        if(WinExe && WinExe->matchModName(szModule)) {
            hMod = WinExe->getInstanceHandle();
        }
        else {
            windll = Win32DllBase::findModule(szModule);
            if(windll) {
                  hMod = windll->getInstanceHandle();
            }
        }
    }
    dprintf(("KERNEL32:  GetModuleHandle %s returned %X\n", lpszModule, hMod));
    /* Patch 671: callers load the dll themselves if the error says so (setup of Office 2010, msimg32.dll) */
    if(hMod == 0) SetLastError(ERROR_MOD_NOT_FOUND);
    return(hMod);
}
//******************************************************************************
//******************************************************************************
HMODULE WIN32API GetModuleHandleW(LPCWSTR lpwszModuleName)
{
  HMODULE rc;
  char   *astring = NULL;

  if (NULL != lpwszModuleName)
    astring = UnicodeToAsciiString((LPWSTR)lpwszModuleName);

  rc = GetModuleHandleA(astring);
  dprintf(("KERNEL32:  OS2GetModuleHandleW %s returned %X\n", astring, rc));

  if (NULL != astring)
    FreeAsciiString(astring);

  if (rc == 0) SetLastError(ERROR_MOD_NOT_FOUND);  // patch 671
  return(rc);
}
//******************************************************************************
// GetModuleHandleExA/W (Windows XP+): GET_MODULE_HANDLE_EX_FLAG_PIN (1) and
// GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT (2) are accepted; the reference
// count is never changed (so PIN is a no-op as Odin never unloads on this path).
// GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS (4): lpModuleName is an address.
//******************************************************************************
extern "C" BOOL WINAPI GetModuleHandleExA(DWORD dwFlags, LPCSTR lpModuleName, HMODULE *phModule)
{
    HMODULE hMod = 0;

    if(phModule == NULL || (dwFlags & ~7) != 0 ||
       (dwFlags & 3) == 3) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *phModule = 0;
    if(dwFlags & 4) {
        Win32DllBase *pMod = Win32DllBase::findModuleByAddr((ULONG)lpModuleName);
        if(pMod) {
            hMod = pMod->getInstanceHandle();
        }
        else if(WinExe) {
            ULONG base = (ULONG)WinExe->getInstanceHandle();
            if((ULONG)lpModuleName >= base && (ULONG)lpModuleName < base + WinExe->getImageSize()) {
                hMod = WinExe->getInstanceHandle();
            }
        }
    }
    else {
        hMod = GetModuleHandleA(lpModuleName);
    }
    if(hMod == 0) {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return FALSE;
    }
    //Without GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT the caller owns a
    //reference and calls FreeLibrary later (Supermium does): take one, or
    //that FreeLibrary unloads a dll that is still in use (chrome.dll got
    //DLL_PROCESS_DETACH while YouTube was loading).  PIN keeps one forever.
    if(!(dwFlags & 2)) {
        Win32DllBase *pDll = Win32DllBase::findModule((HINSTANCE)hMod);
        if(pDll && pDll->isDynamicLib()) {
            pDll->incDynamicLib();
            pDll->AddRef();
        }
    }
    *phModule = hMod;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
//******************************************************************************
//******************************************************************************
extern "C" BOOL WINAPI GetModuleHandleExW(DWORD dwFlags, LPCWSTR lpModuleName, HMODULE *phModule)
{
    BOOL  rc;
    char *astring = NULL;

    if(!(dwFlags & 4) && lpModuleName != NULL) {
        astring = UnicodeToAsciiString((LPWSTR)lpModuleName);
        rc = GetModuleHandleExA(dwFlags, astring, phModule);
        FreeAsciiString(astring);
        return rc;
    }
    return GetModuleHandleExA(dwFlags, (LPCSTR)lpModuleName, phModule);
}
//******************************************************************************
//Checks whether program is LX or PE
//******************************************************************************
BOOL WIN32API ODIN_IsWin32App(LPSTR lpszProgramPath)
{
    DWORD Characteristics;

    return Win32ImageBase::isPEImage(lpszProgramPath, &Characteristics, NULL) == NO_ERROR;
}
//******************************************************************************
//******************************************************************************
static char szPECmdLoader[260] = "";
static char szPEGUILoader[260] = "";
static char szNELoader[260]    = "";
//******************************************************************************
//Set default paths for PE & NE loaders
//******************************************************************************
BOOL InitLoaders()
{
    int len;

    len = PROFILE_GetOdinIniString(ODINSYSTEM_SECTION, "PEC_EXE", "",
                                   szPECmdLoader, sizeof(szPECmdLoader));
    if (len == 0)
        sprintf(szPECmdLoader, "%s\\PEC.EXE", InternalGetSystemDirectoryA());

    len = PROFILE_GetOdinIniString(ODINSYSTEM_SECTION, "PE_EXE", "",
                                   szPEGUILoader, sizeof(szPEGUILoader));
    if (len == 0)
        sprintf(szPEGUILoader, "%s\\PE.EXE", InternalGetSystemDirectoryA());


    len = PROFILE_GetOdinIniString(ODINSYSTEM_SECTION, "W16ODIN_EXE", "",
                                   szNELoader, sizeof(szNELoader));
    if (len == 0)
        sprintf(szNELoader, "%s\\W16ODIN.EXE", InternalGetSystemDirectoryA());

    return TRUE;
}
//******************************************************************************
//Override loader names (PEC, PE, W16ODIN)
//******************************************************************************
BOOL WIN32API ODIN_SetLoaders(LPCSTR pszPECmdLoader, LPCSTR pszPEGUILoader,
                              LPCSTR pszNELoader)
{
    if(pszPECmdLoader) dprintf(("PE Cmd %s", pszPECmdLoader));
    if(pszPEGUILoader) dprintf(("PE GUI %s", pszPEGUILoader));
    if(pszNELoader)    dprintf(("NE %s", pszNELoader));
    if(pszPECmdLoader)   strcpy(szPECmdLoader, pszPECmdLoader);
    if(pszPEGUILoader)   strcpy(szPEGUILoader, pszPEGUILoader);
    if(pszNELoader)      strcpy(szNELoader, pszNELoader);

    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ODIN_QueryLoaders(LPSTR pszPECmdLoader, INT cchPECmdLoader,
                                LPSTR pszPEGUILoader, INT cchPEGUILoader,
                                LPSTR pszNELoader, INT cchNELoader)
{
    if(pszPECmdLoader)   strncpy(pszPECmdLoader, szPECmdLoader, cchPECmdLoader);
    if(pszPEGUILoader)   strncpy(pszPEGUILoader, szPEGUILoader, cchPEGUILoader);
    if(pszNELoader)      strncpy(pszNELoader, szNELoader, cchNELoader);

    return TRUE;
}
//******************************************************************************
//******************************************************************************
extern "C" int HMGetInheritList(char *buf, int cb);
static BOOL WINAPI O32_CreateProcessA(LPCSTR lpApplicationName, LPCSTR lpCommandLine,
                                      LPSECURITY_ATTRIBUTES lpProcessAttributes,
                                      LPSECURITY_ATTRIBUTES lpThreadAttributes,
                                      BOOL bInheritHandles, DWORD dwCreationFlags,
                                      LPVOID lpEnvironment, LPCSTR lpCurrentDirectory,
                                      LPSTARTUPINFOA lpStartupInfo,
                                      LPPROCESS_INFORMATION lpProcessInfo)
{
    dprintf(("KERNEL32: O32_CreateProcessA %s cline:%s inherit:%d cFlags:%x "
             "Env:%x CurDir:%s StartupFlags:%x\n",
            lpApplicationName, lpCommandLine, bInheritHandles, dwCreationFlags,
            lpEnvironment, lpCurrentDirectory, lpStartupInfo));

    LPSTR lpstr;
    DWORD cb;
    BOOL rc;

    #define ALLOC_OEM(v) \
        if (v) { \
            lpstr = (LPSTR)_smalloc(strlen(v) + 1); \
            CharToOemA(v,  lpstr); \
            v = lpstr; \
        }
    #define FREE_OEM(v) \
        if (v) \
            _sfree((void*)v); \


    // this converts all string arguments from ANSI to OEM expected by
    // O32_CreateProcess()

    ALLOC_OEM(lpApplicationName)
    ALLOC_OEM(lpCommandLine)
    ALLOC_OEM(lpCurrentDirectory)

    if (lpEnvironment) {
        cb = 0;
        lpstr = (LPSTR)lpEnvironment;
        while (lpstr[cb]) {
            cb += strlen(&lpstr[cb]) + 1;
        }
        ++cb;
        lpstr = (LPSTR)_smalloc(cb);
        CharToOemBuffA((LPSTR)lpEnvironment, lpstr, cb);
        lpEnvironment = lpstr;
    }

    ALLOC_OEM(lpStartupInfo->lpReserved)
    ALLOC_OEM(lpStartupInfo->lpDesktop)
    ALLOC_OEM(lpStartupInfo->lpTitle)

    rc = O32_CreateProcess(lpApplicationName, lpCommandLine,
                           lpProcessAttributes, lpThreadAttributes,
                           bInheritHandles, dwCreationFlags,
                           lpEnvironment, lpCurrentDirectory,
                           lpStartupInfo, lpProcessInfo);

    FREE_OEM(lpStartupInfo->lpTitle)
    FREE_OEM(lpStartupInfo->lpDesktop)
    FREE_OEM(lpStartupInfo->lpReserved)

    FREE_OEM(lpEnvironment)

    FREE_OEM(lpCurrentDirectory)
    FREE_OEM(lpCommandLine)
    FREE_OEM(lpApplicationName)

    #undef FREE_OEM
    #undef ALLOC_OEM

    return rc;
}
//******************************************************************************
//******************************************************************************
static void OSLibSetBeginLibpathA(char *lpszBeginlibpath)
{
    PSZ psz = NULL;
    if (lpszBeginlibpath) {
        psz = (PSZ)malloc(strlen(lpszBeginlibpath) + 1);
        CharToOemA(lpszBeginlibpath, psz);
    }
    OSLibSetBeginLibpath(psz);
    if (psz) {
        free(psz);
    }
}
//******************************************************************************
//******************************************************************************
static void OSLibQueryBeginLibpathA(char *lpszBeginlibpath, int size)
{
    OSLibQueryBeginLibpath(lpszBeginlibpath, size);
    OemToCharA(lpszBeginlibpath, lpszBeginlibpath);
}
//******************************************************************************
/* Patch 712: OS/2 command line programs that shall run without a window, see hangdump.cpp. The process and thread
 * handles are events that a small thread sets when the process has ended; GetExitCodeProcess goes by the process
 * number (patch 637). The exit code of a detached OS/2 process is not available, it is always reported as 0. */
//******************************************************************************
extern "C" unsigned long OdinStartDetached712(const char *exe, const char *args, const char *env, const char *cwd,
                                              const unsigned long *hStd, unsigned long *err);
extern "C" int OdinPidAlive(unsigned long pid);

typedef struct { DWORD pid; HANDLE event; } WATCH712;

static DWORD WINAPI Watch712(LPVOID arg)
{
    WATCH712 w = *(WATCH712 *)arg;
    free(arg);
    while(OdinPidAlive(w.pid)) Sleep(30);
    SetEvent(w.event);
    CloseHandle(w.event);
    return 0;
}

static BOOL StartNoWindow712(LPCSTR exe, LPCSTR args, LPCSTR env, LPCSTR cwd, LPSTARTUPINFOA si, BOOL useStd,
                             LPPROCESS_INFORMATION pi)
{
    unsigned long h[3] = { 0, 0, 0 }, err = 0, pid;
    char   name[48], *oemExe, *oemArgs, *oemCwd = NULL;
    HANDLE hThread;
    DWORD  tid;
    WATCH712 *w;

    if(!pi) return FALSE;
    if(useStd) {
        h[0] = (unsigned long)si->hStdInput;
        h[1] = (unsigned long)si->hStdOutput;
        h[2] = (unsigned long)si->hStdError;
    }
    oemExe  = (char *)malloc(strlen(exe) + 1);
    oemArgs = (char *)malloc(strlen(args) + 1);
    if(cwd) oemCwd = (char *)malloc(strlen(cwd) + 1);
    w = (WATCH712 *)malloc(sizeof(WATCH712));
    if(!oemExe || !oemArgs || !w || (cwd && !oemCwd)) return FALSE;
    CharToOemA(exe, oemExe);
    CharToOemA(args, oemArgs);
    if(cwd) CharToOemA(cwd, oemCwd);
    pid = OdinStartDetached712(oemExe, oemArgs, env, oemCwd, h, &err);
    free(oemExe);
    free(oemArgs);
    if(oemCwd) free(oemCwd);
    OdinTrace("CP712-nowindow", exe, pid, err);
    if(!pid) { free(w); return FALSE; }

    sprintf(name, "OdinProc712.%08x.%08x", (unsigned)pid, (unsigned)GetTickCount());
    w->pid   = pid;
    w->event = CreateEventA(NULL, TRUE, FALSE, name);
    pi->hProcess    = CreateEventA(NULL, TRUE, FALSE, name);
    pi->hThread     = CreateEventA(NULL, TRUE, FALSE, name);
    pi->dwProcessId = pid;
    pi->dwThreadId  = 1;
    hThread = CreateThread(NULL, 0x8000, Watch712, w, 0, &tid);
    if(hThread) CloseHandle(hThread);
    else { SetEvent(w->event); CloseHandle(w->event); free(w); }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
//Patch 729: a directory is not a program
static BOOL IsFile729(LPCSTR name)
{
    DWORD attr = GetFileAttributesA(name);
    return attr != (DWORD)-1 && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL WINAPI CreateProcessA( LPCSTR lpApplicationName, LPSTR lpCommandLine,
                            LPSECURITY_ATTRIBUTES lpProcessAttributes,
                            LPSECURITY_ATTRIBUTES lpThreadAttributes,
                            BOOL bInheritHandles, DWORD dwCreationFlags,
                            LPVOID lpEnvironment, LPCSTR lpCurrentDirectory,
                            LPSTARTUPINFOA lpStartupInfo,
                            LPPROCESS_INFORMATION lpProcessInfo )
{
    STARTUPINFOA startinfo;
    TEB *pThreadDB = (TEB*)GetThreadTEB();
    char *cmdline = NULL, *newenv = NULL, *oldlibpath = NULL;
    BOOL  rc;
    BOOL  fInheritEnvSet = FALSE;
    LPSTR lpstr;

    /* Word 95: determine whether self-registration starts a helper program. */
    if(getenv("ODIN_WORD95_TRACE") && getenv("ODIN_WORD95_TRACE")[0] == '1') {
        OdinTrace("W95-CreateProcess-App", lpApplicationName ? lpApplicationName : "(null)",
                  (DWORD)dwCreationFlags, (DWORD)lpCurrentDirectory);
        OdinTrace("W95-CreateProcess-Cmd", lpCommandLine ? lpCommandLine : "(null)",
                  (DWORD)bInheritHandles, (DWORD)lpEnvironment);
    }

    /* Patch 222: trace every CreateProcess (program, command line, result) */
    OdinTrace("CP222-App", lpApplicationName ? lpApplicationName : "(null)", (DWORD)dwCreationFlags, 0);
    OdinTrace("CP222-Cmd", lpCommandLine ? lpCommandLine : "(null)", (DWORD)bInheritHandles, 0);

    /* 478: with ODIN_NOCRASHPAD=1 the Crashpad handler (chrome.exe --type=crashpad-handler)
       is not started. Under Odin it aborts at once (ud2 in chrome.dll), and every
       attempt maps the 228 MB chrome.dll again. Opt-in. */
    if(lpCommandLine && getenv("ODIN_NOCRASHPAD") && getenv("ODIN_NOCRASHPAD")[0] == '1' &&
       strstr(lpCommandLine, "--type=crashpad-handler")) {
        OdinTrace("CP478-skip", lpCommandLine, 0, 0);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return FALSE;
    }

    /* Patch 284: Open32 cannot hold a child process suspended (a thread of
       another process can't be resumed with DosResumeThread). A child created
       with CREATE_SUSPENDED (Office 2000 setup custom action FIXMAPI.EXE) then
       never ran and the installer waited for it forever. With
       ODIN_NOSUSPEND=1 the flag is dropped, the child simply starts. */
    if((dwCreationFlags & CREATE_SUSPENDED) && !(getenv("ODIN_NOSUSPEND") && getenv("ODIN_NOSUSPEND")[0] == '0')) { /* patch 317: default on */
        dwCreationFlags &= ~CREATE_SUSPENDED;
        OdinTrace("CP284-nosuspend", lpCommandLine ? lpCommandLine : "(null)", (DWORD)dwCreationFlags, 0);
    }

    dprintf(("KERNEL32: CreateProcessA %s cline:%s inherit:%d cFlags:%x Env:%x CurDir:%s StartupFlags:%x\n",
            lpApplicationName, lpCommandLine, bInheritHandles, dwCreationFlags,
            lpEnvironment, lpCurrentDirectory, lpStartupInfo));

#ifdef DEBUG
    if(lpStartupInfo) {
        dprintf(("lpStartupInfo->lpReserved %x", lpStartupInfo->lpReserved));
        dprintf(("lpStartupInfo->lpDesktop %x", lpStartupInfo->lpDesktop));
        dprintf(("lpStartupInfo->lpTitle %s", lpStartupInfo->lpTitle));
        dprintf(("lpStartupInfo->dwX %x", lpStartupInfo->dwX));
        dprintf(("lpStartupInfo->dwY %x", lpStartupInfo->dwY));
        dprintf(("lpStartupInfo->dwXSize %x", lpStartupInfo->dwXSize));
        dprintf(("lpStartupInfo->dwYSize %x", lpStartupInfo->dwYSize));
        dprintf(("lpStartupInfo->dwXCountChars %x", lpStartupInfo->dwXCountChars));
        dprintf(("lpStartupInfo->dwYCountChars %x", lpStartupInfo->dwYCountChars));
        dprintf(("lpStartupInfo->dwFillAttribute %x", lpStartupInfo->dwFillAttribute));
        dprintf(("lpStartupInfo->dwFlags %x", lpStartupInfo->dwFlags));
        dprintf(("lpStartupInfo->wShowWindow %x", lpStartupInfo->wShowWindow));
        dprintf(("lpStartupInfo->hStdInput %x", lpStartupInfo->hStdInput));
        dprintf(("lpStartupInfo->hStdOutput %x", lpStartupInfo->hStdOutput));
        dprintf(("lpStartupInfo->hStdError %x", lpStartupInfo->hStdError));
    }
#endif

    if(bInheritHandles && lpStartupInfo->dwFlags & STARTF_USESTDHANDLES)
    {
        //Translate standard handles if the child needs to inherit them
        int retcode = 0;

        memcpy(&startinfo, lpStartupInfo, sizeof(startinfo));
        if(lpStartupInfo->hStdInput) {
        retcode |= HMHandleTranslateToOS2(lpStartupInfo->hStdInput, &startinfo.hStdInput);
        }
        if(lpStartupInfo->hStdOutput) {
        retcode |= HMHandleTranslateToOS2(lpStartupInfo->hStdOutput, &startinfo.hStdOutput);
        }
        if(lpStartupInfo->hStdError) {
        retcode |= HMHandleTranslateToOS2(lpStartupInfo->hStdError, &startinfo.hStdError);
        }

        if(retcode) {
            SetLastError(ERROR_INVALID_HANDLE);
            rc = FALSE;
            goto finished;
        }

        lpStartupInfo = &startinfo;
    }

    if(lpApplicationName) {
        //Patch 729: the name is a complete path here. Without quotes the search below stops at the first
        //blank where something exists: D:\Microsoft Office XP\Office10\WINWORD.EXE became the directory
        //D:\Microsoft Office and the start failed with "file not found".
        const char *q729 = (strchr(lpApplicationName, ' ') && *lpApplicationName != '"') ? "\"" : "";
        if(lpCommandLine) {
            //skip exe name in lpCommandLine
            //Patch 653: a name in quotes ends at the second quote, not at the first space. "C:\Paint Shop Pro 7\PSP.EXE"
            //left  Shop Pro 7\PSP.EXE"  as parameters, and the program tried to open a file of that name.
            if(*lpCommandLine == '"') {
                lpCommandLine++;
                while(*lpCommandLine != 0 && *lpCommandLine != '"')
                    lpCommandLine++;
            }
            while(*lpCommandLine != 0 && *lpCommandLine != ' ')
                lpCommandLine++;

            if(*lpCommandLine != 0) {
                lpCommandLine++;
            }
            cmdline = (char *)malloc(strlen(lpApplicationName)+strlen(lpCommandLine) + 16);
            sprintf(cmdline, "%s%s%s %s", q729, lpApplicationName, q729, lpCommandLine);
        }
        else {
            cmdline = (char *)malloc(strlen(lpApplicationName) + 16);
            sprintf(cmdline, "%s%s%s", q729, lpApplicationName, q729);
        }
    }
    else {
        cmdline = (char *)malloc(strlen(lpCommandLine) + 16);
        sprintf(cmdline, "%s", lpCommandLine);
    }
    {
        char *own704 = OwnMsiexec704(cmdline);
        if(own704) {
            free(cmdline);
            cmdline = own704;
        }
    }

    char szAppName[MAX_PATH];
    char buffer[MAX_PATH];
    DWORD fileAttr;
    char *exename;

    szAppName[0] = 0;

    exename = buffer;
    strncpy(buffer, cmdline, sizeof(buffer));
    buffer[MAX_PATH-1] = 0;
    if(*exename == '"') {
        exename++;
        while(*exename != 0 && *exename != '"')
             exename++;

        if(*exename != 0) {
             *exename = 0;
        }
        exename++;
        if (SearchPathA( NULL, &buffer[1], ".exe", sizeof(szAppName), szAppName, NULL ) ||
            SearchPathA( NULL, &buffer[1], NULL, sizeof(szAppName), szAppName, NULL ))
        {
            //
        }
    }
    else {
        BOOL fTerminate = FALSE;
        DWORD fileAttr;

        while(*exename != 0) {
             while(*exename != 0 && *exename != ' ')
                  exename++;

             if(*exename != 0) {
                  *exename = 0;
                  fTerminate = TRUE;
             }
             dprintf(("Trying '%s'", buffer ));
             if ((SearchPathA( NULL, buffer, ".exe", sizeof(szAppName), szAppName, NULL ) && IsFile729(szAppName)) ||
                 (SearchPathA( NULL, buffer, NULL, sizeof(szAppName), szAppName, NULL ) && IsFile729(szAppName)))
             {
                 if(fTerminate) exename++;
                 break;
             }
             else
             {//maybe it's a short name
                 if(GetLongPathNameA(buffer, szAppName, sizeof(szAppName)) && IsFile729(szAppName))
                 {
                     if(fTerminate) exename++;
                     break;
                 }
             }
             if(fTerminate) {
                  *exename = ' ';
                  exename++;
                  fTerminate = FALSE;
             }
        }
    }
    lpCommandLine = cmdline + (exename - buffer); //start of command line parameters

    fileAttr = GetFileAttributesA(szAppName);
    if(fileAttr == -1 || (fileAttr & FILE_ATTRIBUTE_DIRECTORY)) {
        dprintf(("CreateProcess: can't find executable!"));

        SetLastError(ERROR_FILE_NOT_FOUND);

        rc = FALSE;
        goto finished;
    }

    if(lpEnvironment) {
        char *envA = (char *)lpEnvironment;
        if(dwCreationFlags & CREATE_UNICODE_ENVIRONMENT) {
            // process the CREATE_UNICODE_ENVIRONMENT on our own --
            // O32_CreateProcessA() is not aware of it
            dwCreationFlags &= ~CREATE_UNICODE_ENVIRONMENT;

            WCHAR *tmp = (WCHAR *)lpEnvironment;
            int sizeW = 0;
            while (*tmp) {
                int lenW = lstrlenW(tmp);
                sizeW += lenW + 1;
                tmp += lenW + 1;
            }
            sizeW++; // terminating null
            int sizeA = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lpEnvironment, sizeW,
                                            NULL, 0, 0, NULL);
            envA = (char *)malloc(sizeA);
            if(envA == NULL) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                rc = FALSE;
                goto finished;
            }
            WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lpEnvironment, sizeW,
                                envA, sizeA, 0, NULL);
        }
        newenv = CreateNewEnvironment(envA);
        if(envA != (char *)lpEnvironment)
            free(envA);
        if(newenv == NULL) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            rc = FALSE;
            goto finished;
        }
        lpEnvironment = newenv;
    }

    //pass the inheritable pipe/file handles to the child by value (see HMGetInheritList)
    if(bInheritHandles) {
        char inherit[4096];
        if(HMGetInheritList(inherit, sizeof(inherit)) > 0) {
            if(lpEnvironment) {
                char *p2 = (char *)lpEnvironment;
                int   cbOld = 0, cbVar;
                char *blk;
                while(p2[cbOld]) cbOld += strlen(&p2[cbOld]) + 1;
                cbVar = strlen(inherit) + 16;
                blk = (char *)malloc(cbOld + cbVar + 2);
                if(blk) {
                    memcpy(blk, lpEnvironment, cbOld);
                    sprintf(blk + cbOld, "ODIN_INHERIT=%s", inherit);
                    blk[cbOld + strlen(blk + cbOld) + 1] = 0;
                    if(newenv) free(newenv);
                    newenv = blk;
                    lpEnvironment = newenv;
                }
            }
            else {
                SetEnvironmentVariableA("ODIN_INHERIT", inherit);
                fInheritEnvSet = TRUE;
            }
        }
    }

    DWORD Characteristics, SubSystem, fNEExe, fPEExe;

    fPEExe = Win32ImageBase::isPEImage(szAppName, &Characteristics, &SubSystem, &fNEExe) == 0;

    // open32 does not support DEBUG_ONLY_THIS_PROCESS
    if(dwCreationFlags & DEBUG_ONLY_THIS_PROCESS)
      dwCreationFlags |= DEBUG_PROCESS;

    if(!fPEExe && !fNEExe && (dwCreationFlags & (CREATE_NO_WINDOW | DETACHED_PROCESS)) &&       /* patch 712 */
       StartNoWindow712(szAppName, lpCommandLine, (LPCSTR)lpEnvironment, lpCurrentDirectory, lpStartupInfo,
                        lpStartupInfo == &startinfo, lpProcessInfo))
    {
        lpProcessInfo->dwThreadId = MAKE_THREADID(lpProcessInfo->dwProcessId, lpProcessInfo->dwThreadId);
        dwCreationFlags |= DETACHED_PROCESS;    /* GetExitCodeProcess, patch 637 */
        rc = TRUE;
        goto finished;
    }

    //Only use WGSS to launch the app if it's not PE or PE & win32k loaded
    if(!fPEExe || (fPEExe && fWin32k))
    {

    trylaunchagain:
      if (O32_CreateProcessA(szAppName, lpCommandLine, lpProcessAttributes,
                             lpThreadAttributes, bInheritHandles, dwCreationFlags,
                             lpEnvironment, lpCurrentDirectory, lpStartupInfo,
                             lpProcessInfo) == TRUE)
      {
        if (dwCreationFlags & DEBUG_PROCESS && pThreadDB != NULL)
        {
          if(pThreadDB->o.odin.pidDebuggee != 0)
          {
            // TODO: handle this
            dprintf(("KERNEL32: CreateProcess ERROR: This thread is already a debugger\n"));
          }
          else
          {
            pThreadDB->o.odin.pidDebuggee = lpProcessInfo->dwProcessId;
            OSLibStartDebugger((ULONG*)&pThreadDB->o.odin.pidDebuggee);
          }
        }
        else pThreadDB->o.odin.pidDebuggee = 0;

        if(lpProcessInfo)
        {
            lpProcessInfo->dwThreadId = MAKE_THREADID(lpProcessInfo->dwProcessId, lpProcessInfo->dwThreadId);
        }

        rc = TRUE;
        goto finished;
      }
        else
        if(!oldlibpath)
        {//might have failed because it wants to load dlls in its current directory
            // Add the application directory to the ENDLIBPATH, so dlls can be found there
            // Only necessary for OS/2 applications
            oldlibpath = (char *)calloc(4096, 1);
            if(oldlibpath)
            {
                OSLibQueryBeginLibpathA(oldlibpath, 4096);

                char *tmp = strrchr(szAppName, '\\');
                if(tmp) *tmp = 0;

                OSLibSetBeginLibpathA(szAppName);
                if(tmp) *tmp = '\\';

                goto trylaunchagain;
            }

        }
      // verify why O32_CreateProcess actually failed.
      // If GetLastError() == 191 (ERROR_INVALID_EXE_SIGNATURE)
      // we can continue to call "PE.EXE".
      // Note: Open32 does not translate ERROR_INVALID_EXE_SIGNATURE,
      // it is also valid in Win32.
      DWORD dwError = GetLastError();
      if (ERROR_INVALID_EXE_SIGNATURE != dwError && ERROR_FILE_NOT_FOUND != dwError && ERROR_ACCESS_DENIED != dwError)
      {
          dprintf(("CreateProcess: O32_CreateProcess failed with rc=%d, not PE-executable !", dwError));

          // the current value of GetLastError() is still valid.
          rc = FALSE;
          goto finished;
      }
    }

    // else ...

    //probably a win32 exe, so run it in the pe loader
    dprintf(("KERNEL32: CreateProcess %s %s", szAppName, lpCommandLine));

    // pe.exe takes the Win32 executable as the first word of its command line:
    // a path with spaces ("C:\Program Files\Common Files\...\x.exe", started
    // by Acrobat 5) must go there in quotes, else pe.exe looks for
    // "C:\...\Program.exe" ("File not found")
    char szAppArg[MAX_PATH + 2];
    if(strchr(szAppName, ' ') && szAppName[0] != '"')
        sprintf(szAppArg, "\"%s\"", szAppName);
    else
        strcpy(szAppArg, szAppName);

    if(fPEExe)
    {
      LPCSTR    lpszExecutable;
      int  iNewCommandLineLength;

      // calculate base length for the new command line
      iNewCommandLineLength = strlen(szAppArg) + strlen(lpCommandLine);

      // 380: a console program started with DETACHED_PROCESS or CREATE_NO_WINDOW gets no console
      //      on Windows (LibreOffice starts soffice.bin like this). Start it with the PM loader and
      //      tell it not to set up a console, instead of opening a PEC window. ODIN_DETACH=0 turns it off.
      const char *opt380 = "";
      if(SubSystem == IMAGE_SUBSYSTEM_WINDOWS_CUI && (dwCreationFlags & (DETACHED_PROCESS | CREATE_NO_WINDOW))) {
          const char *e380 = getenv("ODIN_DETACH");
          if(!(e380 && !strcmp(e380, "0"))) opt380 = ",NOCONSOLE";
      }
      if(SubSystem == IMAGE_SUBSYSTEM_WINDOWS_CUI && !*opt380)
        lpszExecutable = szPECmdLoader;
      else
        lpszExecutable = szPEGUILoader;

      // 2002-04-24 PH
      // set the ODIN32.DEBUG_CHILD environment variable to start new PE processes
      // under a new instance of the (IPMD) debugger.
      const char *pszDebugChildArg = "";
#ifdef DEBUG
      char          szDebugChild[512];
      const char   *pszChildDebugger = getenv("ODIN32.DEBUG_CHILD");
      if (pszChildDebugger)
      {
        /*
         * Change the executable to the debugger (icsdebug.exe) and
         * move the previous executable onto the commandline.
         */
        szDebugChild[0] = ' ';
        strcpy(&szDebugChild[1], lpszExecutable);
        iNewCommandLineLength += strlen(&szDebugChild[0]);

        pszDebugChildArg = &szDebugChild[0];
        lpszExecutable = pszChildDebugger;
      }
#endif

        //SvL: Allright. Before we call O32_CreateProcess, we must take care of
        //     lpCurrentDirectory ourselves. (Open32 ignores it!)
        //290: OS/2 rejects a current directory with a trailing backslash (error 3,
        //     path not found) - all CreateProcess calls with such a dir failed in x51
        char szCwd290[CCHMAXPATH + 4];
        if(lpCurrentDirectory && strlen(lpCurrentDirectory) < CCHMAXPATH) {
            int l290 = strlen(lpCurrentDirectory);
            strcpy(szCwd290, lpCurrentDirectory);
            if(l290 > 3 && (szCwd290[l290-1] == '\\' || szCwd290[l290-1] == '/')) szCwd290[l290-1] = 0;
            lpCurrentDirectory = szCwd290;
        }
        if(lpCurrentDirectory) {
            char *newcmdline;

            newcmdline = (char *)malloc(strlen(lpCurrentDirectory) + iNewCommandLineLength + 64);
            sprintf(newcmdline, "%s /OPT:[CURDIR=%s%s] %s %s", pszDebugChildArg, lpCurrentDirectory, opt380, szAppArg, lpCommandLine);
            free(cmdline);
            cmdline = newcmdline;
        }
        else {
            char *newcmdline;

            newcmdline = (char *)malloc(iNewCommandLineLength + 32);
            if(*opt380)
                sprintf(newcmdline, "%s /OPT:[NOCONSOLE] %s %s", pszDebugChildArg, szAppArg, lpCommandLine);
            else
                sprintf(newcmdline, "%s %s %s", pszDebugChildArg, szAppArg, lpCommandLine);
            free(cmdline);
            cmdline = newcmdline;
        }

        dprintf(("KERNEL32: CreateProcess starting [%s],[%s]",
                 lpszExecutable,
                 cmdline));

        OdinTrace("CP289-dir", lpCurrentDirectory ? lpCurrentDirectory : "(null)", (DWORD)lpEnvironment, (DWORD)lpStartupInfo);
        OdinTrace("CP289-ldr", lpszExecutable, (DWORD)SubSystem, (DWORD)bInheritHandles);
        OdinTrace("CP289-line", cmdline, (DWORD)dwCreationFlags, *opt380 ? 0x380 : 0);
        OdinXprocInherit534(cmdline, TRUE);     /* patch 534 */
        rc = O32_CreateProcessA(lpszExecutable, (LPCSTR)cmdline,lpProcessAttributes,
                                lpThreadAttributes, bInheritHandles, dwCreationFlags,
                                lpEnvironment, lpCurrentDirectory, lpStartupInfo,
                                lpProcessInfo);
        OdinXprocInherit534(cmdline, FALSE);
        OdinTrace("CP289-rc", cmdline, (DWORD)rc, rc ? 0 : GetLastError());
    }
    else
    if(fNEExe) {//16 bits windows app
        char *newcmdline;

        newcmdline = (char *)malloc(strlen(szAppName) + strlen(cmdline) + strlen(szPEGUILoader) + strlen(lpCommandLine) + 32);

        sprintf(newcmdline, " /PELDR=[%s] %s", szPEGUILoader, szAppName, lpCommandLine);
        free(cmdline);
        cmdline = newcmdline;
        //Force Open32 to use DosStartSession (DosExecPgm won't do)
        dwCreationFlags |= CREATE_NEW_PROCESS_GROUP;

        dprintf(("KERNEL32: CreateProcess starting [%s],[%s]",
                 szNELoader,
                 cmdline));
        rc = O32_CreateProcessA(szNELoader, (LPCSTR)cmdline, lpProcessAttributes,
                                lpThreadAttributes, bInheritHandles, dwCreationFlags,
                                lpEnvironment, lpCurrentDirectory, lpStartupInfo,
                                lpProcessInfo);
    }
    else {//os/2 app??
        rc = O32_CreateProcessA(szAppName, (LPCSTR)lpCommandLine, lpProcessAttributes,
                                lpThreadAttributes, bInheritHandles, dwCreationFlags,
                                lpEnvironment, lpCurrentDirectory, lpStartupInfo,
                                lpProcessInfo);
    }
    if(!lpEnvironment) {
        // Restore old ENDLIBPATH variable
        // TODO:
    }

    if(rc == TRUE)
    {
      if (dwCreationFlags & DEBUG_PROCESS && pThreadDB != NULL)
      {
        if(pThreadDB->o.odin.pidDebuggee != 0)
        {
          // TODO: handle this
          dprintf(("KERNEL32: CreateProcess ERROR: This thread is already a debugger\n"));
        }
        else
        {
          pThreadDB->o.odin.pidDebuggee = lpProcessInfo->dwProcessId;
          OSLibStartDebugger((ULONG*)&pThreadDB->o.odin.pidDebuggee);
        }
      }
      else
        pThreadDB->o.odin.pidDebuggee = 0;
    }
    if(lpProcessInfo)
    {
        lpProcessInfo->dwThreadId = MAKE_THREADID(lpProcessInfo->dwProcessId, lpProcessInfo->dwThreadId);
        dprintf(("KERNEL32:  CreateProcess returned %d hPro:%x hThr:%x pid:%x tid:%x\n",
                 rc, lpProcessInfo->hProcess, lpProcessInfo->hThread,
                 lpProcessInfo->dwProcessId,lpProcessInfo->dwThreadId));
    }
    else
      dprintf(("KERNEL32:  CreateProcess returned %d\n", rc));

finished:

    if(fInheritEnvSet)
        SetEnvironmentVariableA("ODIN_INHERIT", NULL);
    if(rc && lpProcessInfo)     /* patch 530 */
    {
        OdinNoteChildProcess(lpProcessInfo->hProcess, lpProcessInfo->dwProcessId);
        if(dwCreationFlags & DETACHED_PROCESS)  /* patch 637, process.cpp */
            OdinNoteDetached637(lpProcessInfo->hProcess);
    }
    if(rc && lpProcessInfo)     /* patch 531 */
        /* patch 533: lpCommandLine may point into a freed buffer here */
        OdinXprocLaunch531(cmdline, bInheritHandles, lpProcessInfo->dwProcessId);

    OdinTrace("CP222-Result", lpCommandLine ? lpCommandLine : "(null)", (DWORD)rc, rc ? 0 : GetLastError());
    if(rc && lpProcessInfo)
        OdinTrace("CP282-pid", lpCommandLine ? lpCommandLine : "(null)", lpProcessInfo->dwProcessId, (DWORD)lpProcessInfo->hProcess);

    if(oldlibpath) {
        OSLibSetBeginLibpathA(oldlibpath);
        free(oldlibpath);
    }
    if(cmdline) free(cmdline);
    if(newenv)  free(newenv);
    return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API CreateProcessW(LPCWSTR lpApplicationName, LPWSTR lpCommandLine,
                             PSECURITY_ATTRIBUTES lpProcessAttributes,
                             PSECURITY_ATTRIBUTES lpThreadAttributes,
                             BOOL bInheritHandles, DWORD dwCreationFlags,
                             LPVOID lpEnvironment,
                             LPCWSTR lpCurrentDirectory, LPSTARTUPINFOW lpStartupInfo,
                             LPPROCESS_INFORMATION lpProcessInfo)
{
 BOOL rc;
 char *astring1 = 0, *astring2 = 0, *astring3 = 0;

    dprintf(("KERNEL32: CreateProcessW"));
    OdinTraceW("CPROC", lpCommandLine, 0, 0);
    if(lpApplicationName)
        astring1 = UnicodeToAsciiString((LPWSTR)lpApplicationName);
    if(lpCommandLine)
        astring2 = UnicodeToAsciiString(lpCommandLine);
    if(lpCurrentDirectory)
        astring3 = UnicodeToAsciiString((LPWSTR)lpCurrentDirectory);
    if(lpEnvironment) {
        // use a special flag instead of converting the environment here
        dwCreationFlags |= CREATE_UNICODE_ENVIRONMENT;
    }
    rc = CreateProcessA(astring1, astring2, lpProcessAttributes, lpThreadAttributes,
                        bInheritHandles, dwCreationFlags, lpEnvironment,
                        astring3, (LPSTARTUPINFOA)lpStartupInfo,
                        lpProcessInfo);
    OdinTrace("CPROC-rc", astring2, rc, GetLastError());
    if(astring3)    FreeAsciiString(astring3);
    if(astring2)    FreeAsciiString(astring2);
    if(astring1)    FreeAsciiString(astring1);
    return(rc);
}
//******************************************************************************
//******************************************************************************
HINSTANCE WIN32API WinExec(LPCSTR lpCmdLine, UINT nCmdShow)
{
 STARTUPINFOA        startinfo = {0};
 PROCESS_INFORMATION procinfo;
 DWORD               rc;
 HINSTANCE           hInstance;

    if(getenv("ODIN_WORD95_TRACE") && getenv("ODIN_WORD95_TRACE")[0] == '1')
        OdinTrace("W95-WinExec", lpCmdLine ? lpCmdLine : "(null)", (DWORD)nCmdShow, 0);
    dprintf(("KERNEL32: WinExec lpCmdLine='%s' nCmdShow=%d\n", lpCmdLine));
    startinfo.cb = sizeof(startinfo);
    startinfo.dwFlags = STARTF_USESHOWWINDOW;
    startinfo.wShowWindow = nCmdShow;
    if(CreateProcessA(NULL, (LPSTR)lpCmdLine, NULL, NULL, FALSE, 0, NULL, NULL,
                      &startinfo, &procinfo) == FALSE)
    {
        hInstance = (HINSTANCE)GetLastError();
        if(hInstance >= 32) {
            hInstance = 11;
        }
        dprintf(("KERNEL32: WinExec failed with rc %d", hInstance));
        return hInstance;
    }
    //block until the launched app waits for input (or a timeout of 15 seconds)
    //TODO: Shouldn't call Open32, but the api in user32..
    if(fVersionWarp3) {
        Sleep(1000); //WaitForInputIdle not available in Warp 3
    }
    else {
        dprintf(("Calling WaitForInputIdle %x %d", procinfo.hProcess, 15000));
        rc = WaitForInputIdle(procinfo.hProcess, 15000);
#ifdef DEBUG
        if(rc != 0) {
            dprintf(("WinExec: WaitForInputIdle %x returned %x", procinfo.hProcess, rc));
        }
        else dprintf(("WinExec: WaitForInputIdle successfull"));
#endif
    }
    CloseHandle(procinfo.hThread);
    CloseHandle(procinfo.hProcess);
    return 33;
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API WaitForInputIdle(HANDLE hProcess, DWORD dwTimeOut)
{
  dprintf(("USER32: WaitForInputIdle %x %d\n", hProcess, dwTimeOut));

  if(fVersionWarp3) {
        Sleep(1000);
        return 0;
  }
  else  return O32_WaitForInputIdle(hProcess, dwTimeOut);
}
/**********************************************************************
 * LoadModule    (KERNEL32.499)
 *
 * Wine: 20000909
 *
 * Copyright 1995 Alexandre Julliard
 */
HINSTANCE WINAPI LoadModule( LPCSTR name, LPVOID paramBlock )
{
    LOADPARAMS *params = (LOADPARAMS *)paramBlock;
    PROCESS_INFORMATION info;
    STARTUPINFOA startup;
    HINSTANCE hInstance;
    LPSTR cmdline, p;
    char filename[MAX_PATH];
    BYTE len;

    dprintf(("LoadModule %s %x", name, paramBlock));

    if (!name) return ERROR_FILE_NOT_FOUND;

    if (!SearchPathA( NULL, name, ".exe", sizeof(filename), filename, NULL ) &&
        !SearchPathA( NULL, name, NULL, sizeof(filename), filename, NULL ))
        return GetLastError();

    len = (BYTE)params->lpCmdLine[0];
    if (!(cmdline = (LPSTR)HeapAlloc( GetProcessHeap(), 0, strlen(filename) + len + 2 )))
        return ERROR_NOT_ENOUGH_MEMORY;

    strcpy( cmdline, filename );
    p = cmdline + strlen(cmdline);
    *p++ = ' ';
    memcpy( p, params->lpCmdLine + 1, len );
    p[len] = 0;

    memset( &startup, 0, sizeof(startup) );
    startup.cb = sizeof(startup);
    if (params->lpCmdShow)
    {
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = params->lpCmdShow[1];
    }

    if (CreateProcessA( filename, cmdline, NULL, NULL, FALSE, 0,
                        params->lpEnvAddress, NULL, &startup, &info ))
    {
        /* Give 15 seconds to the app to come up */
        if ( WaitForInputIdle ( info.hProcess, 15000 ) ==  0xFFFFFFFF )
            dprintf(("ERROR: WaitForInputIdle failed: Error %ld\n", GetLastError() ));
        hInstance = 33;
        /* Close off the handles */
        CloseHandle( info.hThread );
        CloseHandle( info.hProcess );
    }
    else if ((hInstance = GetLastError()) >= 32)
    {
        dprintf(("ERROR: Strange error set by CreateProcess: %d\n", hInstance ));
        hInstance = 11;
    }

    HeapFree( GetProcessHeap(), 0, cmdline );
    return hInstance;
}
//******************************************************************************
//******************************************************************************
/* Office 95 direct DllRegisterServer diagnostics.  The installer resolves
 * exports directly, so tracing the regsvr32 utility cannot observe them.
 * Preserve every HRESULT and the Win32 calling convention.  Only enabled
 * in the isolated ODIN_COMPAT_WINDIR process.
 */
typedef HRESULT (WIN32API *O95REGPROC)(void);
static O95REGPROC o95RegOriginal[8] = {0};
static HMODULE o95RegModules[8] = {0};
static HRESULT o95RegDispatch(unsigned idx)
{
    HRESULT hr;
    OdinTrace("O95-DllRegEnter", "DllRegisterServer", (DWORD)o95RegModules[idx], (DWORD)idx);
    hr = o95RegOriginal[idx]();
    OdinTrace("O95-DllRegHRESULT", "DllRegisterServer", (DWORD)o95RegModules[idx], (DWORD)hr);
    return hr;
}
#define O95_REG_WRAPPER(n) static HRESULT WIN32API o95RegWrapper##n(void) { return o95RegDispatch(n); }
O95_REG_WRAPPER(0)
O95_REG_WRAPPER(1)
O95_REG_WRAPPER(2)
O95_REG_WRAPPER(3)
O95_REG_WRAPPER(4)
O95_REG_WRAPPER(5)
O95_REG_WRAPPER(6)
O95_REG_WRAPPER(7)
#undef O95_REG_WRAPPER
static FARPROC o95RegWrappers[8] = {
    (FARPROC)o95RegWrapper0, (FARPROC)o95RegWrapper1,
    (FARPROC)o95RegWrapper2, (FARPROC)o95RegWrapper3,
    (FARPROC)o95RegWrapper4, (FARPROC)o95RegWrapper5,
    (FARPROC)o95RegWrapper6, (FARPROC)o95RegWrapper7
};
static FARPROC o95RegMaybeWrap(HMODULE mod, LPCSTR name, FARPROC proc)
{
    unsigned i;
    const char *windir = getenv("ODIN_COMPAT_WINDIR");
    if (!windir || !*windir || !name || (DWORD)name <= 0xFFFF ||
        strcmp(name, "DllRegisterServer") || !proc)
        return proc;
    for (i = 0; i < 8; ++i) {
        if (o95RegModules[i] == mod && o95RegOriginal[i] == (O95REGPROC)proc)
            return o95RegWrappers[i];
    }
    for (i = 0; i < 8; ++i) {
        if (!o95RegOriginal[i]) {
            o95RegOriginal[i] = (O95REGPROC)proc;
            o95RegModules[i] = mod;
            OdinTrace("O95-DllRegWrapped", "DllRegisterServer", (DWORD)mod, (DWORD)i);
            return o95RegWrappers[i];
        }
    }
    OdinTrace("O95-DllRegSlotsFull", "DllRegisterServer", (DWORD)mod, (DWORD)proc);
    return proc;
}

/* Diagnostics for ODBC driver setup (patch 303).  MSI's InstallODBC reports
 * error 1919 when a driver's ConfigDSN returns FALSE.  With ODIN_ODBCTRACE=1
 * the ConfigDSN/ConfigDSNW exports are wrapped so that the request, driver
 * name, attribute list and result are traced.  Behaviour is unchanged.
 */
typedef BOOL (WIN32API *ODBCCFGPROC)(HWND, WORD, LPCVOID, LPCVOID);
static ODBCCFGPROC odbcCfgOrig[8] = {0};
static HMODULE     odbcCfgMod[8]  = {0};
static int         odbcCfgWide[8] = {0};
static void odbcCfgDump(char *out, int max, LPCVOID p, int wide, int multi)
{
    int n = 0;
    if(!p) { strcpy(out, "(null)"); return; }
    for(;;) {
        unsigned c = wide ? ((const unsigned short *)p)[n] : ((const unsigned char *)p)[n];
        unsigned c2 = 1;
        if(n >= max - 2) break;
        if(c == 0) {
            if(!multi) break;
            c2 = wide ? ((const unsigned short *)p)[n+1] : ((const unsigned char *)p)[n+1];
            if(c2 == 0) break;
            out[n++] = '|';
            continue;
        }
        out[n++] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    out[n] = 0;
}
static BOOL odbcCfgDispatch(unsigned idx, HWND h, WORD req, LPCVOID drv, LPCVOID attr)
{
    char buf[420], d[100], a[260];
    BOOL rc;
    odbcCfgDump(d, sizeof(d), drv, odbcCfgWide[idx], 0);
    odbcCfgDump(a, sizeof(a), attr, odbcCfgWide[idx], 1);
    sprintf(buf, "req=%u hwnd=%08lX drv=[%s] attr=[%s]", (unsigned)req, (unsigned long)h, d, a);
    OdinTrace("ODBC303-call", buf, (DWORD)odbcCfgMod[idx], (DWORD)odbcCfgWide[idx]);
    rc = odbcCfgOrig[idx](h, req, drv, attr);
    OdinTrace("ODBC303-ret", d, (DWORD)rc, GetLastError());
    return rc;
}
#define ODBC_CFG_WRAPPER(n) static BOOL WIN32API odbcCfgWrapper##n(HWND h, WORD r, LPCVOID d, LPCVOID a) { return odbcCfgDispatch(n, h, r, d, a); }
ODBC_CFG_WRAPPER(0)
ODBC_CFG_WRAPPER(1)
ODBC_CFG_WRAPPER(2)
ODBC_CFG_WRAPPER(3)
ODBC_CFG_WRAPPER(4)
ODBC_CFG_WRAPPER(5)
ODBC_CFG_WRAPPER(6)
ODBC_CFG_WRAPPER(7)
#undef ODBC_CFG_WRAPPER
static FARPROC odbcCfgWrappers[8] = {
    (FARPROC)odbcCfgWrapper0, (FARPROC)odbcCfgWrapper1,
    (FARPROC)odbcCfgWrapper2, (FARPROC)odbcCfgWrapper3,
    (FARPROC)odbcCfgWrapper4, (FARPROC)odbcCfgWrapper5,
    (FARPROC)odbcCfgWrapper6, (FARPROC)odbcCfgWrapper7
};
static FARPROC odbcCfgMaybeWrap(HMODULE mod, LPCSTR name, FARPROC proc)
{
    unsigned i;
    int wide;
    const char *e;
    if(!proc || !name || (DWORD)name <= 0xFFFF || strncmp(name, "ConfigDSN", 9))
        return proc;
    if(!strcmp(name, "ConfigDSN")) wide = 0;
    else if(!strcmp(name, "ConfigDSNW")) wide = 1;
    else return proc;
    e = getenv("ODIN_ODBCTRACE");
    if(!e || *e != '1') return proc;
    for(i = 0; i < 8; ++i)
        if(odbcCfgMod[i] == mod && odbcCfgOrig[i] == (ODBCCFGPROC)proc && odbcCfgWide[i] == wide)
            return odbcCfgWrappers[i];
    for(i = 0; i < 8; ++i) {
        if(!odbcCfgOrig[i]) {
            odbcCfgOrig[i] = (ODBCCFGPROC)proc;
            odbcCfgMod[i] = mod;
            odbcCfgWide[i] = wide;
            OdinTrace("ODBC303-wrapped", name, (DWORD)mod, i);
            return odbcCfgWrappers[i];
        }
    }
    return proc;
}

/******************************************************************************
 * GetProcAddress cache for lookups by name.
 * Supermium's P_*.DLL wrappers look up FlsGetValue/WerpInitiateRemoteRecovery
 * for almost every call (35000 times per run); every lookup in an LX dll is a
 * DosQueryProcAddr kernel call.  Hits and misses are cached; the entries of a
 * module are dropped when it is really unloaded, all of them when an export
 * changes (ODIN_SetProcAddress).
 ******************************************************************************/
#define PROCCACHE_SIZE   512
#define PROCCACHE_NAME   48
typedef struct {
    HMODULE hMod;
    ULONG   hash;
    FARPROC proc;
    char    name[PROCCACHE_NAME];
} PROCCACHEENTRY;
static PROCCACHEENTRY procCache[PROCCACHE_SIZE];
static VMutex         procCacheMutex;

static ULONG procCacheHash(HMODULE hMod, LPCSTR name)
{
    ULONG h = (ULONG)hMod * 2654435761UL;
    while(*name) h = (h ^ (UCHAR)*name++) * 16777619UL;
    return h;
}

static BOOL procCacheLookup(HMODULE hMod, LPCSTR name, ULONG hash, FARPROC *pproc)
{
    BOOL found = FALSE;
    PROCCACHEENTRY *e = &procCache[hash % PROCCACHE_SIZE];

    procCacheMutex.enter();
    if(e->hMod == hMod && e->hash == hash && !strcmp(e->name, name)) {
        *pproc = e->proc;
        found  = TRUE;
    }
    procCacheMutex.leave();
    return found;
}

static void procCacheStore(HMODULE hMod, LPCSTR name, ULONG hash, FARPROC proc)
{
    PROCCACHEENTRY *e = &procCache[hash % PROCCACHE_SIZE];

    if(strlen(name) >= PROCCACHE_NAME) return;
    procCacheMutex.enter();
    e->hMod = hMod;
    e->hash = hash;
    e->proc = proc;
    strcpy(e->name, name);
    procCacheMutex.leave();
}

static void procCacheClear(void)
{
    procCacheMutex.enter();
    memset(procCache, 0, sizeof(procCache));
    procCacheMutex.leave();
}

static void procCacheClearModule(HMODULE hMod)
{
    procCacheMutex.enter();
    for(int i = 0; i < PROCCACHE_SIZE; i++)
        if(procCache[i].hMod == hMod) procCache[i].hMod = 0;
    procCacheMutex.leave();
}

static FARPROC odinGetProcAddressInner(HMODULE hModule, LPCSTR lpszProc, BOOL trace);
/* 437: the bootstrap makes thousands of unique queries. Keep normal resolver
 * semantics and profile a small sample. Do not write a log line for every
 * normal resolution; full original tracing can be restored by ODIN_PROC437=0.
 * Separate trace-selected timings from non-traced timings. */
static volatile ULONG proc437Enabled=1;
/* attempts, found, notFound, traceSelected, plainSamples, plainMs, plainMax,
 * traceSamples, traceMs, traceMax */
static volatile ULONG proc437Stats[10];
extern "C" void OdinProc437Configure(ULONG enabled)
{
    proc437Enabled=enabled ? 1 : 0;
}
extern "C" ULONG OdinProc437Stats(ULONG *out)
{
    for(int i=0;i<10;++i) out[i]=proc437Stats[i];
    return proc437Enabled;
}
static FARPROC odinGetProcAddress(HMODULE hModule, LPCSTR lpszProc)
{
    volatile ULONG *v=proc437Stats;
    ULONG count=__sync_add_and_fetch(v,1);
    BOOL trace=(!proc437Enabled || count<=32 || (count&127)==0);
    /* Include examples selected for the old verbose trace, but most samples
     * deliberately fall on a different residue to measure lookup itself. */
    BOOL sample=(count<=16 || (count&31)==1 || (count&511)==0);
    DWORD start=sample?GetTickCount():0;
    FARPROC result=odinGetProcAddressInner(hModule,lpszProc,trace);
    DWORD err=GetLastError();
    if(result) __sync_fetch_and_add(v+1,1);
    else __sync_fetch_and_add(v+2,1);
    if(trace) __sync_fetch_and_add(v+3,1);
    if(sample) {
        DWORD ms=GetTickCount()-start;
        int bucket=trace?7:4;
        __sync_fetch_and_add(v+bucket,1);
        __sync_fetch_and_add(v+bucket+1,ms);
        loader436Max(v+bucket+2,ms);
    }
    SetLastError(err);
    return result;
}

/* patch 305: ODBCCP32 DSN helpers called by the Jet driver (ODIN_ODBCTRACE=1).
 * Logs the wide DSN/driver strings char by char (non-ASCII as \xHHHH). */
typedef BOOL (WIN32API *ODBCW2PROC)(LPCWSTR, LPCWSTR);
typedef BOOL (WIN32API *ODBCW1PROC)(LPCWSTR);
static FARPROC odbcW_write = 0, odbcW_remove = 0, odbcW_valid = 0;
static void odbcWDump(char *out, int max, LPCWSTR p)
{
    int n = 0, i;
    if(!p) { strcpy(out, "(null)"); return; }
    if(IsBadReadPtr(p, 2)) { strcpy(out, "(bad)"); return; }
    for(i = 0; p[i] && i < 80 && n < max - 8; i++) {
        if(p[i] >= 32 && p[i] < 127 && p[i] != '\\') out[n++] = (char)p[i];
        else n += sprintf(out + n, "\\x%04X", (unsigned)p[i]);
    }
    sprintf(out + n, "|len=%d", i);
}
static BOOL WIN32API odbcWWrite305(LPCWSTR dsn, LPCWSTR drv)
{
    char b[400], a[180], d[180]; BOOL rc;
    odbcWDump(a, sizeof(a), dsn); odbcWDump(d, sizeof(d), drv);
    sprintf(b, "dsn=[%s] drv=[%s]", a, d);
    OdinTrace("ODBC305-WriteDSNW", b, (DWORD)dsn, (DWORD)drv);
    rc = ((ODBCW2PROC)odbcW_write)(dsn, drv);
    OdinTrace("ODBC305-WriteDSNW-ret", "-", (DWORD)rc, GetLastError());
    return rc;
}
static BOOL WIN32API odbcWRemove305(LPCWSTR dsn)
{
    char b[220], a[180]; BOOL rc;
    odbcWDump(a, sizeof(a), dsn);
    sprintf(b, "dsn=[%s]", a);
    OdinTrace("ODBC305-RemoveDSNW", b, (DWORD)dsn, 0);
    rc = ((ODBCW1PROC)odbcW_remove)(dsn);
    OdinTrace("ODBC305-RemoveDSNW-ret", "-", (DWORD)rc, GetLastError());
    return rc;
}
static BOOL WIN32API odbcWValid305(LPCWSTR dsn)
{
    char b[220], a[180]; BOOL rc;
    odbcWDump(a, sizeof(a), dsn);
    sprintf(b, "dsn=[%s]", a);
    rc = ((ODBCW1PROC)odbcW_valid)(dsn);
    OdinTrace("ODBC305-ValidDSNW", b, (DWORD)dsn, (DWORD)rc);
    return rc;
}
static FARPROC odbcWMaybeWrap(LPCSTR name, FARPROC proc)
{
    const char *e;
    if(!proc || !name || (DWORD)name <= 0xFFFF || strncmp(name, "SQL", 3)) return proc;
    e = getenv("ODIN_ODBCTRACE");
    if(!e || *e != '1') return proc;
    if(!strcmp(name, "SQLWriteDSNToIniW"))    { odbcW_write = proc;  return (FARPROC)odbcWWrite305; }
    if(!strcmp(name, "SQLRemoveDSNFromIniW")) { odbcW_remove = proc; return (FARPROC)odbcWRemove305; }
    if(!strcmp(name, "SQLValidDSNW"))         { odbcW_valid = proc;  return (FARPROC)odbcWValid305; }
    return proc;
}
static FARPROC GetProcAddress_impl(HMODULE hModule, LPCSTR lpszProc);
static int odbcTraceOn(void)
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_ODBCTRACE"); on = (e && *e == '1') ? 1 : 0; }
    return on;
}
FARPROC WIN32API GetProcAddress(HMODULE hModule, LPCSTR lpszProc)
{
    FARPROC proc = GetProcAddress_impl(hModule, lpszProc);
    if(odbcTraceOn()) {
        proc = odbcWMaybeWrap(lpszProc, proc);
        DWORD err = GetLastError();
        if((ULONG)lpszProc <= 0xFFFF) OdinTrace("GP304-ord", "(ordinal)", (DWORD)hModule, (DWORD)lpszProc);
        else OdinTrace(proc ? "GP304-hit" : "GP304-miss", lpszProc, (DWORD)hModule, (DWORD)proc);
        SetLastError(err);
    }
    return proc;
}
static FARPROC GetProcAddress_impl(HMODULE hModule, LPCSTR lpszProc)
{
    FARPROC proc;
    ULONG   hash;

    if((ULONG)lpszProc <= 0xFFFF || !*lpszProc || hModule == 0 || hModule == (HMODULE)-1)
        return odinGetProcAddress(hModule, lpszProc);

    hash = procCacheHash(hModule, lpszProc);
    if(procCacheLookup(hModule, lpszProc, hash, &proc)) {
        SetLastError(proc ? ERROR_SUCCESS : ERROR_PROC_NOT_FOUND);
        return proc;
    }
    proc = odinGetProcAddress(hModule, lpszProc);
    DWORD err = GetLastError();
    if(proc || err == ERROR_PROC_NOT_FOUND)
        procCacheStore(hModule, lpszProc, hash, proc);
    SetLastError(err);
    return proc;
}

static FARPROC odinGetProcAddressInner(HMODULE hModule, LPCSTR lpszProc, BOOL trace)
{
 Win32ImageBase *winmod;
 FARPROC   proc = 0;
 ULONG     ulAPIOrdinal;

  if(hModule == 0 || hModule == -1 || (WinExe && hModule == WinExe->getInstanceHandle())) {
        winmod = WinExe;
  }
  else  winmod = (Win32ImageBase *)Win32DllBase::findModule((HINSTANCE)hModule);

  if(winmod) {
        ulAPIOrdinal = (ULONG)lpszProc;
        if (ulAPIOrdinal <= 0x0000FFFF) {
                proc = (FARPROC)winmod->getApi((int)ulAPIOrdinal);
        }
        else
        if (lpszProc && *lpszProc) {
                proc = (FARPROC)winmod->getApi((char *)lpszProc);
        }
        if(proc == 0) {
#ifdef DEBUG
                if(ulAPIOrdinal <= 0x0000FFFF) {
                        dprintf(("GetProcAddress %x %x not found!", hModule, ulAPIOrdinal));
                }
                else    dprintf(("GetProcAddress %x %s not found!", hModule, lpszProc));
#endif
                if(trace) OdinTrace("GetProcAddress-MISS", (ulAPIOrdinal <= 0xFFFF) ? "(ordinal)" : (const char *)lpszProc, (DWORD)hModule, ulAPIOrdinal);
                SetLastError(ERROR_PROC_NOT_FOUND);
                return 0;
        }
        if(trace) OdinTrace("GetProcAddress-HIT", (ulAPIOrdinal <= 0xFFFF) ? "(ordinal)" : (const char *)lpszProc, (DWORD)hModule, (DWORD)proc);
        if(HIWORD(lpszProc))
                dprintf(("KERNEL32:  GetProcAddress %s from %X returned %X\n", lpszProc, hModule, proc));
        else    dprintf(("KERNEL32:  GetProcAddress %x from %X returned %X\n", lpszProc, hModule, proc));

        proc = odbcCfgMaybeWrap(hModule, lpszProc, o95RegMaybeWrap(hModule, lpszProc, proc));
        SetLastError(ERROR_SUCCESS);
        return proc;
  }
  proc = (FARPROC)OSLibDosGetProcAddress(hModule, lpszProc);
  if(trace && proc == 0) OdinTrace("GetProcAddress-MISS-OS2", ((DWORD)lpszProc <= 0xFFFF) ? "(ordinal)" : (const char *)lpszProc, (DWORD)hModule, (DWORD)lpszProc);
  if(HIWORD(lpszProc))
        dprintf(("KERNEL32:  GetProcAddress %s from %X returned %X\n", lpszProc, hModule, proc));
  else  dprintf(("KERNEL32:  GetProcAddress %x from %X returned %X\n", lpszProc, hModule, proc));
  proc = odbcCfgMaybeWrap(hModule, lpszProc, o95RegMaybeWrap(hModule, lpszProc, proc));
  SetLastError(ERROR_SUCCESS);
  return(proc);
}
//******************************************************************************
// ODIN_SetProcAddress: Override a dll export
//
// Parameters:
//      HMODULE hModule		Module handle
//      LPCSTR  lpszProc	Export name or ordinal
//      FARPROC pfnNewProc	New export function address
//
// Returns: Success -> old address of export
//          Failure -> -1
//
//******************************************************************************
static void procCacheClear(void);
FARPROC WIN32API ODIN_SetProcAddress(HMODULE hModule, LPCSTR lpszProc,
                                     FARPROC pfnNewProc)
{
 procCacheClear();
 Win32ImageBase *winmod;
 FARPROC   proc;
 ULONG     ulAPIOrdinal;

  if(hModule == 0 || hModule == -1 || (WinExe && hModule == WinExe->getInstanceHandle())) {
        winmod = WinExe;
  }
  else  winmod = (Win32ImageBase *)Win32DllBase::findModule((HINSTANCE)hModule);

  if(winmod) {
        ulAPIOrdinal = (ULONG)lpszProc;
        if (ulAPIOrdinal <= 0x0000FFFF) {
                proc = (FARPROC)winmod->setApi((int)ulAPIOrdinal, (ULONG)pfnNewProc);
        }
        else    proc = (FARPROC)winmod->setApi((char *)lpszProc, (ULONG)pfnNewProc);
        if(proc == 0) {
#ifdef DEBUG
                if(ulAPIOrdinal <= 0x0000FFFF) {
                        dprintf(("ODIN_SetProcAddress %x %x not found!", hModule, ulAPIOrdinal));
                }
                else    dprintf(("ODIN_SetProcAddress %x %s not found!", hModule, lpszProc));
#endif
                SetLastError(ERROR_PROC_NOT_FOUND);
                return (FARPROC)-1;
        }
        OdinTrace("GetProcAddress-HIT", (ulAPIOrdinal <= 0xFFFF) ? "(ordinal)" : (const char *)lpszProc, (DWORD)hModule, (DWORD)proc);
        if(HIWORD(lpszProc))
                dprintf(("KERNEL32:  ODIN_SetProcAddress %s from %X returned %X\n", lpszProc, hModule, proc));
        else    dprintf(("KERNEL32:  ODIN_SetProcAddress %x from %X returned %X\n", lpszProc, hModule, proc));

        SetLastError(ERROR_SUCCESS);
        return proc;
  }
  SetLastError(ERROR_INVALID_HANDLE);
  return (FARPROC)-1;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetProcModuleFileNameA(ULONG lpvAddress, LPSTR lpszFileName, UINT cchFileNameMax)
{
    LPSTR lpszModuleName;
    Win32ImageBase *image = NULL;
    int len;

    dprintf(("GetProcModuleFileNameA %x %x %d", lpvAddress, lpszFileName, cchFileNameMax));

    if(WinExe && WinExe->insideModule(lpvAddress) && WinExe->insideModuleCode(lpvAddress)) {
        image = WinExe;
    }
    else {
        Win32DllBase *dll = Win32DllBase::findModuleByAddr(lpvAddress);
        if(dll && dll->insideModuleCode(lpvAddress)) {
            image = dll;
        }
    }
    if(image == NULL) {
        dprintf(("GetProcModuleFileNameA: address not found!!"));
        return 0;
    }
    len = strlen(image->getFullPath());
    if(len < cchFileNameMax) {
        strcpy(lpszFileName, image->getFullPath());
        return len+1; //??
    }
    else {
        dprintf(("GetProcModuleFileNameA: destination string too small!!"));
        return 0;
    }
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DisableThreadLibraryCalls(HMODULE hModule)
{
  Win32DllBase *winmod;
  FARPROC   proc;
  ULONG     ulAPIOrdinal;

  winmod = Win32DllBase::findModule((HINSTANCE)hModule);
  if(winmod)
  {
    // don't call ATTACH/DETACH thread functions in DLL
    winmod->disableThreadLibraryCalls();
    return TRUE;
  }
  else
  {
    // raise error condition
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
}
//******************************************************************************
// Forwarder for PSAPI.DLL
//
// Returns the handles of all loaded modules
//
//******************************************************************************
BOOL WINAPI PSAPI_EnumProcessModules(HANDLE hProcess, HMODULE *lphModule,
                                     DWORD cb, LPDWORD lpcbNeeded)
{
  DWORD	count;
  DWORD	countMax;
  HMODULE     hModule;

  dprintf(("KERNEL32: EnumProcessModules %p, %ld, %p", lphModule, cb, lpcbNeeded));

  if ( lphModule == NULL )
        cb = 0;

  if ( lpcbNeeded != NULL )
       *lpcbNeeded = 0;

  count = 0;
  countMax = cb / sizeof(HMODULE);

  count = Win32DllBase::enumDlls(lphModule, countMax);

  if ( lpcbNeeded != NULL )
     *lpcbNeeded = sizeof(HMODULE) * count;

  return TRUE;
}
//******************************************************************************
// Forwarder for PSAPI.DLL
//
// Returns some information about the module identified by hModule
//
//******************************************************************************
BOOL WINAPI PSAPI_GetModuleInformation(HANDLE hProcess, HMODULE hModule,
                                       LPMODULEINFO lpmodinfo, DWORD cb)
{
    BOOL ret = FALSE;
    Win32DllBase *winmod = NULL;

    dprintf(("KERNEL32: GetModuleInformation hModule=%x", hModule));

    if (!lpmodinfo || cb < sizeof(MODULEINFO)) return FALSE;

    winmod = Win32DllBase::findModule((HINSTANCE)hModule);
    if (!winmod) {
        dprintf(("GetModuleInformation failed to find module"));
        return FALSE;
    }

    lpmodinfo->SizeOfImage = winmod->getImageSize();
    lpmodinfo->EntryPoint  = (LPVOID)winmod->getEntryPoint();
    lpmodinfo->lpBaseOfDll = (void*)hModule;

    return TRUE;
}
//******************************************************************************
//******************************************************************************
/**
 * Gets the startup info which was passed to CreateProcess when
 * this process was created.
 *
 * @param   lpStartupInfo   Where to put the startup info.
 *                          Please don't change the strings :)
 * @status  Partially Implemented.
 * @author  knut st. osmundsen <bird@anduin.net>
 * @remark  The three pointers of the structure is just fake.
 * @remark  Pretty much identical to current wine code.
 */
void WIN32API GetStartupInfoA(LPSTARTUPINFOA lpStartupInfo)
{
    dprintf2(("KERNEL32: GetStartupInfoA %x\n", lpStartupInfo));
    *lpStartupInfo = StartupInfo;
}


/**
 * Gets the startup info which was passed to CreateProcess when
 * this process was created.
 *
 * @param   lpStartupInfo   Where to put the startup info.
 *                          Please don't change the strings :)
 * @status  Partially Implemented.
 * @author  knut st. osmundsen <bird@anduin.net>
 * @remark  The three pointers of the structure is just fake.
 * @remark  Similar to wine code, but they use RtlCreateUnicodeStringFromAsciiz
 *          for creating the UNICODE strings and are doing so for each call.
 *          As I don't wanna call NTDLL code from kernel32 I take the easy path.
 */
void WIN32API GetStartupInfoW(LPSTARTUPINFOW lpStartupInfo)
{
    /*
     * Converted once, this information shouldn't change...
     */

    dprintf2(("KERNEL32: GetStartupInfoW %x\n", lpStartupInfo));

    //assumes the structs are identical but for the strings pointed to.
    memcpy(lpStartupInfo, &StartupInfo, sizeof(STARTUPINFOA));
    lpStartupInfo->cb = sizeof(STARTUPINFOW); /* this really should be the same size else we're in for trouble.. :) */

    /*
     * First time conversion only as this should be pretty static.
     * See remark!
     */
    static LPWSTR pwcReserved = NULL;
    static LPWSTR pwcDesktop = NULL;
    static LPWSTR pwcTitle = NULL;

    if (lpStartupInfo->lpReserved && pwcReserved)
        pwcReserved = AsciiToUnicodeString((LPCSTR)lpStartupInfo->lpReserved);
    lpStartupInfo->lpReserved = pwcReserved;

    if (lpStartupInfo->lpDesktop && pwcDesktop)
        pwcDesktop = AsciiToUnicodeString((LPCSTR)lpStartupInfo->lpDesktop);
    lpStartupInfo->lpDesktop = pwcDesktop;

    if (lpStartupInfo->lpTitle && pwcTitle)
        pwcTitle = AsciiToUnicodeString((LPCSTR)lpStartupInfo->lpTitle);
    lpStartupInfo->lpTitle = pwcTitle;
}

} // extern "C"

