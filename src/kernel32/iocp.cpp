/*
 * KERNEL32: I/O completion ports.
 *
 * A completion port is a counting semaphore (its handle is the port handle)
 * plus a FIFO of completion packets.  File handles are associated with a port
 * by CreateIoCompletionPort; overlapped ReadFile/WriteFile on such a handle
 * complete synchronously (see hmfile.cpp) and then call OdinIocpComplete,
 * which queues a packet for the port exactly as Windows does.  Threads pick
 * the packets up with GetQueuedCompletionStatus, and PostQueuedCompletionStatus
 * queues user packets (java.nio uses it to wake and stop its event threads).
 *
 * Not supported: overlapped socket I/O (nothing posts packets for sockets), the
 * concurrency limit (NumberOfConcurrentThreads is ignored).
 */
#include <os2win.h>
#include <stdlib.h>
#include <string.h>
#include "odintrace.h"
#include "iocp444.h"

/* Older ODIN SDK headers omit this Win32 error code. */
#ifndef ERROR_ABANDONED_WAIT_0
#define ERROR_ABANDONED_WAIT_0 735L
#endif

typedef struct IocpPacket {
    DWORD              bytes;
    DWORD              key;
    LPOVERLAPPED       ov;
    DWORD              status;
    ULONG              stamp444, seq444;
    struct IocpPacket *next;
} IocpPacket;

typedef struct IocpPort {
    HANDLE             hSem;
    BOOL               closed;
    LONG               users; /* active GetQueuedCompletionStatus calls */
    IocpPacket        *head;
    IocpPacket        *tail;
    Iocp444Stats       stat444;
    ULONG              seq444;
    struct IocpPort   *next;
} IocpPort;

typedef struct IocpAssoc {
    HANDLE             hFile;
    IocpPort          *port;
    DWORD              key;
    struct IocpAssoc  *next;
} IocpAssoc;

static IocpPort  *ports  = NULL;
static IocpAssoc *assocs = NULL;
static volatile LONG iocpLock = 0;
static volatile ULONG enabled444=1;
static ULONG serial444=0, lockStamp444=0;
extern "C" ULONG OdinIocp444Configure(ULONG enabled)
{
    enabled444=enabled?1:0;
    return enabled444;
}
/* Read-only watchdog snapshot. Never wait for the application's IOCP lock,
 * allocate memory, perform I/O or call a Win32 API under the snapshot lock. */
extern "C" ULONG OdinIocp444Snapshot(Iocp444Stats *out, ULONG capacity, ULONG *more)
{
    if(more) *more=0;
    if(!enabled444 || !out || !capacity) return 0;
    if(!__sync_bool_compare_and_swap(&iocpLock,0,1)) return 0xffffffffUL;
    ULONG n=0;
    IocpPort *p=ports;
    while(p && n<capacity) {
        out[n]=p->stat444;
        out[n].users=p->users;
        out[n].headSeq=p->head?p->head->seq444:0;
        ++n; p=p->next;
    }
    if(more && p) *more=1;
    __sync_lock_release(&iocpLock);
    return n;
}


extern "C" unsigned long long OdinUI331Begin(void);
extern "C" void OdinUI331End(unsigned long long, unsigned long, unsigned long);

/* 392: contention attribution; trace after releasing the IOCP lock. */
static volatile DWORD owner392 = 0, site392 = 0;
static DWORD wait392 = 0, observedOwner392 = 0, observedSite392 = 0, waiter392 = 0, waiterSite392 = 0;
static DWORD backoff399 = 0;
static void lock(DWORD site)
{
    unsigned long long start = OdinUI331Begin();
    DWORD saved=GetLastError();
    DWORD begin = GetTickCount(), self = GetCurrentThreadId(), owner = 0, heldSite = 0;
    DWORD retries=0, backoffs=0;
    while(__sync_lock_test_and_set(&iocpLock, 1)) {
        owner = owner392; heldSite = site392;
        /* 399: a zero-duration yield alone can keep waiters runnable
         * while the semaphore publisher is being scheduled. After four
         * short yields, block briefly on retries. Uncontended behavior
         * and the FIFO/semaphore transaction remain unchanged. */
        if(retries<4) { ++retries; Sleep(0); }
        else { ++backoffs; Sleep(1); }
    }
    lockStamp444=GetTickCount();
    wait392 = lockStamp444 - begin;
    backoff399 = backoffs;
    observedOwner392 = owner; observedSite392 = heldSite;
    waiter392 = self; waiterSite392 = site;
    owner392 = self; site392 = site;
    if(start) OdinUI331End(start, 28, 0);
    SetLastError(saved);
}
static void unlock(void)
{
    DWORD waited = wait392, owner = observedOwner392, heldSite = observedSite392;
    DWORD waiter = waiter392, site = waiterSite392, backoffs = backoff399;
    DWORD saved = GetLastError();
    owner392 = 0; site392 = 0;
    __sync_lock_release(&iocpLock);
    {
        static volatile LONG marker393 = 0;
        if(__sync_bool_compare_and_swap(&marker393, 0, 1))
            OdinTrace("IOCP399-ACTIVE", NULL, 399, 0);
    }
    if(waited >= 100) {
        OdinTrace("IOCP392-WAIT", NULL, waited, waiter);
        OdinTrace("IOCP392-SITES", NULL, site, heldSite);
        OdinTrace("IOCP392-OWNER", NULL, owner, 0);
        OdinTrace("IOCP399-BACKOFF", NULL, backoffs, waited);
    }
    SetLastError(saved);
}

//lock must be held
static IocpPort *findPort(HANDLE h)
{
    IocpPort *p;

    for(p = ports; p; p = p->next)
        if(p->hSem == h)
            return p;
    return NULL;
}

static IocpPacket *makePacket(DWORD bytes, DWORD key, LPOVERLAPPED ov, DWORD status)
{
    IocpPacket *pkt = (IocpPacket *)malloc(sizeof(IocpPacket));

    if(!pkt)
        return NULL;
    pkt->bytes  = bytes;
    pkt->key    = key;
    pkt->ov     = ov;
    pkt->status = status;
    pkt->stamp444=pkt->seq444=0;
    pkt->next   = NULL;
    return pkt;
}

/* 335: only FIFO pointer updates under the global lock. */
static void enqueue(IocpPort *port, IocpPacket *pkt)
{
    if(port->tail)
        port->tail->next = pkt;
    else
        port->head = pkt;
    port->tail = pkt;
}

static BOOL signalPort(IocpPort *port)
{
    unsigned long long start = OdinUI331Begin();
    BOOL ret = ReleaseSemaphore(port->hSem, 1, NULL);
    DWORD error = GetLastError();
    if(start) OdinUI331End(start, ret ? 35 : 36, 0);
    SetLastError(error);
    return ret;
}

/* 385: publish the semaphore token and FIFO entry as one transaction.
 * A woken consumer takes iocpLock before reading the FIFO.  If signaling
 * fails, the caller retains ownership of pkt and no phantom packet remains. */
static BOOL publishPacket385(IocpPort *port, IocpPacket *pkt, BOOL file444)
{
    const ULONG begin=lockStamp444;
    if(!signalPort(port)) {
        if(enabled444) ++port->stat444.signalFail;
        return FALSE;
    }
    DWORD saved=GetLastError();
    if(enabled444) {
        Iocp444Stats *a=&port->stat444;
        ULONG now=GetTickCount(), delay=now-begin;
        if(delay>a->publishMax) a->publishMax=delay;
        pkt->stamp444=now;
        if(!++port->seq444) ++port->seq444;
        pkt->seq444=port->seq444;
        if(file444) ++a->files; else ++a->posts;
        if(++a->depth>a->peakDepth) a->peakDepth=a->depth;
        a->producerTid=waiter392&0xffffUL;
    }
    enqueue(port, pkt);
    SetLastError(saved);
    return TRUE;
}
/* All statistics are protected by iocpLock. No new wait, retry or signal. */
static void dequeue444(IocpPort *port,IocpPacket *pkt,ULONG waited)
{
    if(!enabled444) return;
    Iocp444Stats *a=&port->stat444;
    a->consumerTid=waiter392&0xffffUL;
    if(waited>a->waitSuccessMax) a->waitSuccessMax=waited;
    if(!pkt) { ++a->emptyWake; return; }
    if(a->depth) --a->depth;
    ++a->dequeues;
    if(pkt->status) ++a->failedIO;
    if(!pkt->seq444) return;
    ULONG age=lockStamp444-pkt->stamp444;
    a->ageSum+=age; a->ageLast=age;
    if(age>a->ageMax) a->ageMax=age;
    if(age<=1) ++a->age0to1;
    else if(age<=15) ++a->age2to15;
    else if(age<=63) ++a->age16to63;
    else if(age<=249) ++a->age64to249;
    else ++a->age250plus;
}

extern "C" {

HANDLE WIN32API CreateIoCompletionPort(HANDLE FileHandle, HANDLE ExistingCompletionPort,
                                       DWORD CompletionKey, DWORD NumberOfConcurrentThreads)
{
    IocpPort *port;

    if(ExistingCompletionPort == NULL)
    {
        HANDLE hSem = CreateSemaphoreA(NULL, 0, 0x7FFFFFFF, NULL);

        if(hSem == NULL)
            return NULL;
        port = (IocpPort *)calloc(1, sizeof(IocpPort));
        if(!port) {
            CloseHandle(hSem);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
        port->hSem = hSem;
        lock(1);
        if(!++serial444) ++serial444;
        port->stat444.serial=serial444;
        port->stat444.handle=(ULONG)hSem;
        port->next = ports;
        ports = port;
        unlock();
        ExistingCompletionPort = hSem;
    }
    if(FileHandle != INVALID_HANDLE_VALUE)
    {
        IocpAssoc *a, *fresh;
        fresh = (IocpAssoc *)malloc(sizeof(IocpAssoc));
        if(!fresh) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return NULL; }

        lock(2);
        port = findPort(ExistingCompletionPort);
        if(!port) {
            OdinTrace("IOCP-CREATE-noport", NULL, (DWORD)FileHandle, (DWORD)ExistingCompletionPort);
            unlock();
            free(fresh);
            SetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        for(a = assocs; a; a = a->next)
            if(a->hFile == FileHandle)
                break;
        if(a) {
            OdinTrace("IOCP-CREATE-dup", NULL, (DWORD)FileHandle, (DWORD)ExistingCompletionPort);
            unlock();                                   //already associated
            free(fresh);
            SetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        fresh->hFile = FileHandle;
        fresh->port = port;
        fresh->key = CompletionKey;
        fresh->next = assocs;
        assocs = fresh;
        unlock();
    }
    OdinTrace("IOCP-CREATE", NULL, (DWORD)FileHandle, (DWORD)ExistingCompletionPort);
    return ExistingCompletionPort;
}

static BOOL PostQueuedCompletionStatus334Inner(HANDLE CompletionPort, DWORD dwNumberOfBytesTransferred,
                                         DWORD dwCompletionKey, LPOVERLAPPED lpOverlapped)
{
    IocpPort *port;
    IocpPacket *pkt = makePacket(dwNumberOfBytesTransferred, dwCompletionKey, lpOverlapped, 0);
    if(!pkt) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    lock(3);
    port = findPort(CompletionPort);
    BOOL ok = port ? publishPacket385(port, pkt, FALSE) : FALSE;
    DWORD error = port ? GetLastError() : ERROR_INVALID_HANDLE;
    unlock();
    if(!ok) free(pkt);
    SetLastError(error);
    return ok;
}

BOOL WIN32API PostQueuedCompletionStatus(HANDLE port, DWORD bytes, DWORD key, LPOVERLAPPED ov)
{
    unsigned long long start = OdinUI331Begin();
    BOOL ret = PostQueuedCompletionStatus334Inner(port, bytes, key, ov);
    DWORD error = GetLastError();
    if(start) OdinUI331End(start, 27, 0);
    SetLastError(error);
    return ret;
}

static BOOL GetQueuedCompletionStatus334Inner(HANDLE CompletionPort, LPDWORD lpNumberOfBytesTransferred,
                                        LPDWORD lpCompletionKey, LPOVERLAPPED *lpOverlapped,
                                        DWORD dwMilliseconds)
{
    IocpPort   *port;
    IocpPacket *pkt;
    DWORD       wr;
    ULONG waitStart444=0;

    if(lpOverlapped)
        *lpOverlapped = NULL;

    lock(4);
    port = findPort(CompletionPort);
    if(port) { ++port->users; waitStart444=lockStamp444; }
    unlock();
    if(!port) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    OdinTrace("IOCP-GET", NULL, (DWORD)CompletionPort, dwMilliseconds);
    wr = WaitForSingleObject(CompletionPort, dwMilliseconds);
    lock(5);
    if(port->closed || wr != WAIT_OBJECT_0) {
        if(enabled444 && !port->closed) {
            Iocp444Stats *a=&port->stat444;
            a->consumerTid=waiter392&0xffffUL;
            if(wr==WAIT_TIMEOUT) {
                ++a->timeouts;
                if(port->head) ++a->timeoutQueued; // FIFO nonempty after return; not proof of missed wake
                ULONG waited=lockStamp444-waitStart444;
                if(waited>a->waitTimeoutMax) a->waitTimeoutMax=waited;
            } else ++a->waitErrors;
        }
        BOOL closed = port->closed;
        BOOL destroy = (--port->users == 0 && closed);
        unlock();
        if(destroy) free(port);
        SetLastError(closed ? ERROR_ABANDONED_WAIT_0 :
                     (wr == WAIT_TIMEOUT ? WAIT_TIMEOUT : ERROR_INVALID_HANDLE));
        return FALSE;
    }
    pkt = port->head;
    if(pkt) {
        port->head = pkt->next;
        if(!port->head)
            port->tail = NULL;
    }
    dequeue444(port,pkt,lockStamp444-waitStart444);
    --port->users;
    unlock();
    if(!pkt) {                                          //semaphore signalled without a packet: treat as timeout
        SetLastError(WAIT_TIMEOUT);
        return FALSE;
    }
    if(lpNumberOfBytesTransferred) *lpNumberOfBytesTransferred = pkt->bytes;
    if(lpCompletionKey)            *lpCompletionKey            = pkt->key;
    if(lpOverlapped)               *lpOverlapped               = pkt->ov;
    wr = pkt->status;
    free(pkt);
    if(wr != 0) {
        SetLastError(wr);                               //failed I/O: packet delivered with FALSE
        return FALSE;
    }
    return TRUE;
}

BOOL WIN32API GetQueuedCompletionStatus(HANDLE port, LPDWORD bytes,
                                        LPDWORD key, LPOVERLAPPED *ov, DWORD timeout)
{
    unsigned long long start = OdinUI331Begin();
    BOOL ret = GetQueuedCompletionStatus334Inner(port, bytes, key, ov, timeout);
    DWORD error = GetLastError();
    if(start) OdinUI331End(start, ret ? 24 : (error == WAIT_TIMEOUT ? 25 : 26), timeout);
    SetLastError(error);
    return ret;
}

/*
 * Called by the file device when an overlapped request on hFile has completed.
 * Returns TRUE when a packet was queued (the handle is associated with a port).
 */
BOOL WIN32API OdinIocpComplete(HANDLE hFile, LPOVERLAPPED ov, DWORD bytes, DWORD status)
{
    IocpAssoc *a;
    IocpPort *port = NULL;
    IocpPacket *pkt;
    pkt = makePacket(bytes, 0, ov, status);
    if(!pkt) return FALSE;
    BOOL ok = FALSE;
    DWORD error = GetLastError();
    lock(6);
    for(a = assocs; a; a = a->next) {
        if(a->hFile == hFile) {
            port = a->port;
            pkt->key = a->key;
            ok = publishPacket385(port, pkt, TRUE);
            error = GetLastError();
            break;
        }
    }
    unlock();
    if(!ok) free(pkt);
    SetLastError(error);
    return ok;
}

/* The file handle is closed: forget its port association. */
VOID WIN32API OdinIocpRemove(HANDLE hFile)
{
    IocpAssoc **pp, *a;

    lock(7);
    for(pp = &assocs; (a = *pp) != NULL; pp = &a->next) {
        if(a->hFile == hFile) {
            *pp = a->next;
            break;
        }
    }
    unlock();
    if(a) free(a);
}

/* Called after the native handle has closed, before the handle table slot
 * can be reused. Remove the port and its associations; active getters own
 * a reference until they return. No native handle operations in this hook. */
VOID WIN32API OdinIocpPortClosed385(HANDLE h)
{
    IocpPort **pp, *p;
    IocpAssoc **aa, *a, *removed = NULL;
    IocpPacket *pkt, *next;
    BOOL destroy;
    lock(8);
    for(pp = &ports; (p = *pp) != NULL; pp = &p->next)
        if(p->hSem == h) break;
    if(!p) { unlock(); return; }
    *pp = p->next;
    p->closed = TRUE;
    for(aa = &assocs; (a = *aa) != NULL;) {
        if(a->port == p) {
            *aa = a->next;
            a->next = removed;
            removed = a;
        } else aa = &a->next;
    }
    pkt = p->head;
    p->head = p->tail = NULL;
    destroy = (p->users == 0);
    unlock();
    while(pkt) { next = pkt->next; free(pkt); pkt = next; }
    while(removed) { a = removed->next; free(removed); removed = a; }
    if(destroy) free(p);
}

} // extern "C"
