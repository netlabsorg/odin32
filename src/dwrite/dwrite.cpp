/*
 * dwrite - minimal DirectWrite factory (patch 348, 354)
 * Odin32 compatibility DLL for programs that import DWrite.dll.
 *
 * Patch 354: LibreOffice (vclplug_winlo.dll) calls abort() when
 * DWriteCreateFactory fails (soff18.log: abort right after the splash
 * screen, caller vclplug_winlo+0x5CE47).  It then only asks the factory for
 * IDWriteGdiInterop and calls CreateFontFaceFromHdc, whose failure it
 * handles (no DirectWrite font face: it stays with GDI).  So the factory
 * exists, and every method that would create a real DirectWrite object fails
 * with E_NOTIMPL and a NULL result.  There is no DirectWrite rendering.
 *
 * All methods are __stdcall and must take exactly the arguments of the
 * Windows SDK declarations (the callee removes them from the stack).
 */
#include <os2win.h>
#include <string.h>
#include <stdlib.h>

#define VC_S_OK         ((LONG)0)
#define VC_E_NOTIMPL    ((LONG)0x80004001)
#define VC_E_NOINTERFACE ((LONG)0x80004002)
#define VC_E_POINTER    ((LONG)0x80004003)

extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

typedef struct { DWORD d1; WORD d2, d3; BYTE d4[8]; } VCGUID;

static const VCGUID IID_Unknown_   = {0x00000000,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const VCGUID IID_Factory_   = {0xb859ee5a,0xd838,0x4b5b,{0xa2,0xe8,0x1a,0xdc,0x7d,0x93,0xdb,0x48}};
static const VCGUID IID_GdiInterop_= {0x1edd9491,0x9853,0x4299,{0x89,0x8f,0x64,0x32,0x98,0x3b,0x6f,0x3a}};

static BOOL sameIID(const void *a, const VCGUID *b)
{
    return a && memcmp(a, b, sizeof(VCGUID)) == 0;
}

typedef struct { void **vtbl; } VCOBJ;

#define NI(p)  do { if(p) *(void **)(p) = NULL; } while(0)

extern "C" {

/* ---------------- IDWriteGdiInterop ---------------- */
static VCOBJ gdiInterop;

static LONG  WINAPI gi_QueryInterface(VCOBJ *t, const void *riid, void **ppv)
{
    if(!ppv) return VC_E_POINTER;
    if(sameIID(riid, &IID_Unknown_) || sameIID(riid, &IID_GdiInterop_)) { *ppv = t; return VC_S_OK; }
    *ppv = NULL;
    return VC_E_NOINTERFACE;
}
static ULONG WINAPI gi_AddRef(VCOBJ *t)  { return 1; }
static ULONG WINAPI gi_Release(VCOBJ *t) { return 1; }
static LONG  WINAPI gi_CreateFontFromLOGFONT(VCOBJ *t, const void *lf, void **font)
{ NI(font); return VC_E_NOTIMPL; }
static LONG  WINAPI gi_ConvertFontToLOGFONT(VCOBJ *t, void *font, void *lf, BOOL *isSystem)
{ if(isSystem) *isSystem = FALSE; return VC_E_NOTIMPL; }
static LONG  WINAPI gi_ConvertFontFaceToLOGFONT(VCOBJ *t, void *face, void *lf)
{ return VC_E_NOTIMPL; }
static LONG  WINAPI gi_CreateFontFaceFromHdc(VCOBJ *t, HDC hdc, void **face)
{
    static int n = 0;
    if(n < 3) { n++; OdinTraceExt("DW354-facefromhdc", (DWORD)hdc, 0); }
    NI(face);
    return VC_E_NOTIMPL;
}
static LONG  WINAPI gi_CreateBitmapRenderTarget(VCOBJ *t, HDC hdc, UINT w, UINT h, void **rt)
{ NI(rt); return VC_E_NOTIMPL; }

static void *gdiInteropVtbl[] = {
    (void *)gi_QueryInterface, (void *)gi_AddRef, (void *)gi_Release,
    (void *)gi_CreateFontFromLOGFONT, (void *)gi_ConvertFontToLOGFONT,
    (void *)gi_ConvertFontFaceToLOGFONT, (void *)gi_CreateFontFaceFromHdc,
    (void *)gi_CreateBitmapRenderTarget
};

/* ---------------- IDWriteFactory ---------------- */
static VCOBJ factory;

static LONG  WINAPI f_QueryInterface(VCOBJ *t, const void *riid, void **ppv)
{
    if(!ppv) return VC_E_POINTER;
    if(sameIID(riid, &IID_Unknown_) || sameIID(riid, &IID_Factory_)) { *ppv = t; return VC_S_OK; }
    *ppv = NULL;
    return VC_E_NOINTERFACE;
}
static ULONG WINAPI f_AddRef(VCOBJ *t)  { return 1; }
static ULONG WINAPI f_Release(VCOBJ *t) { return 1; }
static LONG WINAPI f_GetSystemFontCollection(VCOBJ *t, void **coll, BOOL check)
{ NI(coll); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateCustomFontCollection(VCOBJ *t, void *loader, const void *key, UINT keySize, void **coll)
{ NI(coll); return VC_E_NOTIMPL; }
static LONG WINAPI f_RegisterFontCollectionLoader(VCOBJ *t, void *loader)   { return VC_S_OK; }
static LONG WINAPI f_UnregisterFontCollectionLoader(VCOBJ *t, void *loader) { return VC_S_OK; }
static LONG WINAPI f_CreateFontFileReference(VCOBJ *t, LPCWSTR path, const void *ft, void **file)
{ NI(file); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateCustomFontFileReference(VCOBJ *t, const void *key, UINT keySize, void *loader, void **file)
{ NI(file); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateFontFace(VCOBJ *t, DWORD type, UINT nFiles, void *files, UINT index, DWORD sim, void **face)
{ NI(face); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateRenderingParams(VCOBJ *t, void **p)
{ NI(p); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateMonitorRenderingParams(VCOBJ *t, HANDLE mon, void **p)
{ NI(p); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateCustomRenderingParams(VCOBJ *t, float gamma, float contrast, float cleartype,
                                                 DWORD geometry, DWORD mode, void **p)
{ NI(p); return VC_E_NOTIMPL; }
static LONG WINAPI f_RegisterFontFileLoader(VCOBJ *t, void *loader)   { return VC_S_OK; }
static LONG WINAPI f_UnregisterFontFileLoader(VCOBJ *t, void *loader) { return VC_S_OK; }
static LONG WINAPI f_CreateTextFormat(VCOBJ *t, LPCWSTR family, void *coll, DWORD weight, DWORD style,
                                      DWORD stretch, float size, LPCWSTR locale, void **fmt)
{ NI(fmt); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateTypography(VCOBJ *t, void **typo)
{ NI(typo); return VC_E_NOTIMPL; }
static LONG WINAPI f_GetGdiInterop(VCOBJ *t, void **gi)
{
    if(!gi) return VC_E_POINTER;
    gdiInterop.vtbl = gdiInteropVtbl;
    *gi = &gdiInterop;
    return VC_S_OK;
}
static LONG WINAPI f_CreateTextLayout(VCOBJ *t, LPCWSTR str, UINT len, void *fmt, float w, float h, void **lay)
{ NI(lay); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateGdiCompatibleTextLayout(VCOBJ *t, LPCWSTR str, UINT len, void *fmt, float w, float h,
                                                   float ppd, const void *xform, BOOL natural, void **lay)
{ NI(lay); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateEllipsisTrimmingSign(VCOBJ *t, void *fmt, void **sign)
{ NI(sign); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateTextAnalyzer(VCOBJ *t, void **an)
{ NI(an); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateNumberSubstitution(VCOBJ *t, DWORD method, LPCWSTR locale, BOOL ignore, void **sub)
{ NI(sub); return VC_E_NOTIMPL; }
static LONG WINAPI f_CreateGlyphRunAnalysis(VCOBJ *t, const void *run, float ppd, const void *xform, DWORD rmode,
                                            DWORD mmode, float x, float y, void **an)
{ NI(an); return VC_E_NOTIMPL; }

static void *factoryVtbl[] = {
    (void *)f_QueryInterface, (void *)f_AddRef, (void *)f_Release,
    (void *)f_GetSystemFontCollection, (void *)f_CreateCustomFontCollection,
    (void *)f_RegisterFontCollectionLoader, (void *)f_UnregisterFontCollectionLoader,
    (void *)f_CreateFontFileReference, (void *)f_CreateCustomFontFileReference,
    (void *)f_CreateFontFace, (void *)f_CreateRenderingParams,
    (void *)f_CreateMonitorRenderingParams, (void *)f_CreateCustomRenderingParams,
    (void *)f_RegisterFontFileLoader, (void *)f_UnregisterFontFileLoader,
    (void *)f_CreateTextFormat, (void *)f_CreateTypography, (void *)f_GetGdiInterop,
    (void *)f_CreateTextLayout, (void *)f_CreateGdiCompatibleTextLayout,
    (void *)f_CreateEllipsisTrimmingSign, (void *)f_CreateTextAnalyzer,
    (void *)f_CreateNumberSubstitution, (void *)f_CreateGlyphRunAnalysis
};

LONG WINAPI DWriteCreateFactory(DWORD factoryType, LPVOID iid, LPVOID *ppFactory)
{
    const char *e = getenv("ODIN_DWRITE");
    if(!ppFactory) return VC_E_POINTER;
    *ppFactory = NULL;
    if(e && e[0] == '0') return VC_E_NOTIMPL;           // old behaviour of patch 348
    if(!sameIID(iid, &IID_Unknown_) && !sameIID(iid, &IID_Factory_)) {
        OdinTraceExt("DW354-iid", iid ? *(DWORD *)iid : 0, factoryType);
        return VC_E_NOINTERFACE;                         // IDWriteFactory1..7: not offered
    }
    factory.vtbl = factoryVtbl;
    *ppFactory = &factory;
    OdinTraceExt("DW354-factory", factoryType, 0);
    return VC_S_OK;
}

} // extern "C"
