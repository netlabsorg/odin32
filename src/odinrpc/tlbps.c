/* Proxies and stubs for interfaces that are only described by a type library ("automation marshaler", {00020424-...}).
 * CreateProxyFromTypeInfo/CreateStubFromTypeInfo (ndr_typelib.c, Wine) do the work; this finds the description.
 * Odin's OLEAUT32 has a marshaler of its own from 2002. It sends AddRef and Release to the other program instead of counting
 * them here, so that the object was let go as soon as it had been made (Paint Shop Pro 7 setup, InstallShield).
 * License: LGPL 2.1 or later. */
#include "config.h"
#include "wine/debug.h"
#include "wine/exception.h"
#include "cpsf.h"
#define LOG(...) do { if(orpcDebug) OrpcLog(__VA_ARGS__); } while(0)

static WORD hexNo(const WCHAR *s)
{
    WORD n = 0;
    for(; *s; s++) {
        if(*s >= '0' && *s <= '9') n = n * 16 + *s - '0';
        else if((*s | 32) >= 'a' && (*s | 32) <= 'f') n = n * 16 + (*s | 32) - 'a' + 10;
        else break;
    }
    return n;
}
static HRESULT readInfo(REFIID riid, ITypeInfo **ti)
{
    WCHAR key[160], lib[64], ver[32], file[MAX_PATH + 8];
    WCHAR *dot;
    HKEY  k;
    LONG  n;
    DWORD type, cb;
    ITypeLib *tl;
    CLSID g;
    HRESULT hr;

    *ti = NULL;
    lstrcpyW(key, L"Interface\\");
    StringFromGUID2(riid, key + 10, 40);
    lstrcatW(key, L"\\TypeLib");
    if(RegOpenKeyW(HKEY_CLASSES_ROOT, key, &k)) { LOG("no type library for %s", debugstr_guid(riid)); return E_NOINTERFACE; }
    memset(lib, 0, sizeof(lib)); memset(ver, 0, sizeof(ver));
    cb = sizeof(lib) - 2; hr = RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)lib, &cb);
    cb = sizeof(ver) - 2; if(!hr) hr = RegQueryValueExW(k, L"Version", NULL, &type, (BYTE *)ver, &cb);
    RegCloseKey(k);
    if(hr) { LOG("type library entry of %s is not complete", debugstr_guid(riid)); return E_NOINTERFACE; }
    wsprintfW(key, L"TypeLib\\%s\\%s\\0\\win32", lib, ver);
    n = sizeof(file);
    if(RegQueryValueW(HKEY_CLASSES_ROOT, key, file, &n) == ERROR_SUCCESS) hr = LoadTypeLib(file, &tl);
    else {                                                      /* another language or a newer version */
        for(dot = ver; *dot && *dot != '.'; dot++) ;
        hr = CLSIDFromString(lib, &g);
        if(SUCCEEDED(hr)) hr = LoadRegTypeLib(&g, hexNo(ver), *dot ? hexNo(dot + 1) : 0, 0, &tl);
    }
    if(FAILED(hr)) { LOG("type library for %s: %08lx", debugstr_guid(riid), hr); return hr; }
    hr = ITypeLib_GetTypeInfoOfGuid(tl, riid, ti);              /* tl is kept: in Odin the description does not hold it */
    if(FAILED(hr)) LOG("type library does not describe %s: %08lx", debugstr_guid(riid), hr);
    return hr;
}
/* every description is read once and kept */
typedef struct INFO { struct INFO *next; IID iid; ITypeInfo *ti; BOOL disp; } INFO;
static INFO *infos;
static HRESULT infoFor(REFIID riid, INFO **out)
{
    INFO *n;
    TYPEATTR *ta;
    HRESULT hr;
    for(n = infos; n; n = n->next) if(IsEqualIID(&n->iid, riid)) { *out = n; return S_OK; }
    if(!(n = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*n)))) return E_OUTOFMEMORY;
    n->iid = *riid;
    hr = readInfo(riid, &n->ti);
    if(SUCCEEDED(hr)) hr = ITypeInfo_GetTypeAttr(n->ti, &ta);
    if(FAILED(hr)) { HeapFree(GetProcessHeap(), 0, n); return hr; }
    n->disp = ta->typekind == TKIND_DISPATCH && !(ta->wTypeFlags & TYPEFLAG_FDUAL);     /* only reachable by Invoke */
    ITypeInfo_ReleaseTypeAttr(n->ti, ta);
    do n->next = infos; while(InterlockedCompareExchangePointer((void **)&infos, n, n->next) != n->next);
    *out = n;
    return S_OK;
}
/* an interface that is only reachable by Invoke: IDispatch under another name */
static HRESULT dispProxy(IUnknown *outer, IRpcProxyBuffer **p, void **ppv)
{
    IPSFactoryBuffer *f;
    HRESULT hr = orpcFactoryFor(&IID_IDispatch, &f);
    if(SUCCEEDED(hr)) { hr = IPSFactoryBuffer_CreateProxy(f, outer, &IID_IDispatch, p, ppv); IPSFactoryBuffer_Release(f); }
    return hr;
}
static HRESULT dispStub(IUnknown *server, IRpcStubBuffer **st)
{
    IPSFactoryBuffer *f;
    HRESULT hr = orpcFactoryFor(&IID_IDispatch, &f);
    if(SUCCEEDED(hr)) { hr = IPSFactoryBuffer_CreateStub(f, &IID_IDispatch, server, st); IPSFactoryBuffer_Release(f); }
    return hr;
}
static HRESULT WINAPI f_QI(IPSFactoryBuffer *i, REFIID r, void **pp)
{
    if(!IsEqualIID(r, &IID_IUnknown) && !IsEqualIID(r, &IID_IPSFactoryBuffer)) { *pp = NULL; return E_NOINTERFACE; }
    *pp = i;
    return S_OK;
}
static ULONG WINAPI f_AddRef(IPSFactoryBuffer *i) { return 2; }
static ULONG WINAPI f_Release(IPSFactoryBuffer *i) { return 1; }
static HRESULT WINAPI f_CreateProxy(IPSFactoryBuffer *i, IUnknown *outer, REFIID riid, IRpcProxyBuffer **p, void **ppv)
{
    INFO *n;
    HRESULT hr;
    __TRY {
        hr = infoFor(riid, &n);
        if(SUCCEEDED(hr)) hr = n->disp ? dispProxy(outer, p, ppv) : CreateProxyFromTypeInfo(n->ti, outer, riid, p, ppv);
    }
    __EXCEPT_ALL { hr = E_UNEXPECTED; LOG("exception %08lx in the description", GetExceptionCode()); }
    __ENDTRY
    LOG("proxy from type library for %s: %08lx", debugstr_guid(riid), hr);
    return hr;
}
static HRESULT WINAPI f_CreateStub(IPSFactoryBuffer *i, REFIID riid, IUnknown *server, IRpcStubBuffer **st)
{
    INFO *n;
    HRESULT hr;
    __TRY {
        hr = infoFor(riid, &n);
        if(SUCCEEDED(hr)) hr = n->disp ? dispStub(server, st) : CreateStubFromTypeInfo(n->ti, riid, server, st);
    }
    __EXCEPT_ALL { hr = E_UNEXPECTED; LOG("exception %08lx in the description", GetExceptionCode()); }
    __ENDTRY
    LOG("stub from type library for %s: %08lx", debugstr_guid(riid), hr);
    return hr;
}
static HRESULT WINAPI d_CreateProxy(IPSFactoryBuffer *i, IUnknown *outer, REFIID riid, IRpcProxyBuffer **p, void **ppv) { return dispProxy(outer, p, ppv); }
static HRESULT WINAPI d_CreateStub(IPSFactoryBuffer *i, REFIID riid, IUnknown *server, IRpcStubBuffer **st) { return dispStub(server, st); }
static IPSFactoryBufferVtbl vtbl = { f_QI, f_AddRef, f_Release, f_CreateProxy, f_CreateStub };
static IPSFactoryBufferVtbl dvtbl = { f_QI, f_AddRef, f_Release, d_CreateProxy, d_CreateStub };
static IPSFactoryBuffer factory = { &vtbl }, dfactory = { &dvtbl };
/* {00020424-...}: interface with a table, {00020420-...}: only Invoke */
HRESULT orpcTypelibFactory(BOOL disp, IPSFactoryBuffer **f) { *f = disp ? &dfactory : &factory; return S_OK; }

/* ---- IDispatch::Invoke: on the wire it is RemoteInvoke ----
 * Arguments by reference travel in rgVarRef, once in each direction; in pDispParams they are left out (VT_ERROR). */
HRESULT CALLBACK IDispatch_Invoke_Proxy(IDispatch *This, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *dp,
                                        VARIANT *res, EXCEPINFO *ei, UINT *argErr)
{
    VARIANT  vRes, *args = NULL, *ref = NULL;
    EXCEPINFO xi;
    DISPPARAMS d;
    UINT err = 0, i, n = 0, *idx = NULL, one = 0;
    VARIANT vOne;
    HRESULT hr;

    if(!dp) return E_INVALIDARG;
    d = *dp;
    for(i = 0; i < dp->cArgs; i++) if(V_ISBYREF(&dp->rgvarg[i])) n++;
    if(n) {
        args = CoTaskMemAlloc(dp->cArgs * sizeof(*args));
        ref = CoTaskMemAlloc(n * sizeof(*ref));
        idx = CoTaskMemAlloc(n * sizeof(*idx));
        if(!args || !ref || !idx) { CoTaskMemFree(args); CoTaskMemFree(ref); CoTaskMemFree(idx); return E_OUTOFMEMORY; }
        for(i = n = 0; i < dp->cArgs; i++) {
            args[i] = dp->rgvarg[i];
            if(!V_ISBYREF(&args[i])) continue;
            ref[n] = args[i]; idx[n++] = i;
            VariantInit(&args[i]);
            V_VT(&args[i]) = VT_ERROR;
        }
        d.rgvarg = args;
    }
    VariantInit(&vRes); VariantInit(&vOne);
    memset(&xi, 0, sizeof(xi));
    hr = IDispatch_RemoteInvoke_Proxy(This, id, riid, lcid, flags, &d, &vRes, &xi, &err, n, n ? idx : &one, n ? ref : &vOne);
    if(argErr) *argErr = err;
    if(res) *res = vRes; else VariantClear(&vRes);
    if(ei) *ei = xi; else { SysFreeString(xi.bstrSource); SysFreeString(xi.bstrDescription); SysFreeString(xi.bstrHelpFile); }
    CoTaskMemFree(args); CoTaskMemFree(ref); CoTaskMemFree(idx);
    return hr;
}
HRESULT __RPC_STUB IDispatch_Invoke_Stub(IDispatch *This, DISPID id, REFIID riid, LCID lcid, DWORD flags, DISPPARAMS *dp,
                                         VARIANT *res, EXCEPINFO *ei, UINT *argErr, UINT n, UINT *idx, VARIANTARG *ref)
{
    DISPPARAMS d = *dp;
    VARIANT *args = NULL;
    UINT i;
    HRESULT hr;

    VariantInit(res);
    memset(ei, 0, sizeof(*ei));
    *argErr = 0;
    if(n) {                                                     /* put the arguments by reference back in their places */
        if(!(args = CoTaskMemAlloc(dp->cArgs * sizeof(*args)))) return E_OUTOFMEMORY;
        memcpy(args, dp->rgvarg, dp->cArgs * sizeof(*args));
        for(i = 0; i < n; i++) if(idx[i] < dp->cArgs) args[idx[i]] = ref[i];
        d.rgvarg = args;
    }
    hr = IDispatch_Invoke(This, id, riid, lcid, (WORD)flags, &d, res, ei, argErr);
    if(hr == DISP_E_EXCEPTION && ei->pfnDeferredFillIn) { ei->pfnDeferredFillIn(ei); ei->pfnDeferredFillIn = NULL; }
    CoTaskMemFree(args);
    return hr;
}
