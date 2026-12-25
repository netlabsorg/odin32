#define INCL_WIN
#define INCL_PM
#define INCL_WPCLASS
#include <os2wrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <dbglog.h>
#include <winconst.h>
#include <win32api.h>
#include <wprocess.h>
#include <custombuild.h>

#include "oslibmisc.h"

#define WPS_SHELLLINK_MAGIC	"WPS_SHELLLINK:"
#define WPS_SHELLLINK_DESKTOP   "WPS_SHELLLINK_DESKTOP_"


static BOOL fDisableFolderShellLink = FALSE;

//******************************************************************************
//******************************************************************************
void OSLibStripFile(char *path)
{
  char *pszFilename;
  char *pszFilename1;

   pszFilename  = strrchr(path, '\\');                 /* find rightmost backslash */
   pszFilename1 = strrchr(path, '/');                  /* find rightmost slash */
   if(pszFilename > pszFilename1 && pszFilename != NULL)
     *pszFilename = 0;
   else
   if (pszFilename1 != NULL)
     *pszFilename1 = 0;
}

//Patch 289: Diagnose Verknuepfungen (MSI Warnung 1909); OdinTraceExt gibt den Tag als Text aus
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
static void WPS289(const char *tag, const char *s, ULONG a, ULONG b)
{
    char buf[300];
    int n = 0;
    while(tag[n] && n < 40) { buf[n] = tag[n]; n++; }
    buf[n++] = ' ';
    while(s && *s && n < 290) buf[n++] = *s++;
    buf[n] = 0;
    OdinTraceExt(buf, a, b);
}

//******************************************************************************
// Patch 719: Windows shortcuts belong in the "Programs" folder of the WPS and
// not on the desktop. Returns the object id of the folder to use, or NULL when
// the system has neither the Programs folder nor an Odin folder.
//******************************************************************************
static const char *ProgramsFolder719()
{
    static const char *ids[] = { "<WP_PROGRAMSFOLDER>", "<ODINFOLDER>" };
    int i;

    for(i = 0; i < 2; i++) {
        if(WinQueryObject((PSZ)ids[i])) return ids[i];
    }
    return NULL;
}

//******************************************************************************
// Patch 720: every program gets a folder of its own below the Programs folder.
//
// ProductFolder720 finds the name for shortcuts without a group (start menu top
// level, desktop): the installation directory of the program, e.g.
// D:\\Microsoft Office XP\\Office10\\EXCEL.EXE           -> Microsoft Office XP
// C:\\...\\Program Files\\Supermium\\Application\\x.exe   -> Supermium
// When the path says nothing useful, the name of the shortcut is used.
//******************************************************************************
static BOOL InList720(const char *name, const char **list)
{
    for(; *list; list++) if(!stricmp(name, *list)) return TRUE;
    return FALSE;
}

static void ProductFolder720(const char *pszPath, const char *pszName, char *out, int cbOut)
{
    static const char *skip[] = { "Programs", "Programme", "Apps", "Games", "Spiele", "Tools", NULL };
    static const char *bad[]  = { "Common Files", "usr", "var", "os2", "odin", "Windows",
                                  "WinNT", "Win", "System", "System32", "temp", "tmp", NULL };
    char  up[CCHMAXPATH], part[CCHMAXPATH];
    const char *p, *q;
    char *pf;
    int   len;

    strncpy(out, pszName, cbOut-1);
    out[cbOut-1] = 0;

    if(strlen(pszPath) >= sizeof(up)) return;
    strcpy(up, pszPath);
    strupr(up);

    pf = strstr(up, "\\PROGRAM FILES");
    if(!pf) pf = strstr(up, "\\PROGRA~");
    if(pf) {
        pf = strchr(pf + 1, '\\');
        if(!pf) return;
        p = pszPath + (pf - up) + 1;
    }
    else {
        if(pszPath[0] == 0 || pszPath[1] != ':' || pszPath[2] != '\\') return;
        p = pszPath + 3;
    }
    for(;;) {
        q = strchr(p, '\\');
        if(!q || q == p) return;          //only the file name is left
        len = q - p;
        memcpy(part, p, len);
        part[len] = 0;
        if(!InList720(part, skip)) break;
        p = q + 1;
    }
    if(InList720(part, bad) || strchr(part, ';') || strchr(part, ',')) return;
    strncpy(out, part, cbOut-1);
    out[cbOut-1] = 0;
}

//creates/updates one folder; idParent is replaced by the id of the new folder
static BOOL MakeFolder720(char *idParent, int cbId, const char *key, const char *title)
{
    char    id[CCHMAXPATH+16], setup[CCHMAXPATH+32];
    HOBJECT hObject;

    if(strlen(key) + 12 >= sizeof(id) || strlen(key) + 12 >= (size_t)cbId) return FALSE;
    sprintf(id, "<FOLDER_%s>", key);
    sprintf(setup, "OBJECTID=%s;", id);
    hObject = WinCreateObject("WPFolder", (PSZ)title, setup, idParent, CO_UPDATEIFEXISTS);
    WPS289("WPS720-folder", id, (ULONG)hObject, 0);
    if(!hObject) return FALSE;
    strcpy(idParent, id);
    return TRUE;
}

//idFolder: in = id of the Programs folder, out = id of the folder for the object
static BOOL FolderForLink720(const char *pszLink, const char *pszName, const char *pszPath,
                             BOOL fDesktop, char *idFolder, int cbId)
{
    char  up[CCHMAXPATH], key[CCHMAXPATH], part[CCHMAXPATH];
    const char *p, *q;
    char *s;
    int   len;

    key[0] = 0;
    if(!fDesktop && strlen(pszLink) < sizeof(up)) {
        strcpy(up, pszLink);
        strupr(up);
        s = strstr(up, "\\START MENU\\");
        if(s) {
            s += 12;
            if(!strncmp(s, "PROGRAMS\\", 9)) s += 9;
            p = pszLink + (s - up);
            //groups as the program wants them, also nested ones
            while((q = strchr(p, '\\')) != NULL) {
                len = q - p;
                memcpy(part, p, len);
                part[len] = 0;
                if(len) {
                    if(key[0]) strcat(key, "_");
                    strcat(key, part);
                    if(!MakeFolder720(idFolder, cbId, key, part)) return FALSE;
                }
                p = q + 1;
            }
        }
    }
    if(key[0]) return TRUE;

    ProductFolder720(pszPath, pszName, part, sizeof(part));
    return MakeFolder720(idFolder, cbId, part, part);
}

//Patch 719: is the link somewhere below a start menu directory?
static BOOL IsStartMenu719(const char *pszLink)
{
    char up[CCHMAXPATH];

    strncpy(up, pszLink, sizeof(up)-1);
    up[sizeof(up)-1] = 0;
    strupr(up);
    return strstr(up, "\\START MENU\\") != NULL;
}

extern "C" {

//******************************************************************************
// ODIN_DisableFolderShellLink
//
// Disable object creation in Odin folder. Desktop shortcuts will still be
// created as WPS objects on the desktop.
//
//******************************************************************************
void WIN32API ODIN_DisableFolderShellLink()
{
    fDisableFolderShellLink = TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API OSLibWinCreateObject(LPSTR pszPath, LPSTR pszArgs,
                                   LPSTR pszWorkDir, LPSTR pszLink,
                                   LPSTR pszDescription, LPSTR pszIcoPath,
                                   INT iIcoNdx, BOOL fDesktop)
{
   HOBJECT hObject = 0;
   LPSTR   pszName;
   LPSTR   pszSetupString;
   LPSTR   pszFolder;
   char    szSystemDir[256];
   char    temp[CCHMAXPATH+16];
   char    szWorkDir[CCHMAXPATH+32];
   const char *pszParent;
   char    szPEGUILoaderPath[256];
   BOOL    fWin32App;
   FILE   *lnkfile = NULL;

   if(fDisableFolderShellLink && !fDesktop) {
       return TRUE; //pretend success
   }

   pszParent = ProgramsFolder719();
   if(pszParent) {
       //everything goes to the Programs folder; one object per name, also when
       //the application wants it on the desktop and in the start menu
       if(pszLink && IsStartMenu719(pszLink)) fDesktop = FALSE;
   }
   WPS289("WPS719-parent", pszParent ? pszParent : "(none)", fDesktop, 0);

   if(pszLink) {
       lnkfile = fopen(pszLink, "wb");
       WPS289("WPS289-fopen", pszLink, lnkfile != NULL, fDesktop);

       char *tmp;
       pszName = OSLibStripPath(pszLink);
       tmp = pszName;
       while(*tmp) {
           if(*tmp == '.') {
               *tmp = 0;
               break;
           }
           tmp++;
       }
   }
   else {
       dprintf(("OSLibWinCreateObject: pszLink == NULL!!"));
       goto fail;
   }
   dprintf(("OSLibWinCreateObject %s %s %s\n    %s %s %s %d %d", pszPath, pszArgs,
            pszWorkDir, pszName, pszDescription, pszIcoPath, iIcoNdx, fDesktop));
   dprintf(("Link path %s", pszLink));

   GetSystemDirectoryA(szSystemDir, sizeof(szSystemDir));
   if(pszWorkDir && *pszWorkDir) {
       strcpy(szWorkDir, pszWorkDir);
   }
   else {
       strcpy(szWorkDir, pszPath);
       OSLibStripFile(szWorkDir);
   }

   ODIN_QueryLoaders(NULL, 0, szPEGUILoaderPath, sizeof(szPEGUILoaderPath), NULL, 0);

   pszSetupString = (LPSTR)malloc(128 + strlen(pszPath) + strlen(pszName) +
                                  strlen(pszLink) + strlen(szSystemDir) +
                                  strlen(szWorkDir) + strlen(pszIcoPath) +
                                  strlen(szPEGUILoaderPath) +
                                  ((pszArgs) ? strlen(pszArgs) : 0) +
                                  ((pszWorkDir) ? strlen(pszWorkDir) : 0));
   if(pszSetupString == NULL) {
       DebugInt3();
       goto fail;
   }

   fWin32App = ODIN_IsWin32App(pszPath);
   if(!fWin32App)
   {//don't use the PE loader; use the program path directly
        sprintf(pszSetupString, "PROGTYPE=PM;OBJECTID=<%s%s>;EXENAME=%s;SET BEGINLIBPATH=%s;STARTUPDIR=%s;ICONFILE=%s;PARAMETERS=", (fDesktop && !pszParent) ? WPS_SHELLLINK_DESKTOP : "", pszName, pszPath, szSystemDir, szWorkDir, pszIcoPath);
   }
   else sprintf(pszSetupString, "PROGTYPE=PM;OBJECTID=<%s%s>;EXENAME=%s;SET BEGINLIBPATH=%s;STARTUPDIR=%s;ICONFILE=%s;PARAMETERS=\"%s\"", (fDesktop && !pszParent) ? WPS_SHELLLINK_DESKTOP : "", pszName, szPEGUILoaderPath, szSystemDir, szWorkDir, pszIcoPath, pszPath);
   if(pszArgs && *pszArgs) {
       strcat(pszSetupString, " ");
       strcat(pszSetupString, pszArgs);
   }
   strcat(pszSetupString, ";");

   if(fDesktop) {
       dprintf(("Name = %s", pszName));
       dprintf(("Setup string = %s", pszSetupString));

       if(pszParent) {
           //an object that is already there (start menu) stays in its folder
           strcpy(temp, pszParent);
           sprintf(szWorkDir, "<%s>", pszName);
           if(WinQueryObject(szWorkDir) ||
              FolderForLink720(pszLink, pszName, pszPath, TRUE, temp, sizeof(temp)))
           {
               hObject = WinCreateObject("WPProgram", pszName, pszSetupString,
                                         temp, CO_UPDATEIFEXISTS);
           }
       }
       else {
           //Use a different name for desktop objects
           hObject = WinCreateObject("WPProgram", pszName, pszSetupString,
                                     "<WP_DESKTOP>", CO_REPLACEIFEXISTS);
       }
   }
   else {
       if(pszParent) {
           strcpy(temp, pszParent);
           hObject = FolderForLink720(pszLink, pszName, pszPath, FALSE, temp, sizeof(temp));
       }
       else {
           //e.g.: Link path k:\source\odin32\bin\win\Start Menu\Programs\Winamp\Winamp
           OSLibStripFile(pszLink);
           pszFolder = OSLibStripPath(pszLink);
           sprintf(temp, "<FOLDER_%s>", pszFolder);
           sprintf(szWorkDir, "OBJECTID=%s;", temp);
           hObject = WinCreateObject("WPFolder", pszFolder, szWorkDir,
                                     "<ODINFOLDER>", CO_UPDATEIFEXISTS);
       }
       if(hObject) {
           hObject = WinCreateObject("WPProgram", pszName, pszSetupString,
                                     temp, CO_REPLACEIFEXISTS);
       }
       else {
           hObject = 1; //force silent failure
       }
   }

   WPS289("WPS289-wincreate", pszName, (ULONG)hObject, fDesktop ? 1 : 0);
   if(!hObject) {
       WPS289("WPS289-wincreate-err", pszSetupString, WinGetLastError(0), 0);
       dprintf(("ERROR: WinCreateObject failed!!"));
   }
   else {
       //write WPS object info to lnk file

       //write magic string
       fwrite(WPS_SHELLLINK_MAGIC, 1, sizeof(WPS_SHELLLINK_MAGIC)-1, lnkfile);
       //and WPS object id
       if(fDesktop && !pszParent) {
           fwrite(WPS_SHELLLINK_DESKTOP, 1, sizeof(WPS_SHELLLINK_DESKTOP)-1, lnkfile);
       }
       fwrite(pszName, 1, strlen(pszName), lnkfile);
   }
   free(pszSetupString);
   if(lnkfile) fclose(lnkfile);
   return hObject != 0;

fail:
   if(lnkfile) fclose(lnkfile);
   return FALSE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API OSLibIsShellLink(LPSTR lpszLink)
{
    char szLinkFile[CCHMAXPATH];
    BOOL fIsShellLink = FALSE;

    strcpy(szLinkFile, lpszLink);
    strupr(szLinkFile);
    if(strstr(szLinkFile, ".LNK"))
    {//could be a shelllink file, check for magic string at start of the file
       FILE *lnkfile;

       lnkfile = fopen(lpszLink, "r");
       if(lnkfile == NULL) return FALSE;

       char  szMagic[sizeof(WPS_SHELLLINK_MAGIC)];

       memset(szMagic, 0, sizeof(szMagic));
       fread(szMagic, sizeof(szMagic)-1, 1, lnkfile);

       if(!strcmp(szMagic, WPS_SHELLLINK_MAGIC)) {
           fIsShellLink = TRUE;
       }
       fclose(lnkfile);
    }
    return fIsShellLink;
}
//******************************************************************************
// OSLibWinDeleteObject
//
// Delete object with object id stored in the file
//
// Parameters:
//
//     LPSTR lpszLink        - shelllink file
//
// Returns:
//     FALSE	- failure
//     TRUE     - success
//
//******************************************************************************
BOOL WIN32API OSLibWinDeleteObject(LPSTR lpszLink)
{
    char szObjectId[CCHMAXPATH];
    HOBJECT hObject;
    int wpsobjectidsize;
    FILE *lnkfile;

    lnkfile = fopen(lpszLink, "r");
    if(lnkfile == NULL) return FALSE;

    char  szMagic[sizeof(WPS_SHELLLINK_MAGIC)];

    memset(szMagic, 0, sizeof(szMagic));
    fread(szMagic, sizeof(szMagic)-1, 1, lnkfile);

    if(!strcmp(szMagic, WPS_SHELLLINK_MAGIC))
    {
        fseek(lnkfile, 0, SEEK_END);
        wpsobjectidsize = ftell(lnkfile) - sizeof(WPS_SHELLLINK_MAGIC) + 2;
        fseek(lnkfile, sizeof(WPS_SHELLLINK_MAGIC)-1, SEEK_SET);

        memset(szObjectId, 0, sizeof(szObjectId));
        szObjectId[0] = '<';
        fread(&szObjectId[1], min(wpsobjectidsize, sizeof(szObjectId)-1), 1, lnkfile);
        strcat(szObjectId, ">");

        hObject = WinQueryObject(szObjectId);
        if(hObject) {
            WinDestroyObject(hObject);
        }
    }
    fclose(lnkfile);
    return TRUE;
}
//******************************************************************************
//******************************************************************************

} // extern "C"
