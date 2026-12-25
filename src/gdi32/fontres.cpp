/* $Id: fontres.cpp,v 1.1 2004-01-11 11:42:13 sandervl Exp $ */


/*
 * GDI32 font apis
 *
 * Copyright 2003 Sander van Leeuwen (sandervl@innotek.de)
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
#include <stdio.h>
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
//290: trace helper, the text becomes part of the tag
static void FT290(const char *tag, const char *s, DWORD a, DWORD b)
{
    char buf[300];
    int n = 0;
    while(tag[n] && n < 40) { buf[n] = tag[n]; n++; }
    buf[n++] = ' ';
    while(s && *s && n < 290) buf[n++] = *s++;
    buf[n] = 0;
    OdinTraceExt(buf, a, b);
}
#include <stdarg.h>
#include <ctype.h>
#include <string.h>
#include <dbglog.h>
#include <unicode.h>
#include <heapstring.h>
#include <neexe.h>
#include <objhandle.h>
#include <font.h>
#include <vmutex.h>
#include "ft2supp.h"

#include "oslibgpi.h"
#include <dcdata.h>
#include <winreg.h>

#define DBG_LOCALLOG    DBG_fontres
#include "dbglocal.h"

#define TESTFONT_RESNAME    	"TESTFONT"

//just picking a reasonable maximum; don't want to mess with linked lists
#define MAX_PUBLICFONTS		32

typedef struct {
  char  szFaceName[32];
  char  szFontResName[260];
  char  szFileName[260];
  char *pFontData;
  DWORD dwFontSize;
} SCALABLEFONTS;


static SCALABLEFONTS    *publicfonts = NULL;
static VMutex fntmutex;

#define FntLock()	fntmutex.enter()
#define FntUnlock()     fntmutex.leave()


//******************************************************************************
// Remember the font filename for GetFontData if this is a font previously
// registered with AddFontResource
//******************************************************************************
BOOL RegisterFont(HFONT hFont, LPSTR lfFaceName)
{
    if(!publicfonts) {
        return FALSE;
    }

    FntLock();
    int i;
    for(i=0;i<MAX_PUBLICFONTS;i++) {
        if(strcmp(publicfonts[i].szFaceName, lfFaceName) == 0) {
#ifdef DEBUG
            dprintf(("Remember font file %s for font %x", publicfonts[i].szFileName, hFont));
            if(GetFileAttributesA(publicfonts[i].szFileName) == -1) {
                dprintf(("ERROR: font file does not exist anymore!!!!!!"));
            }
#endif
            ObjSetHandleGDI32Data(hFont, HNDL_FONT, (DWORD)&publicfonts[i]);
            break;
        }
    }
    FntUnlock();
    if(i == MAX_PUBLICFONTS) {
        return FALSE;
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
static LPVOID ReadEntireFile(LPSTR lpszFileName, DWORD *lpdwSize = NULL)
{
    HFILE hFile = INVALID_HANDLE_VALUE;

    DWORD dwSize, dwBytesRead, ret;
    LPVOID lpFileData = NULL;

    hFile = CreateFileA(lpszFileName,
                        GENERIC_READ,      
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL,                              
                        OPEN_EXISTING,
                        0, 
                        NULL);                             

    if(hFile == INVALID_HANDLE_VALUE) {
        DebugInt3();
        goto failure;
    }  
    //determine filesize
    dwSize = SetFilePointer(hFile, 0, NULL, FILE_END);
    SetFilePointer(hFile, 0, NULL, FILE_BEGIN);

    //allocate memory to hold the entire file
    lpFileData = (char *)malloc(dwSize);
    if(lpFileData == NULL) {
        DebugInt3();
        goto failure; 
    }
    //and read it
    ret = ReadFile(hFile, lpFileData, dwSize, &dwBytesRead, NULL);
    if(ret == FALSE || dwBytesRead != dwSize) {
        DebugInt3();
        goto failure;
    }
    if(lpdwSize) *lpdwSize = dwSize;

    CloseHandle(hFile);
    return lpFileData;

failure:
    if(hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
    if(lpFileData) free(lpFileData);
    return NULL;
}
//******************************************************************************
//******************************************************************************
//patch 359: big-endian readers and the sfnt table lookup used by GetFontData
static DWORD be32_359(const BYTE *p) { return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3]; }
static DWORD be16_359(const BYTE *p) { return ((DWORD)p[0] << 8) | p[1]; }

//Copies (or measures) a window of a memory block as GetFontData does.
static DWORD copyWindow359(const BYTE *base, DWORD len, DWORD dwOffset, LPVOID lpvBuffer, DWORD cbData)
{
    DWORD avail, n;
    if(dwOffset > len) return GDI_ERROR;
    avail = len - dwOffset;
    n = (cbData == 0 || cbData > avail) ? avail : cbData;
    if(lpvBuffer == NULL) return n;
    memcpy(lpvBuffer, base + dwOffset, n);
    return n;
}

//dwTable is the table tag as Windows passes it: the four characters in memory order.
//Returns GDI_ERROR if the table is not in the font.
static DWORD sfntTable359(const BYTE *d, DWORD size, DWORD dwTable, DWORD dwOffset,
                          LPVOID lpvBuffer, DWORD cbData)
{
    DWORD base = 0, num, k;
    BOOL  isTtc = (size >= 16 && memcmp(d, "ttcf", 4) == 0);

    if(dwTable == 0) return copyWindow359(d, size, dwOffset, lpvBuffer, cbData);   //whole file
    if(memcmp(&dwTable, "ttcf", 4) == 0)
        return isTtc ? copyWindow359(d, size, dwOffset, lpvBuffer, cbData) : GDI_ERROR;
    if(isTtc) base = be32_359(d + 12);                                              //first font of the collection
    if(base + 12 > size) return GDI_ERROR;
    num = be16_359(d + base + 4);
    for(k = 0; k < num; k++) {
        DWORD e = base + 12 + 16 * k;
        if(e + 16 > size) break;
        if(memcmp(d + e, &dwTable, 4) == 0) {
            DWORD tOff = be32_359(d + e + 8), tLen = be32_359(d + e + 12);
            if(tOff > size || tLen > size - tOff) return GDI_ERROR;
            return copyWindow359(d + tOff, tLen, dwOffset, lpvBuffer, cbData);
        }
    }
    return GDI_ERROR;
}

//******************************************************************************
//Patch 368: GetFontData for fonts that were not loaded with AddFontResource.
//
//Odin had no way to give an application the sfnt tables of an installed font
//(only FT2LIB, whose text output did not work for LibreOffice, soff27/28).
//LibreOffice's HarfBuzz needs them to find the glyphs (otherwise boxes).
//The font file is now found by its name: every TrueType/OpenType file listed
//under HKLM\Software\Microsoft\Windows NT\CurrentVersion\Fonts (Odin also lists
//the OS/2 fonts of \PSFONTS there) and every file in the Windows Fonts folder
//is read once (table directory and 'name' table only); family, full name and
//style are compared with the face selected in the DC. The tables then come
//from that file. ODIN_FONTFILE=0 switches this off.
//******************************************************************************
typedef struct {
    char path[MAX_PATH];
    char family[64];
    char full[96];
    char sub[48];
} FONTFILE368;

static FONTFILE368 *ff368      = NULL;
static int          ff368Count = 0;
static int          ff368Cap   = 0;
static LONG         ff368State = 0;      //0 not built, 1 building, 2 built

typedef struct {
    char   path[MAX_PATH];
    BYTE  *data;
    DWORD  size;
} FONTCACHE368;
static FONTCACHE368 fc368[6];
static int          fc368Next = 0;

//Decodes the name record (platform 3: UTF-16BE, platform 1: 8 bit) into ASCII.
static void name368(const BYTE *p, DWORD len, int utf16, char *out, int cap)
{
    int n = 0;
    DWORD i;
    if(utf16) {
        for(i = 0; i + 1 < len && n < cap - 1; i += 2) {
            DWORD c = ((DWORD)p[i] << 8) | p[i + 1];
            out[n++] = (char)(c < 0x80 ? c : '?');
        }
    }
    else for(i = 0; i < len && n < cap - 1; i++) out[n++] = (char)p[i];
    out[n] = 0;
}

//Fills family/full/sub from a 'name' table; Windows names win over Mac names,
//the typographic family (16/17) is used only when there is no family (1/2).
static void names368(const BYTE *t, DWORD len, FONTFILE368 *f)
{
    DWORD count, strOff, i;
    int got[5] = {0, 0, 0, 0, 0};     //rank of the name found: 0 none, 1 mac, 2 windows
    if(len < 6) return;
    count  = be16_359(t + 2);
    strOff = be16_359(t + 4);
    for(i = 0; i < count && 6 + 12 * i + 12 <= len; i++) {
        const BYTE *r = t + 6 + 12 * i;
        DWORD pid = be16_359(r), eid = be16_359(r + 2), lang = be16_359(r + 4);
        DWORD nid = be16_359(r + 6), l = be16_359(r + 8), o = be16_359(r + 10);
        int rank, slot;
        char *dst; int cap;
        if(nid == 1) slot = 1; else if(nid == 2) slot = 2; else if(nid == 4) slot = 4;
        else continue;
        if(pid == 3 && (eid == 1 || eid == 0)) rank = (lang == 0x409) ? 3 : 2;
        else if(pid == 1 && eid == 0 && lang == 0) rank = 1;
        else continue;
        if(rank <= got[slot]) continue;
        if(strOff + o + l > len) continue;
        dst = slot == 1 ? f->family : slot == 2 ? f->sub : f->full;
        cap = slot == 1 ? (int)sizeof(f->family) : slot == 2 ? (int)sizeof(f->sub) : (int)sizeof(f->full);
        name368(t + strOff + o, l, pid == 3, dst, cap);
        got[slot] = rank;
    }
}

//Reads the names of one font file; FALSE if it is no TrueType/OpenType file.
static BOOL readNames368(const char *path, FONTFILE368 *f)
{
    HANDLE h;
    BYTE   hdr[12 + 16 * 64], *nt = NULL;
    DWORD  got = 0, base = 0, num, k, nOff = 0, nLen = 0;
    BOOL   ok = FALSE;

    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if(h == INVALID_HANDLE_VALUE) return FALSE;
    if(!ReadFile(h, hdr, sizeof(hdr), &got, NULL) || got < 12) goto done;
    if(memcmp(hdr, "ttcf", 4) == 0) {
        base = be32_359(hdr + 12);
        if(SetFilePointer(h, base, NULL, FILE_BEGIN) != base) goto done;
        if(!ReadFile(h, hdr, sizeof(hdr), &got, NULL) || got < 12) goto done;
    }
    if(!(be32_359(hdr) == 0x00010000 || memcmp(hdr, "OTTO", 4) == 0 || memcmp(hdr, "true", 4) == 0)) goto done;
    num = be16_359(hdr + 4);
    for(k = 0; k < num && 12 + 16 * k + 16 <= got; k++) {
        if(memcmp(hdr + 12 + 16 * k, "name", 4) == 0) {
            nOff = be32_359(hdr + 12 + 16 * k + 8);
            nLen = be32_359(hdr + 12 + 16 * k + 12);
        }
    }
    if(!nLen || nLen > 1024 * 1024) goto done;
    nt = (BYTE *)malloc(nLen);
    if(!nt) goto done;
    if(SetFilePointer(h, nOff, NULL, FILE_BEGIN) != nOff) goto done;
    if(!ReadFile(h, nt, nLen, &got, NULL) || got != nLen) goto done;
    memset(f, 0, sizeof(*f));
    strncpy(f->path, path, sizeof(f->path) - 1);
    names368(nt, nLen, f);
    ok = f->family[0] != 0;
done:
    if(nt) free(nt);
    CloseHandle(h);
    return ok;
}

static void addFile368(const char *path)
{
    FONTFILE368 f;
    int i;
    for(i = 0; i < ff368Count; i++)
        if(!stricmp(ff368[i].path, path)) return;
    if(!readNames368(path, &f)) return;
    if(ff368Count == ff368Cap) {
        int ncap = ff368Cap ? ff368Cap * 2 : 256;
        FONTFILE368 *n = (FONTFILE368 *)realloc(ff368, ncap * sizeof(FONTFILE368));
        if(!n) return;
        ff368 = n;
        ff368Cap = ncap;
    }
    ff368[ff368Count++] = f;
}

static BOOL isFontFile368(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!stricmp(dot, ".ttf") || !stricmp(dot, ".otf") || !stricmp(dot, ".ttc"));
}

static void build368(void)
{
    char fontsDir[MAX_PATH], spec[MAX_PATH], path[MAX_PATH];
    HKEY hk;
    WIN32_FIND_DATAA fd;
    HANDLE hf;

    GetWindowsDirectoryA(fontsDir, sizeof(fontsDir) - 8);
    strcat(fontsDir, "\\Fonts");

    if(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
                     0, KEY_READ, &hk) == 0)
    {
        DWORD idx;
        for(idx = 0; idx < 4096; idx++) {
            char name[300], data[MAX_PATH];
            DWORD cbName = sizeof(name), cbData = sizeof(data) - 1, type;
            if(RegEnumValueA(hk, idx, name, &cbName, NULL, &type, (LPBYTE)data, &cbData) != 0) break;
            data[cbData < sizeof(data) ? cbData : sizeof(data) - 1] = 0;
            if(!isFontFile368(data)) continue;
            if(strchr(data, ':') || data[0] == '\\')
                strcpy(path, data);
            else {
                if(strlen(fontsDir) + strlen(data) + 2 >= sizeof(path)) continue;
                sprintf(path, "%s\\%s", fontsDir, data);
            }
            addFile368(path);
        }
        RegCloseKey(hk);
    }
    sprintf(spec, "%s\\*", fontsDir);
    hf = FindFirstFileA(spec, &fd);
    if(hf != INVALID_HANDLE_VALUE) {
        do {
            if(!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && isFontFile368(fd.cFileName) &&
               strlen(fontsDir) + strlen(fd.cFileName) + 2 < sizeof(path)) {
                sprintf(path, "%s\\%s", fontsDir, fd.cFileName);
                addFile368(path);
            }
        } while(FindNextFileA(hf, &fd));
        FindClose(hf);
    }
    OdinTraceExt("FNT368-files", (DWORD)ff368Count, 0);
}

static BOOL hasWord368(const char *s, const char *w)
{
    char a[96], b[32];
    int i;
    for(i = 0; s[i] && i < 95; i++) a[i] = (char)tolower((unsigned char)s[i]);
    a[i] = 0;
    for(i = 0; w[i] && i < 31; i++) b[i] = (char)tolower((unsigned char)w[i]);
    b[i] = 0;
    return strstr(a, b) != NULL;
}

//Finds the file of face (bold/italic as requested); NULL if unknown.
static const char *findFile368(const char *face, BOOL bold, BOOL italic)
{
    int i, best = -1, bestScore = -1;
    for(i = 0; i < ff368Count; i++) {
        FONTFILE368 *f = &ff368[i];
        int score;
        BOOL fb, fi;
        if(!stricmp(f->family, face)) score = 50;           //style decides below
        else if(!stricmp(f->full, face)) score = 100;       //"Arial Bold" asked for as face
        else continue;
        fb = hasWord368(f->sub, "bold") || hasWord368(f->full, "bold");
        fi = hasWord368(f->sub, "italic") || hasWord368(f->sub, "oblique") ||
             hasWord368(f->full, "italic") || hasWord368(f->full, "oblique");
        if(score == 50) {
            if(fb == bold)   score += 20;
            if(fi == italic) score += 20;
            if(!fb && !fi && !hasWord368(f->sub, "regular") && !hasWord368(f->sub, "normal") &&
               !hasWord368(f->sub, "book") && !hasWord368(f->sub, "roman")) score -= 5;   //Light, Condensed ...
        }
        if(score > bestScore) { bestScore = score; best = i; }
    }
    return best >= 0 ? ff368[best].path : NULL;
}

//Returns the file content (cached) or NULL.
static const BYTE *fileData368(const char *path, DWORD *size)
{
    int i;
    for(i = 0; i < 6; i++)
        if(fc368[i].data && !stricmp(fc368[i].path, path)) { *size = fc368[i].size; return fc368[i].data; }
    i = fc368Next;
    fc368Next = (fc368Next + 1) % 6;
    if(fc368[i].data) free(fc368[i].data);
    fc368[i].data = (BYTE *)ReadEntireFile((LPSTR)path, &fc368[i].size);
    strncpy(fc368[i].path, path, sizeof(fc368[i].path) - 1);
    if(!fc368[i].data) return NULL;
    *size = fc368[i].size;
    return fc368[i].data;
}

static VMutex fontFile368Mutex;

//GetFontData through the font file; GDI_ERROR + *handled = FALSE if the file is unknown.
static DWORD GetFontDataFile368(HDC hdc, DWORD dwTable, DWORD dwOffset, LPVOID lpvBuffer, DWORD cbData, BOOL *handled)
{
    const char *e = getenv("ODIN_FONTFILE");
    char face[64];
    LOGFONTA lf;
    HFONT hFont;
    const char *path;
    const BYTE *data;
    DWORD size, ret;
    static LONG t368 = 0;

    *handled = FALSE;
    if(e && e[0] == '0') return GDI_ERROR;

    face[0] = 0;
    GetTextFaceA(hdc, sizeof(face) - 1, face);
    if(!face[0]) return GDI_ERROR;
    memset(&lf, 0, sizeof(lf));
    hFont = (HFONT)GetCurrentObject(hdc, OBJ_FONT);
    if(hFont) GetObjectA(hFont, sizeof(lf), &lf);

    fontFile368Mutex.enter();
    if(ff368State == 0) {
        ff368State = 1;
        build368();
        ff368State = 2;
    }
    path = findFile368(face, lf.lfWeight >= 600, lf.lfItalic != 0);
    if(!path) {
        fontFile368Mutex.leave();
        if(t368 < 30) { t368++; FT290("FNT368-none", face, 0, 0); }
        return GDI_ERROR;
    }
    data = fileData368(path, &size);
    if(!data) {
        fontFile368Mutex.leave();
        if(t368 < 30) { t368++; FT290("FNT368-read", path, 0, 0); }
        return GDI_ERROR;
    }
    ret = sfntTable359(data, size, dwTable, dwOffset, lpvBuffer, cbData);
    fontFile368Mutex.leave();
    *handled = TRUE;
    if(t368 < 30 && dwTable == 0x70616D63 /* cmap */ && lpvBuffer == NULL) {
        t368++;
        FT290("FNT368-file", path, (DWORD)lf.lfWeight | ((DWORD)lf.lfItalic << 16), ret);
    }
    return ret;
}

//******************************************************************************
//Patch 634: the whole font file behind the font selected in hdc (same choice as GetFontData), for
//drawing its glyphs. The data stays valid until FontFileUnlock634, which has to follow a TRUE.
//******************************************************************************
BOOL FontFileLock634(HDC hdc, LOGFONTA *lf, const BYTE **data, DWORD *size, BOOL *fakeBold, BOOL *fakeItalic)
{
    char  face[64];
    HFONT hFont = (HFONT)GetCurrentObject(hdc, OBJ_FONT);
    SCALABLEFONTS *font;
    BOOL  bold, italic;

    *fakeBold = *fakeItalic = FALSE;
    if(!hFont || !GetObjectA(hFont, sizeof(*lf), lf)) return FALSE;
    bold   = lf->lfWeight >= 600;
    italic = lf->lfItalic != 0;

    font = (SCALABLEFONTS *)ObjQueryHandleGDI32Data(hFont, HNDL_FONT);
    fontFile368Mutex.enter();
    if(font) {
        if(font->pFontData == NULL)
            font->pFontData = (char *)ReadEntireFile(font->szFileName, &font->dwFontSize);
        *data = (const BYTE *)font->pFontData;
        *size = font->dwFontSize;
    }
    else {
        const char *path = NULL;
        int i;
        face[0] = 0;
        GetTextFaceA(hdc, sizeof(face) - 1, face);
        if(ff368State == 0) {
            ff368State = 1;
            build368();
            ff368State = 2;
        }
        if(face[0]) path = findFile368(face, bold, italic);
        *data = path ? fileData368(path, size) : NULL;
        for(i = 0; *data && i < ff368Count; i++) {
            FONTFILE368 *f = &ff368[i];
            if(f->path != path) continue;
            *fakeBold   = bold && !hasWord368(f->sub, "bold") && !hasWord368(f->full, "bold") &&
                          !hasWord368(f->full, "black") && !hasWord368(f->full, "heavy");
            *fakeItalic = italic && !hasWord368(f->sub, "italic") && !hasWord368(f->sub, "oblique") &&
                          !hasWord368(f->full, "italic") && !hasWord368(f->full, "oblique");
            break;
        }
    }
    if(*data && *size > 100) return TRUE;
    fontFile368Mutex.leave();
    return FALSE;
}

void FontFileUnlock634(void)
{
    fontFile368Mutex.leave();
}

static DWORD GetFontData358Inner(HDC hdc, DWORD dwTable,
                           DWORD dwOffset,
                           LPVOID lpvBuffer,
                           DWORD cbData)
{
    HFONT hFont;
    SCALABLEFONTS *font;

    dprintf(("GDI32: GetFontData, partially implemented"));

    hFont = GetCurrentObject(hdc, OBJ_FONT);
    if(hFont == 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return GDI_ERROR;
    }
    font = (SCALABLEFONTS *)ObjQueryHandleGDI32Data(hFont, HNDL_FONT);
    if(font == NULL) {
        {   //patch 368: the tables from the font file found by name
            BOOL handled368;
            DWORD r368 = GetFontDataFile368(hdc, dwTable, dwOffset, lpvBuffer, cbData, &handled368);
            if(handled368) return r368;
        }
        //patch 359: the FT2 library wants the presentation space, not the Odin DC handle.
        //ODIN_FONTDATA=0 restores the old call.
        const char *e359 = getenv("ODIN_FONTDATA");
        if(!(e359 && *e359 == '0')) {
            pDCData pHps = (pDCData)OSLibGpiQueryDCData(hdc);
            if(pHps && pHps->hps)
                return FT2Module.Ft2GetFontData(pHps->hps, dwTable, dwOffset, lpvBuffer, cbData);
        }
        return FT2Module.Ft2GetFontData(hdc, dwTable, dwOffset, lpvBuffer, cbData);
    }

    if(font->pFontData == NULL) 
    {
        font->pFontData = (char *)ReadEntireFile(font->szFileName, &font->dwFontSize);
        if(!font->pFontData) return GDI_ERROR;
    }

    //patch 359: tables of a registered TrueType/OpenType file are read from its directory
    //(HarfBuzz in LibreOffice asks for cmap, hmtx, GSUB ...). ODIN_FONTDATA=0: old behaviour
    {
        const char *e359 = getenv("ODIN_FONTDATA");
        if(!(e359 && *e359 == '0'))
            return sfntTable359((const BYTE *)font->pFontData, font->dwFontSize, dwTable, dwOffset, lpvBuffer, cbData);
    }

    cbData = min(cbData, font->dwFontSize);
    if(dwTable == 0 && dwOffset == 0) {
        if(lpvBuffer == NULL) return font->dwFontSize;

        memcpy(lpvBuffer, font->pFontData, cbData);
        return cbData;
    }

    //todo: parse TTF structure (haven't seen anybody rely on that yet)

  return(GDI_ERROR);
}
//patch 358 (diagnostic): log the first requests of font data with face name, table, offset, size and result
DWORD WIN32API GetFontData(HDC hdc, DWORD dwTable,
                           DWORD dwOffset,
                           LPVOID lpvBuffer,
                           DWORD cbData)
{
    static LONG f358 = 0;
    char face[64];
    DWORD ret;

    Ft2AutoEnable364();
    face[0] = 0;
    if(f358 < 40) GetTextFaceA(hdc, 63, face);
    ret = GetFontData358Inner(hdc, dwTable, dwOffset, lpvBuffer, cbData);
    if(f358 < 40) {
        f358++;
        FT290("GFD358", face, dwTable, dwOffset);
        OdinTraceExt("GFD358-cb", cbData, ret);
    }
    return ret;
}
//******************************************************************************
//TODO: supposed to support more than only .fon files
//******************************************************************************
int WIN32API AddFontResourceA(LPCSTR szFont)
{
    DWORD   ret, alignment, nrFonts, fontOrdinal, i;
    PIMAGE_DOS_HEADER pDosHdr = NULL;
    PIMAGE_OS2_HEADER pNEHdr;
    struct resource_typeinfo_s *pResInfo;
    struct resource_nameinfo_s *pNameInfo;
    LPFONTDIR16 pFontDir = NULL;
    char  *pFontNameId;
    char  *pResNameTable;
    char  *pFontPath, *newname = NULL, *extension;
    char   szFamily[32], szFace[32];

    dprintf(("GDI32: AddFontResourceA %s", szFont));
    FT290("FT290-add", szFont, GetFileAttributesA(szFont), 0);

    //277: Windows looks for a plain file name (no path) in the Fonts directory
    //(the MSI installer calls AddFontResource("ARIAL.TTF"))
    char szFontFull[MAX_PATH];
    if(GetFileAttributesA(szFont) == -1 && !strchr(szFont, '\\') && !strchr(szFont, '/') && !strchr(szFont, ':')) {
        UINT l = GetWindowsDirectoryA(szFontFull, sizeof(szFontFull) - 1);
        if(l && l + 8 + strlen(szFont) < sizeof(szFontFull)) {
            strcpy(szFontFull + l, "\\Fonts\\");
            strcat(szFontFull, szFont);
            if(GetFileAttributesA(szFontFull) != -1) szFont = szFontFull;
        }
    }

    if(GetFileAttributesA(szFont) == -1) {
        dprintf(("WARNING: Font res file doesn't exists"));
        FT290("FT290-add-nofile", szFont, 0, 0);
        SetLastError(ERROR_INVALID_PARAMETER); 
        return FALSE;
    }

    //Support for raw .ttf files as well
    newname = strupr(strdup(szFont));
    extension = strrchr(newname, '.');
    if (!strcmp(extension, ".TTF"))
    {    
	    //get font family and face names
	    OSLibGpiQueryFontName(newname, szFamily, szFace, sizeof(szFamily));
    }
    else
    {
	    pDosHdr = (PIMAGE_DOS_HEADER)ReadEntireFile((LPSTR)szFont);
	    if(!pDosHdr) return FALSE;
   
	    pNEHdr  = (PIMAGE_OS2_HEADER) ((char *)pDosHdr + pDosHdr->e_lfanew);
	    if(pDosHdr->e_magic != IMAGE_DOS_SIGNATURE || 
	       pNEHdr->ne_magic != IMAGE_OS2_SIGNATURE) {
	        dprintf(("Unknown file format"));
	        goto failure;
    }

	    pResInfo = (struct resource_typeinfo_s *)((char *)pNEHdr + pNEHdr->ne_rsrctab);
	    alignment = *(WORD *)pResInfo;
	    pResInfo = (struct resource_typeinfo_s *)((char *)pResInfo+sizeof(WORD));

	    //first resource is a font directory
	    if(pResInfo->type_id != NE_RSCTYPE_FONTDIR && pResInfo->count != 1) {
	        dprintf(("Unknown file format"));
	        goto failure;
	    }
	    pNameInfo = (struct resource_nameinfo_s *)(pResInfo+1);
	    pFontDir    = (LPFONTDIR16)((char *)pDosHdr + (pNameInfo->offset << alignment));
	    //first word = length followed by the string (not terminated)
	    pFontNameId = (char *)pResInfo - sizeof(WORD) + pNameInfo->id;
	
	    nrFonts     = *(WORD *)pFontDir;
	    fontOrdinal = *((WORD *)pFontDir+1);
	    pFontDir    = (LPFONTDIR16)((char *)pFontDir + 2*sizeof(WORD));

	    pResNameTable = (char *)pNEHdr + pNEHdr->ne_restab;

	    //second resource is the absolute path of the TTF file
	    pResInfo  = (struct resource_typeinfo_s *)(pNameInfo+1);
	    if(pResInfo->type_id != 0x80CC && pResInfo->count != 1) {
        	dprintf(("Unknown file format"));
	        goto failure;
	    }
	    pNameInfo = (struct resource_nameinfo_s *)(pResInfo+1);
	    pFontPath = ((char *)pDosHdr + (pNameInfo->offset << alignment));

            free(newname);
   
	    //GPI makes assumptions about the file based on the extention (d'oh)
	    newname = strdup(pFontPath);
	    extension = strrchr(newname, '.');
    
	    strcpy(extension, ".TTF");
	    CopyFileA(pFontPath, newname, FALSE);
    }
         	
    //Load the TrueType font
    ret = OSLibGpiLoadFonts(newname);
    FT290("FT290-add-gpi", newname, ret, 0);
    if(ret == FALSE) {
        dprintf(("OSLibGpiLoadFonts %s failed!!", pFontPath));
        //278: ODIN_FONTOK=1 -> report success if the font file exists, so installers
        //     (MSI InstallFonts) do not abort/ask on every font
        {
            const char *e278 = getenv("ODIN_FONTOK");
            if(!(e278 && *e278 == '0')) { //patch 317: default on
                free(newname);
                if(pDosHdr) free(pDosHdr);
                return 1;
            }
        }
        goto failure;
    }

    //add to the list of known public fonts that we added before
    if(publicfonts == NULL) {
        publicfonts = (SCALABLEFONTS*)malloc(MAX_PUBLICFONTS*sizeof(SCALABLEFONTS));
        if(publicfonts == NULL) {
            DebugInt3();
            goto failure;
        }
        memset(publicfonts, 0, MAX_PUBLICFONTS*sizeof(SCALABLEFONTS));
    }
    FntLock();
    for(i=0;i<MAX_PUBLICFONTS;i++) {
        if(publicfonts[i].szFaceName[0] == 0) {
            break;
        }
    }
    if(i == MAX_PUBLICFONTS) {
        FntUnlock();
        DebugInt3();
        goto failure;
    }
    strncpy(publicfonts[i].szFileName, newname, sizeof(publicfonts[i].szFileName));
    if (pFontDir)
      strncpy(publicfonts[i].szFaceName, pFontDir->szDeviceName, sizeof(publicfonts[i].szFaceName));
    else
      strncpy(publicfonts[i].szFaceName, szFace, sizeof(publicfonts[i].szFaceName));
    strncpy(publicfonts[i].szFontResName, szFont, sizeof(publicfonts[i].szFontResName));
    publicfonts[i].pFontData = NULL;
    FntUnlock();

    free(newname);
    free(pDosHdr);
    FT290("FT290-add-ok", szFont, 1, 0);
    return 1;

failure:
    FT290("FT290-add-fail", szFont, 0, 0);
    if(pDosHdr) free(pDosHdr);
    if(newname) free(newname);
    return 0;
}
//******************************************************************************
//******************************************************************************
int WIN32API AddFontResourceW(LPCWSTR szFont)
{
 char *astring = UnicodeToAsciiString((LPWSTR)szFont);
    int  ret;

    dprintf(("GDI32: AddFontResourceW"));
    ret = AddFontResourceA(astring);
    FreeAsciiString(astring);
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API RemoveFontResourceA(LPCSTR lpszFont)
{
    BOOL ret;

    dprintf(("GDI32: RemoveFontResourceA %s", lpszFont));

    //290: on a reinstall MSI first removes the font that an earlier run
    //     registered. This process never loaded it, so it is not in our list
    //     and we returned FALSE -> error 1907 for every font.
    //     ODIN_FONTOK=1: report success for an unknown font.
    const char *e290 = getenv("ODIN_FONTOK");
    BOOL fOk290 = !(e290 && *e290 == '0'); //patch 317: default on
    FT290("FT290-remove", lpszFont, publicfonts != NULL, fOk290);
    
    if(!publicfonts) {
        dprintf(("WARNING: font not found in our list!!"));
        return fOk290 ? TRUE : FALSE;
    }
    FntLock();
    int i;
    for(i=0;i<MAX_PUBLICFONTS;i++) {
        if(strcmp(publicfonts[i].szFontResName, lpszFont) == 0)  
        {
            ret = OSLibGpiUnloadFonts(publicfonts[i].szFileName);
            DeleteFileA(publicfonts[i].szFileName);

            if(publicfonts[i].pFontData) free(publicfonts[i].pFontData);
            publicfonts[i].pFontData     = 0;
            publicfonts[i].szFileName[0] = 0;
            publicfonts[i].szFaceName[0] = 0;
            break;
        }
    }
    FntUnlock();
    if(i == MAX_PUBLICFONTS) {
        dprintf(("WARNING: font not found in our list!!"));
// no need to trap on a warning        DebugInt3();
        return fOk290 ? TRUE : FALSE;
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API RemoveFontResourceW(LPCWSTR szFont)
{
 char *astring = UnicodeToAsciiString((LPWSTR)szFont);
    BOOL  ret;

    dprintf(("GDI32: RemoveFontResourceW"));
    ret = RemoveFontResourceA(astring);
    FreeAsciiString(astring);
    return ret;
}
/*****************************************************************************
 * Name      : BOOL CreateScalableFontResourceA
 * Purpose   : The CreateScalableFontResourceA function creates a font resource
 *             file for a scalable font.
 * Parameters: DWORD   fdwHidden       flag for read-only embedded font
 *             LPCSTR lpszFontRes     address of filename for font resource
 *             LPCSTR lpszFontFile    address of filename for scalable font
 *             LPCSTR lpszCurrentPath address of path to font file
 * Variables :
 * Result    : TRUE / FALSE
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API CreateScalableFontResourceA(DWORD fdwHidden,
                                          LPCSTR lpszFontRes,
                                          LPCSTR lpszFontFile,
                                          LPCSTR lpszCurrentPath)
{
    HRSRC   hRsrc;
    HINSTANCE hGdi32;
    HGLOBAL handle;
    DWORD   dwSize;
    LPVOID  lpData, lpCopy = NULL;
    HANDLE  hFile = 0;
    DWORD   ret, dwBytesWritten, alignment, nrFonts, fontOrdinal, len;
    PIMAGE_DOS_HEADER pDosHdr;
    PIMAGE_OS2_HEADER pNEHdr;
    struct resource_typeinfo_s *pResInfo;
    struct resource_nameinfo_s *pNameInfo;
    LPFONTDIR16 pFontDir;
    char  *pFontNameId;
    char  *pResNameTable;
    char  *pFontPath, *newname, *extension;
    char   szFamily[32], szFace[32];

    dprintf(("GDI32: CreateScalableFontResourceA %x %s %s %s partly implemented", fdwHidden, lpszFontRes, lpszFontFile, lpszCurrentPath));

    if(lpszCurrentPath != NULL) {
        //figure out which possibilities exist
        DebugInt3();
        return FALSE;
    }

    //This function is supposed to create a font resource file (.fot; NE dll with
    //references to the TTF file (absolute path))

    if(GetFileAttributesA(lpszFontRes) != -1) {
        dprintf(("WARNING: Font res file already exists"));
        SetLastError(ERROR_INVALID_PARAMETER); 
        return FALSE;
    }

    //fetch our font resource file example
    hGdi32 = GetModuleHandleA("GDI32");
    hRsrc = FindResourceA( hGdi32, TESTFONT_RESNAME, RT_RCDATAA );
    if(!hRsrc) {
        dprintf(("WARNING: Test font file resource not found!!"));
        DebugInt3();
        return FALSE;
    }
    handle = LoadResource(hGdi32, hRsrc);
    dwSize = SizeofResource(hGdi32, hRsrc);
    lpData = LockResource(handle);
    if(!dwSize || !handle || !lpData) {
        dprintf(("WARNING: Test font file resource not loaded/locked!!"));
        DebugInt3();
        return FALSE;
    }
    lpCopy = malloc(dwSize);
    if(lpCopy == NULL) {
        DebugInt3();
        return FALSE;
    }
    memcpy(lpCopy, lpData, dwSize);

    pDosHdr = (PIMAGE_DOS_HEADER)lpCopy;
    pNEHdr  = (PIMAGE_OS2_HEADER) ((char *)pDosHdr + pDosHdr->e_lfanew);
    if(pDosHdr->e_magic != IMAGE_DOS_SIGNATURE || 
       pNEHdr->ne_magic != IMAGE_OS2_SIGNATURE) {
        dprintf(("Unknown file format"));
        goto failure;
    }

    pResInfo = (struct resource_typeinfo_s *)((char *)pNEHdr + pNEHdr->ne_rsrctab);
    alignment = *(WORD *)pResInfo;
    pResInfo = (struct resource_typeinfo_s *)((char *)pResInfo+sizeof(WORD));

    //first resource is a font directory
    if(pResInfo->type_id != NE_RSCTYPE_FONTDIR && pResInfo->count != 1) {
        dprintf(("Unknown file format"));
        goto failure;
    }
    pNameInfo = (struct resource_nameinfo_s *)(pResInfo+1);
    pFontDir    = (LPFONTDIR16)((char *)pDosHdr + (pNameInfo->offset << alignment));
    //first word = length followed by the string (not terminated)
    pFontNameId = (char *)pResInfo - sizeof(WORD) + pNameInfo->id;

    //GPI makes assumptions about the file based on the extention (d'oh)
    newname = strdup(lpszFontFile);
    extension = strrchr(newname, '.');
    
    strcpy(extension, ".TTF");
    CopyFileA(lpszFontFile, newname, FALSE);

    //get font family and face names
    OSLibGpiQueryFontName(newname, szFamily, szFace, sizeof(szFamily));

    DeleteFileA(newname);
    free(newname);

    nrFonts     = *(WORD *)pFontDir;
    fontOrdinal = *((WORD *)pFontDir+1);
    pFontDir    = (LPFONTDIR16)((char *)pFontDir + 2*sizeof(WORD));

    //copy family and face names to fontdir structure
    len = strlen(szFamily);
    strcpy(pFontDir->szDeviceName, szFamily);
    strcpy(pFontDir->szDeviceName + len + 1, szFace);

    dprintf(("Family %s, Face %s", szFamily, szFace));

    pResNameTable = (char *)pNEHdr + pNEHdr->ne_restab;

    //second resource is the absolute path of the TTF file
    pResInfo  = (struct resource_typeinfo_s *)(pNameInfo+1);
    if(pResInfo->type_id != 0x80CC && pResInfo->count != 1) {
        dprintf(("Unknown file format"));
        goto failure;
    }
    pNameInfo = (struct resource_nameinfo_s *)(pResInfo+1);
    pFontPath = ((char *)pDosHdr + (pNameInfo->offset << alignment));
    //overwrite absolute font path
    strcpy(pFontPath, lpszFontFile);
    pNameInfo->length = strlen(lpszFontFile)+1;

    hFile = CreateFileA(lpszFontRes,                      
                        GENERIC_READ | GENERIC_WRITE,      
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL,                              
                        CREATE_NEW,
                        0, 
                        NULL);                             

    if(hFile == INVALID_HANDLE_VALUE) {
        DebugInt3();
        goto failure;
    }  
    ret = WriteFile(hFile, lpCopy, dwSize, &dwBytesWritten, NULL);
    if(ret == FALSE || dwBytesWritten != dwSize) {
        DebugInt3();
        goto failure;
    }    
    CloseHandle(hFile);

    if(lpCopy) free(lpCopy);

    SetLastError(ERROR_SUCCESS);
    return TRUE;

failure:
    if(hFile != INVALID_HANDLE_VALUE) {
        CloseHandle(hFile);
        DeleteFileA(lpszFontRes);
    }
    if(lpCopy) free(lpCopy);
    SetLastError(ERROR_INVALID_PARAMETER); //not correct
  return FALSE;
}


/*****************************************************************************
 * Name      : BOOL CreateScalableFontResourceW
 * Purpose   : The CreateScalableFontResourceW function creates a font resource
 *             file for a scalable font.
 * Parameters: DWORD   fdwHidden       flag for read-only embedded font
 *             LPCSTR lpszFontRes     address of filename for font resource
 *             LPCSTR lpszFontFile    address of filename for scalable font
 *             LPCSTR lpszCurrentPath address of path to font file
 * Variables :
 * Result    : TRUE / FALSE
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Mon, 1998/06/15 08:00]
 *****************************************************************************/

BOOL WIN32API CreateScalableFontResourceW(DWORD fdwHidden,
                                          LPCWSTR lpszFontRes,
                                          LPCWSTR lpszFontFile,
                                          LPCWSTR lpszCurrentPath)
{
  LPSTR lpszFontFileA = NULL, lpszFontResA = NULL, lpszCurrentPathA = NULL;

  dprintf(("GDI32: CreateScalableFontResourceW %x %ls %ls %ls not implemented", fdwHidden, lpszFontRes, lpszFontFile, lpszCurrentPath));

  STACK_strdupWtoA(lpszFontFile, lpszFontFileA);
  STACK_strdupWtoA(lpszFontRes, lpszFontResA);
  STACK_strdupWtoA(lpszCurrentPath, lpszCurrentPathA);
  return CreateScalableFontResourceA(fdwHidden, lpszFontResA, lpszFontFileA, lpszCurrentPathA);
}
//******************************************************************************
//******************************************************************************
