/* $Id: Fileio.cpp,v 1.71 2003-03-03 16:39:53 sandervl Exp $ */

/*
 * Win32 File IO API functions for OS/2
 *
 * Copyright 1998-2000 Sander van Leeuwen
 * Copyright 1998 Patrick Haller
 *
 * Some parts based on Wine code (CopyFileExA/W, FindFirstFileExW,
 * GetShortPathNameA/W, GetLongPathNameA/W)
 *
 * Copyright 1993 John Burton
 * Copyright 1993 Erik Bos
 * Copyright 1996 Alexandre Julliard
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */


/*****************************************************************************
 * Includes                                                                  *
 *****************************************************************************/

#include <odin.h>
#include <odinwrap.h>
#include <os2sel.h>

#include <os2win.h>
#include <stdio.h>
#include "odintrace.h"
#include <stdlib.h>
#include <string.h>
#include "unicode.h"
#include <heapstring.h>
#include "handlemanager.h"
#include "oslibdos.h"
#include "oslibwps.h"

#define DBG_LOCALLOG    DBG_fileio
#include "dbglocal.h"

ODINDEBUGCHANNEL(KERNEL32-FILEIO)

#include <ctype.h>
#include "fileio.h"
#include <win/file.h>


/***********************************************************************
 *           DOSFS_ValidDOSName
 *
 * Return 1 if OS/2 file 'name' is also a valid MS-DOS name
 * (i.e. contains only valid DOS chars, lower-case only, fits in 8.3 format).
 * File name can be terminated by '\0', '\\' or '/'.
 */
static int DOSFS_ValidDOSName( const char *name, int ignore_case )
{
    static const char invalid_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ" INVALID_DOS_CHARS;
    const char *p = name;
    const char *invalid = ignore_case ? (invalid_chars + 26) : invalid_chars;
    int len = 0;

    if (*p == '.')
    {
        /* Check for "." and ".." */
        p++;
        if (*p == '.') p++;
        /* All other names beginning with '.' are invalid */
        return (IS_END_OF_NAME(*p));
    }
    while (!IS_END_OF_NAME(*p))
    {
        if (strchr( invalid, *p )) return 0;  /* Invalid char */
        if (*p == '.') break;  /* Start of the extension */
        if (++len > 8) return 0;  /* Name too long */
        p++;
    }
    if (*p != '.') return 1;  /* End of name */
    p++;
    if (IS_END_OF_NAME(*p)) return 0;  /* Empty extension not allowed */
    len = 0;
    while (!IS_END_OF_NAME(*p))
    {
        if (strchr( invalid, *p )) return 0;  /* Invalid char */
        if (*p == '.') return 0;  /* Second extension not allowed */
        if (++len > 3) return 0;  /* Extension too long */
        p++;
    }
    return 1;
}

/***********************************************************************
 *           DOSFS_Hash
 *
 * Transform an OS/2 file name into a hashed DOS name. If the name is a valid
 * DOS name, it is converted to upper-case; otherwise it is replaced by a
 * hashed version that fits in 8.3 format.
 * File name can be terminated by '\0', '\\' or '/'.
 * 'buffer' must be at least 13 characters long.
 */

static void DOSFS_Hash( LPCSTR name, LPSTR buffer, BOOL dir_format,
                        BOOL ignore_case );
/* 323: short (8.3) alias of a long name, as GetShortPathName builds it; used by
 * FindFirst/NextFile (cAlternateFileName) and by oslibdos to map such an alias
 * back to the real name. Empty for names that are valid 8.3 names already. */
extern "C" void OdinShortAlias323(LPCSTR name, LPSTR alias)
{
    static int fOff = -1;
    alias[0] = 0;
    if(fOff < 0) {
        const char *e = getenv("ODIN_SHORTALIAS");
        fOff = (e && e[0] == '0'); /* default on, ODIN_SHORTALIAS=0 switches it off */
    }
    if(!fOff && name && name[0] && !DOSFS_ValidDOSName(name, TRUE))
        DOSFS_Hash(name, alias, FALSE, TRUE);
}
static void Alias323(WIN32_FIND_DATAA *fd)
{
    if(fd && !fd->cAlternateFileName[0])
        OdinShortAlias323(fd->cFileName, fd->cAlternateFileName);
}
static void DOSFS_Hash( LPCSTR name, LPSTR buffer, BOOL dir_format,
                        BOOL ignore_case )
{
    static const char invalid_chars[] = INVALID_DOS_CHARS "~.";
    static const char hash_chars[33] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";

    const char *p, *ext;
    char *dst;
    unsigned short hash;
    int i;

    if (dir_format) strcpy( buffer, "           " );

    if (DOSFS_ValidDOSName( name, ignore_case ))
    {
        /* Check for '.' and '..' */
        if (*name == '.')
        {
            buffer[0] = '.';
            if (!dir_format) buffer[1] = buffer[2] = '\0';
            if (name[1] == '.') buffer[1] = '.';
            return;
        }

        /* Simply copy the name, converting to uppercase */

        for (dst = buffer; !IS_END_OF_NAME(*name) && (*name != '.'); name++)
            *dst++ = FILE_toupper(*name);
        if (*name == '.')
        {
            if (dir_format) dst = buffer + 8;
            else *dst++ = '.';
            for (name++; !IS_END_OF_NAME(*name); name++)
                *dst++ = FILE_toupper(*name);
        }
        if (!dir_format) *dst = '\0';
        return;
    }

    /* Compute the hash code of the file name */
    /* If you know something about hash functions, feel free to */
    /* insert a better algorithm here... */
    if (ignore_case)
    {
        for (p = name, hash = 0xbeef; !IS_END_OF_NAME(p[1]); p++)
            hash = (hash<<3) ^ (hash>>5) ^ FILE_tolower(*p) ^ (FILE_tolower(p[1]) << 8);
        hash = (hash<<3) ^ (hash>>5) ^ FILE_tolower(*p); /* Last character*/
    }
    else
    {
        for (p = name, hash = 0xbeef; !IS_END_OF_NAME(p[1]); p++)
            hash = (hash << 3) ^ (hash >> 5) ^ *p ^ (p[1] << 8);
        hash = (hash << 3) ^ (hash >> 5) ^ *p;  /* Last character */
    }

    /* Find last dot for start of the extension */
    for (p = name+1, ext = NULL; !IS_END_OF_NAME(*p); p++)
        if (*p == '.') ext = p;
    if (ext && IS_END_OF_NAME(ext[1]))
        ext = NULL;  /* Empty extension ignored */

    /* Copy first 4 chars, replacing invalid chars with '_' */
    for (i = 4, p = name, dst = buffer; i > 0; i--, p++)
    {
        if (IS_END_OF_NAME(*p) || (p == ext)) break;
        *dst++ = strchr( invalid_chars, *p ) ? '_' : FILE_toupper(*p);
    }
    /* Pad to 5 chars with '~' */
    while (i-- >= 0) *dst++ = '~';

    /* Insert hash code converted to 3 ASCII chars */
    *dst++ = hash_chars[(hash >> 10) & 0x1f];
    *dst++ = hash_chars[(hash >> 5) & 0x1f];
    *dst++ = hash_chars[hash & 0x1f];

    /* Copy the first 3 chars of the extension (if any) */
    if (ext)
    {
        if (!dir_format) *dst++ = '.';
        for (i = 3, ext++; (i > 0) && !IS_END_OF_NAME(*ext); i--, ext++)
            *dst++ = strchr( invalid_chars, *ext ) ? '_' : FILE_toupper(*ext);
    }
    if (!dir_format) *dst = '\0';
}

//******************************************************************************
//******************************************************************************
//******************************************************************************
// Patch 361: the LibreOffice online update check is off by default.
//
// Cause (soff24.log): LibreOffice's UpdateCheckThread calls
// WININET.DLL->InternetGetConnectedStateExW, which the PE WININET.DLL in the
// Odin system directory does not export (error dialog, then a crash in
// UPDCHKLO.DLL). The 32-bit 25.8 branch gets no further updates anyway.
//
// When LibreOffice opens its profile file registrymodifications.xcu (in the
// folder user of its profile) for reading, an item is added once that sets
// AutoCheckEnabled and AutoDownloadEnabled of the job UpdateCheck to false.
// A missing file is created. If the file already has an UpdateCheck entry
// (the user changed it under Tools > Options > Online Update, LibreOffice
// writes that itself) it is left alone. ODIN_LOUPDATE=0 switches this off.
//******************************************************************************
static const char lo361Head[] =
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<oor:items xmlns:oor=\"http://openoffice.org/2001/registry\""
  " xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
  " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n";
static const char lo361End[] = "</oor:items>";
static const char lo361Items[] =
  "<item oor:path=\"/org.openoffice.Office.Jobs/Jobs/org.openoffice.Office.Jobs:Job['UpdateCheck']/Arguments\">"
  "<prop oor:name=\"AutoCheckEnabled\" oor:op=\"fuse\" oor:type=\"xs:boolean\"><value>false</value></prop></item>\n"
  "<item oor:path=\"/org.openoffice.Office.Jobs/Jobs/org.openoffice.Office.Jobs:Job['UpdateCheck']/Arguments\">"
  "<prop oor:name=\"AutoDownloadEnabled\" oor:op=\"fuse\" oor:type=\"xs:boolean\"><value>false</value></prop></item>\n";

// old == NULL: the file does not exist yet. Otherwise old is NUL-terminated and
// has oldLen bytes. Returns a malloc'ed new content, or NULL when nothing is to be done.
static char *lo361Build(const char *old, DWORD oldLen, DWORD *outLen)
{
  const char *last = NULL, *p;
  char *out;
  DWORD pre, items = (DWORD)sizeof(lo361Items) - 1;

  if (!old) {
    DWORD hl = (DWORD)sizeof(lo361Head) - 1, el = (DWORD)sizeof(lo361End) - 1;
    out = (char *)malloc(hl + items + el + 2);
    if (!out) return NULL;
    memcpy(out, lo361Head, hl);
    memcpy(out + hl, lo361Items, items);
    memcpy(out + hl + items, lo361End, el);
    out[hl + items + el] = '\n';
    *outLen = hl + items + el + 1;
    return out;
  }
  if (strstr(old, "UpdateCheck")) return NULL;
  for (p = old; (p = strstr(p, lo361End)) != NULL; p += sizeof(lo361End) - 1) last = p;
  if (!last) return NULL;
  pre = (DWORD)(last - old);
  out = (char *)malloc(oldLen + items + 1);
  if (!out) return NULL;
  memcpy(out, old, pre);
  memcpy(out + pre, lo361Items, items);
  memcpy(out + pre + items, last, oldLen - pre);
  *outLen = oldLen + items;
  return out;
}

static int lo361Write(LPCSTR path, const char *buf, DWORD len)
{
  DWORD done = 0;
  HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) return 0;
  if (!WriteFile(h, buf, len, &done, NULL)) done = 0;
  CloseHandle(h);
  return done == len;
}

static void Lo361Defaults(LPCSTR name)
{
  static volatile int busy = 0, done = 0;
  static const char tail[] = "\\user\\registrymodifications.xcu";
  char norm[1024], tmp[1100];
  size_t n, i;
  const char *env;
  HANDLE h;
  char *buf = NULL, *out = NULL;
  DWORD size = 0, got = 0, outLen = 0;
  int isNew = 0;

  if (done || busy) return;
  n = strlen(name);
  if (n <= sizeof(tail) - 1 || n >= sizeof(norm)) return;
  for (i = 0; i <= n; i++) {
    char c = name[i];
    if (c == '/') c = '\\';
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    norm[i] = c;
  }
  if (strcmp(norm + n - (sizeof(tail) - 1), tail) != 0) return;
  if (!strstr(norm, "\\libreoffice")) return;

  busy = 1;
  done = 1;
  env = getenv("ODIN_LOUPDATE");
  if (env && env[0] == '0') { OdinTrace("LOU361-off", name, 0, 0); busy = 0; return; }

  h = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    DWORD err = GetLastError();
    if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
      OdinTrace("LOU361-open-err", name, err, 0);
      busy = 0;
      return;
    }
    isNew = 1;
  } else {
    size = GetFileSize(h, NULL);
    if (size == (DWORD)-1 || size > 16UL * 1024 * 1024) {
      OdinTrace("LOU361-size", name, size, 0);
      CloseHandle(h);
      busy = 0;
      return;
    }
    buf = (char *)malloc(size + 1);
    if (!buf || !ReadFile(h, buf, size, &got, NULL)) got = 0xFFFFFFFFUL;
    CloseHandle(h);
    if (got != size) {
      OdinTrace("LOU361-read-err", name, size, got);
      free(buf);
      busy = 0;
      return;
    }
    buf[size] = 0;
  }

  out = lo361Build(isNew ? NULL : buf, size, &outLen);
  if (!out) {
    OdinTrace("LOU361-has", name, size, 0);   // entry exists, or not a profile file we know
  } else {
    if (isNew) {
      // create the folders of the profile (the drive part "X:\" is skipped)
      strcpy(tmp, name);
      for (i = 3; tmp[i]; i++) {
        if (tmp[i] == '\\' || tmp[i] == '/') {
          char c = tmp[i];
          tmp[i] = 0;
          CreateDirectoryA(tmp, NULL);
          tmp[i] = c;
        }
      }
      if (lo361Write(name, out, outLen)) OdinTrace("LOU361-new", name, outLen, 0);
      else OdinTrace("LOU361-new-err", name, GetLastError(), 0);
    } else {
      if (strlen(name) + 12 < sizeof(tmp)) {
        strcpy(tmp, name);
        strcat(tmp, ".odin361");
        if (lo361Write(tmp, out, outLen) &&
            MoveFileExA(tmp, name, MOVEFILE_REPLACE_EXISTING))
          OdinTrace("LOU361-add", name, size, outLen);
        else {
          OdinTrace("LOU361-add-err", name, GetLastError(), 0);
          DeleteFileA(tmp);
        }
      }
    }
    free(out);
  }
  free(buf);
  busy = 0;
}

extern "C" BOOL WIN32API OdinInstallerCompat(void);   // directory.cpp
extern "C" { char odin389Name[4][260]; unsigned long odin389Err[4], odin389Acc[4]; unsigned odin389Idx; }
HANDLE WIN32API CreateFileA(LPCSTR lpszName, DWORD fdwAccess, DWORD fdwShareMode,
                            LPSECURITY_ATTRIBUTES lpsa, DWORD fdwCreate,
                            DWORD  fdwAttrsAndFlags, HANDLE hTemplateFile)
{
  DWORD effectiveAttrs = fdwAttrsAndFlags;
  const char *pszCompat = OdinInstallerCompat() ? "1" : NULL;   // setup programs only
  const char *pszBase = lpszName;
  const char *pszSlash;

  /* patch 361: LibreOffice's profile file is opened for reading -> update check off by default */
  if (lpszName && (fdwAccess & GENERIC_READ) && !(fdwAccess & GENERIC_WRITE) &&
      fdwCreate != CREATE_NEW && fdwCreate != CREATE_ALWAYS && fdwCreate != TRUNCATE_EXISTING)
    Lo361Defaults(lpszName);

  /*
   * Office 95 setup's MSCREATE.DIR file-system probe uses CREATE_ALWAYS
   * with FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN.  Repeating the
   * same probe can then fail with ERROR_ACCESS_DENIED because the previous
   * probe left its own file read-only.  In the explicitly opted-in private
   * Windows directory test only, keep HIDDEN but omit READONLY when creating
   * the marker.  No other files or applications are affected.
   *
   * Remove this compatibility workaround after fixing the underlying
   * attribute behavior or confirming it against native Win32.
   */
  if (lpszName && pszCompat && pszCompat[0] &&
      fdwCreate == CREATE_ALWAYS &&
      (fdwAccess & GENERIC_WRITE) &&
      (fdwAttrsAndFlags & FILE_ATTRIBUTE_READONLY)) {
    pszSlash = strrchr(lpszName, '\\');
    if (pszSlash) pszBase = pszSlash + 1;
    pszSlash = strrchr(pszBase, '/');
    if (pszSlash) pszBase = pszSlash + 1;
    if (strlen(pszBase) == 12 &&
        (pszBase[0] == 'M' || pszBase[0] == 'm') &&
        (pszBase[1] == 'S' || pszBase[1] == 's') &&
        (pszBase[2] == 'C' || pszBase[2] == 'c') &&
        (pszBase[3] == 'R' || pszBase[3] == 'r') &&
        (pszBase[4] == 'E' || pszBase[4] == 'e') &&
        (pszBase[5] == 'A' || pszBase[5] == 'a') &&
        (pszBase[6] == 'T' || pszBase[6] == 't') &&
        (pszBase[7] == 'E' || pszBase[7] == 'e') &&
        pszBase[8] == '.' &&
        (pszBase[9] == 'D' || pszBase[9] == 'd') &&
        (pszBase[10] == 'I' || pszBase[10] == 'i') &&
        (pszBase[11] == 'R' || pszBase[11] == 'r')) {
      effectiveAttrs &= ~FILE_ATTRIBUTE_READONLY;
      OdinTrace("O95-ReadonlyCompat", lpszName,
                fdwAttrsAndFlags, effectiveAttrs);
      /* A marker left read-only by an earlier setup run (or an earlier Odin
         without this workaround) can't be replaced either: clear it first. */
      {
        DWORD oldAttr = O32_GetFileAttributes((LPSTR)lpszName);
        if (oldAttr != (DWORD)-1 && (oldAttr & FILE_ATTRIBUTE_READONLY) &&
            !(oldAttr & FILE_ATTRIBUTE_DIRECTORY))
        {
          O32_SetFileAttributes(lpszName, oldAttr & ~FILE_ATTRIBUTE_READONLY);
          OdinTrace("O95-ReadonlyCleared", lpszName, oldAttr, 0);
        }
      }
    }
  }

  dprintf(("CreateFileA %s", lpszName));
  HANDLE hRes = HMCreateFile(lpszName,
                      fdwAccess,
                      fdwShareMode,
                      lpsa,
                      fdwCreate,
                      effectiveAttrs,
                      hTemplateFile);
  OdinTrace("CreateFile", lpszName, (DWORD)hRes, (hRes == INVALID_HANDLE_VALUE) ? GetLastError() : fdwAccess);
  if(hRes == INVALID_HANDLE_VALUE && lpszName) {   /* patch 389: last failed opens, for the abort log */
    DWORD err389 = GetLastError();
    unsigned i = (odin389Idx++) & 3, k;
    for(k = 0; k < 259 && lpszName[k]; k++) odin389Name[i][k] = lpszName[k];
    odin389Name[i][k] = 0; odin389Err[i] = err389; odin389Acc[i] = fdwAccess;
    SetLastError(err389);
  }
  /* Retain diagnostics for Office 95 probe. */
  if (lpszName && strstr(lpszName, "MSCREATE.DIR")) {
    OdinTrace("O95-CreateAccessShare", lpszName, fdwAccess, fdwShareMode);
    OdinTrace("O95-CreateModeFlags", lpszName, fdwCreate, fdwAttrsAndFlags);
  }
  return hRes;
}

//******************************************************************************
//******************************************************************************
HANDLE WIN32API CreateFileW(LPCWSTR lpszName, DWORD fdwAccess, DWORD fdwShareMode,
                            LPSECURITY_ATTRIBUTES lpsa, DWORD fdwCreate,
                            DWORD fdwAttrsAndFlags, HANDLE hTemplateFile)
{
  HANDLE rc;
  char  *astring;

  astring = UnicodeToAsciiString((LPWSTR)lpszName);
  rc = CreateFileA(astring, fdwAccess, fdwShareMode,
                   lpsa, fdwCreate, fdwAttrsAndFlags,
                   hTemplateFile);
  FreeAsciiString(astring);
  return(rc);
}
//******************************************************************************
//******************************************************************************
HANDLE WINAPI FindFirstFileA(LPCSTR lpFileName, WIN32_FIND_DATAA *lpFindFileData)
{
  return FindFirstFileExA(lpFileName, FindExInfoStandard, lpFindFileData,
                          FindExSearchNameMatch, NULL, 0);
}
/*****************************************************************************
 * Name      : HANDLE WIN32API FindFirstFileExA
 * Purpose   : The FindFirstFileExA function searches a directory for a file
 *             whose name and attributes match those specified in the
 *             function call.
 * Parameters: LPCSTR lpFileName                 pointer to the name of the file
 *                                               to search for
 *             FINDEX_INFO_LEVELS fInfoLevelId   information level of the returned data
 *             LPVOID lpFindFileData             pointer to the returned information
 *             FINDEX_SEARCH_OPS fSearchOp       type of filtering to perform
 *             LPVOID lpSearchFilter             pointer to search criteria
 *             DWORD dwAdditionalFlags           additional search control flags
 * Variables :
 * Result    : If the function succeeds, the return value is a search handle
 *             that can be used in a subsequent call to the FindNextFile or
 *             FindClose functions.
 *             If the function fails, the return value is INVALID_HANDLE_VALUE
 * Remark    :
 * Status    :
 *
 * Author    : SvL
 *****************************************************************************/
HANDLE WIN32API FindFirstFileExA(LPCSTR lpFileName, FINDEX_INFO_LEVELS fInfoLevelId,
                                 LPVOID lpFindFileData,
                                 FINDEX_SEARCH_OPS fSearchOp,
                                 LPVOID lpSearchFilter,
                                 DWORD dwAdditionalFlags)
{
  HANDLE hFind;

    //FindExInfoBasic (1, Windows 7) is FindExInfoStandard without the short
    //name; FIND_FIRST_EX_CASE_SENSITIVE (1) and FIND_FIRST_EX_LARGE_FETCH (2)
    //are hints. Chromium lists directories this way; refusing it made every
    //LevelDB database fail ("Could not open/read directory": IndexedDB, GCM).
    if((DWORD)fInfoLevelId == 1) fInfoLevelId = FindExInfoStandard;
    dwAdditionalFlags &= ~3;

    if(lpFileName == NULL || lpFindFileData == NULL || lpSearchFilter != NULL)
    {
        dprintf(("!ERROR!: invalid parameter(s)"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    if(fSearchOp == FindExSearchLimitToDevices) {
        dprintf(("!ERROR!: FindExSearchLimitToDevices not implemented"));
        SetLastError(ERROR_NOT_SUPPORTED);
        return INVALID_HANDLE_VALUE;
    }
    else
    if(fSearchOp == FindExSearchLimitToDirectories) {
        //NOTE: According to the SDK docs we are allowed to silently ignore this option
        dprintf(("!WARNING!: FindExSearchLimitToDirectories IGNORED"));
        fSearchOp = FindExSearchNameMatch;
    }
    if(dwAdditionalFlags != 0) {
        dprintf(("!ERROR!: options not implemented 0x%08x 0x%08lx\n", fSearchOp, dwAdditionalFlags ));
        SetLastError(ERROR_NOT_SUPPORTED);
        return INVALID_HANDLE_VALUE;
    }

    dprintf(("FindFirstFileExA %s %x %x %x %x %x", lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags));

    switch(fInfoLevelId)
    {
    case FindExInfoStandard:
    {
        char  *filename;
        int    namelen;

        //Strip the backslash if 'x:\'. This function is supposed
        //to work in that case, but fail with 'x:\directory\'
        namelen = strlen(lpFileName);
        if(namelen == 3 && lpFileName[1] == ':' && lpFileName[2] == '\\')
        {
            filename = (char *)alloca(namelen+1);
            strcpy(filename, lpFileName);
            filename[namelen-1] = 0;
        }
        else
            filename = (char *)lpFileName;

        hFind = (HANDLE)OSLibDosFindFirst(filename, (WIN32_FIND_DATAA *)lpFindFileData);
        if(hFind != INVALID_HANDLE_VALUE) Alias323((WIN32_FIND_DATAA *)lpFindFileData);
        OdinTrace(hFind == INVALID_HANDLE_VALUE ? "FindFirst-FAIL" : "FindFirst", filename,
                  (DWORD)hFind, (hFind == INVALID_HANDLE_VALUE) ? GetLastError() : 0);
        if(hFind != INVALID_HANDLE_VALUE) { /* 320 (diagnostic): what the caller gets back */
            WIN32_FIND_DATAA *fd320 = (WIN32_FIND_DATAA *)lpFindFileData;
            OdinTrace("FF320-name", fd320->cFileName, fd320->dwFileAttributes, fd320->nFileSizeLow);
            OdinTrace("FF320-alt", fd320->cAlternateFileName, fd320->ftLastWriteTime.dwHighDateTime,
                      fd320->ftLastWriteTime.dwLowDateTime);
        }
        return hFind;
    }

    default: //should never happen
        dprintf(("!ERROR! unsupported fInfoLevelId"));
        SetLastError(ERROR_INVALID_PARAMETER);
        break;
    }
    return INVALID_HANDLE_VALUE;
}
//******************************************************************************
//******************************************************************************
HANDLE WINAPI FindFirstFileW(LPCWSTR lpFileName, WIN32_FIND_DATAW *lpFindFileData)
{
    return FindFirstFileExW(lpFileName, FindExInfoStandard, lpFindFileData,
                            FindExSearchNameMatch, NULL, 0);
}
/*****************************************************************************
 * Name      : HANDLE WIN32API FindFirstFileExW
 * Purpose   : The FindFirstFileExW function searches a directory for a file
 *             whose name and attributes match those specified in the
 *             function call.
 * Parameters: LPCWSTR lpFileName                pointer to the name of the file
 *                                               to search for
 *             FINDEX_INFO_LEVELS fInfoLevelId   information level of the returned data
 *             LPVOID lpFindFileData             pointer to the returned information
 *             FINDEX_SEARCH_OPS fSearchOp       type of filtering to perform
 *             LPVOID lpSearchFilter             pointer to search criteria
 *             DWORD dwAdditionalFlags           additional search control flags
 * Variables :
 * Result    : If the function succeeds, the return value is a search handle
 *             that can be used in a subsequent call to the FindNextFile or
 *             FindClose functions.
 *             If the function fails, the return value is INVALID_HANDLE_VALUE
 * Remark    :
 * Status    :
 *
 * Author    : Wine
 *****************************************************************************/
HANDLE WIN32API FindFirstFileExW(LPCWSTR lpFileName,
                                 FINDEX_INFO_LEVELS fInfoLevelId,
                                 LPVOID lpFindFileData,
                                 FINDEX_SEARCH_OPS fSearchOp,
                                 LPVOID lpSearchFilter,
                                 DWORD dwAdditionalFlags)
{
    HANDLE handle;
    WIN32_FIND_DATAA dataA;
    LPVOID _lpFindFileData;
    LPSTR pathA;

    if((DWORD)fInfoLevelId == 1) fInfoLevelId = FindExInfoStandard;   //FindExInfoBasic
    dwAdditionalFlags &= ~3;
    switch(fInfoLevelId)
    {
      case FindExInfoStandard:
        {
          _lpFindFileData = &dataA;
        }
        break;
      default:
        dprintf(("!ERROR! unsupported fInfoLevelId"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    pathA = HEAP_strdupWtoA( GetProcessHeap(), 0, lpFileName );
    handle = FindFirstFileExA(pathA, fInfoLevelId, _lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
    HeapFree( GetProcessHeap(), 0, pathA );
    if (handle == INVALID_HANDLE_VALUE) return handle;

    switch(fInfoLevelId)
    {
      case FindExInfoStandard:
        {
          WIN32_FIND_DATAW *dataW = (WIN32_FIND_DATAW*) lpFindFileData;
          dataW->dwFileAttributes = dataA.dwFileAttributes;
          dataW->ftCreationTime   = dataA.ftCreationTime;
          dataW->ftLastAccessTime = dataA.ftLastAccessTime;
          dataW->ftLastWriteTime  = dataA.ftLastWriteTime;
          dataW->nFileSizeHigh    = dataA.nFileSizeHigh;
          dataW->nFileSizeLow     = dataA.nFileSizeLow;
          MultiByteToWideChar( CP_ACP, 0, dataA.cFileName, -1,
                               dataW->cFileName, sizeof(dataW->cFileName)/sizeof(WCHAR) );
          MultiByteToWideChar( CP_ACP, 0, dataA.cAlternateFileName, -1,
                               dataW->cAlternateFileName,
                               sizeof(dataW->cAlternateFileName)/sizeof(WCHAR) );
        }
        break;
    }
    return handle;
}
//******************************************************************************
// internal function for faster access (SHELL32)
//******************************************************************************
HANDLE WIN32API FindFirstFileMultiA(LPCSTR lpFileName,
                                    WIN32_FIND_DATAA * lpFindFileData,
                                    DWORD * count)
{
    dprintf(("FindFirstFileMultiA %s %x %x", lpFileName, lpFindFileData, count));
    return (HANDLE)OSLibDosFindFirstMulti(lpFileName,lpFindFileData,count);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FindNextFileA(HANDLE hFindFile, WIN32_FIND_DATAA * lpFindFileData)
{
    BOOL rc = OSLibDosFindNext(hFindFile,lpFindFileData);
    if(rc) Alias323(lpFindFileData);
    return rc;
}
//******************************************************************************
// internal function for faster access (SHELL32)
//******************************************************************************
BOOL WIN32API FindNextFileMultiA(HANDLE hFindFile, WIN32_FIND_DATAA * lpFindFileData,
              DWORD *count)
{
    dprintf(("FindNextFileMultiA %x %x %x", hFindFile, lpFindFileData, count));
    return OSLibDosFindNextMulti(hFindFile,lpFindFileData,count);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FindNextFileW(HANDLE hFindFile, WIN32_FIND_DATAW * lpFindFileData)
{
  WIN32_FIND_DATAA wfda;
  BOOL             rc;

  rc = OSLibDosFindNext(hFindFile,&wfda);
  if(rc) Alias323(&wfda);

  if(rc == 0) {
        memset(lpFindFileData, 0, sizeof(WIN32_FIND_DATAW));
  }
  else {
        // convert back the result structure
        memcpy(lpFindFileData,
               &wfda,
               sizeof(WIN32_FIND_DATAA));

        lstrcpynAtoW (lpFindFileData->cFileName,
                      wfda.cFileName,
                      sizeof(wfda.cFileName));

        lstrcpynAtoW (lpFindFileData->cAlternateFileName,
                      wfda.cAlternateFileName,
                      sizeof(wfda.cAlternateFileName));
  }
  return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FindClose(HANDLE hFindFile)
{
  return OSLibDosFindClose(hFindFile);
}
//******************************************************************************
//******************************************************************************
INT WIN32API CompareFileTime(FILETIME * lpft1, FILETIME * lpft2)
{
   if (lpft1 == NULL || lpft2 == NULL) {
       SetLastError(ERROR_INVALID_PARAMETER);
       return -1;
   }

   if(lpft1->dwHighDateTime > lpft2->dwHighDateTime)
       return 1;

   if(lpft1->dwHighDateTime < lpft2->dwHighDateTime)
       return -1;

   if(lpft1->dwLowDateTime > lpft2->dwLowDateTime)
       return 1;

   if(lpft1->dwLowDateTime < lpft2->dwLowDateTime)
       return -1;

   return 0; //equal
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API CopyFileA(LPCSTR arg1, LPCSTR arg2, BOOL arg3)
{
    dprintf(("CopyFileA %s %s %d", arg1, arg2, arg3));
  BOOL rc277 = OSLibDosCopyFile(arg1, arg2, arg3);
  DWORD err722 = GetLastError();
  OdinTrace("CPY277", arg2, rc277, err722);
  if(!rc277) {
      //Patch 722: flag of the caller and attributes of the existing target
      OdinTrace("CPY722-fail", arg2, arg3, GetFileAttributesA(arg2));
      SetLastError(err722);
  }
  return rc277;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API CopyFileW(LPCWSTR arg1, LPCWSTR arg2, BOOL arg3)
{
  BOOL  rc;
  char *astring1, *astring2;

  astring1 = UnicodeToAsciiString((LPWSTR)arg1);
  astring2 = UnicodeToAsciiString((LPWSTR)arg2);
  rc = CopyFileA(astring1, astring2, arg3);
  FreeAsciiString(astring2);
  FreeAsciiString(astring1);
  return(rc);
}
/*****************************************************************************
 * Name      : BOOL WIN32API CopyFileExA
 * Purpose   : The CopyFileExA function copies an existing file to a new file.
 *             This function preserves extended attributes, OLE structured
 *             storage, NTFS alternate data streams, and file attributes.
 *             Security attributes for the existing file are not copied to
 *             the new file.
 * Parameters: LPCSTR lpExistingFileName   pointer to name of an existing file
 *             LPCSTR lpNewFileName        pointer to filename to copy to
 *             LPPROGRESS_ROUTINE lpProgressRoutine  pointer to the callback function
 *             LPVOID lpData               to be passed to the callback function
 *             LPBOOL pbCancel     flag that can be used to cancel the operation
 *             DWORD dwCopyFlags   flags that specify how the file is copied
 * Variables :
 * Result    : f the function succeeds, the return value is nonzero.
 *             If the function fails, the return value is zero.
 *             To get extended error information call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Markus Montkowski [Thu, 1998/05/19 11:46]
 *****************************************************************************/

BOOL WIN32API CopyFileExA( LPCSTR             lpExistingFileName,
                           LPCSTR             lpNewFileName,
                           LPPROGRESS_ROUTINE lpProgressRoutine,
                           LPVOID             lpData,
                           LPBOOL             pbCancel,
                           DWORD              dwCopyFlags)
{

  dprintf(("KERNEL32: CopyFileExA(%08x,%08x,%08x,%08x,%08x,%08x) not properly implemented\n",
           lpExistingFileName,
           lpNewFileName,
           lpProgressRoutine,
           lpData,
           pbCancel,
           dwCopyFlags
          ));

  BOOL failIfExists = FALSE;

  /*
   * Interpret the only flag that CopyFile can interpret.
   */
  if((dwCopyFlags & COPY_FILE_FAIL_IF_EXISTS) != 0)
  {
      failIfExists = TRUE;
  }

  return CopyFileA(lpExistingFileName, lpNewFileName, failIfExists);
}


/*****************************************************************************
 * Name      : BOOL WIN32API CopyFileExW
 * Purpose   : The CopyFileExW function copies an existing file to a new file.
 *             This function preserves extended attributes, OLE structured
 *             storage, NTFS alternate data streams, and file attributes.
 *             Security attributes for the existing file are not copied to
 *             the new file.
 * Parameters: LPCWSTR lpExistingFileName   pointer to name of an existing file
 *             LPCWSTR lpNewFileName        pointer to filename to copy to
 *             LPPROGRESS_ROUTINE lpProgressRoutine  pointer to the callback function
 *             LPVOID lpData               to be passed to the callback function
 *             LPBOOL pbCancel     flag that can be used to cancel the operation
 *             DWORD dwCopyFlags   flags that specify how the file is copied
 * Variables :
 * Result    : f the function succeeds, the return value is nonzero.
 *             If the function fails, the return value is zero.
 *             To get extended error information call GetLastError.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Markus Montkowski [Thu, 1998/05/19 11:46]
 *****************************************************************************/

BOOL WIN32API CopyFileExW( LPCWSTR            lpExistingFileName,
                           LPCWSTR            lpNewFileName,
                           LPPROGRESS_ROUTINE lpProgressRoutine,
                           LPVOID             lpData,
                           LPBOOL             pbCancel,
                           DWORD              dwCopyFlags)
{
    LPSTR sourceA = HEAP_strdupWtoA( GetProcessHeap(), 0, lpExistingFileName );
    LPSTR destA   = HEAP_strdupWtoA( GetProcessHeap(), 0, lpNewFileName );

    BOOL ret = CopyFileExA(sourceA,
                           destA,
                           lpProgressRoutine,
                           lpData,
                           pbCancel,
                           dwCopyFlags);

    HeapFree( GetProcessHeap(), 0, sourceA );
    HeapFree( GetProcessHeap(), 0, destA );

    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DeleteFileA(LPCSTR lpszFile)
{
 BOOL rc;

#if 0
  if((strstr(lpszFile, "odin32_") || strstr(lpszFile, "pe_")) && strstr(lpszFile, ".log")) {
      return TRUE;
  }
#endif

  if(lpszFile == NULL) {
      SetLastError(ERROR_INVALID_PARAMETER); //??
      return FALSE;
  }
  //If the app is deleting a shellink file (.lnk), then we must delete the WPS object
  if(OSLibIsShellLink((LPSTR)lpszFile))
  {
      OSLibWinDeleteObject((LPSTR)lpszFile);
  }

  rc = OSLibDosDelete((LPSTR)lpszFile);
  if(!rc) {
    dprintf(("DeleteFileA %s returned FALSE; last error %x", lpszFile, GetLastError()));
    if(GetLastError() == ERROR_BAD_UNIT) {
      return TRUE;
    }
  }
  else  dprintf(("DeleteFileA %s", lpszFile));

  return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API DeleteFileW(LPCWSTR arg1)
{
    OdinTraceW("DeleteFileW", arg1, 0, 0);
  BOOL  rc;
  char *astring;

  astring = UnicodeToAsciiString((LPWSTR)arg1);
  rc = DeleteFileA(astring);
  FreeAsciiString(astring);
  return(rc);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetTempFileNameA(LPCSTR lpPathName, LPCSTR lpPrefixString,
                               UINT uUnique, LPSTR lpTempFileName)
{
    // Own implementation (as in Wine): Open32's version failed for "C:\\"
    // and made Paint Shop Pro report every folder as read-only.
    char  szName[MAX_PATH + 16];
    char *p;
    UINT  unique, num, len, tries;

    dprintf(("GetTempFileNameA %s %s", lpPathName, lpPrefixString));
    if(!lpPathName || !lpTempFileName) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    len = strlen(lpPathName);
    if(len > MAX_PATH - 14) {
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return 0;
    }
    strcpy(szName, lpPathName);
    if(len == 0 || (szName[len-1] != '\\' && szName[len-1] != '/')) {
        szName[len++] = '\\';
        szName[len]   = 0;
    }
    if(lpPrefixString) {
        strncat(szName, lpPrefixString, 3);
    }
    p = szName + strlen(szName);

    unique = uUnique & 0xFFFF;
    if(unique) {
        sprintf(p, "%X.TMP", unique);
    }
    else {
        num = GetTickCount() & 0xFFFF;
        if(!num) num = 1;
        unique = 0;
        for(tries = 0; tries < 0x10000; tries++) {
            HANDLE h;
            sprintf(p, "%X.TMP", num);
            h = CreateFileA(szName, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, 0);
            if(h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                unique = num;
                break;
            }
            DWORD err = GetLastError();
            if(err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS &&
               err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED)
                break;
            if(err == ERROR_ACCESS_DENIED && tries > 16) break;  /* really not writable */
            if(++num > 0xFFFF) num = 1;
        }
    }
    OdinTrace("TempFileName", szName, unique, unique ? 0 : GetLastError());
    if(!unique) return 0;
    strcpy(lpTempFileName, szName);
    dprintf(("GetTempFileNameA: returns %d (%s)\n", unique, lpTempFileName));
    return unique;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetTempFileNameW(LPCWSTR lpPathName, LPCWSTR lpPrefixString,
                               UINT uUnique, LPWSTR lpTempFileName)
{
  char *asciipath, *asciiprefix;
  char *asciitemp = (char *)malloc(MAX_PATH+1);
  UINT rc;

  asciipath   = UnicodeToAsciiString((LPWSTR)lpPathName);
  asciiprefix = UnicodeToAsciiString((LPWSTR)lpPrefixString);
  rc = GetTempFileNameA(asciipath, asciiprefix, uUnique, asciitemp);
  if(rc)      AsciiToUnicode(asciitemp, lpTempFileName);
  FreeAsciiString(asciiprefix);
  FreeAsciiString(asciipath);
  free(asciitemp);
  return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ReadFile(HANDLE hFile, PVOID pBuffer, DWORD dwLength,
                       PDWORD lpNumberOfBytesRead, LPOVERLAPPED lpOverlapped)
{
  if(lpNumberOfBytesRead) *lpNumberOfBytesRead = 0;
  if(dwLength == 0) {
      dprintf(("!WARNING!: Nothing to do"));
      //TODO: should we fail here instead?? (wine doesn't)
      return TRUE;
  }
  BOOL rc = HMReadFile(hFile,
                       pBuffer,
                       dwLength,
                       lpNumberOfBytesRead,
                       lpOverlapped, NULL);
  return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ReadFileEx(HANDLE       hFile,
                         LPVOID       lpBuffer,
                         DWORD        nNumberOfBytesToRead,
                         LPOVERLAPPED lpOverlapped,
                         LPOVERLAPPED_COMPLETION_ROUTINE  lpCompletionRoutine)
{
  if(nNumberOfBytesToRead == 0) {
      dprintf(("!WARNING!: Nothing to do"));
      //TODO: should we fail here instead?? (wine doesn't)
      return TRUE;
  }
  if(!lpOverlapped || !lpCompletionRoutine) {
      dprintf(("!WARNING!: !lpOverlapped || !lpCompletionRoutine"));
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }
  //SDK docs say ReadFileEx will fail if this condition is true
  if(GetFileType(hFile) == FILE_TYPE_PIPE && (lpOverlapped->Offset || lpOverlapped->OffsetHigh)) {
      dprintf(("!WARNING!: lpOverlapped->Offset & lpOverlapped->OffsetHigh must be ZERO for named pipes"));
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }
  return (HMReadFile(hFile,
                     lpBuffer,
                     nNumberOfBytesToRead, NULL,
                     lpOverlapped, lpCompletionRoutine));
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API WriteFile(HANDLE hFile, LPCVOID buffer, DWORD nrbytes,
                        LPDWORD nrbyteswritten, LPOVERLAPPED lpOverlapped)
{
    OdinTrace("WriteFile", NULL, (DWORD)hFile, nrbytes);
  {   //patch 370 (diagnostic): text written to stdout/stderr goes into the trace line by line
      //(LibreOffice's Python writes its fatal error there one byte at a time)
      static char  line370[256];
      static int   len370 = 0, lines370 = 0;
      static HANDLE h370 = 0;
      if(buffer && nrbytes && lines370 < 300 &&
         (hFile == GetStdHandle(STD_ERROR_HANDLE) || hFile == GetStdHandle(STD_OUTPUT_HANDLE)))
      {
          const char *b = (const char *)buffer;
          DWORD i;
          if(h370 != hFile && len370) {
              line370[len370] = 0; OdinTrace("STDIO370", line370, (DWORD)h370, len370); lines370++; len370 = 0;
          }
          h370 = hFile;
          for(i = 0; i < nrbytes && i < 4096; i++) {
              char c = b[i];
              if(c == '\n' || len370 >= (int)sizeof(line370) - 1) {
                  line370[len370] = 0;
                  OdinTrace("STDIO370", line370, (DWORD)hFile, len370);
                  lines370++;
                  len370 = 0;
                  if(c == '\n') continue;
              }
              if(c != '\r') line370[len370++] = c ? c : '.';
          }
      }
  }
  if(nrbyteswritten) *nrbyteswritten = 0;
  if(nrbytes == 0) {
      dprintf(("!WARNING!: Nothing to do"));
      //TODO: should we fail here instead?? (wine doesn't)
      return TRUE;
  }

  return (HMWriteFile(hFile,
                      buffer,
                      nrbytes,
                      nrbyteswritten,
                      lpOverlapped, NULL));
}
/*****************************************************************************
 * Name      : BOOL WriteFileEx
 * Purpose   : The WriteFileEx function writes data to a file. It is designed
 *             solely for asynchronous operation, unlike WriteFile, which is
 *             designed for both synchronous and asynchronous operation.
 *             WriteFileEx reports its completion status asynchronously,
 *             calling a specified completion routine when writing is completed
 *             and the calling thread is in an alertable wait state.
 * Parameters: HANDLE       hFile                handle of file to write
 *             LPVOID       lpBuffer             address of buffer
 *             DWORD        nNumberOfBytesToRead number of bytes to write
 *             LPOVERLAPPED lpOverlapped         address of offset
 *             LPOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine address of completion routine
 * Variables :
 * Result    : TRUE / FALSE
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API WriteFileEx(HANDLE       hFile,
                          LPCVOID      lpBuffer,
                          DWORD        nNumberOfBytesToWrite,
                          LPOVERLAPPED lpOverlapped,
                          LPOVERLAPPED_COMPLETION_ROUTINE  lpCompletionRoutine)
{
  if(nNumberOfBytesToWrite == 0) {
      dprintf(("!WARNING!: Nothing to do"));
      //TODO: should we fail here instead?? (wine doesn't)
      return TRUE;
  }
  if(!lpOverlapped || !lpCompletionRoutine) {
      dprintf(("!WARNING!: !lpOverlapped || !lpCompletionRoutine"));
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }
  //SDK docs say WriteFileEx will fail if this condition is true
  if(GetFileType(hFile) == FILE_TYPE_PIPE && (lpOverlapped->Offset || lpOverlapped->OffsetHigh)) {
      dprintf(("!WARNING!: lpOverlapped->Offset & lpOverlapped->OffsetHigh must be ZERO for named pipes"));
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }
  return (HMWriteFile(hFile,
                      (LPVOID)lpBuffer,
                      nNumberOfBytesToWrite, NULL,
                      lpOverlapped, lpCompletionRoutine));
}
//******************************************************************************
//******************************************************************************
static DWORD WIN32API GetFileAttributesA_Impl(LPCSTR lpszFileName)
{
    DWORD rc, error;

    //Disable error popus.
    ULONG oldmode = SetErrorMode(SEM_FAILCRITICALERRORS);

    rc = OSLibGetFileAttributes((LPSTR)lpszFileName);

    SetErrorMode(oldmode);

    //SvL: Open32 returns FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_NORMAL for
    //     directories whereas NT 4 (SP6) only returns FILE_ATTRIBUTE_DIRECTORY
    if(rc != -1 && (rc & FILE_ATTRIBUTE_DIRECTORY)) {
        rc = FILE_ATTRIBUTE_DIRECTORY;
    }

#if 0 // need more tests, maybe there is also a better way to hide simulated b:
    if(rc == -1 && lpszFileName != NULL && !strnicmp(lpszFileName, "B:", 2))
    {
      error = GetLastError();
      if(error = ERROR_DISK_CHANGE)
        SetLastError(ERROR_NOT_READY);
      else
        SetLastError(error);
    }
#endif
    dprintf(("KERNEL32:  GetFileAttributes of %s returned %d\n", lpszFileName, rc));
    OdinTrace("FILEATTR-get", lpszFileName, rc, rc == -1 ? GetLastError() : 0);
    if (getenv("ODIN_COMPAT_WINDIR") && rc == (DWORD)-1) {
        DWORD savedError = GetLastError();
        OdinTrace("O95-GetAttrA-FAIL", lpszFileName, savedError, rc);
        SetLastError(savedError);
    }
    return(rc);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetFileAttributesW(LPCWSTR arg1)
{
  DWORD rc;
  char *astring;

  astring = UnicodeToAsciiString((LPWSTR)arg1);
  dprintf(("GetFileAttributesW %s", astring));
  rc = GetFileAttributesA(astring);
  FreeAsciiString(astring);
  return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API SetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes)
{
    BOOL rc;
    DWORD savedError;
    const char *compat = OdinInstallerCompat() ? "1" : NULL;     // setup programs only

    dprintf(("KERNEL32: SetFileAttributes of %s", lpFileName));

    /* 281: Windows ignores attribute bits it does not know (MSI passes 0x8000);
       the OS/2 layer fails with ERROR_INVALID_PARAMETER. Keep READONLY, HIDDEN,
       SYSTEM and ARCHIVE; if nothing is left use NORMAL. */
    DWORD origAttrs281 = dwFileAttributes;
    dwFileAttributes &= (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN |
                         FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE);
    if (!dwFileAttributes) dwFileAttributes = FILE_ATTRIBUTE_NORMAL;

    /* 281: a trailing backslash ("C:\\Config.Msi\\") is accepted by Windows */
    char pathBuf281[MAX_PATH];
    if (lpFileName) {
        size_t l281 = strlen(lpFileName);
        if (l281 > 3 && l281 < sizeof(pathBuf281) && lpFileName[l281-1] == '\\') {
            memcpy(pathBuf281, lpFileName, l281 - 1);
            pathBuf281[l281 - 1] = 0;
            lpFileName = pathBuf281;
        }
    }

    rc = O32_SetFileAttributes(lpFileName, dwFileAttributes);
    savedError = GetLastError();

    /* Office 95 ANSI pathname vs OS/2 CP850 directory name.  Do not claim
       success: retry the real API only for an existing path failure, only
       in the private Office compatibility mode and only when a character
       from the Windows-1252 German umlaut set is actually present. */
    if (!rc && (savedError == ERROR_PATH_NOT_FOUND || savedError == ERROR_FILE_NOT_FOUND) && lpFileName) {   /* 281/285: no compat guard, only reached on failure; 285: umlaut file name (error 2) too */
        size_t pathLen = strlen(lpFileName);
        char *cp850Path = (char *)malloc(pathLen + 1);
        int converted = 0;
        if (cp850Path) {
            size_t i;
            memcpy(cp850Path, lpFileName, pathLen + 1);
            for (i = 0; i < pathLen; ++i) {
                switch ((unsigned char)cp850Path[i]) {
                    case 0xE4: cp850Path[i] = (char)0x84; converted = 1; break; /* ae */
                    case 0xC4: cp850Path[i] = (char)0x8E; converted = 1; break; /* AE */
                    case 0xF6: cp850Path[i] = (char)0x94; converted = 1; break; /* oe */
                    case 0xD6: cp850Path[i] = (char)0x99; converted = 1; break; /* OE */
                    case 0xFC: cp850Path[i] = (char)0x81; converted = 1; break; /* ue */
                    case 0xDC: cp850Path[i] = (char)0x9A; converted = 1; break; /* UE */
                    case 0xDF: cp850Path[i] = (char)0xE1; converted = 1; break; /* sz */
                    default: break;
                }
            }
            if (converted) {
                DWORD originalError = savedError;
                OdinTrace("O95-AttrCP850Retry", lpFileName, dwFileAttributes, originalError);
                rc = O32_SetFileAttributes(cp850Path, dwFileAttributes);
                savedError = GetLastError();
                OdinTrace("O95-AttrCP850Result", cp850Path, (DWORD)rc,
                          rc ? (DWORD)ERROR_SUCCESS : savedError);
            }
            free(cp850Path);
        }
    }
    if (!rc) OdinTrace("ATTR280-FAIL", lpFileName, savedError, origAttrs281);
    if (compat && *compat) {
        OdinTrace("O95-SetAttrA", lpFileName, dwFileAttributes, (DWORD)rc);
        if (!rc) OdinTrace("O95-SetAttrA-FAIL", lpFileName, savedError, 0);
        SetLastError(savedError);
    }
    OdinTrace("FILEATTR-set", lpFileName, dwFileAttributes, rc ? 0 : savedError);
    return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API SetFileAttributesW(LPCWSTR lpFileName, DWORD dwFileAttributes)
{
  char *asciifile;
  BOOL  rc;

  asciifile = UnicodeToAsciiString((LPWSTR)lpFileName);
  rc = SetFileAttributesA(asciifile, dwFileAttributes);
  FreeAsciiString(asciifile);
  return(rc);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetFullPathNameA(LPCSTR lpFileName, DWORD nBufferLength, LPSTR lpBuffer,
                                LPSTR *lpFilePart)
{
    char *ptr, *lpszFileName;
    DWORD rc;

    dprintf(("KERNEL32: GetFullPathName(%s,%d,0x%X)", lpFileName, nBufferLength, lpBuffer));

    lpszFileName = strdup(lpFileName);

    while((ptr = strchr(lpszFileName, '/')) != NULL)
        *ptr = '\\';

    rc = O32_GetFullPathName(lpszFileName, nBufferLength, lpBuffer, lpFilePart);

#ifdef DEBUG
    if (rc > nBufferLength) {
        dprintf(("KERNEL32: GetFullPathName returns %d (needs a bgger buffer)", rc));
    } else if (rc > 0) {
        dprintf(("KERNEL32: GetFullPathName returns %d (%s,%s)", rc, lpBuffer,
                 lpFilePart ? *lpFilePart : NULL));
    }
#endif

    free(lpszFileName);

    return rc;
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetFullPathNameW(LPCWSTR lpFileName, DWORD nBufferLength,
                                LPWSTR lpBuffer, LPWSTR *lpFilePart)
{
 char *astring = NULL, *asciibuffer = NULL, *asciipart = NULL;
 DWORD rc;

  if(nBufferLength) {
      asciibuffer = (char *)malloc(nBufferLength+1);
  }
  astring     = UnicodeToAsciiString((LPWSTR)lpFileName);

  rc = GetFullPathNameA(astring, nBufferLength,
                        asciibuffer, &asciipart);

  if(rc>0 && rc<nBufferLength && asciibuffer)
    AsciiToUnicode(asciibuffer,
                   lpBuffer);

  if(lpFilePart) {
    if (asciipart == NULL)
      *lpFilePart = NULL;
    else
      *lpFilePart = lpBuffer + ((int)asciipart - (int)asciibuffer);
  }

  FreeAsciiString(astring);
  if(asciibuffer) free(asciibuffer);
  return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API MoveFileA(LPCSTR arg1, LPCSTR arg2)
{
    dprintf(("KERNEL32: MoveFileA %s %s", arg1, arg2));
    return OSLibDosMoveFile(arg1, arg2);
}
//******************************************************************************
//******************************************************************************


/*****************************************************************************
 * Name      : MoveFileExA
 * Purpose   : Move or delete a file
 * Parameters: LPCSTR lpExistingFileName
 *             LPCSTR lpNewFileName
 *             DWORD  dwFlags
 * Variables :
 * Result    :
 * Remark    : "delete on system-reboot" feature is not supported!
 * Status    :
 *
 * Author    : Patrick Haller [2001-08-30]
 *****************************************************************************/

BOOL WIN32API MoveFileExA(LPCSTR lpszOldFilename,
                          LPCSTR lpszNewFilename,
                          DWORD fdwFlags)
{
  dprintf(("KERNEL32:  MoveFileExA %s to %s %x, not complete!\n",
           lpszOldFilename,
           lpszNewFilename,
           fdwFlags));

  // this parameter combination is illegal
  if ( (fdwFlags & MOVEFILE_DELAY_UNTIL_REBOOT) &&
       (fdwFlags & MOVEFILE_COPY_ALLOWED) )
  {
    // Note: error code not verified
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  // first, we take care about the special cases
  if (fdwFlags && MOVEFILE_DELAY_UNTIL_REBOOT)
  {
    // We cannot really support this in any other way than
    // to call the IBMCSFLK driver. As the first place I've encountered
    // this call is Microsoft ACMSETUP wanting to replace OLEPRO32.DLL
    // in the ODIN system directory, we are better skipping the call.

    // Anyway, this is only supported under Windows NT
    fdwFlags &= ~MOVEFILE_DELAY_UNTIL_REBOOT;

    // Until we support this, we have to intercept
    // lpszNewFilename == NULL
    if (NULL == lpszNewFilename)
    {
      // try to delete the filename
      dprintf(("KERNEL32-MoveFileExA: trying to delete file [%s], skipped.",
               lpszOldFilename));

      SetLastError( NO_ERROR );
      return TRUE;
    }
  }

  if (fdwFlags && MOVEFILE_COPY_ALLOWED)
  {
    // if lpszOldFilename and lpszNewFilename refer to different
    // volumes, this flag controls if a copy operation is allowed.
  }

  if ((fdwFlags & MOVEFILE_REPLACE_EXISTING) && lpszNewFilename &&
      GetFileAttributesA(lpszNewFilename) != 0xFFFFFFFF)
  {
    // 1 move away the current file,
    // 2 do the current move operation
    // 3 if succesful, delete the backup
    //   otherwise restore the original file
    char szBackup[MAX_PATH + 16];
    BOOL fRet;

    if (strlen(lpszNewFilename) + 8 >= sizeof(szBackup)) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    sprintf(szBackup, "%s.~mv%03x", lpszNewFilename, (unsigned)(GetCurrentThreadId() & 0xfff));
    DeleteFileA(szBackup);
    if (!OSLibDosMoveFile(lpszNewFilename, szBackup)) {
        return FALSE;
    }
    fRet = OSLibDosMoveFile(lpszOldFilename, lpszNewFilename);
    if (fRet) {
        DeleteFileA(szBackup);
    }
    else {
        DWORD dwErr = GetLastError();
        OSLibDosMoveFile(szBackup, lpszNewFilename);
        SetLastError(dwErr);
    }
    return fRet;
  }

  return OSLibDosMoveFile(lpszOldFilename,
                          lpszNewFilename);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API MoveFileW(LPCWSTR lpSrc, LPCWSTR lpDest)
{
  char *asciisrc, *asciidest;
  BOOL  rc;

  asciisrc  = UnicodeToAsciiString((LPWSTR)lpSrc);
  asciidest = UnicodeToAsciiString((LPWSTR)lpDest);
  rc = MoveFileA(asciisrc, asciidest);
  FreeAsciiString(asciisrc);
  FreeAsciiString(asciidest);
  return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API MoveFileExW(LPCWSTR lpSrc, LPCWSTR lpDest, DWORD fdwFlags)
{
  dprintf(("KERNEL32: MoveFileExW %ls to %ls %x",
           lpSrc,
           lpDest,
           fdwFlags));

  char *asciisrc,
       *asciidest;
  BOOL rc;

  asciisrc  = UnicodeToAsciiString((LPWSTR)lpSrc);
  if (NULL != lpDest)
    asciidest = UnicodeToAsciiString((LPWSTR)lpDest);
  else
    asciidest = NULL;

  rc = MoveFileExA(asciisrc,
                   asciidest,
                   fdwFlags);

  if (NULL != asciidest)
    FreeAsciiString(asciidest);

  FreeAsciiString(asciisrc);

  return(rc);
}
//******************************************************************************
//Behaviour in NT 4, SP6:
//- converts long filename to 8.3 short filname (TODO: not yet done here!)
//- fails on volume that doesn't support 8.3 filenames
//- if lpszShortPath 0 or cchBuffer too small -> return required length
//  (INCLUDING 0 terminator)
//- if lpszLongPath == NULL -> ERROR_INVALID_PARAMETER (return 0)
//- if lpszLongPath empty -> proceed as if nothing is wrong
//- does NOT clear the last error if successful!
//- if successful -> return length of string (excluding 0 terminator)
//******************************************************************************
DWORD WIN32API GetShortPathNameA(LPCTSTR lpszLongPath,
                                 LPTSTR lpszShortPath,
                                 DWORD cchBuffer)
{
  char  short_name[MAX_PATHNAME_LEN];  /* Long pathname in Unix format */
  int length, marker = 0;
  LPSTR tmpshortpath,tmplongpath;
  DWORD attr, sp = 0, lp = 0;
  int tmplen, drive;

  dprintf(("KERNEL32:  GetShortPathNameA %s", lpszLongPath));

  if(!lpszLongPath) {
      SetLastError(ERROR_INVALID_PARAMETER);
      return 0;
  }
  if (!lpszLongPath[0]) {
      SetLastError(ERROR_BAD_PATHNAME);
      return 0;
  }

  if ( ( tmpshortpath = (char*) HeapAlloc ( GetProcessHeap(), 0, MAX_PATHNAME_LEN ) ) == NULL ) {
      SetLastError ( ERROR_NOT_ENOUGH_MEMORY );
      return 0;
  }

  if ( ( tmplongpath = (char*) HeapAlloc ( GetProcessHeap(), 0, MAX_PATHNAME_LEN ) ) == NULL ) {
      SetLastError ( ERROR_NOT_ENOUGH_MEMORY );
      return 0;
  }

  lstrcpyA(tmplongpath,lpszLongPath);

  /* check for drive letter */
  if ( lpszLongPath[1] == ':' ) {
      tmpshortpath[0] = lpszLongPath[0];
      tmpshortpath[1] = ':';
      sp = 2;
      lp = 2;
    }

   //todo: check drive validity!

   while ( lpszLongPath[lp] ) {
      marker = 0;
      /* check for path delimiters and reproduce them */
      if ( lpszLongPath[lp] == '\\' || lpszLongPath[lp] == '/' ) {
	if (!sp || tmpshortpath[sp-1]!= '\\')
        {
	    /* strip double "\\" */
	    tmpshortpath[sp] = '\\';
	    sp++;
        }
        tmpshortpath[sp]=0;/*terminate string*/
	lp++;
	continue;
      }

      tmplen = strcspn ( lpszLongPath + lp, "\\/" );
      lstrcpynA ( tmpshortpath+sp, lpszLongPath + lp, tmplen+1 );

      /* Check, if the current element is a valid dos name */
      if ( DOSFS_ValidDOSName ( lpszLongPath + lp, TRUE ) ) {
	sp += tmplen;
	lp += tmplen;
	continue;
      }

      if (tmplongpath[lp + tmplen] == '\\')
      {
         tmplongpath[lp + tmplen] = 0;
         marker = 1;
      }

      attr = GetFileAttributesA(tmplongpath);

      if (attr == -1)
      {
         SetLastError ( ERROR_FILE_NOT_FOUND );
         HeapFree ( GetProcessHeap(), 0, tmpshortpath );
         HeapFree ( GetProcessHeap(), 0, tmplongpath );
         return 0;
      }

      DOSFS_Hash(tmpshortpath+sp, short_name, FALSE, TRUE );

      strcpy( tmpshortpath+sp, short_name);
      sp += strlen ( tmpshortpath+sp );
      if (marker)
         tmplongpath[lp + tmplen] = '\\';
      lp += tmplen;

    }

    tmpshortpath[sp] = 0;

    lstrcpynA ( lpszShortPath, tmpshortpath, cchBuffer );
    dprintf(("returning %s\n", lpszShortPath));
    tmplen = strlen ( lpszShortPath  );

    HeapFree ( GetProcessHeap(), 0, tmpshortpath );
    HeapFree ( GetProcessHeap(), 0, tmplongpath );

    return tmplen;
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetShortPathNameW(LPCWSTR lpszLongPath, LPWSTR lpszShortPath,
                                 DWORD cchBuffer)
{
    LPSTR longpathA, shortpathA;
    DWORD ret = 0;

    longpathA = HEAP_strdupWtoA( GetProcessHeap(), 0, lpszLongPath );
    shortpathA = (LPSTR) HeapAlloc ( GetProcessHeap(), 0, cchBuffer );

    ret = GetShortPathNameA ( longpathA, shortpathA, cchBuffer );
    if (cchBuffer > 0 && !MultiByteToWideChar( CP_ACP, 0, shortpathA, -1, lpszShortPath, cchBuffer ))
        lpszShortPath[cchBuffer-1] = 0;
    HeapFree( GetProcessHeap(), 0, longpathA );
    HeapFree( GetProcessHeap(), 0, shortpathA );

    return ret;
}
//******************************************************************************
//Behaviour in NT 4, SP6: (presumably the same as GetShortPathNameA; TODO check)
//- converts short filename to long filenames (TODO: not yet done here!)
//- if lpszShortPath 0 or cchBuffer too small -> return required length
//  (INCLUDING 0 terminator)
//- if lpszLongPath == NULL -> ERROR_INVALID_PARAMETER (return 0)
//- if lpszLongPath empty -> proceed as if nothing is wrong
//- does NOT clear the last error if successful!
//- if successful -> return length of string (excluding 0 terminator)
//******************************************************************************
DWORD WINAPI GetLongPathNameA( LPCSTR lpszShortPath, LPSTR lpszLongPath,
                               DWORD cchBuffer )
{
  int tmplen;
  char  short_name[MAX_PATHNAME_LEN];  /* Long pathname in Unix format */
  WIN32_FIND_DATAA FindFileData;
  HANDLE hFind;
  DWORD sp = 0, lp = 0,attr;
  LPSTR tmpshortpath,tmplongpath;
  LPCSTR lpszShortPath1;
  LPSTR lpszLongPath1;

   dprintf(("GetLongPathNameA %s %x %d", lpszShortPath, lpszLongPath, cchBuffer));

   if(!lpszShortPath) {
     SetLastError(ERROR_INVALID_PARAMETER);
     return 0;
   }

   if ( ( tmpshortpath = (char*) HeapAlloc ( GetProcessHeap(), 0, MAX_PATHNAME_LEN ) ) == NULL ) {
      SetLastError ( ERROR_NOT_ENOUGH_MEMORY );
      return 0;
   }

   if ( ( tmplongpath = (char*) HeapAlloc ( GetProcessHeap(), 0, MAX_PATHNAME_LEN ) ) == NULL ) {
      SetLastError ( ERROR_NOT_ENOUGH_MEMORY );
      return 0;
   }

   lpszShortPath1 = ODINHelperStripUNC(lpszShortPath);
   lpszLongPath1 = ODINHelperStripUNC(lpszLongPath);

   lstrcpyA(tmpshortpath,lpszShortPath1);

   /* check for drive letter */
   if ( lpszShortPath1[1] == ':' ) {
       tmplongpath[0] = lpszShortPath1[0];

      tmplongpath[1] = ':';
      sp = 2;
      lp = 2;
   }

   //todo: check drive validity!

   while ( lpszShortPath1[lp] ) {

      /* check for path delimiters and reproduce them */
      if ( lpszShortPath1[lp] == '\\' || lpszShortPath1[lp] == '/' ) {
	if (!sp || tmplongpath[sp-1]!= '\\')
        {
	    /* strip double "\\" */
	    tmplongpath[sp] = '\\';
	    sp++;
        }
        tmplongpath[sp]=0;/*terminate string*/
	lp++;
	continue;
      }

      tmplen = strcspn ( lpszShortPath1 + lp, "\\/" );
      lstrcpynA ( tmplongpath+sp, lpszShortPath1 + lp, tmplen+1 );

      attr = GetFileAttributesA(tmplongpath);
      if (attr != -1)
      {
	sp += tmplen;
	lp += tmplen;
	continue;
      }
      else
        // it may be hashed name or name with weird characters!
        if ((tmplongpath+sp)[4] == '~')
        {
          //hashed entry Wine does linear dir search.. incredible.. we will be
          //better ;)
          if (strchr(tmplongpath+sp,'_'))
          {
            (tmplongpath+sp)[0] = '*';
            (tmplongpath+sp)[1] = 0;
          }
          else
          {
            (tmplongpath+sp)[4] = '*';
            (tmplongpath+sp)[5] = 0;
          }
          hFind = FindFirstFileExA(tmplongpath, FindExInfoStandard, &FindFileData,
                                   FindExSearchNameMatch, NULL, 0 );

          if (hFind == INVALID_HANDLE_VALUE)
          {
            //no possible variants!
            SetLastError ( ERROR_FILE_NOT_FOUND );
            HeapFree ( GetProcessHeap(), 0, tmpshortpath );
            HeapFree ( GetProcessHeap(), 0, tmplongpath );
            return 0;
          }
          else
           do
           {
             DOSFS_Hash(FindFileData.cFileName, short_name, FALSE, TRUE );
             //this happens on files like [hello world]
             if (!lstrncmpA(short_name, lpszShortPath1+lp, (lpszShortPath1+lp+tmplen)[-1] == '.' ? tmplen-1 : tmplen ))
             {
               strcpy( tmplongpath+sp, FindFileData.cFileName);
               sp += strlen ( tmplongpath+sp );
               lp += tmplen;
               break;
             }
            }
            while (FindNextFileA(hFind, &FindFileData));

          // no FindClose() here or else GetLastError() will not give its error
          if (GetLastError() == ERROR_NO_MORE_FILES)
          {
             FindClose(hFind);
             SetLastError ( ERROR_FILE_NOT_FOUND );
             HeapFree ( GetProcessHeap(), 0, tmpshortpath );
             HeapFree ( GetProcessHeap(), 0, tmplongpath );
             return 0;
          }
          FindClose(hFind);
        }
        else
        {
            // if this file can't be found in common or hashed files
            // it does not exist
            SetLastError ( ERROR_FILE_NOT_FOUND );
            HeapFree ( GetProcessHeap(), 0, tmpshortpath );
            HeapFree ( GetProcessHeap(), 0, tmplongpath );
            return 0;
        }
   }
   tmplongpath[sp] = 0;

   lstrcpynA ( lpszLongPath1, tmplongpath, cchBuffer );
   dprintf(("returning %s\n", lpszLongPath));
   tmplen = strlen ( lpszLongPath  );

   HeapFree ( GetProcessHeap(), 0, tmpshortpath );
   HeapFree ( GetProcessHeap(), 0, tmplongpath );

   return tmplen;
}
//******************************************************************************
//******************************************************************************
DWORD WINAPI GetLongPathNameW( LPCWSTR lpszShortPath, LPWSTR lpszLongPath,
                               DWORD cchBuffer )
{
 int length;

  dprintf(("GetLongPathNameW %x %ls %d", lpszShortPath, lpszLongPath, cchBuffer));
  dprintf(("WARNING: WIN98 ONLY!!"));

  if(!lpszShortPath) {
      SetLastError(ERROR_INVALID_PARAMETER);
      return 0;
  }

  length = lstrlenW(lpszShortPath) + 1;
  if(length > cchBuffer) {
      if(lpszLongPath) {
          *lpszLongPath = 0;
      }
      return(length); //return length required (including 0 terminator)
  }
  lstrcpyW(lpszLongPath, lpszShortPath);
  return(length-1);
}
//******************************************************************************
//******************************************************************************
void WIN32API SetFileApisToANSI()
{
    dprintf(("!WARNING! SetFileApisToANSI() stub\n"));
}

/*****************************************************************************
 * Name      : DWORD GetCompressedFileSizeA
 * Purpose   : The GetCompressedFileSizeA function obtains the compressed
 *             size, in bytes, of a specified file.
 * Parameters: LPCTSTR  lpFileName,    // pointer to name of file
 *             LPDWORD  lpFileSizeHigh // pointer to DWORD to receive
 *                                        high-order doubleword of file size
 * Variables :
 * Result    : size of compressed file
 * Remark    :
 * Status    : UNTESTED
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

DWORD WIN32API GetCompressedFileSizeA(LPCTSTR lpFileName, LPDWORD lpFileSizeHigh)
{
  dprintf(("KERNEL32: GetCompressedFileSizeA (%s, %08xh) not implemented.\n",
           lpFileName,
           lpFileSizeHigh));

  /* @@@PH: simply return the standard filesize */
  return 0;
}


/*****************************************************************************
 * Name      : DWORD GetCompressedFileSizeW
 * Purpose   : The GetCompressedFileSizeE function obtains the compressed
 *             size, in bytes, of a specified file.
 * Parameters: LPCWSTR  lpFileName,    // pointer to name of file
 *             LPDWORD  lpFileSizeHigh // pointer to DWORD to receive
 *                                        high-order doubleword of file size
 * Variables :
 * Result    : size of compressed file
 * Remark    :
 * Status    : UNTESTED
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

DWORD WIN32API GetCompressedFileSizeW(LPCWSTR lpFileName, LPDWORD lpFileSizeHigh)
{
  LPCTSTR lpAsciiFileName;                             /* converted filename */
  DWORD   rc;                                             /* function result */

  dprintf(("KERNEL32: GetCompressedFileSizeW (%s, %08xh)\n",
           lpFileName,
           lpFileSizeHigh));

  lpAsciiFileName = UnicodeToAsciiString( (LPWSTR) lpFileName);

  rc = GetCompressedFileSizeA(lpAsciiFileName,
                                 lpFileSizeHigh);

  FreeAsciiString( (char *) lpAsciiFileName);

  return (rc);                                              /* return result */
}


/*****************************************************************************
 * Name      : BOOL GetFileAttributesExA
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : KERNEL32.874
 * Status    : UNTESTED
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API GetFileAttributesExA(LPCSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId,
                                   LPVOID lpFileInformation)
{
  BOOL rc;

  dprintf(("KERNEL32: GetFileAttributesExA(%s,%08xh,%08xh) mostly implemented.\n",
           lpFileName,
           fInfoLevelId,
           lpFileInformation));

  if (lpFileName == NULL) return FALSE;
  if (lpFileInformation == NULL) return FALSE;

  if (fInfoLevelId == GetFileExInfoStandard)
  {
    LPWIN32_FILE_ATTRIBUTE_DATA lpFad = (LPWIN32_FILE_ATTRIBUTE_DATA) lpFileInformation;

    rc = OSLibDosGetFileAttributesEx((LPSTR)lpFileName,
                                     fInfoLevelId,
                                     lpFileInformation);
    return (rc);
  }
  else
  {
    dprintf(("KERNEL32: GetFileAttributesExA - invalid info level %d!\n",
             fInfoLevelId));
    return FALSE;
  }
}


/*****************************************************************************
 * Name      : BOOL GetFileAttributesExW
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : KERNEL32.875
 * Status    : UNTESTED
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API GetFileAttributesExW(LPCWSTR lpFileName,
                                   GET_FILEEX_INFO_LEVELS fInfoLevelId,
                                   LPVOID lpFileInformation)
{
  LPSTR nameA = HEAP_strdupWtoA( GetProcessHeap(), 0, lpFileName );
  BOOL res = GetFileAttributesExA( nameA, fInfoLevelId, lpFileInformation);
  HeapFree( GetProcessHeap(), 0, nameA );
  return res;
}

//******************************************************************************
//******************************************************************************
HANDLE WIN32API FindFirstChangeNotificationA(LPCSTR lpPathName,
                                             BOOL bWatchSubtree,
                                             DWORD dwNotifyFilter)
{
  dprintf(("KERNEL32:  FindFirstChangeNotificationA %s, Not implemented (faked)", lpPathName));
  return -1;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FindNextChangeNotification(HANDLE hChange)
{
  dprintf(("KERNEL32: FindNextChangeNotification (%08xh), Not implemented\n",
           hChange));

  return FALSE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API FindCloseChangeNotification(HANDLE hChange)
{
  dprintf(("KERNEL32:  OS2FindNextChangeNotification, Not implemented\n"));

  return(TRUE);
}
/*****************************************************************************
 * Name      : HANDLE WIN32API FindFirstChangeNotificationW
 * Purpose   : The FindFirstChangeNotification function creates a change
 *             notification handle and sets up initial change notification
 *             filter conditions. A wait on a notification handle succeeds when
 *             a change matching the filter conditions occurs in the specified
 *             directory or subtree.
 * Parameters: LPCWSTR lpPathName           pointer to name of directory to watch
 *             BOOL bWatchSubtree           flag for monitoring directory or
 *                                          directory tree
 *             DWORD dwNotifyFilter         filter conditions to watch for
 * Variables :
 * Result    : If the function succeeds, the return value is a handle to a find
 *             change notification object.
 *             If the function fails, the return value is INVALID_HANDLE_VALUE
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Markus Montkowski [Tha, 1998/05/21 20:57]
 *****************************************************************************/
HANDLE WIN32API FindFirstChangeNotificationW(LPCWSTR lpPathName,
                                             BOOL  bWatchSubtree,
                                             DWORD dwNotifyFilter)
{
  LPSTR  lpAsciiPath;
  HANDLE hChange;

    lpAsciiPath = UnicodeToAsciiString( (LPWSTR) lpPathName);
    hChange = FindFirstChangeNotificationA(lpAsciiPath, bWatchSubtree,
                                           dwNotifyFilter );
    if (lpAsciiPath) FreeAsciiString(lpAsciiPath);
    return hChange;
}
/*****************************************************************************
 * Name      : BOOL GetOverlappedResult
 * Purpose   : forward call to Open32
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : handle translation is done in GetOverlappedResult
 * Status    :
 *
 * Author    : Patrick Haller [Fri, 1999/06/18 03:44]
 *****************************************************************************/

BOOL WIN32API  GetOverlappedResult(HANDLE hFile,              /* [in] handle of file to check on */
                                   LPOVERLAPPED lpOverlapped, /* [in/out] pointer to overlapped  */
                                   LPDWORD lpTransferred,     /* [in/out] number of bytes transferred  */
                                   BOOL bWait)                /* [in] wait for the transfer to complete ? */
{
  //NOTE: According to the SDK docs lpOverlapped->hEvent can be 0. This function
  //      is supposed to wait on the file handle in that case. We don't support
  //      this, so we just fail.
  if(lpOverlapped == NULL || lpOverlapped->hEvent == 0) {
      dprintf(("!ERROR!: lpOverlapped == NULL || lpOverlapped->hEvent == 0"));
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }

  return HMGetOverlappedResult(hFile,
                               lpOverlapped,
                               lpTransferred,
                               bWait);
}
//******************************************************************************
//******************************************************************************

//******************************************************************************
//******************************************************************************
DWORD WIN32API GetFileAttributesA(LPCSTR lpszFileName)
{
    DWORD rc = GetFileAttributesA_Impl(lpszFileName);
    OdinTrace("GetFileAttr", lpszFileName ? lpszFileName : "(null)", rc, 0);
    return rc;
}
