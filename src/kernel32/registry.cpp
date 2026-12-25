/* $Id: registry.cpp,v 1.22 2004-10-08 08:41:13 cinc Exp $ */

/*
 * Win32 registry API functions for OS/2
 *
 * 1998/06/12
 *
 * Copyright 1998 Sander van Leeuwen
 * Copyright 1998 Patrick Haller
 *
 *
 * TODO: Many unicode apis are still wrong (missing unicode conversions and wrong sizes)!!!!!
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
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <odinwrap.h>
#include <misc.h>
#include "unicode.h"
#include <winreg.h>
#include <heapstring.h>

#define DBG_LOCALLOG    DBG_registry
#include "dbglocal.h"
#include "odintrace.h"


ODINDEBUGCHANNEL(ADVAPI32-REGISTRY)


/*****************************************************************************
 * Defines                                                                   *
 *****************************************************************************/

                /* this define enables certain less important debug messages */
//#define DEBUG_LOCAL 1


static HKEY hKeyClassesRoot  = HKEY_CLASSES_ROOT_O32;
static HKEY hKeyCurrentUser  = HKEY_CURRENT_USER_O32;
static HKEY hKeyLocalMachine = HKEY_LOCAL_MACHINE_O32;
static HKEY hKeyUsers        = HKEY_USERS_O32;

/*****************************************************************************
 * Eigene Registry (regstore): ODIN_REGSTORE=1
 *
 * Die Open32-Registry (SYSTEM.DAT) hat eine Schluesselknoten-Tabelle fester
 * Groesse; ist sie voll, scheitert jeder neue Schluessel mit Fehler 14.
 * Mit ODIN_REGSTORE=1 laeuft alles ueber regstore_os2.cpp (Journal-Datei,
 * keine feste Groesse).  Beim ersten Start wird die Open32-Registry einmal
 * hineinkopiert.  Ohne ODIN_REGSTORE bleibt alles beim Alten.
 * Die RS_Reg*-Funktionen haben die Signatur der O32_Reg*-Funktionen; darunter
 * (nach den #define) rufen die bestehenden Funktionen diese auf.
 *****************************************************************************/
extern "C" {
int RsStoreBegin(void);
int RsStoreImportDone(int ok);
int RsOpenKey(unsigned long h, const char *sub, unsigned long *out);
int RsCreateKey(unsigned long h, const char *sub, const char *cls, unsigned long *out, unsigned long *disp);
int RsCloseKey(unsigned long h);
int RsSetValue(unsigned long h, const char *name, unsigned long type, const unsigned char *data, unsigned long len);
int RsQueryValue(unsigned long h, const char *name, unsigned long *type, unsigned char *data, unsigned long *len);
int RsDeleteValue(unsigned long h, const char *name);
int RsDeleteKey(unsigned long h, const char *sub);
int RsEnumKey(unsigned long h, unsigned long idx, char *name, unsigned long bufsize, unsigned long *outlen,
              char *cls, unsigned long clssize, unsigned long *clslen);
int RsEnumValue(unsigned long h, unsigned long idx, char *name, unsigned long namesize, unsigned long *namelen,
                unsigned long *type, unsigned char *data, unsigned long *datalen);
int RsQueryInfo(unsigned long h, unsigned long *nsub, unsigned long *maxsub, unsigned long *maxcls,
                unsigned long *nval, unsigned long *maxvname, unsigned long *maxvdata);
}

#define RS_HKCR 0x5E000001UL
#define RS_HKCU 0x5E000002UL
#define RS_HKLM 0x5E000003UL
#define RS_HKU  0x5E000004UL

static volatile int g_rsMode = -1;          /* -1 offen, 0 Open32, 1 regstore */
static unsigned long g_rsImpKeys = 0, g_rsImpVals = 0;

/* Kopiert den Teilbaum src (Open32) nach dst (regstore). */
static void RsImportTree(HKEY src, unsigned long dst, int depth)
{
  DWORD nSub = 0, maxSub = 0, maxCls = 0, nVal = 0, maxVName = 0, maxVData = 0;
  DWORD i;
  if(depth > 64) return;
  if(O32_RegQueryInfoKey(src, NULL, NULL, NULL, &nSub, &maxSub, &maxCls,
                         &nVal, &maxVName, &maxVData, NULL, NULL) != ERROR_SUCCESS)
    return;

  /* Werte */
  {
    DWORD nameCap = maxVName + 16 < 1024 ? 1024 : maxVName + 16;
    DWORD dataCap = maxVData + 64 < 65536 ? 65536 : maxVData + 64;
    char *name = (char *)malloc(nameCap);
    BYTE *data = (BYTE *)malloc(dataCap);
    if(name && data) {
      for(i = 0; i < nVal; i++) {
        DWORD nlen = nameCap, dlen = dataCap, type = 0;
        LONG rc = O32_RegEnumValue(src, i, name, &nlen, NULL, &type, data, &dlen);
        if(rc == ERROR_MORE_DATA && dlen > dataCap) {
          BYTE *nd = (BYTE *)realloc(data, dlen + 16);
          if(nd) {
            data = nd; dataCap = dlen + 16;
            nlen = nameCap; dlen = dataCap;
            rc = O32_RegEnumValue(src, i, name, &nlen, NULL, &type, data, &dlen);
          }
        }
        if(rc == ERROR_SUCCESS) {
          RsSetValue(dst, name, type, data, dlen);
          g_rsImpVals++;
        }
      }
    }
    free(name); free(data);
  }

  /* Unterschluessel */
  {
    DWORD nameCap = maxSub + 16 < 1024 ? 1024 : maxSub + 16;
    DWORD clsCap  = maxCls + 16 < 256 ? 256 : maxCls + 16;
    char *name = (char *)malloc(nameCap);
    char *cls  = (char *)malloc(clsCap);
    if(name && cls) {
      for(i = 0; i < nSub; i++) {
        DWORD nlen = nameCap, clen = clsCap;
        FILETIME ft;
        cls[0] = 0;
        if(O32_RegEnumKeyEx(src, i, name, &nlen, NULL, cls, &clen, &ft) != ERROR_SUCCESS)
          continue;
        {
          unsigned long hd = 0;
          HKEY hs = 0;
          if(RsCreateKey(dst, name, cls[0] ? cls : NULL, &hd, NULL) != 0)
            continue;
          g_rsImpKeys++;
          if(O32_RegOpenKeyEx(src, name, 0, KEY_READ, &hs) == ERROR_SUCCESS) {
            RsImportTree(hs, hd, depth + 1);
            O32_RegCloseKey(hs);
          }
          RsCloseKey(hd);
        }
      }
    }
    free(name); free(cls);
  }
}

static int RsImportAll(void)
{
  static const unsigned long o32[4] = { HKEY_CLASSES_ROOT_O32, HKEY_CURRENT_USER_O32,
                                        HKEY_LOCAL_MACHINE_O32, HKEY_USERS_O32 };
  static const unsigned long rs[4]  = { RS_HKCR, RS_HKCU, RS_HKLM, RS_HKU };
  int i;
  for(i = 0; i < 4; i++)
    RsImportTree((HKEY)o32[i], rs[i], 0);
  return 1;
}

static int RsOn(void)
{
  int r;
  if(g_rsMode >= 0) return g_rsMode;
  {
    const char *e = getenv("ODIN_REGSTORE");
    /* patch 317: on by default, ODIN_REGSTORE=0 switches it off */
    if(e != NULL && e[0] == '0') { g_rsMode = 0; return 0; }
  }
  r = RsStoreBegin();
  if(r == 0) {
    OdinTrace("RS-INIT", "regstore not available, using Open32", 0, 0);
    g_rsMode = 0;
    return 0;
  }
  if(hKeyClassesRoot  == (HKEY)HKEY_CLASSES_ROOT_O32)  hKeyClassesRoot  = (HKEY)RS_HKCR;
  if(hKeyCurrentUser  == (HKEY)HKEY_CURRENT_USER_O32)  hKeyCurrentUser  = (HKEY)RS_HKCU;
  if(hKeyLocalMachine == (HKEY)HKEY_LOCAL_MACHINE_O32) hKeyLocalMachine = (HKEY)RS_HKLM;
  if(hKeyUsers        == (HKEY)HKEY_USERS_O32)         hKeyUsers        = (HKEY)RS_HKU;
  g_rsMode = 1;
  if(r == 2) {
    int ok = RsImportAll();
    RsStoreImportDone(ok);
    OdinTrace("RS-IMPORT", "keys/values copied from Open32", (DWORD)g_rsImpKeys, (DWORD)g_rsImpVals);
  }
  return 1;
}

/* Der erste Aufruf wertet ConvertKey() noch vor RsOn() aus und liefert dann
 * die Open32-Wurzel; hier auf die regstore-Wurzel umsetzen. */
static unsigned long RsH(HKEY h)
{
  switch((unsigned long)h) {
    case HKEY_CLASSES_ROOT_O32:  return RS_HKCR;
    case HKEY_CURRENT_USER_O32:  return RS_HKCU;
    case HKEY_LOCAL_MACHINE_O32: return RS_HKLM;
    case HKEY_USERS_O32:         return RS_HKU;
  }
  return (unsigned long)h;
}

static LONG RS_RegCloseKey(HKEY h)
{
  return RsOn() ? RsCloseKey(RsH(h)) : O32_RegCloseKey(h);
}

static LONG RS_RegOpenKey(HKEY h, LPCSTR sub, PHKEY phk)
{
  unsigned long o = 0; int rc;
  if(!RsOn()) return O32_RegOpenKey(h, sub, phk);
  rc = RsOpenKey(RsH(h), sub, &o);
  if(rc == 0 && phk) *phk = (HKEY)o;
  return rc;
}

static LONG RS_RegOpenKeyEx(HKEY h, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY phk)
{
  unsigned long o = 0; int rc;
  if(!RsOn()) return O32_RegOpenKeyEx(h, sub, opt, sam, phk);
  rc = RsOpenKey(RsH(h), sub, &o);
  if(rc == 0 && phk) *phk = (HKEY)o;
  return rc;
}

static LONG RS_RegCreateKey(HKEY h, LPCSTR sub, PHKEY phk)
{
  unsigned long o = 0; int rc;
  if(!RsOn()) return O32_RegCreateKey(h, sub, phk);
  rc = RsCreateKey(RsH(h), sub, NULL, &o, NULL);
  if(rc == 0 && phk) *phk = (HKEY)o;
  return rc;
}

static LONG RS_RegCreateKeyEx(HKEY h, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt, REGSAM sam,
                              LPSECURITY_ATTRIBUTES sa, PHKEY phk, PDWORD pdisp)
{
  unsigned long o = 0, d = 0; int rc;
  if(!RsOn()) return O32_RegCreateKeyEx(h, sub, res, cls, opt, sam, sa, phk, pdisp);
  rc = RsCreateKey(RsH(h), sub, cls, &o, &d);
  if(rc == 0) {
    if(phk) *phk = (HKEY)o;
    if(pdisp) *pdisp = d;
  }
  return rc;
}

static LONG RS_RegDeleteKey(HKEY h, LPCSTR sub)
{
  if(!RsOn()) return O32_RegDeleteKey(h, sub);
  return RsDeleteKey(RsH(h), sub);
}

static LONG RS_RegDeleteValue(HKEY h, LPCSTR name)
{
  if(!RsOn()) return O32_RegDeleteValue(h, name);
  return RsDeleteValue(RsH(h), name);
}

static LONG RS_RegEnumKey(HKEY h, DWORD idx, LPSTR buf, DWORD cb)
{
  unsigned long n = 0;
  if(!RsOn()) return O32_RegEnumKey(h, idx, buf, cb);
  return RsEnumKey(RsH(h), idx, buf, cb, &n, NULL, 0, NULL);
}

static LONG RS_RegEnumKeyEx(HKEY h, DWORD idx, LPSTR name, PDWORD pcbName, PDWORD res,
                            LPSTR cls, PDWORD pcbCls, FILETIME *ft)
{
  unsigned long n = 0, cn = 0;
  int rc;
  if(!RsOn()) return O32_RegEnumKeyEx(h, idx, name, pcbName, res, cls, pcbCls, ft);
  if(pcbName == NULL) return ERROR_INVALID_PARAMETER;
  rc = RsEnumKey(RsH(h), idx, name, *pcbName, &n, cls, (cls && pcbCls) ? *pcbCls : 0, &cn);
  if(rc == 0) {
    *pcbName = n;
    if(pcbCls) *pcbCls = cn;
    if(ft) memset(ft, 0, sizeof(*ft));
  }
  return rc;
}

static LONG RS_RegEnumValue(HKEY h, DWORD idx, LPSTR name, PDWORD pcbName, PDWORD res,
                            PDWORD ptype, LPBYTE data, PDWORD pcbData)
{
  unsigned long nl = 0, t = 0, dl = pcbData ? *pcbData : 0;
  int rc;
  if(!RsOn()) return O32_RegEnumValue(h, idx, name, pcbName, res, ptype, data, pcbData);
  if(pcbName == NULL) return ERROR_INVALID_PARAMETER;
  rc = RsEnumValue(RsH(h), idx, name, *pcbName, &nl, &t, data, pcbData ? &dl : NULL);
  if(rc == 0 || rc == ERROR_MORE_DATA) {
    if(rc == 0) *pcbName = nl;
    if(ptype) *ptype = t;
    if(pcbData) *pcbData = dl;
  }
  return rc;
}

static LONG RS_RegQueryInfoKey(HKEY h, LPSTR cls, PDWORD pcbCls, PDWORD res, PDWORD pnSub,
                               PDWORD pMaxSub, PDWORD pMaxCls, PDWORD pnVal, PDWORD pMaxVName,
                               PDWORD pMaxVData, PDWORD pSec, FILETIME *ft)
{
  unsigned long a = 0, b = 0, c = 0, d = 0, e = 0, f = 0;
  int rc;
  if(!RsOn())
    return O32_RegQueryInfoKey(h, cls, pcbCls, res, pnSub, pMaxSub, pMaxCls, pnVal,
                               pMaxVName, pMaxVData, pSec, ft);
  rc = RsQueryInfo(RsH(h), &a, &b, &c, &d, &e, &f);
  if(rc) return rc;
  if(cls && pcbCls && *pcbCls) cls[0] = 0;
  if(pcbCls) *pcbCls = 0;
  if(pnSub) *pnSub = a;
  if(pMaxSub) *pMaxSub = b;
  if(pMaxCls) *pMaxCls = c;
  if(pnVal) *pnVal = d;
  if(pMaxVName) *pMaxVName = e;
  if(pMaxVData) *pMaxVData = f;
  if(pSec) *pSec = 0;
  if(ft) memset(ft, 0, sizeof(*ft));
  return ERROR_SUCCESS;
}

static LONG RS_RegQueryValueEx(HKEY h, LPCSTR name, PDWORD res, PDWORD ptype, LPBYTE data, PDWORD pcb)
{
  unsigned long t = 0, l = pcb ? *pcb : 0;
  int rc;
  if(!RsOn()) return O32_RegQueryValueEx(h, name, res, ptype, data, pcb);
  rc = RsQueryValue(RsH(h), name, &t, data, pcb ? &l : NULL);
  if(rc == 0 || rc == ERROR_MORE_DATA) {
    if(ptype) *ptype = t;
    if(pcb) *pcb = l;
  }
  return rc;
}

static LONG RS_RegSetValueEx(HKEY h, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD cb)
{
  if(!RsOn()) return O32_RegSetValueEx(h, name, res, type, data, cb);
  return RsSetValue(RsH(h), name, type, data, cb);
}

/* RegQueryValue: Standardwert des Unterschluessels (Zeichenkette) */
static LONG RS_RegQueryValue(HKEY h, LPCSTR sub, LPSTR buf, PLONG pcb)
{
  unsigned long o = 0, t = 0, l;
  int rc;
  unsigned long hk = RsH(h);
  int opened = 0;
  if(!RsOn()) return O32_RegQueryValue(h, sub, buf, pcb);
  if(sub && sub[0]) {
    rc = RsOpenKey(hk, sub, &o);
    if(rc) return rc;
    hk = o; opened = 1;
  }
  l = pcb ? (unsigned long)*pcb : 0;
  rc = RsQueryValue(hk, NULL, &t, (unsigned char *)buf, pcb ? &l : NULL);
  if(rc == ERROR_FILE_NOT_FOUND) {                 /* kein Standardwert: leere Zeichenkette */
    if(buf && pcb && *pcb >= 1) { buf[0] = 0; l = 1; rc = 0; }
    else if(!buf && pcb) { l = 1; rc = 0; }
  }
  if(rc == 0 || rc == ERROR_MORE_DATA) { if(pcb) *pcb = (LONG)l; }
  if(opened) RsCloseKey(hk);
  return rc;
}

/* RegSetValue: Standardwert des Unterschluessels setzen (nur REG_SZ) */
static LONG RS_RegSetValue(HKEY h, LPCSTR sub, DWORD type, LPCSTR data, DWORD cb)
{
  unsigned long o = 0, hk = RsH(h);
  int rc, opened = 0;
  if(!RsOn()) return O32_RegSetValue(h, sub, type, data, cb);
  if(type != REG_SZ || data == NULL) return ERROR_INVALID_PARAMETER;
  if(sub && sub[0]) {
    rc = RsCreateKey(hk, sub, NULL, &o, NULL);
    if(rc) return rc;
    hk = o; opened = 1;
  }
  rc = RsSetValue(hk, NULL, REG_SZ, (const unsigned char *)data, (unsigned long)strlen(data) + 1);
  if(opened) RsCloseKey(hk);
  return rc;
}

#define O32_RegCloseKey      RS_RegCloseKey
#define O32_RegOpenKey       RS_RegOpenKey
#define O32_RegOpenKeyEx     RS_RegOpenKeyEx
#define O32_RegCreateKey     RS_RegCreateKey
#define O32_RegCreateKeyEx   RS_RegCreateKeyEx
#define O32_RegDeleteKey     RS_RegDeleteKey
#define O32_RegDeleteValue   RS_RegDeleteValue
#define O32_RegEnumKey       RS_RegEnumKey
#define O32_RegEnumKeyEx     RS_RegEnumKeyEx
#define O32_RegEnumValue     RS_RegEnumValue
#define O32_RegQueryInfoKey  RS_RegQueryInfoKey
#define O32_RegQueryValue    RS_RegQueryValue
#define O32_RegQueryValueEx  RS_RegQueryValueEx
#define O32_RegSetValue      RS_RegSetValue
#define O32_RegSetValueEx    RS_RegSetValueEx


/*****************************************************************************
 * Name      : Convert Key
 * Purpose   : convert key handle values between win32 and os/2
 * Parameters: HKEY winkey - the win32 key handle value
 * Variables :
 * Result    : the os/2 warp registry key handle value
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

//
// HKEY_CURRENT_CONFIG and HKEY_DYN_DATA (Windows 95 Plug&Play data) are
// unknown to the OS/2 registry. Map them to keys below HKEY_LOCAL_MACHINE,
// like Windows 95 does for HKEY_CURRENT_CONFIG (HKLM\Config\0001).
// HKEY_DYN_DATA gets "Config Manager\Enum" with one display adapter,
// game setups enumerate it for 3D cards (Need for Speed 3 3DSETUP:
// "Could not open HKEY_DYN_DATA\Config Manager\Enum").
//
static HKEY hKeyCurrentConfig = 0;
static HKEY hKeyDynData       = 0;

//
// Windows 95 lists every device below HKEY_DYN_DATA\Config Manager\Enum\<id>
// with the value HardWareKey, which names the device key below HKLM\Enum.
// Setups enumerate this list for the display adapter and do not expect it to
// be empty (Need for Speed 3 3DSETUP: "Could not get 'HardWareKey' value").
// Odin registers one standard VGA compatible display adapter (*PNP0900),
// linked to its driver key below Services\Class\Display, as Windows 95 does.
// Existing keys are left alone.
//
static void RegSetStr(HKEY hKey, const char *pszName, const char *pszValue)
{
  O32_RegSetValueEx(hKey, (LPSTR)pszName, 0, REG_SZ, (const BYTE *)pszValue, strlen(pszValue) + 1);
}
static void RegSetDword(HKEY hKey, const char *pszName, DWORD dwValue)
{
  O32_RegSetValueEx(hKey, (LPSTR)pszName, 0, REG_DWORD, (const BYTE *)&dwValue, sizeof(dwValue));
}

#define ODIN_DISPLAY_HWKEY  "ROOT\\*PNP0900\\0000"
#define ODIN_DISPLAY_DRIVER "Display\\0000"
#define ODIN_DISPLAY_DESC   "Odin DirectDraw Display Adapter"

static void CreateDisplayDevice(HKEY hKeyDyn)
{
  HKEY hKey = 0, hSub = 0;

  // HKEY_DYN_DATA\Config Manager\Enum\C29A1F40
  if(O32_RegOpenKey(hKeyDyn, (LPSTR)"Config Manager\\Enum\\C29A1F40", &hKey) == ERROR_SUCCESS)
  {
    O32_RegCloseKey(hKey);
    return;                            // already there
  }
  if(O32_RegCreateKey(hKeyDyn, (LPSTR)"Config Manager\\Enum\\C29A1F40", &hKey) == ERROR_SUCCESS)
  {
    RegSetStr(hKey, "HardWareKey", ODIN_DISPLAY_HWKEY);
    RegSetDword(hKey, "Problem", 0);
    RegSetDword(hKey, "Status", 0x0180200A);   // DN_STARTED | DN_DRIVER_LOADED ...
    O32_RegCloseKey(hKey);
  }

  // HKLM\Enum\ROOT\*PNP0900\0000
  if(O32_RegCreateKey(hKeyLocalMachine, (LPSTR)"Enum\\" ODIN_DISPLAY_HWKEY, &hKey) == ERROR_SUCCESS)
  {
    RegSetStr(hKey, "Class",      "Display");
    RegSetStr(hKey, "ClassGUID",  "{4D36E968-E325-11CE-BFC1-08002BE10318}");
    RegSetStr(hKey, "DeviceDesc", ODIN_DISPLAY_DESC);
    RegSetStr(hKey, "Driver",     ODIN_DISPLAY_DRIVER);
    RegSetStr(hKey, "Mfg",        "Odin");
    RegSetStr(hKey, "HardwareID", "*PNP0900");
    O32_RegCloseKey(hKey);
  }

  // HKLM\System\CurrentControlSet\Services\Class\Display\0000
  if(O32_RegCreateKey(hKeyLocalMachine, (LPSTR)"System\\CurrentControlSet\\Services\\Class\\" ODIN_DISPLAY_DRIVER, &hKey) == ERROR_SUCCESS)
  {
    RegSetStr(hKey, "DriverDesc",   ODIN_DISPLAY_DESC);
    RegSetStr(hKey, "ProviderName", "Odin");
    RegSetStr(hKey, "Ver",          "4.0");
    RegSetStr(hKey, "DevLoader",    "*vdd");
    if(O32_RegCreateKey(hKey, (LPSTR)"DEFAULT", &hSub) == ERROR_SUCCESS)
    {
      RegSetStr(hSub, "drv",       "display.drv");
      RegSetStr(hSub, "minivdd",   "");
      RegSetStr(hSub, "RefreshRate", "0");
      O32_RegCloseKey(hSub);
    }
    O32_RegCloseKey(hKey);
  }
}

static HKEY OpenMappedRoot(HKEY *phKey, const char *pszPath, const char *pszSubKey)
{
  HKEY hKey = 0;

  if(*phKey)
    return *phKey;
  if(O32_RegCreateKey(hKeyLocalMachine, (LPSTR)pszPath, &hKey) != ERROR_SUCCESS)
    return (HKEY)0;
  if(pszSubKey)
  {
    HKEY hSub = 0;
    if(O32_RegCreateKey(hKey, (LPSTR)pszSubKey, &hSub) == ERROR_SUCCESS)
      O32_RegCloseKey(hSub);
    if(phKey == &hKeyDynData)
      CreateDisplayDevice(hKey);
  }
  *phKey = hKey;
  return hKey;
}

static HKEY ConvertKey(HKEY winkey)
{
  switch((DWORD)winkey)
  {
    case HKEY_CLASSES_ROOT:   return hKeyClassesRoot;
    case HKEY_CURRENT_USER:   return hKeyCurrentUser;
    case HKEY_LOCAL_MACHINE:  return hKeyLocalMachine;
    case HKEY_USERS:          return hKeyUsers;
    case HKEY_CURRENT_CONFIG: return OpenMappedRoot(&hKeyCurrentConfig, "Config\\0001", NULL);
    case HKEY_DYN_DATA:       return OpenMappedRoot(&hKeyDynData, "Odin\\DynData", "Config Manager\\Enum");
  }
  return(winkey);
}

extern "C" {

void WIN32API SetRegistryRootKey(HKEY hRootkey, HKEY hKey)
{
  switch((DWORD)hRootkey)
  {
    case HKEY_CLASSES_ROOT:
        hKeyClassesRoot = hKey;
        break;
    case HKEY_CURRENT_USER:
        hKeyCurrentUser = hKey;
        break;
    case HKEY_LOCAL_MACHINE:
        hKeyLocalMachine = hKey;
        break;
    case HKEY_USERS:
        hKeyUsers = hKey;
        break;
  }
}

/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegCloseKey(HKEY hKey)
{
    switch(hKey)
    {//Closing a root key should just return success (matters for custom builds)
    case HKEY_CLASSES_ROOT:
    case HKEY_CURRENT_USER:
    case HKEY_LOCAL_MACHINE:
    case HKEY_USERS:
    case HKEY_CURRENT_CONFIG:
    case HKEY_DYN_DATA:
        return 0;
    }
    return O32_RegCloseKey(ConvertKey(hKey));
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

void regNegClear();

LONG WIN32API RegCreateKeyA(HKEY hKey, LPCSTR lpszSubKey, PHKEY phkResult)
{
  regNegClear();
  dprintf(("RegCreateKeyA %x %s", hKey, lpszSubKey));
  return O32_RegCreateKey(ConvertKey(hKey),
                          lpszSubKey,
                          phkResult);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegCreateKeyW(HKEY hKey, LPCWSTR lpszSubKey, PHKEY phkResult)
{
  regNegClear();
  char *astring = UnicodeToAsciiString((LPWSTR)lpszSubKey);
  LONG  rc;

  dprintf(("RegCreateKeyW %x %s", hKey, astring));
  rc = O32_RegCreateKey(ConvertKey(hKey),
                        astring,
                        phkResult);

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegCreateKeyExA(HKEY                  hKey,
                              LPCSTR                lpszSubKey,
                              DWORD                 dwReserved,
                              LPSTR                 lpszClass,
                              DWORD                 fdwOptions,
                              REGSAM                samDesired,
                              LPSECURITY_ATTRIBUTES lpSecurityAttributes,
                              PHKEY                 phkResult,
                              LPDWORD               lpdwDisposition)
{
  regNegClear();
  dprintf(("RegCreateKeyExA %x %s", hKey, lpszSubKey));

  LONG rc279 = O32_RegCreateKeyEx(ConvertKey(hKey),
                             lpszSubKey,
                             dwReserved,
                             lpszClass,
                             fdwOptions,
                             samDesired, //  | KEY_READ
                             lpSecurityAttributes,
                             phkResult,
                             lpdwDisposition);
  OdinTrace("RegCreateKeyEx", lpszSubKey ? lpszSubKey : "(null)", (DWORD)hKey, (DWORD)rc279);

  /* Patch 286: Open32 answers ERROR_OUTOFMEMORY (14) for some new keys that
     the Windows Installer creates (205x in the Office 2000 setup), while the
     same keys can be created with plain parameters (regtest).  Find out which
     parameter triggers it and retry with simpler ones.  Only reached on rc 14. */
  if(rc279 == 14) {
      LONG r1 = -1, r2 = -1;
      OdinTrace("REG286-fail", lpszSubKey ? lpszSubKey : "(null)", (DWORD)lpSecurityAttributes, (DWORD)fdwOptions);
      OdinTrace("REG286-sam", lpszClass ? lpszClass : "(null)", (DWORD)samDesired, (DWORD)lpdwDisposition);
      if(lpSecurityAttributes) {
          r1 = O32_RegCreateKeyEx(ConvertKey(hKey), lpszSubKey, dwReserved, lpszClass,
                                  fdwOptions, samDesired, NULL, phkResult, lpdwDisposition);
          OdinTrace("REG286-nosa", lpszSubKey ? lpszSubKey : "(null)", (DWORD)hKey, (DWORD)r1);
          if(r1 == 0) return 0;
      }
      r2 = O32_RegCreateKeyEx(ConvertKey(hKey), lpszSubKey, 0, NULL, 0, KEY_ALL_ACCESS,
                              NULL, phkResult, lpdwDisposition);
      OdinTrace("REG286-plain", lpszSubKey ? lpszSubKey : "(null)", (DWORD)hKey, (DWORD)r2);
      if(r2 == 0) return 0;
  }
  return rc279;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegCreateKeyExW(HKEY                  hKey,
                              LPCWSTR               lpszSubKey,
                              DWORD                 dwReserved,
                              LPWSTR                lpszClass,
                              DWORD                 fdwOptions,
                              REGSAM                samDesired,
                              LPSECURITY_ATTRIBUTES lpSecurityAttributes,
                              PHKEY                 phkResult,
                              LPDWORD               lpdwDisposition)
{
  regNegClear();
  char *astring1 = UnicodeToAsciiString((LPWSTR)lpszSubKey);
  char *astring2 = UnicodeToAsciiString(lpszClass);
  LONG  rc;

  dprintf(("RegCreateKeyExW %x %s", hKey, astring1));

  rc = O32_RegCreateKeyEx(ConvertKey(hKey),
                          astring1,
                          dwReserved,
                          astring2,
                          fdwOptions,
                          samDesired, //  | KEY_READ
                          lpSecurityAttributes,
                          phkResult,
                          lpdwDisposition);

  if (NULL != astring1)
    FreeAsciiString(astring1);

  if (NULL != astring2)
    FreeAsciiString(astring2);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegDeleteKeyW(HKEY hKey, LPCWSTR lpszSubKey)
{
  char *astring = UnicodeToAsciiString(lpszSubKey);
  LONG  rc;

  dprintf(("RegDeleteKeyW %s", astring));
  rc = O32_RegDeleteKey(ConvertKey(hKey),
                        astring);
  OdinTrace("REG302-DelKey", astring ? astring : "(null)", (DWORD)hKey, (DWORD)rc);

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegDeleteKeyA(HKEY hKey, LPCSTR lpszSubKey)
{
  LONG rc302;
  dprintf(("RegDeleteKeyW %s", lpszSubKey));
  rc302 = O32_RegDeleteKey(ConvertKey(hKey), lpszSubKey);
  OdinTrace("REG302-DelKey", lpszSubKey ? lpszSubKey : "(null)", (DWORD)hKey, (DWORD)rc302);
  return rc302;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegDeleteValueA(HKEY hKey, LPCSTR lpszValue)
{
  return O32_RegDeleteValue(ConvertKey(hKey),
                            lpszValue);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : CORRECTED UNTESTED
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegDeleteValueW(HKEY hKey, LPCWSTR lpszValue)
{
  char *astring = UnicodeToAsciiString(lpszValue);
  LONG  rc;

  rc = O32_RegDeleteValue(ConvertKey(hKey),
                          astring);

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumKeyA(HKEY hKey, DWORD iSubKey, LPSTR lpszName,
                          DWORD cchName)
{
  return O32_RegEnumKey(ConvertKey(hKey),
                        iSubKey,
                        lpszName,
                        cchName);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumKeyW(HKEY  hKey, DWORD  iSubKey, LPWSTR lpszName,
                          DWORD cchName)
{
  char *astring;
  LONG  rc;

  rc = O32_RegEnumKey(ConvertKey(hKey),
                      iSubKey,
                      (char *)lpszName,
                      cchName);
  if(rc == ERROR_SUCCESS)
  {
    astring = (char *)malloc(cchName);
    strcpy(astring, (char *)lpszName);
    AsciiToUnicode(astring, lpszName);
    free(astring);
  }
  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumKeyExA(HKEY       arg1,
                            DWORD      arg2,
                            LPSTR      arg3,
                            LPDWORD    arg4,
                            LPDWORD    arg5,
                            LPSTR      arg6,
                            LPDWORD    arg7,
                            LPFILETIME arg8)
{
  LONG rc302 = O32_RegEnumKeyEx(ConvertKey(arg1),
                          arg2,
                          arg3,
                          arg4,
                          arg5,
                          arg6,
                          arg7,
                          arg8);
  OdinTrace("REG302-EnumKeyA", (rc302 == ERROR_SUCCESS && arg3) ? arg3 : "-",
            (DWORD)arg1, (DWORD)((arg2 << 16) | (rc302 & 0xFFFF)));
  return rc302;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumKeyExW(HKEY       hKey,
                            DWORD      iSubkey,
                            LPWSTR     lpszName,
                            LPDWORD    lpcchName,
                            LPDWORD    lpdwReserved,
                            LPWSTR     lpszClass,
                            LPDWORD    lpcchClass,
                            LPFILETIME lpffLastWrite)
{
  char *astring;
  LONG  rc;

  rc = O32_RegEnumKeyEx(ConvertKey(hKey),
                        iSubkey,
                        (char *)lpszName,
                        lpcchName,
                        lpdwReserved,
                        (char *)lpszClass,
                        lpcchClass,
                        lpffLastWrite);
  OdinTrace("REG302-EnumKeyW", (rc == ERROR_SUCCESS && lpszName) ? (char *)lpszName : "-",
            (DWORD)hKey, (DWORD)((iSubkey << 16) | (rc & 0xFFFF)));
  if(rc == ERROR_SUCCESS)
  {
    astring = (char *)malloc(max(*lpcchName+1, (lpcchClass) ? (*lpcchClass+1) : 0));   //class & keyname
    strcpy(astring, (char *)lpszName);
    AsciiToUnicode(astring, lpszName);
    if(lpszClass != NULL)
    {
      strcpy(astring, (char *)lpszClass);
      AsciiToUnicode(astring, lpszClass);
    }
    free(astring);
  }
  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumValueA(HKEY    arg1,
                            DWORD   arg2,
                            LPSTR   arg3,
                            LPDWORD arg4,
                            LPDWORD arg5,
                            LPDWORD arg6,
                            LPBYTE  arg7,
                            LPDWORD arg8)
{
  LONG rc302 = O32_RegEnumValue(ConvertKey(arg1),
                          arg2,
                          arg3,
                          arg4,
                          arg5,
                          arg6,
                          arg7,
                          arg8);
  OdinTrace("REG302-EnumValA", (rc302 == ERROR_SUCCESS && arg3) ? arg3 : "-",
            (DWORD)arg1, (DWORD)((arg2 << 16) | (rc302 & 0xFFFF)));
  return rc302;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegEnumValueW(HKEY    hkey,
                            DWORD   iValue,
                            LPWSTR  lpszValue,
                            LPDWORD lpcchValue,
                            LPDWORD lpdwReserved,
                            LPDWORD lpdwType,
                            LPBYTE  lpbData,
                            LPDWORD lpcbData)
{
  /* 730: fetch name and data as ANSI into own buffers and convert them, like
   * RegQueryValueExW since 300. Before, REG_MULTI_SZ data was returned as ANSI:
   * MsiEnumComponentQualifiers could not decode any entry, so Office found no
   * assistant figure. Name and data are now also checked against the size of
   * the caller's buffers in Unicode. */
  char  nameA[1028];
  char *dataA = NULL;
  LONG  rc;
  DWORD cchA, cbA = 0, dwType = 0, cbW;
  int   nW, nA;

  if(!lpszValue || !lpcchValue || (lpbData && !lpcbData))
      return ERROR_INVALID_PARAMETER;

  cchA = sizeof(nameA) - 1;
  nameA[0] = 0;
  rc = O32_RegEnumValue(ConvertKey(hkey), iValue, nameA, &cchA, lpdwReserved,
                        &dwType, NULL, &cbA);
  if(rc == ERROR_MORE_DATA && cbA) rc = ERROR_SUCCESS;       //only the size of the data was asked for
  if(rc != ERROR_SUCCESS) goto done;
  nameA[sizeof(nameA) - 1] = 0;

  if(lpdwType) *lpdwType = dwType;
  nW = MultiByteToWideChar(CP_ACP, 0, nameA, -1, NULL, 0);
  if((int)*lpcchValue < nW) {
      rc = ERROR_MORE_DATA;
      goto done;
  }

  if(lpcbData)
  {
      BOOL fText = (dwType == REG_SZ || dwType == REG_EXPAND_SZ || dwType == REG_MULTI_SZ);

      dataA = (char *)malloc(cbA + 2);
      if(!dataA) {
          rc = ERROR_NOT_ENOUGH_MEMORY;
          goto done;
      }
      if(cbA && (lpbData || fText)) {
          char  name2[1028];
          DWORD cch2 = sizeof(name2) - 1, cb2 = cbA, type2 = 0;

          rc = O32_RegEnumValue(ConvertKey(hkey), iValue, name2, &cch2, lpdwReserved,
                                &type2, (LPBYTE)dataA, &cb2);
          if(rc != ERROR_SUCCESS) goto done;
          if(cb2 < cbA) cbA = cb2;
      }
      dataA[cbA] = 0;
      dataA[cbA + 1] = 0;

      if(fText) {
          nA = (int)cbA;
          if(nA == 0 || dataA[nA - 1]) nA++;                    /* terminator */
          if(dwType == REG_MULTI_SZ && (nA < 2 || dataA[nA - 2])) nA++;
          cbW = MultiByteToWideChar(CP_ACP, 0, dataA, nA, NULL, 0) * sizeof(WCHAR);
          if(lpbData) {
              if(*lpcbData < cbW) {
                  *lpcbData = cbW;
                  rc = ERROR_MORE_DATA;
                  goto done;
              }
              MultiByteToWideChar(CP_ACP, 0, dataA, nA, (LPWSTR)lpbData, *lpcbData / sizeof(WCHAR));
          }
          *lpcbData = cbW;
      }
      else {
          if(lpbData) {
              if(*lpcbData < cbA) {
                  *lpcbData = cbA;
                  rc = ERROR_MORE_DATA;
                  goto done;
              }
              memcpy(lpbData, dataA, cbA);
          }
          *lpcbData = cbA;
      }
  }
  MultiByteToWideChar(CP_ACP, 0, nameA, -1, lpszValue, *lpcchValue);
  *lpcchValue = nW - 1;

done:
  OdinTrace("REG302-EnumValW", (rc == ERROR_SUCCESS) ? nameA : "-",
            (DWORD)hkey, (DWORD)((iValue << 16) | (rc & 0xFFFF)));
  if(dataA) free(dataA);
  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegOpenKeyA(HKEY hKey, LPCSTR arg2, PHKEY arg3)
{
  LONG rc;

  dprintf(("RegOpenKey %s", arg2));

  rc = O32_RegOpenKey(ConvertKey(hKey),
                      arg2,
                      arg3);
  if(rc)
    *arg3 = 0;

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegOpenKeyW(HKEY hKey, LPCWSTR arg2, PHKEY arg3)
{
  char *astring = UnicodeToAsciiString((LPWSTR)arg2);
  LONG  rc;

  rc = RegOpenKeyA(hKey, astring, arg3);
  if(rc)
    *arg3 = 0;

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

static LONG WIN32API RegOpenKeyExA_Impl(HKEY hKey, LPCSTR arg2, DWORD arg3,
                            REGSAM arg4, PHKEY arg5)
{
  LONG rc;

  dprintf(("RegOpenKeyEx %s", arg2));
  rc = O32_RegOpenKeyEx(ConvertKey(hKey),
                        arg2,
                        arg3,
                        arg4,
                        arg5);

  //SvL: This fixes crashes in pmwinx.dll. (if an app doesn't check the
  //     return value and uses the whatever *arg5 contains)
  if(rc)
    *arg5 = 0;

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

/* Patch 622 (log only): which fonts does the browser look up in FontLink\\SystemLink? */
extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
static HKEY hkFontLink622 = 0;
static volatile LONG n622 = 0;
static void fontLink622(const char *name, LONG rc)
{
  char tag[64];
  int  i;
  if(n622 >= 40) return;
  InterlockedIncrement((LPLONG)&n622);
  strcpy(tag, "FONTLINK:");
  for(i = 0; name && name[i] && i < 50; i++) tag[9 + i] = (name[i] == ' ' || name[i] == '%') ? '_' : name[i];
  tag[9 + i] = 0;
  OdinEvent348(tag, rc, 0, 0);
}
LONG WIN32API RegOpenKeyExW(HKEY    arg1,
                            LPCWSTR arg2,
                            DWORD   arg3,
                            REGSAM  arg4,
                            PHKEY   arg5)
{
  char *astring = UnicodeToAsciiString((LPWSTR)arg2);
  LONG  rc;

  rc = RegOpenKeyExA(arg1, astring, arg3, arg4, arg5);
  //SvL: This fixes crashes in pmwinx.dll. (if an app doesn't check the
  //     return value and uses the whatever *arg5 contains)
  if(rc)
    *arg5 = 0;
  else
  if(astring && strstr(astring, "FontLink")) hkFontLink622 = *arg5;

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryInfoKeyA(HKEY        hkey,
                               LPSTR       lpszClass,
                               LPDWORD     lpcchClass,
                               LPDWORD     lpdwReserved,
                               LPDWORD     lpcSubKeys,
                               LPDWORD     lpcchMaxSubKey,
                               LPDWORD     lpcchMaxClass,
                               LPDWORD     lpcValues,
                               LPDWORD     lpcchMaxValueName,
                               LPDWORD     lpcbMaxValueData,
                               LPDWORD     lpcbSecurityDescriptor,
                               LPFILETIME  lpftLastWriteTime)
{
    LONG rc302 = O32_RegQueryInfoKey(ConvertKey(hkey), lpszClass,
                               lpcchClass, lpdwReserved, lpcSubKeys,
                               lpcchMaxSubKey, lpcchMaxClass, lpcValues,
                               lpcchMaxValueName, lpcbMaxValueData,
                               lpcbSecurityDescriptor,lpftLastWriteTime);
    OdinTrace("REG302-InfoA", "-", (DWORD)hkey, (DWORD)rc302);
    return rc302;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryInfoKeyW(HKEY        hkey,
                               LPWSTR      lpszClass,
                               LPDWORD     lpcchClass,
                               LPDWORD     lpdwReserved,
                               LPDWORD     lpcSubKeys,
                               LPDWORD     lpcchMaxSubKey,
                               LPDWORD     lpcchMaxClass,
                               LPDWORD     lpcValues,
                               LPDWORD     lpcchMaxValueName,
                               LPDWORD     lpcbMaxValueData,
                               LPDWORD     lpcbSecurityDescriptor,
                               LPFILETIME  lpftLastWriteTime)
{
    LONG  rc;

    rc = O32_RegQueryInfoKey(ConvertKey(hkey), (char *)lpszClass,
                             lpcchClass, lpdwReserved, lpcSubKeys,
                             lpcchMaxSubKey, lpcchMaxClass, lpcValues,
                             lpcchMaxValueName, lpcbMaxValueData,
                             lpcbSecurityDescriptor,lpftLastWriteTime);
    OdinTrace("REG302-InfoW", "-", (DWORD)hkey, (DWORD)rc);
    if(rc == ERROR_SUCCESS)
    {
        if(lpcchClass && *lpcchClass) {
            char *astring = (char *)malloc(*lpcchClass+1); //returned length does NOT include 0 terminator
            strcpy(astring, (char *)lpszClass);
            AsciiToUnicode(astring, lpszClass);
            free(astring);
        }
        else
        if(lpszClass) *lpszClass = 0;
    }
    //lpcbMaxValueData is the ANSI size; Unicode strings need twice as much
    //(DirectWrite sizes its RegEnumValueW buffer with it and skipped every value)
    if(rc == ERROR_SUCCESS && lpcbMaxValueData)
        *lpcbMaxValueData = *lpcbMaxValueData * sizeof(WCHAR);
    return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryValueA(HKEY  arg1,
                             LPCSTR arg2,
                             LPSTR  arg3,
                             PLONG  arg4)
{
  dprintf(("ADVAPI32:Registry key=%s\n",
           arg2));
  return O32_RegQueryValue(ConvertKey(arg1),
                           arg2,
                           arg3,
                           arg4);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryValueW(HKEY    hkey,
                             LPCWSTR lpszSubKey,
                             LPWSTR  lpszValue,
                             PLONG   pcbValue)
{
  char *astring1 = UnicodeToAsciiString((LPWSTR)lpszSubKey);
  char *astring2;
  LONG  rc;

  rc = RegQueryValueA(hkey, astring1, (char *)lpszValue, pcbValue);
  if(rc == ERROR_SUCCESS)
  {
    if(pcbValue) {
            astring2 = (char *)malloc(*pcbValue);   //includes 0 terminator
            strcpy(astring2, (char *)lpszValue);
            AsciiToUnicode(astring2, lpszValue);
            free(astring2);
    }
  }

  if((rc == ERROR_SUCCESS || rc == ERROR_MORE_DATA) &&
     pcbValue)
  {
      *pcbValue = *pcbValue * sizeof(WCHAR); //size in bytes!!
  }

  if (NULL != astring1)
    FreeAsciiString(astring1);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

static LONG WIN32API RegQueryValueExA_Impl(HKEY   hkey,
                               LPCSTR lpszValueName,
                               LPDWORD lpdwReserved,
                               LPDWORD lpdwType,
                               LPBYTE  lpbData,
                               LPDWORD lpcbData)
{
  LONG ret;
  DWORD dwType = 0;

  dprintf(("ADVAPI32:Registry key=%s", lpszValueName ? lpszValueName : "(Default)"));

  if(lpdwType == NULL)
      lpdwType = &dwType;

  ret = O32_RegQueryValueEx(ConvertKey(hkey),
                            lpszValueName, lpdwReserved, lpdwType,
                            lpbData, lpcbData);

  if(ret == ERROR_SUCCESS) {
      dprintf(("key type: %x", *lpdwType));
      if(lpcbData) dprintf(("key length: %lu", (unsigned long)*lpcbData));
  }

  /* WORD95 REGAPI FIX V16:
   * O32_RegQueryValueEx may report an incorrect required byte count for a
   * REG_SZ size probe. The old workaround replaced the CALLER'S *lpcbData
   * with 4096, then used that very same pointer as a scratch-buffer size.
   * In failure cases it could return the scratch capacity instead of the
   * actual required string length, breaking Win32 registry size semantics.
   * Keep the caller's data pointer intact. Query into private storage and
   * publish only a successfully determined required size.
   */
  if(lpcbData != NULL && *lpdwType == REG_SZ &&
     (ret == ERROR_SUCCESS || ret == ERROR_MORE_DATA) &&
     (lpbData == NULL || ret == ERROR_MORE_DATA)) {
      DWORD scratchLen = 4096;
      LPBYTE scratch = (LPBYTE)malloc(scratchLen);
      if(scratch != NULL) {
          DWORD actualLen = scratchLen;
          DWORD scratchType = 0;
          LONG scratchRc = O32_RegQueryValueEx(ConvertKey(hkey),
                                 lpszValueName, lpdwReserved, &scratchType,
                                 scratch, &actualLen);
          if(scratchRc == ERROR_MORE_DATA &&
             actualLen > scratchLen && actualLen <= 65536) {
              LPBYTE grown = (LPBYTE)realloc(scratch, actualLen);
              if(grown != NULL) {
                  scratch = grown;
                  scratchLen = actualLen;
                  scratchRc = O32_RegQueryValueEx(ConvertKey(hkey),
                                 lpszValueName, lpdwReserved, &scratchType,
                                 scratch, &scratchLen);
                  actualLen = scratchLen;
              }
          }
          if(scratchRc == ERROR_SUCCESS && scratchType == REG_SZ) {
              /* Length includes the NUL terminator for REG_SZ. */
              /* O32 reports bytes including NUL for a normal REG_SZ. */
              *lpcbData = actualLen;
              dprintf(("WORD95-REGAPI-V16 REG_SZ required=%lu rc=%ld",
                       (unsigned long)actualLen, (long)ret));
          } else {
              dprintf(("WORD95-REGAPI-V16 size-probe fallback failed rc=%ld",
                       (long)scratchRc));
          }
          free(scratch);
      }
  }
  return ret;
}

/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : TODO: DOESN'T WORK FOR STRING DATA!!
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryValueExW(HKEY   hkey,
                               LPCWSTR  lpszValueName,
                               LPDWORD lpdwReserved,
                               LPDWORD lpdwType,
                               LPBYTE  lpbData,
                               LPDWORD lpcbData)
{
  /* 300: the old code fetched the ANSI value with the caller's buffer size and
   * then wrote it as Unicode (twice as long) into that buffer: a string longer
   * than half the buffer overflowed it (stack overwritten in the Unicode
   * ODBCCP32.DLL during MSI InstallODBC). Now: fetch the whole ANSI value,
   * convert, and return ERROR_MORE_DATA with the Unicode size if it does not
   * fit, like Windows. REG_MULTI_SZ is converted too. */
  char *astring = UnicodeToAsciiString(lpszValueName);
  char *akeydata = NULL;
  LONG  rc;
  DWORD dwType = 0, cbA = 0, cbW;
  int   nA;

  if(lpbData && !lpcbData) {
      rc = ERROR_INVALID_PARAMETER;
      goto done;
  }
  rc = RegQueryValueExA(hkey, astring, lpdwReserved, &dwType, NULL, &cbA);
  if(hkFontLink622 && hkey == hkFontLink622) fontLink622(astring, rc);
  if(rc != ERROR_SUCCESS && rc != ERROR_MORE_DATA)
      goto done;
  akeydata = (char *)malloc(cbA + 2);
  if(akeydata == NULL) {
      rc = ERROR_NOT_ENOUGH_MEMORY;
      goto done;
  }
  if(cbA) {
      DWORD cb2 = cbA;
      rc = RegQueryValueExA(hkey, astring, lpdwReserved, &dwType, (LPBYTE)akeydata, &cb2);
      if(rc != ERROR_SUCCESS)
          goto done;
      if(cb2 < cbA) cbA = cb2;
  }
  rc = ERROR_SUCCESS;
  akeydata[cbA] = 0;
  akeydata[cbA + 1] = 0;
  if(lpdwType) *lpdwType = dwType;

  switch(dwType) {
  case REG_SZ:
  case REG_EXPAND_SZ:
  case REG_MULTI_SZ:
      nA = (int)cbA;
      if(nA == 0 || akeydata[nA - 1]) nA++;                     /* terminator */
      if(dwType == REG_MULTI_SZ && (nA < 2 || akeydata[nA - 2])) nA++;
      cbW = MultiByteToWideChar(CP_ACP, 0, akeydata, nA, NULL, 0) * sizeof(WCHAR);
      if(lpbData) {
          if(*lpcbData < cbW) {
              *lpcbData = cbW;
              rc = ERROR_MORE_DATA;
              goto done;
          }
          MultiByteToWideChar(CP_ACP, 0, akeydata, nA, (LPWSTR)lpbData, *lpcbData / sizeof(WCHAR));
      }
      if(lpcbData) *lpcbData = cbW;
      break;
  default:
      if(lpbData) {
          if(*lpcbData < cbA) {
              *lpcbData = cbA;
              rc = ERROR_MORE_DATA;
              goto done;
          }
          memcpy(lpbData, akeydata, cbA);
      }
      if(lpcbData) *lpcbData = cbA;
      break;
  }

done:
  if (NULL != astring)
    FreeAsciiString(astring);

  if(akeydata)
    free(akeydata);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSetValueA(HKEY  hkey,
                           LPCSTR lpSubKey,
                           DWORD  dwType,
                           LPCSTR lpData,
                           DWORD  cbData)
{
  regNegClear();
 LONG rc;

  //SvL: 8-11-'97: Bugfix: crash in pmwinx if size == 0 and string is large
  if(cbData == 0)
    cbData = strlen(lpData);

  rc = O32_RegSetValue(ConvertKey(hkey), lpSubKey,
                       dwType, lpData, cbData);

  if(rc == ERROR_NOT_ENOUGH_MEMORY && cbData == 0 && dwType == REG_SZ)
  {
    char regdata = 0;
    //SvL: Netscape sets an empty string key this way; Open32 doesn't like it
    rc = O32_RegSetValue(ConvertKey(hkey),
                         lpSubKey,
                         dwType,
                         &regdata,
                         1);
  }
  return rc;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSetValueW(HKEY   hkey,
                           LPCWSTR lpSubKey,
                           DWORD   dwType,
                           LPCWSTR lpData,
                           DWORD   cbData)
{
  regNegClear();
  char *astring1 = UnicodeToAsciiString((LPWSTR)lpSubKey);
  char *astring2 = UnicodeToAsciiString((LPWSTR)lpData);
  LONG  rc;

  rc = RegSetValueA(hkey, astring1, dwType, astring2, cbData);

  if (NULL != astring1)
    FreeAsciiString(astring1);

  if (NULL != astring2)
    FreeAsciiString(astring2);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : TODO:Check for string length here too?
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSetValueExA(HKEY   hkey,
                             LPCSTR lpszValueName,
                             DWORD  dwReserved,
                             DWORD  fdwType,
                             const BYTE *lpbData,
                             DWORD  cbData)
{
  LPSTR lpszExpandedString = NULL;
  LONG  ret;

  if(fdwType == REG_SZ || fdwType == REG_EXPAND_SZ) {
    dprintf(("ADVAPI32: RegSetValueExA)%08xh,%s,%08xh,%08xh,%s,%08xh)",
               hkey,
               lpszValueName,
               dwReserved,
               fdwType,
               lpbData,
               cbData));
  }
  else {
    dprintf(("ADVAPI32: RegSetValueExA)%08xh,%s,%08xh,%08xh,%08xh,%08xh)",
               hkey,
               lpszValueName,
               dwReserved,
               fdwType,
               lpbData,
               cbData));
  }

  if(fdwType == REG_EXPAND_SZ) {
      dprintf(("!WARNING!: REG_EXPAND_SZ converted to REG_SZ"));
      fdwType = REG_SZ; //registry.dll doesn't like this type

      //Expand string
      lpszExpandedString = (LPSTR)malloc(cbData);
      if(lpszExpandedString == NULL) {
          DebugInt3();
          return ERROR_NOT_ENOUGH_MEMORY;
      }
      ExpandEnvironmentStringsA((LPSTR)lpbData, lpszExpandedString, cbData);
      lpbData = (BYTE *)lpszExpandedString;
      cbData  = strlen(lpszExpandedString)+1;
      dprintf(("Expanded to: %s", lpszExpandedString));
  }
  ret = O32_RegSetValueEx(ConvertKey(hkey), lpszValueName, dwReserved,
                          fdwType, lpbData, cbData);
  OdinTrace("RegSetValueEx", lpszValueName ? lpszValueName : "(default)", (DWORD)hkey, (DWORD)ret);

  if(lpszExpandedString) free(lpszExpandedString);

  return ret;
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    : TODO:Check for string length here too?
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSetValueExW(HKEY  hkey,
                             LPCWSTR lpszValueName,
                             DWORD  dwReserved,
                             DWORD  fdwType,
                             const BYTE *lpbData,
                             DWORD  cbData)
{
  char *astring = UnicodeToAsciiString(lpszValueName);
  char *akeydata = NULL;
  char *amulti = NULL;
  LONG  rc;

  switch(fdwType) {
  case REG_SZ:
  case REG_EXPAND_SZ:
        akeydata = UnicodeToAsciiString((LPWSTR)lpbData);
        lpbData = (BYTE *)akeydata;
        /* 299: cbData counts Unicode bytes (2 per char); the ANSI copy has half of
         * that. Passing the Unicode size made RegSetValueExA read past the copy
         * (garbage in the value; with ODIN_REGSTORE=1 a crash in RegisterTypeLib,
         * VBAEN32.OLB). */
        if(akeydata && cbData)
            cbData = strlen(akeydata) + 1;
        break;
  case REG_MULTI_SZ:
        /* 300: convert the whole multi string (cbData Unicode bytes) */
        if(lpbData && cbData >= sizeof(WCHAR)) {
            int nW = cbData / sizeof(WCHAR);
            int nA = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lpbData, nW, NULL, 0, NULL, NULL);
            amulti = (char *)malloc(nA + 2);
            if(amulti) {
                nA = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lpbData, nW, amulti, nA, NULL, NULL);
                amulti[nA] = 0; amulti[nA + 1] = 0;
                lpbData = (BYTE *)amulti;
                cbData  = nA;
            }
        }
        break;
  case REG_LINK: //???
        dprintf(("ERROR: key data must be translated from Unicode to Ascii!!"));
        break;
  }
  rc = RegSetValueExA(hkey, astring, dwReserved, fdwType, lpbData, cbData);

  if(akeydata)
    FreeAsciiString(akeydata);
  if(amulti)
    free(amulti);

  if (NULL != astring)
    FreeAsciiString(astring);

  return(rc);
}


/*****************************************************************************
 * Name      :
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegFlushKey(HKEY hkey)
{
  dprintf(("ADVAPI32: RegFlushKey not implemented yet."));

  return(ERROR_SUCCESS);
}


/*****************************************************************************
 * Name      : RegConnectRegistryA
 * Purpose   : The RegConnectRegistry function establishes a connection to a
 *             predefined registry handle on another computer.
 * Parameters: LPTSTR lpszComputerName address of name of remote computer
 *             HKEY   hKey             predefined registry handle
 *             PHKEY  phkResult        address of buffer for remote registry handle
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegConnectRegistryA(LPCSTR lpszComputerName,
                                  HKEY   hKey,
                                  PHKEY  phkResult)
{
  char szLocalName[256];
  DWORD dwNameLength = sizeof(szLocalName)-2;

  szLocalName[0] = '\\';
  szLocalName[1] = '\\';
  GetComputerNameA(szLocalName+2, &dwNameLength);

  dprintf(("ADVAPI32: RegConnectRegistryA(%s,local %s) not implemented yet.\n",
           lpszComputerName,
           szLocalName));

  /* local registry ? */
  if ( (                    lpszComputerName  == NULL) ||
       (strcmp(szLocalName, lpszComputerName) == 0   ) )
  {
    /* @@@PH experimental !!! */
    *phkResult = hKey;

    return (NO_ERROR);
  }

  return (ERROR_ACCESS_DENIED);
}


/*****************************************************************************
 * Name      : RegConnectRegistryW
 * Purpose   : The RegConnectRegistry function establishes a connection to a
 *             predefined registry handle on another computer.
 * Parameters: LPWSTR lpszComputerName address of name of remote computer
 *             HKEY   hKey             predefined registry handle
 *             PHKEY  phkResult        address of buffer for remote registry handle
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegConnectRegistryW(LPCWSTR lpszComputerName,
                                  HKEY   hKey,
                                  PHKEY  phkResult)
{
                                               /* corresponding ascii string */
  LPSTR pszAscii;
  LONG rc;         /* returncode from call to ascii version of this function */

  dprintf(("ADVAPI32: RegConnectRegistryW not implemented yet."));

  if (lpszComputerName != NULL)
    pszAscii = UnicodeToAsciiString((LPWSTR)lpszComputerName);
  else
    pszAscii = NULL;

  rc = RegConnectRegistryA(pszAscii,
                           hKey,
                           phkResult);

  if (pszAscii != NULL)
    FreeAsciiString(pszAscii);

  return (rc);                                                         /* OK */
}


/*****************************************************************************
 * Name      : RegGetKeySecurity
 * Purpose   : The RegGetKeySecurity function retrieves a copy of the security
 *             descriptor protecting the specified open registry key.
 * Parameters: HKEY                 hKey        open handle of key to set
 *             SECURITY_INFORMATION SecInf      descriptor contents
 *             PSECURITY_DESCRIPTOR pSecDesc    address of descriptor for key
 *             LPDWORD              lpcbSecDesc address of size of buffer and descriptor
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegGetKeySecurity(HKEY                 hKey,
                                SECURITY_INFORMATION SecInf,
                                PSECURITY_DESCRIPTOR pSecDesc,
                                LPDWORD              lpcbSecDesc)
{
  dprintf(("ADVAPI32: RegGetKeySecurity not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegLoadKeyA
 * Purpose   : The RegLoadKey function creates a subkey under HKEY_USER or
 *             HKEY_LOCAL_MACHINE and stores registration information from a
 *             specified file into that subkey. This registration information
 *             is in the form of a hive. A hive is a discrete body of keys,
 *             subkeys, and values that is rooted at the top of the registry
 *             hierarchy. A hive is backed by a single file and .LOG file.
 * Parameters: HKEY    hKey       handle of open key
 *             LPCSTR lpszSubKey address of name of subkey
 *             LPCSTR lpszFile   address of filename for registry information
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegLoadKeyA(HKEY  hKey,
                          LPCSTR lpszSubKey,
                          LPCSTR lpszFile)
{
  dprintf(("ADVAPI32: RegLoadKeyA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegLoadKeyW
 * Purpose   : The RegLoadKey function creates a subkey under HKEY_USER or
 *             HKEY_LOCAL_MACHINE and stores registration information from a
 *             specified file into that subkey. This registration information
 *             is in the form of a hive. A hive is a discrete body of keys,
 *             subkeys, and values that is rooted at the top of the registry
 *             hierarchy. A hive is backed by a single file and .LOG file.
 * Parameters: HKEY    hKey       handle of open key
 *             LPCWSTR lpszSubKey address of name of subkey
 *             LPCWSTR lpszFile   address of filename for registry information
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegLoadKeyW(HKEY   hKey,
                          LPCWSTR lpszSubKey,
                          LPCWSTR lpszFile)
{
  dprintf(("ADVAPI32: RegLoadKeyW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegQueryMultipleValuesA
 * Purpose   : The RegQueryMultipleValues function retrieves the type and data
 *             for a list of value names associated with an open registry key.
 * Parameters: HKEY    hKey        handle of key to query
 *             PVALENT val_list    address of array of value entry structures
 *             DWORD   num_vals    size of array of value entry structures
 *             LPTSTR  lpValueBuf  address of buffer for value information
 *             LPDWORD ldwTotsize  address of size of value buffer
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryMultipleValuesA(HKEY     hKey,
                                      PVALENTA val_list,
                                      DWORD    num_vals,
                                      LPTSTR   lpValueBuf,
                                      LPDWORD  ldwTotsize)
{
  dprintf(("ADVAPI32: RegQueryMultipleValuesA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegQueryMultipleValuesW
 * Purpose   : The RegQueryMultipleValues function retrieves the type and data
 *             for a list of value names associated with an open registry key.
 * Parameters: HKEY    hKey        handle of key to query
 *             PVALENT val_list    address of array of value entry structures
 *             DWORD   num_vals    size of array of value entry structures
 *             LPWSTR  lpValueBuf  address of buffer for value information
 *             LPDWORD ldwTotsize  address of size of value buffer
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegQueryMultipleValuesW(HKEY     hKey,
                                      PVALENTW val_list,
                                      DWORD    num_vals,
                                      LPWSTR   lpValueBuf,
                                      LPDWORD  ldwTotsize)
{
  dprintf(("ADVAPI32: RegQueryMultipleValuesW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegRemapPreDefKey
 * Purpose   :
 * Parameters:
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

#if 0
LONG WIN32API RegRemapPreDefKey(HKEY hKey)
{
  dprintf(("ADVAPI32: RegRemapPreDefKey not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}
#endif


/*****************************************************************************
 * Name      : RegReplaceKeyA
 * Purpose   : The RegReplaceKey function replaces the file backing a key and
 *             all its subkeys with another file, so that when the system is
 *             next started, the key and subkeys will have the values stored in the new file.
 * Parameters: HKEY    hKey      handle of open key
 *             LPCSTR lpSubKey  address of name of subkey
 *             LPCSTR lpNewFile address of filename for file with new data
 *             LPCSTR lpOldFile address of filename for backup file
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegReplaceKeyA(HKEY hKey, LPCSTR lpSubKey, LPCSTR lpNewFile,
                             LPCSTR lpOldFile)
{
  dprintf(("ADVAPI32: RegReplaceKeyA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegReplaceKeyW
 * Purpose   : The RegReplaceKey function replaces the file backing a key and
 *             all its subkeys with another file, so that when the system is
 *             next started, the key and subkeys will have the values stored in the new file.
 * Parameters: HKEY    hKey      handle of open key
 *             LPCWSTR lpSubKey  address of name of subkey
 *             LPCWSTR lpNewFile address of filename for file with new data
 *             LPCWSTR lpOldFile address of filename for backup file
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegReplaceKeyW(HKEY   hKey,
                             LPCWSTR lpSubKey,
                             LPCWSTR lpNewFile,
                             LPCWSTR lpOldFile)
{
  dprintf(("ADVAPI32: RegReplaceKeyW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegRestoreKeyA
 * Purpose   : The RegRestoreKey function reads the registry information in a
 *             specified file and copies it over the specified key. This
 *             registry information may be in the form of a key and multiple
 *             levels of subkeys.
 * Parameters: HKEY    hKey      handle of key where restore begins
 *             LPCSTR lpszFile  address of filename containing saved tree
 *             DWORD   fdw       optional flags
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegRestoreKeyA(HKEY   hKey,
                             LPCSTR lpszFile,
                             DWORD   fdw)
{
  dprintf(("ADVAPI32: RegRestoreKeyA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegRestoreKeyW
 * Purpose   : The RegRestoreKey function reads the registry information in a
 *             specified file and copies it over the specified key. This
 *             registry information may be in the form of a key and multiple
 *             levels of subkeys.
 * Parameters: HKEY    hKey      handle of key where restore begins
 *             LPCWSTR lpszFile  address of filename containing saved tree
 *             DWORD   fdw       optional flags
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegRestoreKeyW(HKEY    hKey,
                             LPCWSTR  lpszFile,
                             DWORD    fdw)
{
  dprintf(("ADVAPI32: RegRestoreKeyW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegSaveKeyA
 * Purpose   : The RegSaveKey function saves the specified key and all of its
 *             subkeys and values to a new file.
 * Parameters: HKEY                  hKey      handle of key where save begins
 *             LPCSTR               lpszFile  address of filename to save to
 *             LPSECURITY_ATTRIBUTES lpsa      address of security structure
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSaveKeyA(HKEY                  hKey,
                          LPCSTR                lpszFile,
                          LPSECURITY_ATTRIBUTES lpsa)
{
  dprintf(("ADVAPI32: RegSaveKeyA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegSaveKeyW
 * Purpose   : The RegSaveKey function saves the specified key and all of its
 *             subkeys and values to a new file.
 * Parameters: HKEY                  hKey      handle of key where save begins
 *             LPCWSTR               lpszFile  address of filename to save to
 *             LPSECURITY_ATTRIBUTES lpsa      address of security structure
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSaveKeyW(HKEY                  hKey,
                          LPCWSTR               lpszFile,
                          LPSECURITY_ATTRIBUTES lpsa)
{
  dprintf(("ADVAPI32: RegSaveKeyW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegSetKeySecurity
 * Purpose   : The RegSetKeySecurity function sets the security of an open registry key.
 * Parameters: HKEY                 hKey open handle of key to set
 *             SECURITY_INFORMATION si   descriptor contents
 *             PSECURITY_DESCRIPTOR psd  address of descriptor for key
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegSetKeySecurity(HKEY                 hKey,
                                SECURITY_INFORMATION si,
                                PSECURITY_DESCRIPTOR psd)
{
  dprintf(("ADVAPI32: RegSetKeySecurity not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegUnLoadKeyA
 * Purpose   : The RegUnLoadKey function unloads the specified key and subkeys from the registry.
 * Parameters: HKEY    hKey       handle of open key
 *             LPCSTR lpszSubKey address of name of subkey to unload
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegUnLoadKeyA(HKEY    hKey,
                            LPCSTR  lpszSubKey)
{
  dprintf(("ADVAPI32: RegUnLoadKeyA not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegUnLoadKeyW
 * Purpose   : The RegUnLoadKey function unloads the specified key and subkeys from the registry.
 * Parameters: HKEY    hKey       handle of open key
 *             LPCWSTR lpszSubKey address of name of subkey to unload
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegUnLoadKeyW(HKEY    hKey,
                            LPCWSTR  lpszSubKey)
{
  dprintf(("ADVAPI32: RegUnLoadKeyW not implemented.\n"));

  return (ERROR_ACCESS_DENIED); /* signal failure */
}


/*****************************************************************************
 * Name      : RegNotifyChangeKeyValue
 * Purpose   :
 * Parameters: HKEY    hKey       handle of open key
 *             LPCWSTR lpszSubKey address of name of subkey to unload
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Tue, 1998/06/16 23:00]
 *****************************************************************************/

LONG WIN32API RegNotifyChangeKeyValue(HKEY   hKey,
                                      BOOL   bWatchSubtree,
                                      DWORD  dwNotifyFilter,
                                      HANDLE hEvent,
                                      BOOL   fAsynchronus)
{
   dprintf(("ADVAPI32: RegNotifyChangeKeyValue() not implemented.\n"));

   return ERROR_ACCESS_DENIED;
}

} // extern "C"

//******************************************************************************
// ODIN_TRACE: registry keys and values a program asks for
//******************************************************************************
//Keys below a root key that do not exist: programs ask for them again and again
//(Supermium: "SYSTEM\\CurrentControlSet\\Control\\Terminal Server" on the UI thread, many
//times a second), and every lookup in the OS/2 registry is slow. Remembered for 3 s;
//creating a key in this process forgets all of them.
#define REGNEG_SIZE 16
static struct { DWORD hKey; DWORD tick; char name[128]; } regNeg[REGNEG_SIZE];
static int           regNegNext = 0;
static volatile LONG regNegLock = 0;
static void regNegEnter() { while(InterlockedExchange((LPLONG)&regNegLock, 1)) Sleep(0); }
static void regNegLeave() { InterlockedExchange((LPLONG)&regNegLock, 0); }
static BOOL regNegRoot(HKEY hKey) { return (DWORD)hKey >= 0x80000000 && (DWORD)hKey <= 0x80000006; }

void regNegClear()
{
    int i;
    regNegEnter();
    for(i = 0; i < REGNEG_SIZE; i++) regNeg[i].hKey = 0;
    regNegLeave();
}

static BOOL regNegFind(HKEY hKey, LPCSTR name)
{
    int i; BOOL found = FALSE; DWORD now = GetTickCount();
    regNegEnter();
    for(i = 0; i < REGNEG_SIZE; i++) {
        if(regNeg[i].hKey == (DWORD)hKey && now - regNeg[i].tick < 3000 &&
           !stricmp(regNeg[i].name, name)) { found = TRUE; break; }
    }
    regNegLeave();
    return found;
}

static void regNegStore(HKEY hKey, LPCSTR name)
{
    int i;
    regNegEnter();
    i = regNegNext;
    regNegNext = (regNegNext + 1) % REGNEG_SIZE;
    regNeg[i].hKey = (DWORD)hKey;
    regNeg[i].tick = GetTickCount();
    strcpy(regNeg[i].name, name);
    regNegLeave();
}

LONG WIN32API RegOpenKeyExA(HKEY hKey, LPCSTR arg2, DWORD arg3,
                            REGSAM arg4, PHKEY arg5)
{
    BOOL fNeg = regNegRoot(hKey) && arg2 && arg2[0] && strlen(arg2) < 128;
    if(fNeg && regNegFind(hKey, arg2)) {
        if(arg5) *arg5 = 0;
        return ERROR_FILE_NOT_FOUND;
    }
    LONG rc = RegOpenKeyExA_Impl(hKey, arg2, arg3, arg4, arg5);
    OdinTrace("RegOpenKeyEx", arg2 ? arg2 : "(null)", (DWORD)hKey, rc);
    if(fNeg && rc == ERROR_FILE_NOT_FOUND) regNegStore(hKey, arg2);
    return rc;
}

//******************************************************************************
//******************************************************************************
LONG WIN32API RegQueryValueExA(HKEY   hkey,
                               LPCSTR   lpszValueName,
                               LPDWORD lpdwReserved,
                               LPDWORD lpdwType,
                               LPBYTE  lpbData,
                               LPDWORD lpcbData)
{
    LONG rc = RegQueryValueExA_Impl(hkey, lpszValueName, lpdwReserved, lpdwType, lpbData, lpcbData);
    OdinTrace("RegQueryValueEx", lpszValueName ? lpszValueName : "(default)", (DWORD)hkey, rc);
    return rc;
}
