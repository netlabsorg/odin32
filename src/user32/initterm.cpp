/* $Id: initterm.cpp,v 1.34 2003-01-21 11:22:08 sandervl Exp $
 *
 * USER32 DLL entry point
 *
 * Copyright 1998 Sander van Leeuwen
 * Copyright 1998 Peter Fitzsimmons
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */

#define  INCL_DOSMODULEMGR
#define  INCL_DOSPROCESS
#define  INCL_DOSFILEMGR
#define  INCL_DOSSEMAPHORES
#define  INCL_DOSMISC
#define  INCL_DOSERRORS
#define  INCL_WINSHELLDATA
#define  INCL_WINERRORS
#define  INCL_GPILCIDS
#include <os2wrap.h>    //Odin32 OS/2 api wrappers
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <odin.h>
#include <misc.h>       /*PLF Wed  98-03-18 23:18:29*/
#include <win32type.h>
#include <win32api.h>
#include <winconst.h>
#include <odinlx.h>
#include <spy.h>
#include <monitor.h>
#include <exitlist.h>
#include <initdll.h>
#include <stats.h>

#include "pmwindow.h"
#include "win32wdesktop.h"
#include "win32wndhandle.h"
#include "syscolor.h"
#include "initterm.h"
#include "auxthread.h"

#define DBG_LOCALLOG    DBG_initterm
#include "dbglocal.h"

extern "C" INT __cdecl wsnprintfA(LPSTR,UINT,LPCSTR,...);

// Win32 resource table (produced by wrc)
extern DWORD user32_PEResTab;

DWORD hInstanceUser32 = 0;

BOOL  fVersionWarp3 = FALSE;

#define FONTSDIRECTORY "Fonts"
#define REGPATH "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"

static ULONG font543[5] = {0};         // patch 543
static ULONG ms543() { ULONG ms = 0; DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms)); return ms; }

static void MigrateWindowsFonts()
{
  HKEY  hkFonts,hkOS2Fonts;
  char  buffer[512];
  UINT  len;

  if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REGPATH ,0, KEY_ALL_ACCESS, &hkFonts) == 0)
  {
      DWORD dwIndex, dwType;
      char subKeyName[255], dataArray[512];
      DWORD sizeOfSubKeyName = 254, sizeOfDataArray = 511;

      // loop over all values of the current key
      for (dwIndex=0;
           RegEnumValueA(hkFonts, dwIndex, subKeyName, &sizeOfSubKeyName, NULL, &dwType ,(LPBYTE)dataArray, &sizeOfDataArray) != ERROR_NO_MORE_ITEMS_W;
           ++dwIndex, sizeOfSubKeyName = 254, sizeOfDataArray = 511)
      {
         HDIR          hdirFindHandle = HDIR_CREATE;
         FILEFINDBUF3  FindBuffer     = {0};
         ULONG         ulResultBufLen = sizeof(FILEFINDBUF3);
         ULONG         ulFindCount    = 1, ret;
         APIRET        rc             = NO_ERROR;

         font543[0]++;
         GetWindowsDirectoryA( buffer, sizeof(buffer) );
         wsnprintfA( buffer, sizeof(buffer), "%s\\%s\\%s", buffer, FONTSDIRECTORY, dataArray );

         rc = DosFindFirst( buffer, &hdirFindHandle, FILE_NORMAL,&FindBuffer, ulResultBufLen, &ulFindCount, FIL_STANDARD);
         //Check that file actaully exist
         if ( rc == NO_ERROR  && !(FindBuffer.attrFile & FILE_DIRECTORY))
         {
            ULONG t = ms543();
            font543[1]++;
            //Check OS/2 INI profile for font entry
            len = PrfQueryProfileString(HINI_PROFILE, "PM_Fonts", dataArray,
                                        NULL, (PVOID)subKeyName, (LONG)sizeof(subKeyName));

            font543[2] += ms543() - t;
            //If it doesn't exist OR if it's outdated
            if(len == 0 || strcmp(subKeyName, buffer))
            {
              dprintf(("Migrating font %s to OS/2",dataArray));

              t = ms543();
              ret = GpiLoadFonts(0, buffer);
              font543[3]++;
              font543[4] += ms543() - t;
              if(ret == FALSE) {
                  dprintf(("GpiLoadFonts %s failed with %x", buffer, WinGetLastError(0)));
              }
            }
         }
         DosFindClose(hdirFindHandle);
      }
      RegCloseKey(hkFonts);
  }
}

//******************************************************************************
// Make the TrueType/OpenType fonts of OS/2 (<boot drive>:\PSFONTS) known to Win32
// programs: one value per font file in HKLM\...\CurrentVersion\Fonts with the full
// path, as Windows does for fonts outside its Fonts folder. DirectWrite based
// programs (Supermium/Chromium) find their fonts only there; without any font
// they recurse endlessly. Existing values are left alone.
//******************************************************************************
static void RegisterOS2FontsPattern(HKEY hkFonts, const char *dir, const char *pattern)
{
    HDIR         hdir  = HDIR_CREATE;
    FILEFINDBUF3 fb    = {0};
    ULONG        count = 1;
    char         spec[CCHMAXPATH], path[CCHMAXPATH], name[300];
    APIRET       rc;

    sprintf(spec, "%s\\%s", dir, pattern);
    rc = DosFindFirst(spec, &hdir, FILE_NORMAL | FILE_READONLY | FILE_ARCHIVED, &fb, sizeof(fb), &count, FIL_STANDARD);
    while(rc == NO_ERROR && count == 1) {
        DWORD type, cb = sizeof(path);
        sprintf(name, "%s (TrueType)", fb.achName);
        if(RegQueryValueExA(hkFonts, name, NULL, &type, (LPBYTE)path, &cb) != 0) {
            sprintf(path, "%s\\%s", dir, fb.achName);
            RegSetValueExA(hkFonts, name, 0, 1 /*REG_SZ*/, (const BYTE *)path, strlen(path) + 1);
        }
        count = 1;
        rc = DosFindNext(hdir, &fb, sizeof(fb), &count);
    }
    DosFindClose(hdir);
}

// TrueType family for the Win32 UI fonts (SPI_GETNONCLIENTMETRICS W, user32.cpp):
// "MS Sans Serif" is a bitmap font that DirectWrite cannot open. Empty: keep it.
extern "C" { char szOdinTTUIFont[32] = ""; }

static void PickTTUIFont(const char *dir)
{
    static const char *cand[][2] = {
        { "DroidSans.ttf",               "Droid Sans" },
        { "SourceSansPro-Regular.ttf",   "Source Sans Pro" },
        { "DejaVuSans.ttf",              "DejaVu Sans" },
    };
    FILESTATUS3 fs;
    char        path[CCHMAXPATH];
    int         i;

    for(i = 0; i < (int)(sizeof(cand) / sizeof(cand[0])); i++) {
        sprintf(path, "%s\\%s", dir, cand[i][0]);
        if(DosQueryPathInfo(path, FIL_STANDARD, &fs, sizeof(fs)) == NO_ERROR) {
            strcpy(szOdinTTUIFont, cand[i][1]);
            return;
        }
    }
}

//******************************************************************************
// The Windows core fonts Arial, Times New Roman and Courier New come with WinOS2
// (<boot>:\OS2\MDOS\WINOS2\SYSTEM). Blink (Chromium) needs at least one of them
// as last resort font and ends the program otherwise. Copy them once into the
// Odin Windows font folder and register them there like Windows does.
//******************************************************************************
static void CopyWinOS2Fonts(HKEY hkFonts, char bootdrv)
{
    HDIR         hdir  = HDIR_CREATE;
    FILEFINDBUF3 fb    = {0};
    ULONG        count = 1;
    char         src[CCHMAXPATH], dst[CCHMAXPATH], spec[CCHMAXPATH], name[300];
    char         windir[CCHMAXPATH];
    FILESTATUS3  fs;
    APIRET       rc;
    UINT         len;

    len = GetWindowsDirectoryA(windir, sizeof(windir) - 16);
    if(len == 0 || len >= sizeof(windir) - 16) return;
    sprintf(spec, "%c:\\OS2\\MDOS\\WINOS2\\SYSTEM\\*.TTF", bootdrv);
    rc = DosFindFirst(spec, &hdir, FILE_NORMAL | FILE_READONLY | FILE_ARCHIVED, &fb, sizeof(fb), &count, FIL_STANDARD);
    while(rc == NO_ERROR && count == 1) {
        sprintf(src, "%c:\\OS2\\MDOS\\WINOS2\\SYSTEM\\%s", bootdrv, fb.achName);
        sprintf(dst, "%s\\Fonts\\%s", windir, fb.achName);
        if(DosQueryPathInfo(dst, FIL_STANDARD, &fs, sizeof(fs)) != NO_ERROR)
            DosCopy(src, dst, 0);
        if(DosQueryPathInfo(dst, FIL_STANDARD, &fs, sizeof(fs)) == NO_ERROR) {
            DWORD type, cb = sizeof(spec);
            sprintf(name, "%s (TrueType)", fb.achName);
            if(RegQueryValueExA(hkFonts, name, NULL, &type, (LPBYTE)spec, &cb) != 0)
                RegSetValueExA(hkFonts, name, 0, 1 /*REG_SZ*/, (const BYTE *)fb.achName, strlen(fb.achName) + 1);
        }
        count = 1;
        rc = DosFindNext(hdir, &fb, sizeof(fb), &count);
    }
    DosFindClose(hdir);
}

//******************************************************************************
// Patch 620: FontLink tells Win32 programs which fonts to ask for characters the
// UI font does not have. Droid Sans has no non-breaking hyphen (U+2011) and no
// key symbols; Chromium drew boxes for them. Existing entries are left alone.
//******************************************************************************
static void LinkTTUIFont620(const char *dir)
{
    static const char *cand[][2] = {
        { "DejaVuSans.ttf",              "DejaVu Sans" },
        { "SourceSansPro-Regular.ttf",   "Source Sans Pro" },
        { "SourceSansPro-Regular.otf",   "Source Sans Pro" },
        { "LiberationSans-Regular.ttf",  "Liberation Sans" },
        { "FreeSans.ttf",                "FreeSans" },
    };
    FILESTATUS3 fs;
    char        path[CCHMAXPATH], list[512];
    HKEY        hk;
    DWORD       type, cb = 0;
    int         i, n = 0;

    if(!szOdinTTUIFont[0]) return;
    for(i = 0; i < (int)(sizeof(cand) / sizeof(cand[0])); i++) {
        if(!strcmp(cand[i][1], szOdinTTUIFont)) continue;
        sprintf(path, "%s\\%s", dir, cand[i][0]);
        if(DosQueryPathInfo(path, FIL_STANDARD, &fs, sizeof(fs)) != NO_ERROR) continue;
        sprintf(list + n, "%s,%s", cand[i][0], cand[i][1]);
        n += strlen(list + n) + 1;
    }
    {   // which fonts were found, only with ODIN_VIZSTAT=1
        const char *e = getenv("ODIN_VIZSTAT");
        HFILE hf = 0;
        ULONG act, wr, pos;
        if(e && *e == '1' &&
           DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINFNT.LOG", &hf, &act, 0, 0, 0x11, 0x41, NULL) == NO_ERROR) {
            DosSetFilePtr(hf, 0, FILE_END, &pos);
            DosWrite(hf, szOdinTTUIFont, strlen(szOdinTTUIFont), &wr);
            DosWrite(hf, (PVOID)" ->", 3, &wr);
            for(i = 0; i < n; i += strlen(list + i) + 1) {
                DosWrite(hf, (PVOID)" ", 1, &wr);
                DosWrite(hf, list + i, strlen(list + i), &wr);
            }
            DosWrite(hf, (PVOID)"\r\n", 2, &wr);
            DosClose(hf);
        }
    }
    if(!n) return;
    list[n++] = 0;                              // REG_MULTI_SZ: an empty string at the end
    if(RegCreateKeyA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink", &hk) != 0)
        return;
    // 624: some labels (the button "KI-Modus") are set in Segoe UI, which is not there; what is drawn
    // is the UI font again, but the link is looked up under this name
    const char *names[2];
    names[0] = szOdinTTUIFont;
    names[1] = "Segoe UI";
    for(i = 0; i < 2; i++) {
        cb = 0;
        if(RegQueryValueExA(hk, names[i], NULL, &type, NULL, &cb) != 0)
            RegSetValueExA(hk, names[i], 0, 7 /*REG_MULTI_SZ*/, (const BYTE *)list, n);
    }
    RegCloseKey(hk);
}

static void RegisterOS2Fonts()
{
    HKEY  hkFonts;
    ULONG boot = 3;
    char  dir[16];

    DosQuerySysInfo(QSV_BOOT_DRIVE, QSV_BOOT_DRIVE, &boot, sizeof(boot));
    sprintf(dir, "%c:\\PSFONTS", (char)('A' + boot - 1));
    PickTTUIFont(dir);
    LinkTTUIFont620(dir);
    if(RegOpenKeyExA(HKEY_LOCAL_MACHINE, REGPATH, 0, KEY_ALL_ACCESS, &hkFonts) != 0)
        return;
    RegisterOS2FontsPattern(hkFonts, dir, "*.TTF");
    RegisterOS2FontsPattern(hkFonts, dir, "*.OTF");
    CopyWinOS2Fonts(hkFonts, (char)('A' + boot - 1));
    RegCloseKey(hkFonts);
}

// patch 543: ODIN_TIME543=1 - duration of the steps of DLL_InitUser32 and what the
// font migration did (registered, found on disk, PM profile ms, loaded, loading ms)
static ULONG t543[12];
static void mark543(int n) { DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t543[n], sizeof(ULONG)); }
static void write543()
{
    const char *e = getenv("ODIN_TIME543");
    char   line[300];
    HFILE  hf = 0;
    ULONG  act, wr, pos;

    if(!e || *e != '1') return;
    sprintf(line, "USER543 start %08lX kernel %lu pm %lu handles %lu classes %lu monitor %lu migrate %lu os2fonts %lu clip %lu"
                  "  fonts %lu found %lu prfms %lu loaded %lu loadms %lu\r\n",
            t543[0], t543[1]-t543[0], t543[2]-t543[1], t543[3]-t543[2], t543[4]-t543[3], t543[5]-t543[4],
            t543[6]-t543[5], t543[7]-t543[6], t543[8]-t543[7],
            font543[0], font543[1], font543[2], font543[3], font543[4]);
    if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINTIME.LOG", &hf, &act, 0, 0, 0x11, 0x41, NULL) == NO_ERROR) {
        DosSetFilePtr(hf, 0, FILE_END, &pos);
        DosWrite(hf, line, strlen(line), &wr);
        DosClose(hf);
    }
}

static BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID fImpLoad)
{
    switch (fdwReason)
    {
        case DLL_PROCESS_ATTACH:
        case DLL_THREAD_ATTACH:
        case DLL_THREAD_DETACH:
            return TRUE;
        case DLL_PROCESS_DETACH:
        {
            StopAuxThread();
            return TRUE;
        }
        default:
            break;
    }
    return FALSE;
}

void RestoreCursorAtExit();
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

//******************************************************************************
// Early exit list routine (order 0x10, before the DLL termination routines at
// 0x7000-0x9F00 and before PM's own cleanup): gives the system wide PM pointer
// back even when the process is killed (TOP, kill) while a game had it hidden.
//******************************************************************************
static VOID APIENTRY PointerExitList(ULONG ulReason)
{
    OdinTraceExt("USER32-PointerExitList", ulReason, 0);
    RestoreCursorAtExit();
    DosExitList(EXLST_EXIT, NULL);
}

ULONG SYSTEM DLL_InitUser32(ULONG hModule)
{
    APIRET rc;

    ULONG version[2];
    mark543(0);
    rc = DosQuerySysInfo(QSV_VERSION_MAJOR, QSV_VERSION_MINOR, version, sizeof(version));
    if (rc == 0)
    {
         if (version[0] >= 20 && version[1] <= 30)
             fVersionWarp3 = TRUE;
    }

    STATS_InitializeUSER32();

    ParseLogStatusUSER32();

    if (!InitializeKernel32())
        return -1;

    CheckVersionFromHMOD(PE2LX_VERSION, hModule); /*PLF Wed  98-03-18 05:28:48*/

    mark543(1);
    hInstanceUser32 = RegisterLxDll(hModule, DllMain, (PVOID)&user32_PEResTab,
                                    USER32_MAJORIMAGE_VERSION, USER32_MINORIMAGE_VERSION,
                                    IMAGE_SUBSYSTEM_WINDOWS_GUI);
    if (hInstanceUser32 == 0)
        return -1;

    dprintf(("user32 init %s %s (%x)", __DATE__, __TIME__, DLL_InitUser32));

    DosExitList(EXLST_ADD | 0x00001000, (PFNEXITLIST)PointerExitList);

    //SvL: Try to start communication with our message spy queue server
    InitSpyQueue();

    //SvL: Init win32 PM classes
    //PH:  initializes HAB!
    if (FALSE == InitPM())
        return -1;

    mark543(2);
    InitializeWindowHandles();

    mark543(3);
    //SvL: 18-7-'98, Register system window classes (button, listbox etc etc)
    //CB: register internal classes
    RegisterSystemClasses(hModule);

    mark543(4);
    //CB: initialize PM monitor driver
    MONITOR_Initialize(&MONITOR_PrimaryMonitor);

    mark543(5);
    //PF: migrate windows fonts
    MigrateWindowsFonts();
    mark543(6);
    RegisterOS2Fonts();

    mark543(7);
    InitClipboardFormats();
    mark543(8);
    write543();

    RasEntry (RAS_EVENT_User32InitComplete, &hInstanceUser32, sizeof (hInstanceUser32));

    return EXITLIST_USER32;
}

void SYSTEM DLL_TermUser32(ULONG hModule)
{
    dprintf(("user32 exit\n"));

    // a game that hid the pointer must not leave the desktop without one
    RestoreCursorAtExit();

 //SvL: Causes PM hangs on some (a lot?) machines. Reason unknown.
 ////   RestoreCursor();

    //Destroy CD notification window
    WinDestroyWindow(hwndCD);
    DestroyDesktopWindow();
    Win32BaseWindow::DestroyAll();
    UnregisterSystemClasses();
    Win32WndClass::DestroyAll();
    MONITOR_Finalize(&MONITOR_PrimaryMonitor);
    SYSCOLOR_Save();
    CloseSpyQueue();
    FinalizeWindowHandles();
    STATS_DumpStatsUSER32();
    dprintf(("user32 exit done\n"));

    if (hInstanceUser32) {
        UnregisterLxDll(hInstanceUser32);
    }
    STATS_UninitializeUSER32();
}

ULONG SYSTEM DLL_Init(ULONG hModule)
{
    if (DLL_InitDefault(hModule) == -1)
        return -1;
    return DLL_InitUser32(hModule);
}

void SYSTEM DLL_Term(ULONG hModule)
{
    DLL_TermUser32(hModule);
    DLL_TermDefault(hModule);
}
