/* ODINRPC - COM between two programs for Odin
 *
 * Wine's NDR code (ndr/, gen/) turns the arguments of an interface method into bytes and back. This file does the rest:
 *  - every program that hands out an object listens on the pipe OdinCom.<pid>; one thread per connection reads requests
 *  - a call runs in the thread that handed out the object (hidden window + message), as COM demands for apartments
 *  - a thread that waits for an answer keeps serving calls that come in for its own objects
 *  - objects are counted per outside reference and let go when the last one is given back
 * A connection carries one call at a time (request, then answer). A nested call uses another connection.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser General
 * Public License as published by the Free Software Foundation; either version 2.1 of the License, or (at your option)
 * any later version.
 */
#include "wine/debug.h"
#include "wine/exception.h"
#include "orpc.h"
#include <stdio.h>

#define MAGIC   0x4D43444F                /* "ODCM" */
#define PIPE    "\\\\.\\pipe\\OdinCom."
#define CPIPE   "\\\\.\\pipe\\OdinComClass."
#define WM_CALL (WM_USER + 1)
#define PIPEBUF 4096
#define BIGMSG  0x10000000

enum { RQ_CALL = 1, RQ_QI, RQ_ADDREF, RQ_RELEASE, RQ_MARSHAL, RQ_DESTROY };

typedef struct { DWORD magic, type, id, method, count, hres, len; IID iid; } HDR;
typedef struct { DWORD magic, kind, pid, oid, ipid, mshl; IID iid; } OBJREF_;       /* kind 1 = by us, 2 = own IMarshal, 0 = NULL */

typedef struct APT { struct APT *next; DWORD tid; HWND hwnd; HANDLE ev; struct WORK *first; } APT;      /* hwnd 0: any thread (MTA) */
typedef struct IFACE { struct IFACE *next; DWORD ipid; IID iid; IUnknown *itf; IRpcStubBuffer *stub; } IFACE;
typedef struct OBJ { struct OBJ *next; DWORD oid; IUnknown *unk; APT *apt; IFACE *ifs; LONG refs; IExternalConnection *ext; BOOL dead; } OBJ;
typedef struct CONN { struct CONN *next; DWORD pid; HANDLE pipe, evGo, evDone; HDR rq; const void *data; HDR rs; void *answer; BOOL busy; } CONN;
typedef struct WORK { struct WORK *next; HDR *rq; void *data; HDR rs; void *answer; IUnknown *unk; HANDLE done; LONG refs; } WORK;

static CRITICAL_SECTION cs;
static HINSTANCE hInst;
static DWORD  tlsApt = TLS_OUT_OF_INDEXES;
static APT   *apts, mta;
static OBJ   *objs;
static CONN  *conns;
static LONG   lastId;
static HANDLE hListen;
static ORPC_HOST host;
int orpcDebug;
static char logName[MAX_PATH];

static void *mem(SIZE_T n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void  drop(void *p) { if(p) HeapFree(GetProcessHeap(), 0, p); }
static void  lock(void)   { EnterCriticalSection(&cs); }
static void  unlock(void) { LeaveCriticalSection(&cs); }

void OrpcLog(const char *fmt, ...)
{
    char b[1100], fmt2[300];
    int i, k;
    va_list a;
    HANDLE f;
    DWORD n;
    int l;
    if(!orpcDebug) return;
    l = wsprintfA(b, "%08lX #%lX.%lX ", GetTickCount(), GetCurrentProcessId(), GetCurrentThreadId());
    /* Odin's wvsprintfA does not know %p: it skips the argument, a later %s then gets a wrong pointer. Long strings
       must not run over the buffer. */
    for(i = k = 0; fmt[i] && k < (int)sizeof(fmt2) - 8; i++) {
        if(fmt[i] == '%' && fmt[i + 1] == '%')      { fmt2[k++] = '%'; fmt2[k++] = '%'; i++; }
        else if(fmt[i] == '%' && fmt[i + 1] == 'p') { lstrcpyA(fmt2 + k, "%08lX"); k += 5; i++; }
        else if(fmt[i] == '%' && fmt[i + 1] == 's') { lstrcpyA(fmt2 + k, "%.90s"); k += 5; i++; }
        else fmt2[k++] = fmt[i];
    }
    fmt2[k] = 0;
    va_start(a, fmt); l += wvsprintfA(b + l, fmt2, a); va_end(a);
    if(l && b[l - 1] != '\n') b[l++] = '\n';
    f = CreateFileA(logName, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if(f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, NULL, FILE_END);
    WriteFile(f, b, l, &n, NULL);
    CloseHandle(f);
}
#define LOG if(orpcDebug) OrpcLog

/* ---- pipes ---- */
static BOOL wr(HANDLE h, const void *p, DWORD n)
{
    DWORD d;
    while(n) {
        if(!WriteFile(h, p, n > PIPEBUF ? PIPEBUF : n, &d, NULL) || !d) return FALSE;
        p = (const char *)p + d; n -= d;
    }
    return TRUE;
}
static BOOL rd(HANDLE h, void *p, DWORD n)
{
    DWORD d;
    while(n) {
        d = 0;
        if(!ReadFile(h, p, n > PIPEBUF ? PIPEBUF : n, &d, NULL) || !d) return FALSE;
        p = (char *)p + d; n -= d;
    }
    return TRUE;
}
static BOOL sendMsg(HANDLE h, HDR *hd, const void *data) { hd->magic = MAGIC; return wr(h, hd, sizeof(*hd)) && (!hd->len || wr(h, data, hd->len)); }
static BOOL readMsg(HANDLE h, HDR *hd, void **data)
{
    *data = NULL;
    if(!rd(h, hd, sizeof(*hd)) || hd->magic != MAGIC || hd->len > BIGMSG) return FALSE;
    if(!hd->len) return TRUE;
    if(!(*data = mem(hd->len + 8))) return FALSE;
    if(rd(h, *data, hd->len)) return TRUE;
    drop(*data); *data = NULL;
    return FALSE;
}
static HANDLE makePipe(const char *name)
{
    return CreateNamedPipeA(name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                            PIPEBUF, PIPEBUF, 0, NULL);
}
static HANDLE openPipe(const char *name, DWORD wait)
{
    DWORD t = GetTickCount();
    HANDLE h;
    for(;;) {
        h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if(h != INVALID_HANDLE_VALUE || GetTickCount() - t >= wait) return h;
        Sleep(20);
    }
}

/* ---- apartments ---- */
static LRESULT CALLBACK aptProc(HWND h, UINT m, WPARAM w, LPARAM l);
static APT *myApt(void)
{
    APT *a;
    WNDCLASSA wc;
    if(host.isMTA && host.isMTA()) return &mta;
    if((a = TlsGetValue(tlsApt)) != NULL) return a;
    if(!(a = mem(sizeof(*a)))) return NULL;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = aptProc; wc.hInstance = hInst; wc.lpszClassName = "OdinRpcApartment";
    RegisterClassA(&wc);
    a->tid = GetCurrentThreadId();
    a->hwnd = CreateWindowA("OdinRpcApartment", "", WS_POPUP, 0, 0, 0, 0, NULL, NULL, hInst, NULL);
    if(!a->hwnd) { LOG("no apartment window, error %ld", GetLastError()); drop(a); return NULL; }
    a->ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    TlsSetValue(tlsApt, a);
    lock(); a->next = apts; apts = a; unlock();
    return a;
}

/* ---- calls to other programs ---- */
static DWORD WINAPI connThread(void *p)
{
    CONN *c = p;
    for(;;) {
        WaitForSingleObject(c->evGo, INFINITE);
        c->answer = NULL;
        if(!sendMsg(c->pipe, &c->rq, c->data) || !readMsg(c->pipe, &c->rs, &c->answer)) {
            LOG("connection to %lx lost, error %ld", c->pid, GetLastError());
            CloseHandle(c->pipe);
            c->pipe = INVALID_HANDLE_VALUE;
            c->rs.hres = RPC_E_SERVER_DIED_DNE;
            c->rs.len = 0;
            SetEvent(c->evDone);
            return 0;
        }
        SetEvent(c->evDone);
    }
}
static CONN *getConn(DWORD pid)
{
    CONN *c;
    char  n[60];
    DWORD tid;
    HANDLE h;

    lock();
    for(c = conns; c; c = c->next) if(c->pid == pid && !c->busy) { c->busy = TRUE; break; }
    unlock();
    if(c) return c;
    wsprintfA(n, PIPE "%08lX", pid);
    h = openPipe(n, 5000);
    if(h == INVALID_HANDLE_VALUE) { LOG("cannot open %s, error %ld", n, GetLastError()); return NULL; }
    if(!(c = mem(sizeof(*c)))) { CloseHandle(h); return NULL; }
    c->pid = pid; c->pipe = h; c->busy = TRUE;
    c->evGo = CreateEventA(NULL, FALSE, FALSE, NULL);
    c->evDone = CreateEventA(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, connThread, c, 0, &tid));
    lock(); c->next = conns; conns = c; unlock();
    return c;
}
/* Wait for ev. Meanwhile calls for objects of this thread are served; other messages stay in the queue.
 * No MsgWaitForMultipleObjects here: PM can hand a sent message (activation) to the program in the middle of it, and when
 * the program then posts a message to itself, Odin signals an event on which this very thread is registered as waiting.
 * WGSS50 crashes there and keeps its lock. Calls therefore wake the thread with an event of their own (a->ev). */
static void drain(APT *a);
static void waitServing(HANDLE ev)
{
    APT *a = TlsGetValue(tlsApt);
    HANDLE h[2];
    MSG  m;
    if(!a) { WaitForSingleObject(ev, INFINITE); return; }
    h[0] = ev; h[1] = a->ev;
    for(;;) {
        DWORD r = WaitForMultipleObjects(2, h, FALSE, 20);
        if(r == WAIT_OBJECT_0) return;
        if(r == WAIT_OBJECT_0 + 1) drain(a);
        while(PeekMessageA(&m, a->hwnd, 0, 0, PM_REMOVE)) DispatchMessageA(&m);     /* lets PM deliver sent messages, too */
    }
}
/* rs and *answer: what came back; the answer belongs to the caller */
static HRESULT transact(DWORD pid, HDR *rq, const void *data, HDR *rs, void **answer)
{
    CONN *c = getConn(pid), **pp;
    HRESULT hr;
    if(answer) *answer = NULL;
    if(!c) return RPC_E_SERVER_DIED_DNE;
    c->rq = *rq; c->data = data;
    SetEvent(c->evGo);
    waitServing(c->evDone);
    *rs = c->rs;
    if(answer) *answer = c->answer; else drop(c->answer);
    c->answer = NULL;
    hr = rs->hres;
    lock();
    if(c->pipe != INVALID_HANDLE_VALUE) c->busy = FALSE;
    else {
        for(pp = &conns; *pp && *pp != c; pp = &(*pp)->next) ;
        if(*pp) *pp = c->next;
        CloseHandle(c->evGo); CloseHandle(c->evDone);
        drop(c);
    }
    unlock();
    return hr;
}

/* ---- channel buffer ---- */
typedef struct { IRpcChannelBuffer IRpcChannelBuffer_iface; LONG refs; DWORD pid, ipid; } CHAN;      /* pid 0: answer of a stub */
static HRESULT WINAPI ch_QI(IRpcChannelBuffer *i, REFIID r, void **pp)
{
    if(!IsEqualIID(r, &IID_IUnknown) && !IsEqualIID(r, &IID_IRpcChannelBuffer)) { *pp = NULL; return E_NOINTERFACE; }
    *pp = i; IRpcChannelBuffer_AddRef(i);
    return S_OK;
}
static ULONG WINAPI ch_AddRef(IRpcChannelBuffer *i) { return InterlockedIncrement(&((CHAN *)i)->refs); }
static ULONG WINAPI ch_Release(IRpcChannelBuffer *i) { ULONG n = InterlockedDecrement(&((CHAN *)i)->refs); if(!n) drop(i); return n; }
static HRESULT WINAPI ch_GetBuffer(IRpcChannelBuffer *i, RPCOLEMESSAGE *m, REFIID r)
{
    m->Buffer = mem(m->cbBuffer + 8);
    m->dataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    return m->Buffer ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI ch_SendReceive(IRpcChannelBuffer *i, RPCOLEMESSAGE *m, ULONG *fault)
{
    CHAN *c = (CHAN *)i;
    HDR  rq, rs;
    void *a;
    HRESULT hr;
    DWORD t = GetTickCount();
    memset(&rq, 0, sizeof(rq));
    rq.type = RQ_CALL; rq.id = c->ipid; rq.method = m->iMethod & 0x7FFF; rq.len = m->cbBuffer;
    hr = transact(c->pid, &rq, m->Buffer, &rs, &a);
    drop(m->Buffer);
    m->Buffer = a;
    m->cbBuffer = rs.len;
    if(!a && SUCCEEDED(hr)) m->Buffer = mem(8);
    m->dataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    if(fault) *fault = hr;
    t = GetTickCount() - t;
    if(FAILED(hr) || t >= 200) LOG("call %lx/%lx method %ld took %ld ms: %08lx", c->pid, c->ipid, m->iMethod & 0x7FFF, t, hr);
    return hr;
}
static HRESULT WINAPI ch_FreeBuffer(IRpcChannelBuffer *i, RPCOLEMESSAGE *m) { drop(m->Buffer); m->Buffer = NULL; return S_OK; }
static HRESULT WINAPI ch_GetDestCtx(IRpcChannelBuffer *i, DWORD *ctx, void **pv) { *ctx = MSHCTX_LOCAL; if(pv) *pv = NULL; return S_OK; }
static HRESULT WINAPI ch_IsConnected(IRpcChannelBuffer *i) { return S_OK; }
static IRpcChannelBufferVtbl chanVtbl = { ch_QI, ch_AddRef, ch_Release, ch_GetBuffer, ch_SendReceive, ch_FreeBuffer, ch_GetDestCtx, ch_IsConnected };
static IRpcChannelBuffer *newChan(DWORD pid, DWORD ipid)
{
    CHAN *c = mem(sizeof(*c));
    if(!c) return NULL;
    c->IRpcChannelBuffer_iface.lpVtbl = &chanVtbl; c->refs = 1; c->pid = pid; c->ipid = ipid;
    return &c->IRpcChannelBuffer_iface;
}

/* ---- proxy/stub factories ---- */
extern const ProxyFileInfo *aProxyFileList[];
extern CStdPSFactoryBuffer gPFactory;      /* dlldata.c */
static const CLSID clsidPsf = { 0x320, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } };
static const CLSID clsidOle = { 0, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } };
static const IID never[] = {          /* a window cannot live inside a window of another program here: the server then opens its own */
    { 0x113, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } }, { 0x115, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } }, { 0x116, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } },
    { 0x117, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } }, { 0x119, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } }, { 0x114, 0, 0, { 0xC0,0,0,0,0,0,0,0x46 } } };
HRESULT orpcTypelibFactory(BOOL disp, IPSFactoryBuffer **f);                    /* tlbps.c */
static HRESULT factoryFor(REFIID riid, IPSFactoryBuffer **f)
{
    const ProxyFileInfo **p;
    const WCHAR *e;
    WCHAR key[100], val[64];
    CLSID c;
    LONG  n = sizeof(val);
    int   i;
    HRESULT hr;
    (void)e;
    for(i = 0; i < sizeof(never) / sizeof(never[0]); i++) if(IsEqualIID(riid, &never[i])) return E_NOINTERFACE;
    for(p = aProxyFileList; *p; p++) for(i = 0; (*p)->pProxyVtblList[i]; i++)
        if(IsEqualIID(riid, (*p)->pStubVtblList[i]->header.piid))
            return NdrDllGetClassObject(&clsidPsf, &IID_IPSFactoryBuffer, (void **)f, aProxyFileList, &clsidPsf, &gPFactory);
    lstrcpyW(key, L"Interface\\");
    StringFromGUID2(riid, key + 10, 40);
    lstrcatW(key, L"\\ProxyStubClsid32");
    if(RegQueryValueW(HKEY_CLASSES_ROOT, key, val, &n) != ERROR_SUCCESS || FAILED(CLSIDFromString(val, &c))) {
        LOG("no proxy for interface %s", debugstr_guid(riid));
        return E_NOINTERFACE;
    }
    if((c.Data1 == 0x20420 || c.Data1 == 0x20424) && !memcmp(&c.Data2, &clsidOle.Data2, 12)) return orpcTypelibFactory(c.Data1 == 0x20420, f);  /* described by a type library */
    hr = CoGetClassObject(&c, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)f);
    LOG("proxy for %s from registry: %08lx", debugstr_guid(riid), hr);
    return hr;
}

HRESULT orpcFactoryFor(REFIID riid, IPSFactoryBuffer **f) { return factoryFor(riid, f); }

/* ---- objects handed out ---- */
static DWORD newId(void) { return InterlockedIncrement(&lastId); }

static OBJ *findObj(DWORD oid) { OBJ *o; for(o = objs; o; o = o->next) if(o->oid == oid && !o->dead) return o; return NULL; }

/* in the thread of the object; find or make the stub for one interface */
static HRESULT addIface(OBJ *o, REFIID riid, IFACE **out)
{
    IFACE *f;
    IPSFactoryBuffer *ps;
    HRESULT hr;

    lock();
    for(f = o->ifs; f; f = f->next) if(IsEqualIID(&f->iid, riid)) break;
    unlock();
    if(f) { *out = f; return S_OK; }
    if(!(f = mem(sizeof(*f)))) return E_OUTOFMEMORY;
    f->iid = *riid; f->ipid = newId();
    hr = IUnknown_QueryInterface(o->unk, riid, (void **)&f->itf);
    if(SUCCEEDED(hr) && !IsEqualIID(riid, &IID_IUnknown)) {
        hr = factoryFor(riid, &ps);
        if(SUCCEEDED(hr)) {
            hr = IPSFactoryBuffer_CreateStub(ps, riid, f->itf, &f->stub);
            IPSFactoryBuffer_Release(ps);
        }
        if(FAILED(hr)) { IUnknown_Release(f->itf); f->itf = NULL; }
    }
    LOG("export obj %lx %s -> %lx, %08lx", o->oid, debugstr_guid(riid), f->ipid, hr);
    if(FAILED(hr)) { drop(f); return hr; }
    lock(); f->next = o->ifs; o->ifs = f; unlock();
    *out = f;
    return S_OK;
}
static void destroyObj(OBJ *o)         /* in the thread of the object, already unlinked */
{
    IFACE *f, *n;
    LOG("let go obj %lx", o->oid);
    if(o->ext) { IExternalConnection_ReleaseConnection(o->ext, EXTCONN_STRONG, 0, TRUE); IExternalConnection_Release(o->ext); }
    for(f = o->ifs; f; f = n) {
        n = f->next;
        if(f->stub) { IRpcStubBuffer_Disconnect(f->stub); IRpcStubBuffer_Release(f->stub); }
        if(f->itf) IUnknown_Release(f->itf);
        drop(f);
    }
    IUnknown_Release(o->unk);
    drop(o);
}
static HRESULT exportObj(IUnknown *unk, REFIID riid, DWORD refs, OBJREF_ *ref)
{
    OBJ *o;
    IFACE *f;
    IUnknown *id;
    APT *a = myApt();
    HRESULT hr;

    if(!a) return CO_E_NOTINITIALIZED;
    hr = IUnknown_QueryInterface(unk, &IID_IUnknown, (void **)&id);
    if(FAILED(hr)) return hr;
    lock();
    for(o = objs; o; o = o->next) if(o->unk == id && o->apt == a && !o->dead) { o->refs += refs; break; }
    unlock();
    if(o) IUnknown_Release(id);
    else {
        if(!(o = mem(sizeof(*o)))) { IUnknown_Release(id); return E_OUTOFMEMORY; }
        o->oid = newId(); o->unk = id; o->apt = a; o->refs = refs;
        if(SUCCEEDED(IUnknown_QueryInterface(id, &IID_IExternalConnection, (void **)&o->ext))) IExternalConnection_AddConnection(o->ext, EXTCONN_STRONG, 0);
        else o->ext = NULL;
        lock(); o->next = objs; objs = o; unlock();
    }
    hr = addIface(o, riid, &f);
    if(FAILED(hr)) {
        OBJ **pp;
        BOOL last;
        lock();
        last = (o->refs -= refs) <= 0;
        if(last) { for(pp = &objs; *pp && *pp != o; pp = &(*pp)->next) ; if(*pp) *pp = o->next; }
        unlock();
        if(last) destroyObj(o);
        return hr;
    }
    ref->magic = MAGIC; ref->kind = 1; ref->pid = GetCurrentProcessId(); ref->oid = o->oid; ref->ipid = f->ipid; ref->iid = *riid;
    return S_OK;
}

/* ---- the serving side ---- */
static void runWork(WORK *w)           /* in the right thread */
{
    OBJ *o;
    IFACE *f = NULL;
    HRESULT hr = S_OK;

    switch(w->rq->type) {
    case RQ_CALL: {
        RPCOLEMESSAGE m;
        IRpcChannelBuffer *ch;
        IRpcStubBuffer *st = NULL;
        IID iid;
        DWORD t;
        lock();
        for(o = objs; o && !f; o = o->next) for(f = o->ifs; f; f = f->next) if(f->ipid == w->rq->id) break;
        if(f && (st = f->stub) != NULL) { IRpcStubBuffer_AddRef(st); iid = f->iid; }
        unlock();
        if(!st) { hr = RPC_E_DISCONNECTED; break; }
        memset(&m, 0, sizeof(m));
        m.dataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
        m.Buffer = w->data; m.cbBuffer = w->rq->len; m.iMethod = w->rq->method;
        if(!(ch = newChan(0, 0))) { hr = E_OUTOFMEMORY; IRpcStubBuffer_Release(st); break; }
        t = GetTickCount();
        __TRY { hr = IRpcStubBuffer_Invoke(st, &m, ch); }
        __EXCEPT_ALL { hr = RPC_E_SERVERFAULT; LOG("exception %08lx in method %ld of %s", GetExceptionCode(), w->rq->method, debugstr_guid(&iid)); }
        __ENDTRY
        t = GetTickCount() - t;
        if(t >= 200 || FAILED(hr)) LOG("served %s method %ld in %ld ms: %08lx", debugstr_guid(&iid), w->rq->method, t, hr);
        if(m.Buffer != w->data) { w->answer = m.Buffer; w->rs.len = SUCCEEDED(hr) ? m.cbBuffer : 0; }
        IRpcChannelBuffer_Release(ch);
        IRpcStubBuffer_Release(st);
        break; }
    case RQ_QI:
        lock(); o = findObj(w->rq->id); if(o) o->refs++; unlock();
        if(!o) { hr = RPC_E_DISCONNECTED; break; }
        hr = addIface(o, &w->rq->iid, &f);
        if(SUCCEEDED(hr)) w->rs.id = f->ipid;
        lock(); o->refs--; unlock();
        break;
    case RQ_MARSHAL: {
        OBJREF_ *r = mem(sizeof(*r));
        hr = exportObj(w->unk, &w->rq->iid, 1, r);
        w->answer = r; w->rs.len = sizeof(*r);
        break; }
    case RQ_DESTROY:
        destroyObj((OBJ *)w->unk);
        break;
    }
    w->rs.hres = hr;
}
static void dropWork(WORK *w) { if(!InterlockedDecrement(&w->refs)) { if(w->done) CloseHandle(w->done); drop(w); } }

static void drain(APT *a)
{
    WORK *k;
    for(;;) {
        lock();
        if((k = a->first) != NULL) a->first = k->next;
        unlock();
        if(!k) return;
        runWork(k);
        SetEvent(k->done);
        dropWork(k);
    }
}
static LRESULT CALLBACK aptProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if(m == WM_CALL && w == MAGIC) {
        APT *a = TlsGetValue(tlsApt);
        if(a) drain(a);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}
/* let the thread of a run the work; rq and data must stay valid until this returns */
static HRESULT runIn(APT *a, HDR *rq, void *data, IUnknown *unk, HDR *rs, void **answer)
{
    WORK *w = mem(sizeof(*w)), **pp;
    HRESULT hr;
    *answer = NULL;
    if(!w) return E_OUTOFMEMORY;
    w->rq = rq; w->data = data; w->unk = unk; w->refs = 1;
    if(!a->hwnd || a->tid == GetCurrentThreadId()) runWork(w);
    else {
        w->done = CreateEventA(NULL, TRUE, FALSE, NULL);
        w->refs = 2;
        lock();
        for(pp = &a->first; *pp; pp = &(*pp)->next) ;
        *pp = w;
        unlock();
        SetEvent(a->ev);                                /* if it waits for an answer */
        PostMessageA(a->hwnd, WM_CALL, MAGIC, 0);       /* if it is in the message loop of the program */
        while(WaitForSingleObject(w->done, 2000) == WAIT_TIMEOUT)
            if(!IsWindow(a->hwnd)) {
                LOG("thread %lx is gone", a->tid);
                lock();
                for(pp = &a->first; *pp && *pp != w; pp = &(*pp)->next) ;
                if(*pp) { *pp = w->next; w->refs = 1; }
                unlock();
                dropWork(w);
                return RPC_E_DISCONNECTED;
            }
    }
    *rs = w->rs; *answer = w->answer;
    hr = w->rs.hres;
    dropWork(w);
    return hr;
}
static DWORD WINAPI serveThread(void *p)
{
    HANDLE h = p;
    HDR   rq, rs;
    void *data, *ans;
    OBJ  *o, **pp;
    IFACE *f;
    APT  *a;
    BOOL  last;

    while(readMsg(h, &rq, &data)) {
        memset(&rs, 0, sizeof(rs));
        ans = NULL; a = NULL; last = FALSE;
        lock();
        if(rq.type == RQ_CALL) { for(o = objs; o; o = o->next) { for(f = o->ifs; f; f = f->next) if(f->ipid == rq.id) break; if(f) break; } }
        else o = findObj(rq.id);
        if(o) {
            a = o->apt;
            if(rq.type == RQ_ADDREF) o->refs += rq.count;
            if(rq.type == RQ_RELEASE && (o->refs -= rq.count) <= 0) {
                last = o->dead = TRUE;
                for(pp = &objs; *pp && *pp != o; pp = &(*pp)->next) ;
                if(*pp) *pp = o->next;
            }
        }
        unlock();
        if(!o) rs.hres = RPC_E_DISCONNECTED;
        else if(rq.type == RQ_CALL || rq.type == RQ_QI) { rs.hres = runIn(a, &rq, data, NULL, &rs, &ans); }
        else if(last) {                                 /* answer first: letting go may take the program with it */
            if(!sendMsg(h, &rs, NULL)) { drop(data); data = NULL; }
            rq.type = RQ_DESTROY;
            runIn(a, &rq, NULL, (IUnknown *)o, &rs, &ans);
            drop(data);
            continue;
        }
        if(FAILED(rs.hres)) rs.len = 0;
        if(!sendMsg(h, &rs, ans)) { drop(data); drop(ans); break; }
        drop(data); drop(ans);
    }
    DisconnectNamedPipe(h);
    CloseHandle(h);
    return 0;
}
static DWORD WINAPI listenThread(void *p)
{
    HANDLE h = p;
    char  n[60];
    DWORD tid;
    wsprintfA(n, PIPE "%08lX", GetCurrentProcessId());
    while(h != INVALID_HANDLE_VALUE) {
        if(ConnectNamedPipe(h, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) CloseHandle(CreateThread(NULL, 0, serveThread, h, 0, &tid));
        else { LOG("ConnectNamedPipe: %ld", GetLastError()); CloseHandle(h); Sleep(50); }
        h = makePipe(n);
    }
    LOG("listening ends, error %ld", GetLastError());
    return 0;
}
static HRESULT startListen(void)
{
    char  n[60];
    DWORD tid;
    HANDLE h;
    HRESULT hr = S_OK;
    lock();
    if(!hListen) {
        wsprintfA(n, PIPE "%08lX", GetCurrentProcessId());
        h = makePipe(n);
        if(h == INVALID_HANDLE_VALUE) { LOG("cannot make %s, error %ld", n, GetLastError()); hr = E_FAIL; }
        else hListen = CreateThread(NULL, 0, listenThread, h, 0, &tid);
    }
    unlock();
    return hr;
}

/* ---- objects of other programs ---- */
typedef struct PIF { struct PIF *next; IID iid; IRpcProxyBuffer *buf; void *pv; } PIF;
typedef struct PROXY { IUnknown IUnknown_iface; LONG refs; struct PROXY *next; DWORD pid, oid; LONG ext; APT *apt; PIF *ifs; CRITICAL_SECTION qi; } PROXY;
static PROXY *proxies;
static IUnknownVtbl proxyVtbl;

static void giveBack(DWORD pid, DWORD oid, DWORD n)
{
    HDR rq, rs;
    memset(&rq, 0, sizeof(rq));
    rq.type = RQ_RELEASE; rq.id = oid; rq.count = n;
    transact(pid, &rq, NULL, &rs, NULL);
}
static HRESULT addProxyIface(PROXY *p, REFIID riid, DWORD ipid, void **ppv)
{
    IPSFactoryBuffer *ps;
    IRpcChannelBuffer *ch;
    PIF *f;
    HRESULT hr = factoryFor(riid, &ps);
    if(FAILED(hr)) return hr;
    if(!(f = mem(sizeof(*f)))) { IPSFactoryBuffer_Release(ps); return E_OUTOFMEMORY; }
    f->iid = *riid;
    hr = IPSFactoryBuffer_CreateProxy(ps, &p->IUnknown_iface, riid, &f->buf, &f->pv);
    IPSFactoryBuffer_Release(ps);
    if(FAILED(hr)) { LOG("CreateProxy %s: %08lx", debugstr_guid(riid), hr); drop(f); return hr; }
    ch = newChan(p->pid, ipid);
    hr = ch ? IRpcProxyBuffer_Connect(f->buf, ch) : E_OUTOFMEMORY;
    if(ch) IRpcChannelBuffer_Release(ch);
    lock(); f->next = p->ifs; p->ifs = f; unlock();
    *ppv = f->pv;                       /* CreateProxy has counted the caller's reference already */
    return hr;
}
static HRESULT WINAPI px_QI(IUnknown *i, REFIID riid, void **ppv)
{
    PROXY *p = (PROXY *)i;
    PIF *f;
    HDR rq, rs;
    HRESULT hr;

    *ppv = NULL;
    if(IsEqualIID(riid, &IID_IUnknown)) { *ppv = i; IUnknown_AddRef(i); return S_OK; }
    if(IsEqualIID(riid, &IID_IMarshal)) return E_NOINTERFACE;
    lock();
    for(f = p->ifs; f; f = f->next) if(IsEqualIID(&f->iid, riid)) break;
    unlock();
    if(f) { *ppv = f->pv; IUnknown_AddRef((IUnknown *)f->pv); return S_OK; }
    for(hr = 0; hr < sizeof(never) / sizeof(never[0]); hr++) if(IsEqualIID(riid, &never[hr])) return E_NOINTERFACE;
    memset(&rq, 0, sizeof(rq));
    rq.type = RQ_QI; rq.id = p->oid; rq.iid = *riid;
    hr = transact(p->pid, &rq, NULL, &rs, NULL);
    if(SUCCEEDED(hr)) hr = addProxyIface(p, riid, rs.id, ppv);
    LOG("ask %lx/%lx for %s: %08lx", p->pid, p->oid, debugstr_guid(riid), hr);
    return hr;
}
static ULONG WINAPI px_AddRef(IUnknown *i) { return InterlockedIncrement(&((PROXY *)i)->refs); }
static ULONG WINAPI px_Release(IUnknown *i)
{
    PROXY *p = (PROXY *)i, **pp;
    PIF *f, *n;
    LONG r;
    lock();
    r = InterlockedDecrement(&p->refs);
    if(!r) { for(pp = &proxies; *pp && *pp != p; pp = &(*pp)->next) ; if(*pp) *pp = p->next; }
    unlock();
    if(r) return r;
    p->refs = 0x10000;                  /* no second end while the interface proxies go */
    for(f = p->ifs; f; f = n) { n = f->next; IRpcProxyBuffer_Disconnect(f->buf); IRpcProxyBuffer_Release(f->buf); drop(f); }
    giveBack(p->pid, p->oid, p->ext);
    drop(p);
    return 0;
}
static IUnknownVtbl proxyVtbl = { px_QI, px_AddRef, px_Release };

static HRESULT importObj(const OBJREF_ *r, REFIID riid, void **ppv)
{
    PROXY *p;
    PIF *f;
    HRESULT hr;
    APT *a = myApt();
    HDR rq, rs;
    void *pv;

    if(r->mshl == MSHLFLAGS_TABLESTRONG) {              /* the table keeps its reference */
        memset(&rq, 0, sizeof(rq));
        rq.type = RQ_ADDREF; rq.id = r->oid; rq.count = 1;
        hr = transact(r->pid, &rq, NULL, &rs, NULL);
        if(FAILED(hr)) return hr;
    }
    lock();
    for(p = proxies; p; p = p->next) if(p->pid == r->pid && p->oid == r->oid && p->apt == a) { p->refs++; p->ext++; break; }
    unlock();
    if(!p) {
        if(!(p = mem(sizeof(*p)))) return E_OUTOFMEMORY;
        p->IUnknown_iface.lpVtbl = &proxyVtbl; p->refs = 1; p->ext = 1; p->pid = r->pid; p->oid = r->oid; p->apt = a;
        lock(); p->next = proxies; proxies = p; unlock();
    }
    hr = S_OK;
    if(!IsEqualIID(&r->iid, &IID_IUnknown)) {
        lock(); for(f = p->ifs; f; f = f->next) if(IsEqualIID(&f->iid, &r->iid)) break; unlock();
        if(!f && SUCCEEDED(hr = addProxyIface(p, &r->iid, r->ipid, &pv))) IUnknown_Release((IUnknown *)pv);
    }
    if(SUCCEEDED(hr)) hr = IUnknown_QueryInterface(&p->IUnknown_iface, IsEqualIID(riid, &IID_NULL) ? &r->iid : riid, ppv);
    IUnknown_Release(&p->IUnknown_iface);
    return hr;
}

/* ---- marshalling ---- */
HRESULT WINAPI OrpcGetMarshalSizeMax(ULONG *size, REFIID riid, IUnknown *unk, DWORD ctx, void *pv, DWORD flags)
{
    IMarshal *m;
    DWORD n = 0;
    *size = sizeof(OBJREF_) + sizeof(CLSID);
    if(unk && SUCCEEDED(IUnknown_QueryInterface(unk, &IID_IMarshal, (void **)&m)) && m) {
        if(SUCCEEDED(IMarshal_GetMarshalSizeMax(m, riid, unk, ctx, pv, flags, &n))) *size += n;
        IMarshal_Release(m);
    }
    return S_OK;
}
HRESULT WINAPI OrpcMarshalInterface(IStream *stm, REFIID riid, IUnknown *unk, DWORD ctx, void *pv, DWORD flags)
{
    OBJREF_ r;
    IMarshal *m;
    IUnknown *id;
    HRESULT hr;
    HDR rq, rs;
    CLSID c;

    memset(&r, 0, sizeof(r));
    r.magic = MAGIC; r.mshl = flags; r.iid = *riid;
    if(!unk) return IStream_Write(stm, &r, sizeof(r), NULL);

    hr = IUnknown_QueryInterface(unk, &IID_IUnknown, (void **)&id);
    if(FAILED(hr)) return hr;
    if(id->lpVtbl == &proxyVtbl) {                      /* object of another program: pass on where it lives */
        PROXY *p = (PROXY *)id;
        memset(&rq, 0, sizeof(rq));
        rq.type = RQ_QI; rq.id = p->oid; rq.iid = *riid;
        hr = transact(p->pid, &rq, NULL, &rs, NULL);
        r.kind = 1; r.pid = p->pid; r.oid = p->oid; r.ipid = rs.id;
        if(SUCCEEDED(hr)) {
            memset(&rq, 0, sizeof(rq));
            rq.type = RQ_ADDREF; rq.id = p->oid; rq.count = 1;
            hr = transact(p->pid, &rq, NULL, &rs, NULL);
        }
        IUnknown_Release(id);
        return FAILED(hr) ? hr : IStream_Write(stm, &r, sizeof(r), NULL);
    }
    IUnknown_Release(id);

    if(SUCCEEDED(IUnknown_QueryInterface(unk, &IID_IMarshal, (void **)&m)) && m) {
        r.kind = 2;
        hr = IMarshal_GetUnmarshalClass(m, riid, unk, ctx, pv, flags, &c);
        if(SUCCEEDED(hr)) hr = IStream_Write(stm, &r, sizeof(r), NULL);
        if(SUCCEEDED(hr)) hr = IStream_Write(stm, &c, sizeof(c), NULL);
        if(SUCCEEDED(hr)) hr = IMarshal_MarshalInterface(m, stm, riid, unk, ctx, pv, flags);
        IMarshal_Release(m);
        LOG("own marshaler %s for %s: %08lx", debugstr_guid(&c), debugstr_guid(riid), hr);
        return hr;
    }
    hr = startListen();
    if(SUCCEEDED(hr)) hr = exportObj(unk, riid, 1, &r);
    return FAILED(hr) ? hr : IStream_Write(stm, &r, sizeof(r), NULL);
}
static HRESULT readRef(IStream *stm, OBJREF_ *r, IMarshal **m)
{
    ULONG n = 0;
    CLSID c;
    HRESULT hr = IStream_Read(stm, r, sizeof(*r), &n);
    *m = NULL;
    if(FAILED(hr) || n != sizeof(*r) || r->magic != MAGIC) return FAILED(hr) ? hr : E_UNEXPECTED;
    if(r->kind != 2) return S_OK;
    hr = IStream_Read(stm, &c, sizeof(c), &n);
    return FAILED(hr) ? hr : CoCreateInstance(&c, NULL, CLSCTX_INPROC_SERVER, &IID_IMarshal, (void **)m);
}
HRESULT WINAPI OrpcUnmarshalInterface(IStream *stm, REFIID want, void **ppv)
{
    const IID *riid = want;
    OBJREF_ r;
    IMarshal *m;
    OBJ *o;
    IUnknown *u = NULL;
    BOOL last = FALSE;
    HRESULT hr = readRef(stm, &r, &m);

    *ppv = NULL;
    if(FAILED(hr)) { LOG("unmarshal: %08lx", hr); return hr; }
    if(!r.kind) return S_OK;
    if(IsEqualIID(riid, &IID_NULL)) riid = &r.iid;
    if(m) { hr = IMarshal_UnmarshalInterface(m, stm, riid, ppv); IMarshal_Release(m); return hr; }
    if(r.pid == GetCurrentProcessId()) {                /* came home: the object itself, as Odin always did between threads */
        lock();
        o = findObj(r.oid);
        if(o) {
            u = o->unk;
            IUnknown_AddRef(u);
            if(r.mshl != MSHLFLAGS_TABLESTRONG && --o->refs <= 0) {
                OBJ **pp;
                last = o->dead = TRUE;
                for(pp = &objs; *pp && *pp != o; pp = &(*pp)->next) ;
                if(*pp) *pp = o->next;
            }
        }
        unlock();
        if(u) {
            hr = IUnknown_QueryInterface(u, riid, ppv);
            if(last) destroyObj(o);
            IUnknown_Release(u);
            return hr;
        }
    }
    return importObj(&r, riid, ppv);
}
HRESULT WINAPI OrpcReleaseMarshalData(IStream *stm)
{
    OBJREF_ r;
    IMarshal *m;
    HRESULT hr = readRef(stm, &r, &m);
    if(FAILED(hr) || !r.kind) return hr;
    if(m) { hr = IMarshal_ReleaseMarshalData(m, stm); IMarshal_Release(m); return hr; }
    giveBack(r.pid, r.oid, 1);
    return S_OK;
}
HRESULT WINAPI OrpcDisconnectObject(IUnknown *obj)
{
    OBJ *o, **pp;
    IUnknown *id;
    APT *a = TlsGetValue(tlsApt);
    if(FAILED(IUnknown_QueryInterface(obj, &IID_IUnknown, (void **)&id))) return E_INVALIDARG;
    lock();
    for(pp = &objs; (o = *pp) != NULL; pp = &o->next) if(o->unk == id && (o->apt == a || !o->apt->hwnd)) { *pp = o->next; o->dead = TRUE; break; }
    unlock();
    if(o) destroyObj(o);
    IUnknown_Release(id);
    return S_OK;
}

/* ---- classes a program offers ---- */
typedef struct CLS { struct CLS *next; DWORD cookie; CLSID clsid; IUnknown *obj; APT *apt; DWORD flags; BOOL gone, mine; HANDLE ready; } CLS;
static CLS *classes;

/* patch 844: OrpcRegisterClass waits for this */
static void classReady(CLS *c) { HANDLE h = InterlockedExchangePointer(&c->ready, NULL); if(h) SetEvent(h); }

static DWORD WINAPI classThread(void *p)
{
    CLS  *c = p;
    char  n[100];
    HANDLE h;
    HDR   rq, rs;
    void *d, *ans;
    HANDLE ev;

    /* If two programs offer the same class, the first one gets the calls; this one waits until that one is gone. */
    lstrcpyA(n, "OdinComClass."); lstrcatA(n, debugstr_guid(&c->clsid));
    for(;;) {
        SetLastError(0);
        ev = CreateEventA(NULL, TRUE, FALSE, n);
        if(ev && GetLastError() != ERROR_ALREADY_EXISTS) break;
        if(ev) CloseHandle(ev);
        classReady(c);
        Sleep(1000);
        if(c->gone) return 0;
    }
    c->mine = TRUE;
    lstrcpyA(n, CPIPE); lstrcatA(n, debugstr_guid(&c->clsid));
    for(;;) {
        h = makePipe(n);
        classReady(c);
        if(h == INVALID_HANDLE_VALUE) { LOG("cannot make %s, error %ld", n, GetLastError()); CloseHandle(ev); return 0; }
        if(!ConnectNamedPipe(h, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(h); Sleep(50); continue; }
        if(c->gone) { CloseHandle(h); CloseHandle(ev); return 0; }
        if(readMsg(h, &rq, &d)) {
            drop(d);
            memset(&rs, 0, sizeof(rs));
            rq.type = RQ_MARSHAL;
            rs.hres = runIn(c->apt, &rq, NULL, c->obj, &rs, &ans);
            if(FAILED(rs.hres)) rs.len = 0;
            LOG("class %s asked for: %08lx", debugstr_guid(&c->clsid), rs.hres);
            sendMsg(h, &rs, ans);
            drop(ans);
            readMsg(h, &rq, &d);               /* until the other side closes; it has everything then */
            drop(d);
        }
        DisconnectNamedPipe(h);
        CloseHandle(h);
        if((c->flags & 7) == REGCLS_SINGLEUSE) { c->mine = FALSE; CloseHandle(ev); return 0; }
    }
}
HRESULT WINAPI OrpcRegisterClass(REFCLSID clsid, IUnknown *obj, DWORD flags, DWORD *cookie)
{
    CLS *c;
    DWORD tid;
    HANDLE ready;
    APT *a = myApt();
    HRESULT hr = startListen();
    if(FAILED(hr)) return hr;
    if(!a) return CO_E_NOTINITIALIZED;
    if(!(c = mem(sizeof(*c)))) return E_OUTOFMEMORY;
    c->clsid = *clsid; c->obj = obj; c->apt = a; c->flags = flags; c->cookie = newId();
    IUnknown_AddRef(obj);
    lock(); c->next = classes; classes = c; unlock();
    *cookie = c->cookie;
    /* patch 844: the class can be found when this returns. Animation Shop starts Paint Shop Pro and asks for it at once;
       it was not there yet, and a second Paint Shop Pro was started. */
    ready = c->ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, classThread, c, 0, &tid));
    if(ready) {
        if(WaitForSingleObject(ready, 3000) == WAIT_OBJECT_0) CloseHandle(ready);
        else LOG("class %s is late", debugstr_guid(clsid));     /* the thread may still use the event */
    }
    LOG("class %s offered", debugstr_guid(clsid));
    return S_OK;
}
HRESULT WINAPI OrpcRevokeClass(DWORD cookie)
{
    CLS *c, **pp;
    char n[100];
    HANDLE h;
    lock();
    for(pp = &classes; (c = *pp) != NULL; pp = &c->next) if(c->cookie == cookie) { *pp = c->next; break; }
    unlock();
    if(!c) return E_INVALIDARG;
    c->gone = TRUE;                     /* wake the thread; the small record stays, the thread may still look at it */
    if(c->mine) {
        lstrcpyA(n, CPIPE); lstrcatA(n, debugstr_guid(&c->clsid));
        h = openPipe(n, 0);
        if(h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    IUnknown_Release(c->obj);
    return S_OK;
}
/* patch 844: ask in a thread of its own and serve meanwhile. The other program answers when it gets to its message
   loop; while it starts it sends messages to our windows, and both waited for each other. */
typedef struct { HANDLE pipe, done; HDR rq, rs; void *answer; BOOL ok; } ASK;
static DWORD WINAPI askThread(void *p)
{
    ASK *k = p;
    k->ok = sendMsg(k->pipe, &k->rq, NULL) && readMsg(k->pipe, &k->rs, &k->answer);
    SetEvent(k->done);
    return 0;
}
static BOOL askServing(HANDLE pipe, HDR *rq, HDR *rs, void **answer)
{
    ASK   k;
    DWORD tid;
    HANDLE t = NULL;

    memset(&k, 0, sizeof(k));
    k.pipe = pipe; k.rq = *rq;
    myApt();                            /* waitServing needs its window */
    if((k.done = CreateEventA(NULL, TRUE, FALSE, NULL)) != NULL) t = CreateThread(NULL, 0, askThread, &k, 0, &tid);
    if(t) {
        waitServing(k.done);
        WaitForSingleObject(t, INFINITE);       /* k is on our stack */
        CloseHandle(t);
    }
    else k.ok = sendMsg(pipe, &k.rq, NULL) && readMsg(pipe, &k.rs, &k.answer);
    if(k.done) CloseHandle(k.done);
    *rs = k.rs; *answer = k.answer;
    return k.ok;
}
HRESULT WINAPI OrpcGetClassObject(REFCLSID clsid, REFIID riid, void **ppv, DWORD wait)
{
    char  n[100];
    HANDLE h;
    HDR   rq, rs;
    void *a = NULL;
    HRESULT hr;

    *ppv = NULL;
    lstrcpyA(n, CPIPE); lstrcatA(n, debugstr_guid(clsid));
    h = openPipe(n, wait);
    if(h == INVALID_HANDLE_VALUE) return REGDB_E_CLASSNOTREG;
    memset(&rq, 0, sizeof(rq));
    rq.type = RQ_MARSHAL; rq.iid = *riid;
    hr = askServing(h, &rq, &rs, &a) ? rs.hres : CO_E_SERVER_EXEC_FAILURE;
    CloseHandle(h);
    if(SUCCEEDED(hr)) hr = a && rs.len == sizeof(OBJREF_) ? importObj(a, riid, ppv) : E_UNEXPECTED;
    drop(a);
    LOG("class object %s: %08lx", debugstr_guid(clsid), hr);
    return hr;
}
/* what LocalServer32 says, with quotes around the program and " -Embedding" behind */
static BOOL serverCommand(REFCLSID clsid, WCHAR *out, DWORD max)
{
    WCHAR k[100], v[MAX_PATH * 2], x[MAX_PATH * 2], *e;
    HKEY  key;
    DWORD type = 0, n = sizeof(v) - sizeof(WCHAR);
    LONG  r;

    lstrcpyW(k, L"CLSID\\"); StringFromGUID2(clsid, k + 6, 40); lstrcatW(k, L"\\LocalServer32");
    if(RegOpenKeyExW(HKEY_CLASSES_ROOT, k, 0, KEY_READ, &key) != ERROR_SUCCESS) return FALSE;
    memset(v, 0, sizeof(v));
    r = RegQueryValueExW(key, NULL, NULL, &type, (BYTE *)v, &n);
    RegCloseKey(key);
    if(r != ERROR_SUCCESS || !v[0]) return FALSE;
    if(!ExpandEnvironmentStringsW(v, x, MAX_PATH * 2)) lstrcpyW(x, v);
    out[0] = 0;
    for(e = x; *e; e++) if(e[0] == '.' && (e[1] | 32) == 'e' && (e[2] | 32) == 'x' && (e[3] | 32) == 'e' && (!e[4] || e[4] == ' ')) break;
    if(x[0] != '"' && *e) {
        lstrcpyW(out, L"\"");
        lstrcpynW(out + 1, x, (int)(e + 4 - x) + 1);
        lstrcatW(out, L"\"");
        lstrcatW(out, e + 4);
    }
    else lstrcpyW(out, x);
    lstrcatW(out, L" -Embedding");
    return TRUE;
}
HRESULT WINAPI OrpcGetServer(REFCLSID clsid, REFIID riid, void **ppv)
{
    WCHAR cmd[MAX_PATH * 2 + 40];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD t0, gone = 0;
    APT  *a;
    MSG   m;
    HRESULT hr = OrpcGetClassObject(clsid, riid, ppv, 0);

    if(hr != REGDB_E_CLASSNOTREG) return hr;                /* the program runs already */
    if(!serverCommand(clsid, cmd, sizeof(cmd) / sizeof(WCHAR))) return REGDB_E_CLASSNOTREG;
    a = myApt();
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if(!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        LOG("cannot start %s, error %ld", debugstr_w(cmd), GetLastError());
        return CO_E_SERVER_EXEC_FAILURE;
    }
    LOG("started %s, pid %lx", debugstr_w(cmd), pi.dwProcessId);
    CloseHandle(pi.hThread);
    for(t0 = GetTickCount(); GetTickCount() - t0 < 60000;) {
        /* the new program may send a message to all windows and wait for us */
        while(PeekMessageA(&m, a && a->hwnd ? a->hwnd : (HWND)-1, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        hr = OrpcGetClassObject(clsid, riid, ppv, 0);
        if(hr != REGDB_E_CLASSNOTREG) break;
        if(!gone && WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) { gone = GetTickCount() | 1; LOG("server program has ended"); }
        if(gone && GetTickCount() - gone > 3000) break;
        Sleep(50);
    }
    CloseHandle(pi.hProcess);
    LOG("server for %s after %ld ms: %08lx", debugstr_guid(clsid), GetTickCount() - t0, hr);
    return hr == REGDB_E_CLASSNOTREG ? CO_E_SERVER_EXEC_FAILURE : hr;
}
HRESULT WINAPI OrpcCreateInstance(REFCLSID clsid, REFIID riid, void **ppv)
{
    IClassFactory *cf;
    HRESULT hr = OrpcGetServer(clsid, &IID_IClassFactory, (void **)&cf);
    *ppv = NULL;
    if(FAILED(hr)) return hr;
    hr = IClassFactory_CreateInstance(cf, NULL, riid, ppv);
    IClassFactory_Release(cf);
    LOG("instance of %s: %08lx", debugstr_guid(clsid), hr);
    return hr;
}
void WINAPI OrpcSetHost(const ORPC_HOST *h) { if(h && h->size >= sizeof(host)) host = *h; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID res)
{
    char v[MAX_PATH], *e;
    if(why == DLL_PROCESS_ATTACH) {
        hInst = h;
        InitializeCriticalSection(&cs);
        tlsApt = TlsAlloc();
        /* protocol next to the one of Odin: C:\VAR\TEMP\x.log -> x.com.log */
        if(GetEnvironmentVariableA("ODIN_TRACE", v, sizeof(v) - 16)) {
            for(e = v + lstrlenA(v); e > v && *e != '.' && *e != '\\'; e--) ;
            if(*e != '.') e = v + lstrlenA(v);
            *e = 0;
            wsprintfA(logName, "%s.com.log", v);
            orpcDebug = 1;
            if(GetEnvironmentVariableA("ODIN_COMTRACE", v, sizeof(v))) orpcDebug = v[0] - '0';
        }
    }
    return TRUE;
}
