/* $Id: directory.cpp,v 1.47 2003-01-03 16:34:33 sandervl Exp $ */

/*
 * Win32 Directory functions for OS/2
 *
 * Copyright 1998 Sander van Leeuwen
 *
 * NOTE: Directory creation has to be done in install program (odin\win)
 *
 * Parts based on Wine code (991031) (files\directory.c)
 *
 * DOS directories functions
 *
 * Copyright 1995 Alexandre Julliard
 *
 * TODO:
 *  - System/window directories should be created by install program!
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */


/*****************************************************************************
 * Includes                                                                  *
 *****************************************************************************/

#include <odin.h>
#include <odinwrap.h>
#include <os2win.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GNUC__
#include <alloca.h>
#endif
#include <unicode.h>
#include <heapstring.h>
#include <options.h>
#include "initterm.h"
#include <win/file.h>
#include "oslibdos.h"
#include "profile.h"
#include "fileio.h"
#include "odintrace.h"

#define DBG_LOCALLOG	DBG_directory
#include "dbglocal.h"

ODINDEBUGCHANNEL(KERNEL32-DIRECTORY)

/*
 * Installer compatibility (Office 95 / Microsoft ACME setup and friends).
 * Active when ODIN_COMPAT_WINDIR is set (test override) or when the running
 * EXE is a known setup program. Ordinary applications keep Windows semantics.
 */
const char *OdinGetExeFullPath();   // winimagebase.cpp: the Win32 EXE, NULL until loaded

extern "C" BOOL WIN32API OdinInstallerCompat(void)
{
    static int state = -1;
    if (state < 0)
    {
        static const char *setups[] = { "ACMSETUP.EXE", "SETUP.EXE", "SETUP32.EXE",
                                        "INSTALL.EXE", "_INS0432._MP", "_INS5576._MP",
                                        "IKERNEL.EXE", "_ISDEL.EXE", NULL };
        const char *psz = getenv("ODIN_COMPAT_WINDIR");
        char  exe[MAX_PATH];
        char *base;
        int   i, st = 0;
        BOOL  fKnown = FALSE;

        if (psz && psz[0])
        {
            st = 1;
            fKnown = TRUE;
        }
        else if (OdinGetExeFullPath() && lstrcpynA(exe, OdinGetExeFullPath(), sizeof(exe)))
        {
            base = strrchr(exe, '\\');
            base = base ? base + 1 : exe;
            for (i = 0; setups[i]; i++)
                if (!lstrcmpiA(base, setups[i]))
                    st = 1;
            // early calls (DLL loading) may still see PE.EXE: decide later
            fKnown = lstrcmpiA(base, "PE.EXE") && lstrcmpiA(base, "PEC.EXE");
        }
        if (!fKnown)
            return FALSE;
        state = st;
        dprintf(("KERNEL32: installer compatibility %s (%s)", state ? "on" : "off", exe));
    }
    return state;
}
static BOOL O95DirectoryTraceActive(void)
{
    return OdinInstallerCompat();
}


/*****************************************************************************
 * Local Prototypes                                                          *
 *****************************************************************************/


static char DIR_Windows[MAX_PATHNAME_LEN];
static char DIR_System[MAX_PATHNAME_LEN];
static char DIR_WinSystem[MAX_PATHNAME_LEN];     // SYSTEM folder reported to programs

//******************************************************************************
// The SYSTEM folder of the private Windows directory (DLL search, see
// Win32ImageBase::findDll)
//******************************************************************************
char *InternalGetWinSystemDirectoryA()
{
   return DIR_WinSystem;
}
static BOOL fDirInit = FALSE;

//******************************************************************************
//******************************************************************************
char *InternalGetWindowsDirectoryA()
{
   return DIR_Windows;
}
//******************************************************************************
//******************************************************************************
char *InternalGetSystemDirectoryA()
{
   return DIR_System;
}
//******************************************************************************
//******************************************************************************
void InitDirectories()
{
 char *endofwinpath, *tmp;
 int   len;

   if(fDirInit == TRUE) return;

   fDirInit = TRUE;
   strcpy(DIR_System, kernel32Path);
   len = strlen(DIR_System);
   if(DIR_System[len-1] == '\\') {
	DIR_System[len-1] = 0;
   }
   /*
    * The Windows directory of the Win32 programs is a folder of its own, so
    * setups don't copy their DLLs and INI files between Odin's DLLs:
    *   1. ODIN_COMPAT_WINDIR (environment, test override)
    *   2. ODIN.INI [DEVDIRECTORIES] WINDOWS= (ODINDIRECTORIES)
    *   3. %UNIXROOT%\var\lib\odin, as the ArcaOS Odin RPM sets it up
    *      (without UNIXROOT: <drive of KERNEL32.DLL>:\var\lib\odin)
    * The system directory reported to programs is its SYSTEM subfolder;
    * InternalGetSystemDirectoryA() stays Odin's DLL folder.
    */
   tmp = getenv("ODIN_WINDIR");     // plain override: Windows directory without installer compatibility
   if (!(tmp && tmp[0] && tmp[1] == ':'))
       tmp = getenv("ODIN_COMPAT_WINDIR");
   if (tmp && tmp[0] && tmp[1] == ':' && strlen(tmp) < sizeof(DIR_Windows) - 16)
       strcpy(DIR_Windows, tmp);
   else {
       len = PROFILE_GetOdinIniString(ODINDIRECTORIES,"WINDOWS","",DIR_Windows,sizeof(DIR_Windows) - 16);
       if (len <= 2) {
           tmp = getenv("UNIXROOT");
           if (tmp && tmp[0] && tmp[1] == ':' && strlen(tmp) < sizeof(DIR_Windows) - 32) {
               strcpy(DIR_Windows, tmp);
               len = strlen(DIR_Windows);
               while (len > 2 && (DIR_Windows[len-1] == '\\' || DIR_Windows[len-1] == '/'))
                   DIR_Windows[--len] = 0;
           }
           else {
               DIR_Windows[0] = DIR_System[0];
               DIR_Windows[1] = ':';
               DIR_Windows[2] = 0;
           }
           strcat(DIR_Windows, "\\var\\lib\\odin");
       }
   }
   len = strlen(DIR_Windows);
   while (len > 3 && (DIR_Windows[len-1] == '\\' || DIR_Windows[len-1] == '/'))
       DIR_Windows[--len] = 0;
   (void)endofwinpath;

   strcpy(DIR_WinSystem, DIR_Windows);
   strcat(DIR_WinSystem, "\\SYSTEM");
   // the folders are created on first use (Office95CompatDirectory)
   dprintf(("Windows  dir: %s", DIR_Windows));
   dprintf(("System32 dir: %s (Odin), %s (programs)", DIR_System, DIR_WinSystem));
}
//*****************************************************************************
//*****************************************************************************
void WIN32API InitDirectoriesCustom(char *szSystemDir, char *szWindowsDir)
{
   int len;

   if(fDirInit == TRUE) return;
   fDirInit = TRUE;

   strcpy(DIR_System, szSystemDir);
   len = strlen(DIR_System);
   if(DIR_System[len-1] == '\\') {
	DIR_System[len-1] = 0;
   }
   strcpy(DIR_Windows, szWindowsDir);
   len = strlen(DIR_Windows);
   if(DIR_Windows[len-1] == '\\') {
	DIR_Windows[len-1] = 0;
   }

   dprintf(("Windows  dir: %s", DIR_Windows));
   dprintf(("System32 dir: %s", DIR_System));
}
/*****************************************************************************
 * Name      : GetCurrentDirectoryA
 * Purpose   : query the current directory
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : returned length is number of characters required or used for current dir
 *             *excluding* terminator
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

UINT WIN32API GetCurrentDirectoryA(UINT nBufferLength, LPSTR lpBuffer)
{
 UINT rc;

  rc = OSLibDosQueryDir(nBufferLength, lpBuffer);
  if(rc && rc < nBufferLength) {
       dprintf(("CurrentDirectory = %s (%d)", lpBuffer, rc));
  }
  else dprintf(("CurrentDirectory returned %d", rc));
  return rc;
}


/*****************************************************************************
 * Name      : GetCurrentDirectoryW
 * Purpose   : query the current directory
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

UINT WIN32API GetCurrentDirectoryW(UINT nBufferLength, LPWSTR lpBuffer)
{
  // Always use a buffer large enough for a full path so the size query
  // (nBufferLength too small / 0, lpBuffer NULL) never converts uninitialized
  // memory or writes to the caller's buffer.
  char asciidir[1024];
  int  rc;

  rc = GetCurrentDirectoryA(sizeof(asciidir), asciidir);
  if(rc == 0)
    return 0;
  if(rc >= (int)sizeof(asciidir)) {
    // path longer than our buffer: just report the required size
    return rc;
  }
  if(nBufferLength == 0 || lpBuffer == NULL || (UINT)rc >= nBufferLength) {
    // caller's buffer too small: return required size incl. terminator
    return rc + 1;
  }
  AsciiToUnicode(asciidir, lpBuffer);
  return rc;
}


/*****************************************************************************
 * Name      : SetCurrentDirectoryA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/
BOOL WIN32API SetCurrentDirectoryA(LPCSTR lpstrDirectory)
{
  if(HIWORD(lpstrDirectory) == 0)
  {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  // cut off trailing backslashes
  // not if a process wants to change to the root directory
  int len = lstrlenA(lpstrDirectory);
  if ( ( (lpstrDirectory[len - 1] == '\\') ||
         (lpstrDirectory[len - 1] == '/') ) &&
       (len != 1) )
  {
    LPSTR lpTemp = (LPSTR)alloca(len);
    lstrcpynA(lpTemp,
              lpstrDirectory,
              len); // len is including trailing NULL!!
    lpstrDirectory = lpTemp;
  }

  dprintf(("SetCurrentDirectoryA %s", lpstrDirectory));
  return O32_SetCurrentDirectory((LPSTR)lpstrDirectory);
}


/*****************************************************************************
 * Name      : SetCurrentDirectoryW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

BOOL WIN32API SetCurrentDirectoryW(LPCWSTR lpPathName)
{
  char *asciipath;
  BOOL  rc;

  asciipath = UnicodeToAsciiString((LPWSTR)lpPathName);
  rc = SetCurrentDirectoryA(asciipath);
  FreeAsciiString(asciipath);
  return(rc);
}


/*****************************************************************************
 * Name      : CreateDirectoryA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

BOOL WIN32API CreateDirectoryA(LPCSTR lpstrDirectory, PSECURITY_ATTRIBUTES arg2)
{
  BOOL fO95Trace = O95DirectoryTraceActive();
  BOOL fResult;
  DWORD dwError;

  if (fO95Trace)
      OdinTrace("O95-CreateDirA-IN", lpstrDirectory, (DWORD)arg2, 0);

  // 2001-05-28 PH
  // verify filename first (NT4SP6)
  // @@@PH: if (IsBadStringPtr( (LPVOID)lpstrDirectory, 0xFFFF))
  if (lpstrDirectory == NULL)
  {
      SetLastError(ERROR_PATH_NOT_FOUND);
      if (fO95Trace)
          OdinTrace("O95-CreateDirA-OUT", NULL, 0, ERROR_PATH_NOT_FOUND);
      return FALSE;
  }

  int len = strlen(lpstrDirectory);

  // cut off trailing backslashes
  if ( (lpstrDirectory[len - 1] == '\\') ||
       (lpstrDirectory[len - 1] == '/') )
  {
    LPSTR lpTemp = (LPSTR)alloca(len);
    lstrcpynA(lpTemp,
              lpstrDirectory,
              len ); // len is including trailing NULL!!
    lpstrDirectory = lpTemp;
  }

  dprintf(("CreateDirectoryA %s", lpstrDirectory));

  // Creation of an existing directory will fail (verified in NT4 & XP)
  DWORD dwAttr = GetFileAttributesA(lpstrDirectory);
  if(dwAttr != -1)
  {
      if (dwAttr & FILE_ATTRIBUTE_DIRECTORY)
      {
          /* Office 95's installer treats ERROR_ALREADY_EXISTS as fatal.
           * In this explicitly opt-in test mode, creating an already
           * existing DIRECTORY is idempotent.  Do not turn real filesystem
           * errors, or collisions with ordinary files, into success.
           * Outside ODIN_COMPAT_WINDIR keep Windows semantics intact.
           */
          if (fO95Trace)
          {
              OdinTrace("O95-ExistingDirCompat", lpstrDirectory, 1, 0);
              SetLastError(ERROR_SUCCESS);
              OdinTrace("O95-CreateDirA-OUT", lpstrDirectory, 1, ERROR_SUCCESS);
              return TRUE;
          }
          SetLastError(ERROR_ALREADY_EXISTS);
          if (fO95Trace)
              OdinTrace("O95-CreateDirA-OUT", lpstrDirectory, 0, ERROR_ALREADY_EXISTS);
          return FALSE;
      }
  }
  fResult = OSLibDosCreateDirectory(lpstrDirectory);
  if (fO95Trace)
  {
      dwError = GetLastError();
      OdinTrace("O95-CreateDirA-OUT", lpstrDirectory, (DWORD)fResult, dwError);
      SetLastError(dwError);
  }
  return fResult;
}

/*****************************************************************************
 * Name      : CreateDirectoryW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

BOOL WIN32API CreateDirectoryW(LPCWSTR arg1, PSECURITY_ATTRIBUTES arg2)
{
  BOOL  rc;
  char *astring;

  astring = UnicodeToAsciiString((LPWSTR)arg1);
  rc = CreateDirectoryA(astring, arg2);
  FreeAsciiString(astring);
  return(rc);
}

/*****************************************************************************
 * Name      : BOOL WIN32API CreateDirectoryExA
 * Purpose   : The CreateDirectoryExA function creates a new directory with a
 *             specified path that retains the attributes of a specified
 *             template directory. If the underlying file system supports
 *             security on files and directories, the function applies a
 *             specified security descriptor to the new directory.
 *             The new directory retains the other attributes of the specified
 *             template directory. Note that CreateDirectoryEx has a template
 *             parameter, while CreateDirectory does not.
 * Parameters: LPCSTR lpTemplateDirectory  pointer to path string of template
 *                                         directory
 *             LPCSTR lpNewDirectory      pointer to path string of directory
 *                                         to create
 *             LPSECURITY_ATTRIBUTES lpSecurityAttributes  pointer to security
 *                                                         descriptor
 *
 * Variables :
 * Result    : If the function succeeds, the return value is nonzero.
 *             If the function fails, the return value is zero.
 *             To get extended error information, call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Markus Montkowski [Tha, 1998/05/21 17:46]
 *****************************************************************************/

BOOL WIN32API CreateDirectoryExA( LPCSTR lpTemplateDirectory,
                                  LPCSTR lpNewDirectory,
                                  LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{

  dprintf(("KERNEL32:CreateDirectoryExA(%08x,%08x,%08x) not properly implemented\n",
           lpTemplateDirectory,lpNewDirectory,lpSecurityAttributes
          ));

  return CreateDirectoryA(lpNewDirectory, lpSecurityAttributes);
}

/*****************************************************************************
 * Name      : BOOL WIN32API CreateDirectoryExW
 * Purpose   : The CreateDirectoryExW function creates a new directory with a
 *             specified path that retains the attributes of a specified
 *             template directory. If the underlying file system supports
 *             security on files and directories, the function applies a
 *             specified security descriptor to the new directory.
 *             The new directory retains the other attributes of the specified
 *             template directory. Note that CreateDirectoryEx has a template
 *             parameter, while CreateDirectory does not.
 * Parameters: LPCWSTR lpTemplateDirectory  pointer to path string of template
 *                                          directory
 *             LPCWSTR lpNewDirectory      pointer to path string of directory
 *                                         to create
 *             LPSECURITY_ATTRIBUTES lpSecurityAttributes  pointer to security
 *                                                         descriptor
 *
 * Variables :
 * Result    : If the function succeeds, the return value is nonzero.
 *             If the function fails, the return value is zero.
 *             To get extended error information, call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Markus Montkowski [Tha, 1998/05/21 17:46]
 *****************************************************************************/

BOOL WIN32API CreateDirectoryExW( LPCWSTR lpTemplateDirectory,
                                  LPCWSTR lpNewDirectory,
                                  LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{

  dprintf(("KERNEL32:CreateDirectoryExW(%08x,%08x,%08x) not properly implemented\n",
           lpTemplateDirectory,lpNewDirectory,lpSecurityAttributes
          ));

  return CreateDirectoryW(lpNewDirectory, lpSecurityAttributes);
}

/*****************************************************************************
 * Name      : GetSystemDirectoryA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : Should return length of system dir even if lpBuffer == NULL
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

/*
 * Programs see the private Windows directory and its SYSTEM folder (see
 * InitDirectories); Odin itself keeps using its own DLL folder.
 */
static const char *Office95CompatDirectory(BOOL fSystem)
{
    static BOOL fCreated = FALSE;
    if (!fCreated)
    {
        // create the folders when a program first asks (too early in
        // InitDirectories: the code page functions need the process heap)
        char  sub[MAX_PATHNAME_LEN + 16];
        DWORD err = GetLastError();
        fCreated = TRUE;
        OSLibDosCreateDirectory(DIR_Windows);
        OSLibDosCreateDirectory(DIR_WinSystem);
        strcpy(sub, DIR_Windows); strcat(sub, "\\FONTS");
        OSLibDosCreateDirectory(sub);
        strcpy(sub, DIR_Windows); strcat(sub, "\\TEMP");
        OSLibDosCreateDirectory(sub);
        SetLastError(err);
    }
    return fSystem ? DIR_WinSystem : DIR_Windows;
}

UINT WIN32API GetSystemDirectoryA(LPSTR lpBuffer, UINT uSize)
{
 int   len;
 char *dir;

	dir = (char *)Office95CompatDirectory(TRUE);
	if (!dir) dir = InternalGetSystemDirectoryA();
	len = lstrlenA(dir);
	if(lpBuffer)
		lstrcpynA(lpBuffer, dir, uSize);
	if (O95DirectoryTraceActive())
	    OdinTrace("O95-GetSystemDirA", dir, (DWORD)uSize, (DWORD)len);
	return len;
}


/*****************************************************************************
 * Name      : GetSystemDirectoryW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : Should return length of system dir even if lpBuffer == NULL
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

UINT WIN32API GetSystemDirectoryW(LPWSTR lpBuffer, UINT uSize)
{
  char *asciibuffer = NULL;
  UINT  rc;

  if(lpBuffer)
    asciibuffer = (char *)alloca(uSize+1);

  if(lpBuffer && asciibuffer == NULL)
  {
    DebugInt3();
  }

  rc = GetSystemDirectoryA(asciibuffer, uSize);
  if(rc && asciibuffer)
    AsciiToUnicode(asciibuffer, lpBuffer);

  return(rc);
}


/*****************************************************************************
 * Name      : GetWindowsDirectoryA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : Should return length of system dir even if lpBuffer == NULL
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

UINT WIN32API GetWindowsDirectoryA(LPSTR lpBuffer, UINT uSize)
{
 char *dir;
 int   len;

	dir = (char *)Office95CompatDirectory(FALSE);
	if (!dir) dir = InternalGetWindowsDirectoryA();
	len = lstrlenA(dir);
	if(lpBuffer)
		lstrcpynA(lpBuffer, dir, uSize);
	if (O95DirectoryTraceActive())
	    OdinTrace("O95-GetWindowsDirA", dir, (DWORD)uSize, (DWORD)len);
	return len;
}


/*****************************************************************************
 * Name      : GetWindowsDirectoryW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : Should return length of system dir even if lpBuffer == NULL
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

UINT WIN32API GetWindowsDirectoryW(LPWSTR lpBuffer, UINT uSize)
{
  char *asciibuffer = NULL;
  UINT  rc;

  if(lpBuffer)
    asciibuffer = (char *)alloca(uSize+1);

  if(lpBuffer && asciibuffer == NULL)
  {
    DebugInt3();
  }

  rc = GetWindowsDirectoryA(asciibuffer, uSize);
  if(rc && asciibuffer)
    AsciiToUnicode(asciibuffer, lpBuffer);

  return(rc);
}


/*****************************************************************************
 * Name      : RemoveDirectoryA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/


BOOL WIN32API RemoveDirectoryA(LPCSTR lpstrDirectory)
{
  int len = strlen(lpstrDirectory);

  if(lpstrDirectory == NULL) {
     SetLastError(ERROR_INVALID_PARAMETER);
     return FALSE;
  }
  // cut off trailing backslashes
  if ( (lpstrDirectory[len - 1] == '\\') ||
       (lpstrDirectory[len - 1] == '/') )
  {
    LPSTR lpTemp = (LPSTR)alloca(len);
    lstrcpynA(lpTemp,
              lpstrDirectory,
              len ); // len is including trailing NULL!!
    lpstrDirectory = lpTemp;
  }

  dprintf(("RemoveDirectory %s", lpstrDirectory));

  return OSLibDosRemoveDir(lpstrDirectory);
}


/*****************************************************************************
 * Name      : RemoveDirectoryW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    :
 *
 * Author    : Patrick Haller [Wed, 1999/09/28 20:44]
 *****************************************************************************/

BOOL WIN32API RemoveDirectoryW(LPCWSTR lpPathName)
{
  char *asciipath;
  BOOL  rc;

  asciipath = UnicodeToAsciiString((LPWSTR)lpPathName);
  rc = RemoveDirectoryA(asciipath);
  FreeAsciiString(asciipath);
  return(rc);
}

/***********************************************************************
 *           DIR_TryModulePath
 *
 * Helper function for DIR_SearchPath.
 */
static BOOL DIR_TryModulePath( LPCSTR name, char *full_name )
{
    char buffer[OFS_MAXPATHNAME];
    LPSTR p;

    if (!GetModuleFileNameA( 0, buffer, sizeof(buffer) ))
	buffer[0]='\0';

    if (!(p = strrchr( buffer, '\\' ))) return FALSE;
    if (sizeof(buffer) - (++p - buffer) <= strlen(name)) return FALSE;
    strcpy( p, name );

    return OSLibDosSearchPath(OSLIB_SEARCHFILE, NULL, buffer, full_name, MAX_PATHNAME_LEN);
}


/***********************************************************************
 *           DIR_SearchPath
 *
 * Implementation of SearchPath32A. 'win32' specifies whether the search
 * order is Win16 (module path last) or Win32 (module path first).
 *
 * FIXME: should return long path names.
 */
DWORD DIR_SearchPath( LPCSTR path, LPCSTR name, LPCSTR ext,
                      char *full_name )
{
    DWORD len;
    LPCSTR p;
    LPSTR tmp = NULL;
    BOOL ret = TRUE;

    /* First check the supplied parameters */

    p = strrchr( name, '.' );
    if (p && !strchr( p, '/' ) && !strchr( p, '\\' ))
        ext = NULL;  /* Ignore the specified extension */
    if ((*name && (name[1] == ':')) ||
        strchr( name, '/' ) || strchr( name, '\\' ))
        path = NULL;  /* Ignore path if name already contains a path */
    if (path && !*path) path = NULL;  /* Ignore empty path */

    /* See if path is a list of directories to search. If so, only search
       those (according to SDK docs) */
    if ((path != NULL) && strchr(path, ';')) {
        ret = OSLibDosSearchPath(OSLIB_SEARCHDIR, (LPSTR)path, (LPSTR)name,
                                 full_name, MAX_PATHNAME_LEN);
        goto done;
    }

    len = strlen(name);
    if (ext) len += strlen(ext);
    if (path) len += strlen(path) + 1;

    /* Allocate a buffer for the file name and extension */

    if (path || ext)
    {
        if (!(tmp = (LPSTR)HeapAlloc( GetProcessHeap(), 0, len + 1 )))
        {
            SetLastError( ERROR_OUTOFMEMORY );
            return 0;
        }
        if (path)
        {
            strcpy( tmp, path );
            strcat( tmp, "\\" );
            strcat( tmp, name );
        }
        else strcpy( tmp, name );
        if (ext) strcat( tmp, ext );
        name = tmp;
    }

    /* If we have an explicit path, everything's easy */

    if (path || (*name && (name[1] == ':')) ||
        strchr( name, '/' ) || strchr( name, '\\' ))
    {
	ret = OSLibDosSearchPath(OSLIB_SEARCHFILE, NULL, (LPSTR)name, full_name, MAX_PATHNAME_LEN);
        goto done;
    }

    /* Try the path of the current executable (for Win32 search order) */
    if (DIR_TryModulePath( name, full_name )) goto done;

    /* Try the current directory */
    if (OSLibDosSearchPath(OSLIB_SEARCHCURDIR, NULL, (LPSTR)name, full_name, MAX_PATHNAME_LEN))
	goto done;

    /* Try the Windows system directory */
    if (OSLibDosSearchPath(OSLIB_SEARCHDIR, (LPSTR)&DIR_System, (LPSTR)name, full_name, MAX_PATHNAME_LEN))
        goto done;

    /* Try the Windows directory */
    if (OSLibDosSearchPath(OSLIB_SEARCHDIR, (LPSTR)&DIR_Windows, (LPSTR)name, full_name, MAX_PATHNAME_LEN))
        goto done;

    /* Try all directories in path */
    ret = OSLibDosSearchPath(OSLIB_SEARCHENV, "PATH", (LPSTR)name, full_name, MAX_PATHNAME_LEN);

done:
    if (tmp) HeapFree( GetProcessHeap(), 0, tmp );
    return ret;
}


/***********************************************************************
 * SearchPath32A [KERNEL32.447]
 *
 * Searches for a specified file in the search path.
 *
 * PARAMS
 *    path	[I] Path to search
 *    name	[I] Filename to search for.
 *    ext	[I] File extension to append to file name. The first
 *		    character must be a period. This parameter is
 *                  specified only if the filename given does not
 *                  contain an extension.
 *    buflen	[I] size of buffer, in characters
 *    buffer	[O] buffer for found filename
 *    lastpart  [O] address of pointer to last used character in
 *                  buffer (the final '\')
 *
 * RETURNS
 *    Success: length of string copied into buffer, not including
 *             terminating null character. If the filename found is
 *             longer than the length of the buffer, the length of the
 *             filename is returned.
 *    Failure: Zero
 *
 * NOTES
 *    Should call SetLastError(but currently doesn't).
 */
DWORD WINAPI SearchPathA(LPCSTR path, LPCSTR name, LPCSTR ext, DWORD buflen,
                         LPSTR buffer, LPSTR *lastpart )
{
    char full_name[MAX_PATHNAME_LEN];

    dprintf(("SearchPathA %s %s %s", path, name, ext));
    if (!DIR_SearchPath( path, name, ext, (LPSTR)full_name )) return 0;
    lstrcpynA( buffer, (LPSTR)full_name, buflen);
    SetLastError(0);
    return strlen(full_name);
}


/***********************************************************************
 *           SearchPath32W   (KERNEL32.448)
 */
DWORD WINAPI SearchPathW(LPCWSTR path, LPCWSTR name, LPCWSTR ext,
                         DWORD buflen, LPWSTR buffer, LPWSTR *lastpart )
{
    char full_name[MAX_PATHNAME_LEN];

    LPSTR pathA = HEAP_strdupWtoA( GetProcessHeap(), 0, path );
    LPSTR nameA = HEAP_strdupWtoA( GetProcessHeap(), 0, name );
    LPSTR extA  = HEAP_strdupWtoA( GetProcessHeap(), 0, ext );

    dprintf(("SearchPathA %s %s %s", pathA, nameA, extA));
    DWORD ret = DIR_SearchPath( pathA, nameA, extA, (LPSTR)full_name );

    if (NULL != extA)
      HeapFree( GetProcessHeap(), 0, extA );

    if (NULL != nameA)
      HeapFree( GetProcessHeap(), 0, nameA );

    if (NULL != pathA)
      HeapFree( GetProcessHeap(), 0, pathA );

    if (!ret) return 0;

    lstrcpynAtoW( buffer, full_name, buflen);
    SetLastError(0);
    return ret;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetTempPathA(UINT count, LPSTR path)
{
    UINT ret;
    if (!(ret = GetEnvironmentVariableA( "TMP", path, count )))
        if (!(ret = GetEnvironmentVariableA( "TEMP", path, count )))
            if (!(ret = GetCurrentDirectoryA( count, path )))
                return 0;
    if (count && (ret < count - 1) && (path[ret-1] != '\\'))
    {
        path[ret++] = '\\';
        path[ret]   = '\0';
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetTempPathW(UINT count, LPWSTR path)
{
    static const WCHAR tmp[]  = { 'T', 'M', 'P', 0 };
    static const WCHAR temp[] = { 'T', 'E', 'M', 'P', 0 };
    UINT ret;
    if (!(ret = GetEnvironmentVariableW( tmp, path, count )))
        if (!(ret = GetEnvironmentVariableW( temp, path, count )))
            if (!(ret = GetCurrentDirectoryW( count, path )))
                return 0;
    if (count && (ret < count - 1) && (path[ret-1] != '\\'))
    {
        path[ret++] = '\\';
        path[ret]   = '\0';
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
