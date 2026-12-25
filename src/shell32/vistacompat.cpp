/*
 * SHELL32 shims for the Vista+ shell item / PIDL helpers.  The OS/2 host has
 * no shell namespace of this kind, so they fail with E_NOTIMPL and callers
 * take their fallback (plain file operations).
 */
#include <os2win.h>
#include <string.h>

#define VC_E_NOTIMPL    ((LONG)0x80004001)

extern "C" {

/* ---- minimal file-system IShellItem ------------------------------------------------ */
typedef struct { DWORD d1; WORD d2, d3; BYTE d4[8]; } SGUID;
static const SGUID IID_SIUnknown   = {0x00000000,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const SGUID IID_SIShellItem = {0x43826D1E,0xE718,0x42EE,{0xBC,0x55,0xA1,0xE2,0x61,0xC3,0x7B,0xFE}};

struct SItem;
struct SItemVtbl {
    LONG  (WINAPI *QueryInterface)(SItem*, const SGUID*, void**);
    ULONG (WINAPI *AddRef)(SItem*);
    ULONG (WINAPI *Release)(SItem*);
    LONG  (WINAPI *BindToHandler)(SItem*, void*, const SGUID*, const SGUID*, void**);
    LONG  (WINAPI *GetParent)(SItem*, SItem**);
    LONG  (WINAPI *GetDisplayName)(SItem*, DWORD, LPWSTR*);
    LONG  (WINAPI *GetAttributes)(SItem*, DWORD, DWORD*);
    LONG  (WINAPI *Compare)(SItem*, SItem*, DWORD, int*);
};
struct SItem { const SItemVtbl *vt; LONG ref; WCHAR path[MAX_PATH + 1]; };

LONG WINAPI SHCreateItemFromParsingName(LPCWSTR pszPath, LPVOID pbc, LPVOID riid, LPVOID *ppv);
static bool SameGuid(const SGUID *a, const SGUID *b) { return memcmp(a, b, sizeof(SGUID)) == 0; }

static LPWSTR SiAlloc(DWORD cb)
{
    typedef LPVOID (WINAPI *PFN)(DWORD);
    HMODULE h = LoadLibraryA("ole32.dll");
    PFN pfn = h ? (PFN)GetProcAddress(h, "CoTaskMemAlloc") : NULL;
    return pfn ? (LPWSTR)pfn(cb) : NULL;
}

static LONG WINAPI Si_QI(SItem *This, const SGUID *riid, void **ppv)
{
    if(!ppv) return (LONG)0x80004003;
    if(SameGuid(riid, &IID_SIUnknown) || SameGuid(riid, &IID_SIShellItem)) {
        This->vt->AddRef(This);
        *ppv = This;
        return 0;
    }
    *ppv = NULL;
    return (LONG)0x80004002;
}
static ULONG WINAPI Si_AddRef(SItem *This) { return ++This->ref; }
static ULONG WINAPI Si_Release(SItem *This)
{
    ULONG r = --This->ref;
    if(r == 0) HeapFree(GetProcessHeap(), 0, This);
    return r;
}
static LONG WINAPI Si_Bind(SItem*, void*, const SGUID*, const SGUID*, void **ppv) { if(ppv) *ppv = NULL; return VC_E_NOTIMPL; }
static LONG WINAPI Si_GetParent(SItem *This, SItem **ppsi)
{
    WCHAR dir[MAX_PATH + 1];
    int   i;
    if(!ppsi) return (LONG)0x80004003;
    *ppsi = NULL;
    lstrcpyW(dir, This->path);
    for(i = lstrlenW(dir) - 1; i > 2; i--)
        if(dir[i] == '\\' || dir[i] == '/') break;
    if(i <= 2) return (LONG)0x80070002;
    dir[i] = 0;
    return SHCreateItemFromParsingName(dir, NULL, (LPVOID)&IID_SIShellItem, (LPVOID*)ppsi);
}
static LONG WINAPI Si_GetDisplayName(SItem *This, DWORD sigdn, LPWSTR *ppsz)
{
    const WCHAR *src = This->path;
    LPWSTR out;
    if(!ppsz) return (LONG)0x80004003;
    *ppsz = NULL;
    if(sigdn == 0 || sigdn == 0x8001c001 /*PARENTRELATIVE*/ || sigdn == 0x80018001 /*PARENTRELATIVEPARSING*/
       || sigdn == 0x80031001 /*PARENTRELATIVEEDITING*/ || sigdn == 0x8007c001 /*FORADDRESSBAR*/) {
        const WCHAR *p;
        for(p = src + lstrlenW(src); p > src && p[-1] != '\\' && p[-1] != '/'; p--) ;
        if(*p) src = p;
    }
    out = SiAlloc((lstrlenW(src) + 1) * sizeof(WCHAR));
    if(!out) return (LONG)0x8007000E;
    lstrcpyW(out, src);
    *ppsz = out;
    return 0;
}
static LONG WINAPI Si_GetAttributes(SItem *This, DWORD mask, DWORD *pattr)
{
    DWORD a = GetFileAttributesW(This->path);
    DWORD r = 0;
    if(!pattr) return (LONG)0x80004003;
    if(a == 0xFFFFFFFF) { *pattr = 0; return 1; }
    r |= 0x40000000 | 0x20000000;                     /* SFGAO_FILESYSTEM | SFGAO_STREAM-ish */
    if(a & FILE_ATTRIBUTE_DIRECTORY) r |= 0x20000000 | 0x00000020; /* FOLDER | CANRENAME-ish */
    *pattr = r & mask;
    return (*pattr == mask) ? 0 : 1;
}
static LONG WINAPI Si_Compare(SItem *This, SItem *other, DWORD, int *piOrder)
{
    LPWSTR n = NULL;
    int c;
    if(!other || !piOrder) return (LONG)0x80004003;
    if(other->vt->GetDisplayName(other, 0x80058000, &n) != 0 || !n) return (LONG)0x80004005;
    c = lstrcmpiW(This->path, n);
    *piOrder = c;
    return c == 0 ? 0 : 1;
}
static const SItemVtbl g_SItemVtbl = { Si_QI, Si_AddRef, Si_Release, Si_Bind, Si_GetParent,
                                       Si_GetDisplayName, Si_GetAttributes, Si_Compare };

LONG WINAPI SHCreateItemFromParsingName(LPCWSTR pszPath, LPVOID pbc, LPVOID riid, LPVOID *ppv)
{
    SItem *it;
    LONG   hr;
    if(!ppv) return (LONG)0x80004003;
    *ppv = NULL;
    if(!pszPath || lstrlenW(pszPath) > MAX_PATH) return (LONG)0x80070057;
    it = (SItem *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SItem));
    if(!it) return (LONG)0x8007000E;
    it->vt = &g_SItemVtbl;
    it->ref = 1;
    lstrcpyW(it->path, pszPath);
    hr = Si_QI(it, riid ? (const SGUID *)riid : &IID_SIShellItem, ppv);
    Si_Release(it);
    return hr;
}

LONG WINAPI SHParseDisplayName(LPCWSTR pszName, LPVOID pbc, LPVOID *ppidl,
                               DWORD sfgaoIn, DWORD *psfgaoOut)
{
    if(ppidl) *ppidl = NULL;
    return VC_E_NOTIMPL;
}

LONG WINAPI SHOpenFolderAndSelectItems(LPVOID pidlFolder, UINT cidl, LPVOID *apidl, DWORD dwFlags)
{
    return VC_E_NOTIMPL;
}


/* ---- SHGetKnownFolderPath (Vista+), patch 331 -------------------------------------
 * Maps the common FOLDERIDs to CSIDLs and asks SHGetFolderPathW; the result is
 * CoTaskMemAlloc'ed like on Windows.  LibreOffice's MSI custom action DLL
 * (reg_dlls) imports it.  Unknown ids: E_INVALIDARG (0x80070057) as Windows
 * gives for an unregistered id, with a trace showing the GUID's first DWORD. */
HRESULT WINAPI SHGetFolderPathW(HWND, int, HANDLE, DWORD, LPWSTR);
VOID WINAPI OdinTraceExt(const char *tag, DWORD a, DWORD b);

static const struct { SGUID id; int csidl; } KfMap[] = {
    { {0x1ac14e77,0x02e7,0x4e5d,{0xb7, 0x44, 0x2e, 0xb1, 0xae, 0x51, 0x98, 0xb7}}, 0x25 }, /* System */
    { {0xd65231b0,0xb2f1,0x4857,{0xa4, 0xce, 0xa8, 0xe7, 0xc6, 0xea, 0x7d, 0x27}}, 0x29 }, /* SystemX86 */
    { {0xf38bf404,0x1d43,0x42f2,{0x93, 0x05, 0x67, 0xde, 0x0b, 0x28, 0xfc, 0x23}}, 0x24 }, /* Windows */
    { {0x905e63b6,0xc1bf,0x494e,{0xb2, 0x9c, 0x65, 0xb7, 0x32, 0xd3, 0xd2, 0x1a}}, 0x26 }, /* ProgramFiles */
    { {0x7c5a40ef,0xa0fb,0x4bfc,{0x87, 0x4a, 0xc0, 0xf2, 0xe0, 0xb9, 0xfa, 0x8e}}, 0x2A }, /* ProgramFilesX86 */
    { {0xf7f1ed05,0x9f6d,0x47a2,{0xaa, 0xae, 0x29, 0xd3, 0x17, 0xc6, 0xf0, 0x66}}, 0x2B }, /* ProgramFilesCommon */
    { {0xde974d24,0xd9c6,0x4d3e,{0xbf, 0x91, 0xf4, 0x45, 0x51, 0x20, 0xb9, 0x17}}, 0x2C }, /* ProgramFilesCommonX86 */
    { {0x3eb685db,0x65f9,0x4cf6,{0xa0, 0x3a, 0xe3, 0xef, 0x65, 0x72, 0x9f, 0x3d}}, 0x1A }, /* RoamingAppData */
    { {0xf1b32785,0x6fba,0x4fcf,{0x9d, 0x55, 0x7b, 0x8e, 0x7f, 0x15, 0x70, 0x91}}, 0x1C }, /* LocalAppData */
    { {0x62ab5d82,0xfdc1,0x4dc3,{0xa9, 0xdd, 0x07, 0x0d, 0x1d, 0x49, 0x5d, 0x97}}, 0x23 }, /* ProgramData */
    { {0xfdd39ad0,0x238f,0x46af,{0xad, 0xb4, 0x6c, 0x85, 0x48, 0x03, 0x69, 0xc7}}, 0x05 }, /* Documents */
    { {0xb4bfcc3a,0xdb2c,0x424c,{0xb0, 0x29, 0x7f, 0xe9, 0x9a, 0x87, 0xc6, 0x41}}, 0x10 }, /* Desktop */
    { {0xfd228cb7,0xae11,0x4ae3,{0x86, 0x4c, 0x16, 0xf3, 0x91, 0x0a, 0xb8, 0xfe}}, 0x14 }, /* Fonts */
    { {0x5e6c858f,0x0e22,0x4760,{0x9a, 0xfe, 0xea, 0x33, 0x17, 0xb6, 0x71, 0x73}}, 0x28 }, /* Profile */
    { {0x625b53c3,0xab48,0x4ec1,{0xba, 0x1f, 0xa1, 0xef, 0x41, 0x46, 0xfc, 0x19}}, 0x0B }, /* StartMenu */
    { {0xa77f5d77,0x2e2b,0x44c3,{0xa6, 0xa2, 0xab, 0xa6, 0x01, 0x05, 0x4a, 0x51}}, 0x02 }, /* Programs */
    { {0x0139d44e,0x6afe,0x49f2,{0x86, 0x90, 0x3d, 0xaf, 0xca, 0xe6, 0xff, 0xb8}}, 0x17 }, /* CommonPrograms */
    { {0xa4115719,0xd62e,0x491d,{0xaa, 0x7c, 0xe7, 0x4b, 0x8b, 0xe3, 0xb0, 0x67}}, 0x16 }, /* CommonStartMenu */
    { {0xc4aa340d,0xf20f,0x4863,{0xaf, 0xef, 0xf8, 0x7e, 0xf2, 0xe6, 0xba, 0x25}}, 0x19 }, /* PublicDesktop */
    { {0xb97d20bb,0xf46a,0x4c97,{0xba, 0x10, 0x5e, 0x36, 0x08, 0x43, 0x08, 0x54}}, 0x07 }, /* Startup */
    { {0x82a5ea35,0xd9cd,0x47c5,{0x96, 0x29, 0xe1, 0x5d, 0x2f, 0x71, 0x4e, 0x6e}}, 0x18 }, /* CommonStartup */
    { {0xa63293e8,0x664e,0x48db,{0xa0, 0x79, 0xdf, 0x75, 0x9e, 0x05, 0x09, 0xf7}}, 0x15 }, /* Templates */
    { {0xb94237e7,0x57ac,0x4347,{0x91, 0x51, 0xb0, 0x8c, 0x6c, 0x32, 0xd1, 0xf7}}, 0x2D }, /* CommonTemplates */
    { {0xae50c081,0xebd2,0x438a,{0x86, 0x55, 0x8a, 0x09, 0x2e, 0x34, 0x98, 0x7a}}, 0x08 }, /* Recent */
    { {0x8983036c,0x27c0,0x404b,{0x8f, 0x08, 0x10, 0x2d, 0x10, 0xdc, 0xfd, 0x74}}, 0x09 }, /* SendTo */
    { {0x1777f761,0x68ad,0x4d8a,{0x87, 0xbd, 0x30, 0xb7, 0x59, 0xfa, 0x33, 0xdd}}, 0x06 }, /* Favorites */
    { {0x33e28130,0x4e1e,0x4676,{0x83, 0x5a, 0x98, 0x39, 0x5c, 0x3b, 0xc3, 0xbb}}, 0x27 }, /* Pictures */
    { {0x4bd8d571,0x6d19,0x48d3,{0xbe, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0e, 0x43}}, 0x0D }, /* Music */
    { {0x18989b1d,0x99b5,0x455b,{0x84, 0x1c, 0xab, 0x7c, 0x74, 0xe4, 0xdd, 0xfc}}, 0x0E }, /* Videos */
    { {0x352481e8,0x33be,0x4251,{0xba, 0x85, 0x60, 0x07, 0xca, 0xed, 0xcf, 0x9d}}, 0x20 }, /* InternetCache */
    { {0x2b0f765d,0xc0e9,0x4171,{0x90, 0x8e, 0x08, 0xa6, 0x11, 0xb8, 0x4f, 0xf6}}, 0x21 }, /* Cookies */
    { {0xd9dc8a3b,0xb784,0x432e,{0xa7, 0x81, 0x5a, 0x11, 0x30, 0xa7, 0x59, 0x63}}, 0x22 }, /* History */
    { {0xed4824af,0xdce4,0x45a8,{0x81, 0xe2, 0xfc, 0x79, 0x65, 0x08, 0x36, 0x34}}, 0x2E }, /* PublicDocuments */
    { {0x724ef170,0xa42d,0x4fef,{0x9f, 0x26, 0xb6, 0x0e, 0x84, 0x6f, 0xba, 0x4f}}, 0x30 }, /* AdminTools */
    { {0xd0384e7d,0xbac3,0x4797,{0x8f, 0x14, 0xcb, 0xa2, 0x29, 0xb3, 0x92, 0xb5}}, 0x2F }, /* CommonAdminTools */
    { {0x8ad10c31,0x2adb,0x4296,{0xa8, 0xf7, 0xe4, 0x70, 0x12, 0x32, 0xc9, 0x72}}, 0x38 }, /* ResourceDir */
};

LONG WINAPI SHGetKnownFolderPath(const SGUID *rfid, DWORD dwFlags, HANDLE hToken, LPWSTR *ppszPath)
{
    WCHAR  path[MAX_PATH];
    LPWSTR out;
    LONG   hr;
    int    i, csidl = -1;
    DWORD  cb;

    if(!ppszPath) return (LONG)0x80070057;
    *ppszPath = NULL;
    if(!rfid) return (LONG)0x80070057;
    for(i = 0; i < (int)(sizeof(KfMap) / sizeof(KfMap[0])); i++)
        if(SameGuid(rfid, &KfMap[i].id)) { csidl = KfMap[i].csidl; break; }
    if(csidl < 0) {
        OdinTraceExt("KF331-unknown", rfid->d1, ((DWORD)rfid->d2 << 16) | rfid->d3);
        return (LONG)0x80070057;
    }
    if(dwFlags & 0x00008000) csidl |= 0x8000;          /* KF_FLAG_CREATE -> CSIDL_FLAG_CREATE */
    path[0] = 0;
    hr = SHGetFolderPathW(NULL, csidl, hToken, 0, path);
    OdinTraceExt("KF331-get", csidl, (DWORD)hr);
    if(hr < 0) return hr;
    cb = (lstrlenW(path) + 1) * sizeof(WCHAR);
    out = SiAlloc(cb);
    if(!out) return (LONG)0x8007000E;
    memcpy(out, path, cb);
    *ppszPath = out;
    return 0;
}

/* patch 348: imported by LibreOffice vclplug_winlo.dll (taskbar grouping);
 * window property stores are not supported */
LONG WINAPI SHGetPropertyStoreForWindow(HWND hwnd, const void *riid, void **ppv)
{
    if(ppv) *ppv = NULL;
    return (LONG)0x80004001;   //E_NOTIMPL
}

} // extern "C"
