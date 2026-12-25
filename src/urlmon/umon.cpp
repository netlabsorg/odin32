/* $Id: umon.cpp,v 1.2 2000-08-02 15:50:41 bird Exp $ */
/*
 * UrlMon
 *
 * Copyright 1999 Corel Corporation
 *
 * Ulrich Czekalla
 *
 */

#include "windows.h"
#include "objbase.h"
#include "debugtools.h"

#include "urlmon.h"
/*
DEFAULT_DEBUG_CHANNEL(win32);

#include <os2win.h>
#include <odinwrap.h>
#include <heapstring.h>
#include <winnt.h>
#include "urlmon.h"
*/
// ODINDEBUGCHANNEL(imagehlp)


/* >>> 670 */
/*****************************************************************************
 * Patch 670: URL monikers for local files.
 *
 * MSXML loads a document in asynchronous mode (the default) with the help of
 * URLMON: CreateURLMoniker, RegisterBindStatusCallback, BindToStorage. All of
 * that was missing, so no document could be loaded that way (setup.xml files of
 * the setup of Office 2010).
 * The file is read at once: all notifications are sent before BindToStorage
 * returns, in the order of Windows.
 *
 * The interfaces are plain tables of functions, in the order of objidl.idl and
 * urlmon.idl; only the methods that are called are given a type.
 *****************************************************************************/
struct Obj670 { void **v; };
#define U670 unsigned long WINAPI
#define H670 HRESULT WINAPI

typedef HRESULT (WINAPI *QI670)(void *, const GUID *, void **);
typedef unsigned long (WINAPI *REF670)(void *);
typedef HRESULT (WINAPI *START670)(void *, DWORD, void *);
typedef HRESULT (WINAPI *PROGR670)(void *, ULONG, ULONG, ULONG, LPCWSTR);
typedef HRESULT (WINAPI *STOP670)(void *, HRESULT, LPCWSTR);
typedef HRESULT (WINAPI *INFO670)(void *, DWORD *, void *);
typedef HRESULT (WINAPI *DATA670)(void *, DWORD, DWORD, void *, void *);
typedef HRESULT (WINAPI *REGPAR670)(void *, LPWSTR, void *);
typedef HRESULT (WINAPI *GETPAR670)(void *, LPWSTR, void **);
typedef HRESULT (WINAPI *REVPAR670)(void *, LPWSTR);
typedef HRESULT (WINAPI *DISP670)(void *, void *, void *, LPWSTR *);
typedef HRESULT (WINAPI *TOPATH670)(LPCWSTR, LPWSTR, DWORD *, DWORD);
typedef HRESULT (WINAPI *COMBINE670)(LPCWSTR, LPCWSTR, LPWSTR, DWORD *, DWORD);

#define VT670(type, obj, slot) ((type)(*(void ***)(obj))[slot])
#define ADDREF670(obj)  VT670(REF670, obj, 1)(obj)
#define RELEASE670(obj) VT670(REF670, obj, 2)(obj)

static const GUID iidUnknown670  = {0x00000000,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const GUID iidPersist670  = {0x0000010C,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const GUID iidPersStr670  = {0x00000109,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const GUID iidMoniker670  = {0x0000000F,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const GUID iidStream670   = {0x0000000C,0x0000,0x0000,{0xC0,0,0,0,0,0,0,0x46}};
static const GUID iidSeqStr670   = {0x0C733A30,0x2A1C,0x11CE,{0xAD,0xE5,0x00,0xAA,0x00,0x44,0x77,0x3D}};
static const GUID iidBSCB670     = {0x79EAC9C1,0xBAF9,0x11CE,{0x8C,0x82,0x00,0xAA,0x00,0x4B,0xA9,0x0B}};
static const GUID iidBinding670  = {0x79EAC9C0,0xBAF9,0x11CE,{0x8C,0x82,0x00,0xAA,0x00,0x4B,0xA9,0x0B}};
static const GUID clsidUrlMk670  = {0x79EAC9E0,0xBAF9,0x11CE,{0x8C,0x82,0x00,0xAA,0x00,0x4B,0xA9,0x0B}};

/* key under which Windows keeps the callback in the bind context */
static WCHAR holder670[] = {'_','B','S','C','B','_','H','o','l','d','e','r','_',0};

static BOOL same670(const GUID *a, const GUID *b) { return memcmp(a, b, sizeof(GUID)) == 0; }
static int  len670(LPCWSTR s) { int n = 0; while(s[n]) n++; return n; }

static BOOL isFile670(LPCWSTR s)
{
    return s && (s[0] | 0x20) == 'f' && (s[1] | 0x20) == 'i' && (s[2] | 0x20) == 'l' &&
           (s[3] | 0x20) == 'e' && s[4] == ':';
}

static void *shlwapi670(const char *name)
{
    HMODULE h = LoadLibraryA("shlwapi.dll");
    return h ? (void *)GetProcAddress(h, name) : NULL;
}

static H670 nimpl0(void *)                               { return E_NOTIMPL; }
static H670 nimpl1(void *, void *)                       { return E_NOTIMPL; }
static H670 nimpl2(void *, void *, void *)               { return E_NOTIMPL; }
static H670 nimpl3(void *, void *, void *, void *)       { return E_NOTIMPL; }
static H670 nimpl4(void *, void *, void *, void *, void *) { return E_NOTIMPL; }
static H670 nimpl5(void *, void *, void *, void *, void *, void *) { return E_NOTIMPL; }

/* ---- IBinding: the transfer is over before the caller can do anything with it ---- */
struct Binding670 { void **v; LONG ref; };

static H670 bQI(Binding670 *b, const GUID *iid, void **ppv)
{
    if(!ppv) return E_POINTER;
    *ppv = NULL;
    if(!same670(iid, &iidUnknown670) && !same670(iid, &iidBinding670)) return E_NOINTERFACE;
    InterlockedIncrement(&b->ref);
    *ppv = b;
    return S_OK;
}
static U670 bAddRef(Binding670 *b)  { return InterlockedIncrement(&b->ref); }
static U670 bRelease(Binding670 *b)
{
    LONG n = InterlockedDecrement(&b->ref);
    if(n == 0) HeapFree(GetProcessHeap(), 0, b);
    return n;
}
static H670 bNothing(Binding670 *)         { return S_OK; }        /* Abort, Suspend, Resume */
static H670 bSetPrio(Binding670 *, LONG)   { return S_OK; }
static H670 bGetPrio(Binding670 *, LONG *p){ if(p) *p = 0; return S_OK; }
static H670 bResult(Binding670 *, GUID *cls, DWORD *res, LPWSTR *str, DWORD *)
{
    if(cls) memset(cls, 0, sizeof(*cls));
    if(res) *res = 0;
    if(str) *str = NULL;
    return S_OK;
}
static void *bindVt670[] = {
    (void *)bQI, (void *)bAddRef, (void *)bRelease,
    (void *)bNothing, (void *)bNothing, (void *)bNothing, (void *)bSetPrio, (void *)bGetPrio, (void *)bResult };

/* ---- IMoniker ---- */
struct Moniker670 { void **v; LONG ref; WCHAR url[1]; };

static H670 mQI(Moniker670 *m, const GUID *iid, void **ppv)
{
    if(!ppv) return E_POINTER;
    *ppv = NULL;
    if(!same670(iid, &iidUnknown670) && !same670(iid, &iidPersist670) &&
       !same670(iid, &iidPersStr670) && !same670(iid, &iidMoniker670)) return E_NOINTERFACE;
    InterlockedIncrement(&m->ref);
    *ppv = m;
    return S_OK;
}
static U670 mAddRef(Moniker670 *m)  { return InterlockedIncrement(&m->ref); }
static U670 mRelease(Moniker670 *m)
{
    LONG n = InterlockedDecrement(&m->ref);
    if(n == 0) HeapFree(GetProcessHeap(), 0, m);
    return n;
}
static H670 mClassID(Moniker670 *, GUID *cls) { if(!cls) return E_POINTER; *cls = clsidUrlMk670; return S_OK; }
static H670 mIsDirty(Moniker670 *)            { return S_FALSE; }
static H670 mIsSystem(Moniker670 *, DWORD *p) { if(!p) return E_POINTER; *p = 6; /* MKSYS_URLMONIKER */ return S_OK; }
static H670 mDisplay(Moniker670 *m, void *, void *, LPWSTR *name)
{
    int n = len670(m->url) + 1;
    if(!name) return E_POINTER;
    *name = (LPWSTR)CoTaskMemAlloc(n * sizeof(WCHAR));
    if(!*name) return E_OUTOFMEMORY;
    memcpy(*name, m->url, n * sizeof(WCHAR));
    return S_OK;
}

/* the whole file as a stream on global memory */
static HRESULT fileStream670(LPCWSTR url, IStream **stm, DWORD *size)
{
    TOPATH670 toPath = (TOPATH670)shlwapi670("PathCreateFromUrlW");
    WCHAR   path[520];
    DWORD   n = 519, got = 0, hi = 0;
    HANDLE  h;
    HGLOBAL mem;
    void   *p;
    HRESULT hr;

    *stm = NULL; *size = 0;
    if(!toPath || FAILED(toPath(url, path, &n, 0))) return MK_E_SYNTAX;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, 0);
    if(h == INVALID_HANDLE_VALUE) return (HRESULT)0x800C0006;      /* INET_E_OBJECT_NOT_FOUND */
    n = GetFileSize(h, &hi);
    if(n == 0xFFFFFFFF || hi) { CloseHandle(h); return E_OUTOFMEMORY; }
    mem = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
    if(!mem) { CloseHandle(h); return E_OUTOFMEMORY; }
    p  = GlobalLock(mem);
    hr = (p && (!n || (ReadFile(h, p, n, &got, NULL) && got == n))) ? S_OK : (HRESULT)0x800C0007;
    GlobalUnlock(mem);
    CloseHandle(h);
    if(SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(mem, TRUE, stm);
    if(FAILED(hr)) { GlobalFree(mem); return hr; }
    {   /* global memory may be larger than asked for */
        ULARGE_INTEGER len;
        memset(&len, 0, sizeof(len));
        *(DWORD *)&len = n;
        typedef HRESULT (WINAPI *SETSIZE670)(void *, ULARGE_INTEGER);
        VT670(SETSIZE670, *stm, 6)(*stm, len);
    }
    *size = n;
    return S_OK;
}

struct Fmt670 { DWORD cf; void *ptd; DWORD aspect; LONG lindex; DWORD tymed; };    /* FORMATETC (cf: WORD + padding) */
struct Med670 { DWORD tymed; void *stm; void *unk; };                              /* STGMEDIUM */

static H670 mBindToStorage(Moniker670 *m, void *pbc, void *, const GUID *iid, void **ppv)
{
    void       *unk = NULL, *cb = NULL;
    IStream    *stm = NULL;
    Binding670 *b;
    DWORD       size = 0, bindf = 0;
    DWORD       info[32];                       /* BINDINFO */
    HRESULT     hr;

    if(!ppv) return E_INVALIDARG;
    *ppv = NULL;
    if(!same670(iid, &iidStream670) && !same670(iid, &iidSeqStr670) && !same670(iid, &iidUnknown670))
        return E_NOINTERFACE;

    if(pbc && SUCCEEDED(VT670(GETPAR670, pbc, 10)(pbc, holder670, &unk)) && unk) {
        VT670(QI670, unk, 0)(unk, &iidBSCB670, &cb);
        RELEASE670(unk);
    }
    if(!cb) {                                   /* nobody to tell: just the stream */
        hr = fileStream670(m->url, &stm, &size);
        if(SUCCEEDED(hr)) *ppv = stm;
        return hr;
    }

    b = (Binding670 *)HeapAlloc(GetProcessHeap(), 0, sizeof(*b));
    if(!b) { RELEASE670(cb); return E_OUTOFMEMORY; }
    b->v = bindVt670;
    b->ref = 1;

    memset(info, 0, sizeof(info));
    info[0] = 60;                               /* cbSize without the later security fields */
    VT670(INFO670, cb, 8)(cb, &bindf, info);
    if(info[1]) CoTaskMemFree((void *)info[1]); /* szExtraInfo */

    hr = VT670(START670, cb, 3)(cb, 0, b);
    if(FAILED(hr) && hr != E_NOTIMPL) {
        VT670(STOP670, cb, 7)(cb, hr, NULL);
        RELEASE670(b);
        RELEASE670(cb);
        return hr;
    }

    hr = fileStream670(m->url, &stm, &size);
    if(SUCCEEDED(hr)) {
        Fmt670 fmt;
        Med670 med;
        fmt.cf = 0; fmt.ptd = NULL; fmt.aspect = 1; fmt.lindex = -1; fmt.tymed = 4;    /* TYMED_ISTREAM */
        med.tymed = 4; med.stm = stm; med.unk = NULL;
        VT670(PROGR670, cb, 6)(cb, 0,    size, 4, m->url);        /* BINDSTATUS_BEGINDOWNLOADDATA */
        VT670(PROGR670, cb, 6)(cb, size, size, 6, m->url);        /* BINDSTATUS_ENDDOWNLOADDATA */
        /* BSCF_FIRSTDATANOTIFICATION | BSCF_LASTDATANOTIFICATION | BSCF_DATAFULLYAVAILABLE */
        hr = VT670(DATA670, cb, 9)(cb, 1 | 4 | 8, size, &fmt, &med);
        if(hr == E_NOTIMPL) hr = S_OK;
    }
    VT670(STOP670, cb, 7)(cb, SUCCEEDED(hr) ? S_OK : hr, NULL);

    RELEASE670(b);
    RELEASE670(cb);
    if(FAILED(hr)) { if(stm) RELEASE670(stm); return hr; }
    if(bindf & 1) {                             /* BINDF_ASYNCHRONOUS: the data came with OnDataAvailable */
        RELEASE670(stm);
        return (HRESULT)0x000401E8;             /* MK_S_ASYNCHRONOUS */
    }
    *ppv = stm;
    return S_OK;
}

static void *monVt670[] = {
    (void *)mQI, (void *)mAddRef, (void *)mRelease,
    (void *)mClassID, (void *)mIsDirty,
    (void *)nimpl1,             /* Load */
    (void *)nimpl2,             /* Save */
    (void *)nimpl1,             /* GetSizeMax */
    (void *)nimpl4,             /* BindToObject */
    (void *)mBindToStorage,
    (void *)nimpl4,             /* Reduce */
    (void *)nimpl3,             /* ComposeWith */
    (void *)nimpl2,             /* Enum */
    (void *)nimpl1,             /* IsEqual */
    (void *)nimpl1,             /* Hash */
    (void *)nimpl3,             /* IsRunning */
    (void *)nimpl3,             /* GetTimeOfLastChange */
    (void *)nimpl1,             /* Inverse */
    (void *)nimpl2,             /* CommonPrefixWith */
    (void *)nimpl2,             /* RelativePathTo */
    (void *)mDisplay,
    (void *)nimpl5,             /* ParseDisplayName */
    (void *)mIsSystem };

/***********************************************************************
 *           CreateURLMoniker (URLMON.6)
 *
 * file: URLs only; everything else gets a file moniker as before
 */
extern "C"
HRESULT WINAPI CreateURLMoniker(IMoniker *pmkContext, LPWSTR szURL, IMoniker **ppmk)
{
    WCHAR      *full = NULL;
    LPWSTR      base = NULL;
    Moniker670 *m;
    int         n, i;

    if(!ppmk || !szURL) return E_INVALIDARG;
    *ppmk = NULL;

    for(i = 0; szURL[i] && szURL[i] != ':' && szURL[i] != '/' && szURL[i] != '\\'; i++) ;
    if(pmkContext && !(szURL[i] == ':' && i > 1) &&              /* relative to another moniker */
       SUCCEEDED(VT670(DISP670, pmkContext, 20)(pmkContext, NULL, NULL, &base)) && base)
    {
        COMBINE670 combine = (COMBINE670)shlwapi670("UrlCombineW");
        DWORD len = 2083;                       /* INTERNET_MAX_URL_LENGTH */
        full = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
        if(full && combine && SUCCEEDED(combine(base, szURL, full, &len, 0))) szURL = full;
        CoTaskMemFree(base);
    }
    if(!isFile670(szURL)) {
        HRESULT hr = CreateFileMoniker(szURL, ppmk);
        if(full) HeapFree(GetProcessHeap(), 0, full);
        return hr;
    }
    n = len670(szURL);
    m = (Moniker670 *)HeapAlloc(GetProcessHeap(), 0, sizeof(Moniker670) + n * sizeof(WCHAR));
    if(m) {
        m->v = monVt670;
        m->ref = 1;
        memcpy(m->url, szURL, (n + 1) * sizeof(WCHAR));
        *ppmk = (IMoniker *)m;
    }
    if(full) HeapFree(GetProcessHeap(), 0, full);
    return m ? S_OK : E_OUTOFMEMORY;
}

/***********************************************************************
 *           RegisterBindStatusCallback (URLMON.26)
 */
extern "C"
HRESULT WINAPI RegisterBindStatusCallback(void *pbc, void *pbsc, void **ppbscPrevious, DWORD dwReserved)
{
    void *prev = NULL, *cb = NULL;

    if(ppbscPrevious) *ppbscPrevious = NULL;
    if(!pbc || !pbsc) return E_INVALIDARG;
    if(SUCCEEDED(VT670(GETPAR670, pbc, 10)(pbc, holder670, &prev)) && prev) {
        VT670(QI670, prev, 0)(prev, &iidBSCB670, &cb);
        RELEASE670(prev);
        VT670(REVPAR670, pbc, 12)(pbc, holder670);
        if(cb && ppbscPrevious) *ppbscPrevious = cb;
        else if(cb) RELEASE670(cb);
    }
    return VT670(REGPAR670, pbc, 9)(pbc, holder670, pbsc);
}

/***********************************************************************
 *           RevokeBindStatusCallback (URLMON.30)
 */
extern "C"
HRESULT WINAPI RevokeBindStatusCallback(void *pbc, void *pbsc)
{
    void *cur = NULL;

    if(!pbc || !pbsc) return E_INVALIDARG;
    if(SUCCEEDED(VT670(GETPAR670, pbc, 10)(pbc, holder670, &cur)) && cur) {
        if(cur == pbsc) VT670(REVPAR670, pbc, 12)(pbc, holder670);
        RELEASE670(cur);
    }
    return S_OK;
}
