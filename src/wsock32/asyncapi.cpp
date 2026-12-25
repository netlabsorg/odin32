/* $Id: asyncapi.cpp,v 1.21 2004-01-30 22:02:11 bird Exp $ */

/*
 *
 * Win32 SOCK32 for OS/2 (Async apis)
 *
 * Copyright (C) 2000 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * Parts based on Wine code: (dlls\winsock\async.c)
 * (C) 1993,1994,1996,1997 John Brezak, Erik Bos, Alex Korobka.
 * (C) 1999 Marcus Meissner
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#define INCL_BASE
#include <os2wrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <odin.h>
#include <odinwrap.h>
#include <os2sel.h>
#include <misc.h>
#include <win32api.h>
#include "wsock32.h"
#include "asyncthread.h"
#include "wsastruct.h"

#define DBG_LOCALLOG	DBG_async
#include "dbglocal.h"

//kso: dirty fix to make this compile! not permanent!
BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER *p);
#define LowPart u.LowPart


ODINDEBUGCHANNEL(WSOCK32-ASYNC)

//******************************************************************************
//NOTE: Must execute RemoveFromQueue before returning
//******************************************************************************
void ASYNCCNV WSAsyncThreadProc(void *pparm)
{
 PASYNCTHREADPARM pThreadParm = (PASYNCTHREADPARM)pparm;
 LPARAM           lParam;
 int              size = 0;
 int              fail = NO_ERROR;

   if(!pThreadParm->fCancelled)
   {
	switch(pThreadParm->request)
	{
	case ASYNC_GETHOSTBYNAME:
	case ASYNC_GETHOSTBYADDR:
	{
	  struct hostent  *ret;

		if(pThreadParm->request == ASYNC_GETHOSTBYNAME) {
	      		ret = gethostbyname(pThreadParm->u.gethostbyname.name);

   			free(pThreadParm->u.gethostbyname.name);
			pThreadParm->u.gethostbyname.name = 0;
		}
		else {
			ret = gethostbyaddr(pThreadParm->u.gethostbyaddr.addr,
                                            pThreadParm->u.gethostbyaddr.len,
                                            pThreadParm->u.gethostbyaddr.type);

   			free(pThreadParm->u.gethostbyaddr.addr);
			pThreadParm->u.gethostbyaddr.addr = 0;
		}
	      	if (ret != NULL) {
			size = WS_copy_he((struct ws_hostent *)pThreadParm->buf,
	                                  pThreadParm->buf,
	                                  pThreadParm->buflen,
	                                  ret);
			if(size < 0) {
	            		fail = WSAENOBUFS;
				size = -size;
	         	}
	      	}
	      	else  	fail = wsaHerrno();
		break;
	}

	case ASYNC_GETPROTOBYNAME:
	case ASYNC_GETPROTOBYNUMBER:
	{
	  struct protoent *ret;

		if(pThreadParm->request == ASYNC_GETPROTOBYNAME) {
	      		ret = getprotobyname(pThreadParm->u.getprotobyname.name);

			free(pThreadParm->u.getprotobyname.name);
			pThreadParm->u.getprotobyname.name = 0;
		}
      		else	ret = getprotobynumber(pThreadParm->u.getprotobynumber.number);

	      	if (ret != NULL) {
			size = WS_copy_pe((struct ws_protoent *)pThreadParm->buf,
	                                  pThreadParm->buf,
	                                  pThreadParm->buflen,
	                                  ret);
			if(size < 0) {
	            		fail = WSAENOBUFS;
				size = -size;
	         	}
	      	}
	      	else  	fail = WSANO_DATA;

		break;
	}

	case ASYNC_GETSERVBYNAME:
	case ASYNC_GETSERVBYPORT:
	{
	  struct servent  *ret;

		if(pThreadParm->request == ASYNC_GETSERVBYNAME) {
	      		ret = getservbyname(pThreadParm->u.getservbyname.name, pThreadParm->u.getservbyname.proto);

   			free(pThreadParm->u.getservbyname.name);
			pThreadParm->u.getservbyname.name = 0;

	   		if(pThreadParm->u.getservbyname.proto) {
				free(pThreadParm->u.getservbyname.proto);
				pThreadParm->u.getservbyname.proto = 0;
   			}

		}
		else {
			ret = getservbyport(pThreadParm->u.getservbyport.port, pThreadParm->u.getservbyport.proto);
	   		if(pThreadParm->u.getservbyport.proto) {
				free(pThreadParm->u.getservbyport.proto);
				pThreadParm->u.getservbyport.proto = 0;
   			}
		}

	      	if (ret != NULL) {
			size = WS_copy_se((struct ws_servent *)pThreadParm->buf,
	                                  pThreadParm->buf,
	                                  pThreadParm->buflen,
        	                          ret);
			if(size < 0) {
	            		fail = WSAENOBUFS;
				size = -size;
	         	}
	      	}
	      	else  	fail = WSANO_DATA;
		break;
	}
	}
   }
   lParam = (fail << 16) | size;

   if(!pThreadParm->fCancelled) {
   	dprintf(("WSAsyncThreadProc %x %x %x %x", pThreadParm->notifyHandle, pThreadParm->notifyData, pThreadParm->hAsyncTaskHandle, lParam));
  	PostMessageA((HWND)pThreadParm->notifyHandle, (DWORD)pThreadParm->notifyData,
                     (WPARAM)pThreadParm->hAsyncTaskHandle, lParam);
   }
   pThreadParm->fActive = FALSE;
   RemoveFromQueue(pThreadParm);
}
//******************************************************************************
//******************************************************************************
LHANDLE WSAAsyncRequest(AsyncRequestType requesttype, HWND hwnd, int msg, char *buf,
                        int buflen, PVOID param1, PVOID param2, PVOID param3,
                        PVOID param4)
{
  PASYNCTHREADPARM pThreadParm;
  LHANDLE          hAsyncRequest = 0;
  LPSTR            tempname  = 0;
  LPSTR            tempproto = 0;
  LPSTR            tempaddr  = 0;

   if(!fWSAInitialized)
   {
      	WSASetLastError(WSANOTINITIALISED);
   }
   else
   if(WSAIsBlocking())
   {
        WSASetLastError(WSAEINPROGRESS);      	// blocking call in progress
   }
   else
   if(!IsWindow(hwnd))
   {
        WSASetLastError(WSAEINVAL);           	// invalid parameter
   }
   else
   if(buf == NULL || buflen == 0) {
        WSASetLastError(WSAENOBUFS);         	// invalid parameter
   }
   else
   {
	pThreadParm = (PASYNCTHREADPARM)malloc(sizeof(ASYNCTHREADPARM));
	if(pThreadParm == NULL) {
		dprintf(("WSAAsyncRequest: malloc failure!"));
		DebugInt3();
		WSASetLastError(WSAEFAULT);
		return 0;
	}
	memset(pThreadParm, 0, sizeof(*pThreadParm));
	pThreadParm->request      = requesttype;
        pThreadParm->notifyHandle = (int)hwnd;
        pThreadParm->notifyData   = (int)msg;
        pThreadParm->buf          = buf;
        pThreadParm->buflen       = buflen;

	switch(requesttype) {
	case ASYNC_GETHOSTBYNAME:
		tempname = (LPSTR)malloc(strlen((char *)param1)+1);
        	if(tempname == NULL)
		{
			dprintf(("WSAAsyncGetHostByName: malloc failure!"));
			DebugInt3();
			WSASetLastError(WSAEFAULT);
			return 0;
		}
		pThreadParm->u.gethostbyname.name   = tempname;
		strcpy(pThreadParm->u.gethostbyname.name, (char *)param1);
		break;

	case ASYNC_GETHOSTBYADDR:
		tempaddr = (LPSTR)malloc(strlen((char *)param1)+1);
	        if(tempaddr == NULL)
		{
			dprintf(("WSAAsyncGetHostByAddr: malloc failure!"));
			DebugInt3();
			WSASetLastError(WSAEFAULT);
			return 0;
		}

        	pThreadParm->u.gethostbyaddr.len  = (int)param2;
	        pThreadParm->u.gethostbyaddr.type = (int)param3;
		pThreadParm->u.gethostbyaddr.addr = tempaddr;
		strcpy(pThreadParm->u.gethostbyaddr.addr, (char *)param1);
		break;

	case ASYNC_GETPROTOBYNAME:
		tempname = (LPSTR)malloc(strlen((char *)param1)+1);
	        if(tempname == NULL)
		{
			dprintf(("WSAAsyncGetProtoByName: malloc failure!"));
			DebugInt3();
			WSASetLastError(WSAEFAULT);
			return 0;
		}
		pThreadParm->u.getprotobyname.name = tempname;
		strcpy(pThreadParm->u.getprotobyname.name, (char *)param1);
		break;

	case ASYNC_GETPROTOBYNUMBER:
		pThreadParm->u.getprotobynumber.number = (int)param1;
		break;

	case ASYNC_GETSERVBYNAME:
		tempname    = (LPSTR)malloc(strlen((char *)param1)+1);
		tempproto   = NULL;
		if(param2) {
			tempproto = (LPSTR)malloc(strlen((char *)param2)+1);
		}
	        if(tempname == NULL || (param2 && !tempproto))
		{
			dprintf(("WSAAsyncGetServByName: malloc failure!"));
			DebugInt3();
			WSASetLastError(WSAEFAULT);
			return 0;
		}
		pThreadParm->u.getservbyname.name   = tempname;
		strcpy(pThreadParm->u.getservbyname.name, (char *)param1);
		pThreadParm->u.getservbyname.proto   = tempproto;
		if(param2)
			strcpy(pThreadParm->u.getservbyname.proto, (char *)param2);
		break;

	case ASYNC_GETSERVBYPORT:
		if(param2) {
			tempproto = (LPSTR)malloc(strlen((char *)param2)+1);
		}
	        if(param2 && !tempproto)
		{
			dprintf(("WSAAsyncGetServByPort: malloc failure!"));
			DebugInt3();
			WSASetLastError(WSAEFAULT);
			return 0;
		}
		pThreadParm->u.getservbyport.port   = (int)param1;
		pThreadParm->u.getservbyport.proto  = tempproto;
		if(param2)
			strcpy(pThreadParm->u.getservbyport.proto, (char *)param2);
		break;
	}
   	hAsyncRequest = (LHANDLE)QueueAsyncJob(WSAsyncThreadProc, pThreadParm);
	if(hAsyncRequest == 0) {
		free(pThreadParm);
		if(tempname)	free(tempname);
		if(tempaddr)	free(tempaddr);
		if(tempproto)	free(tempproto);

		dprintf(("WSAAsyncRequest: QueueAsyncJob failure!"));
		DebugInt3();
		WSASetLastError(WSAEFAULT);
	 	return 0;
	}
	return hAsyncRequest;
   }
   return 0;
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION5(LHANDLE,WSAAsyncGetHostByName,
              HWND,hWnd,
              u_int,wMsg,
              const char *,name,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetHostByName %s", name));

   return WSAAsyncRequest(ASYNC_GETHOSTBYNAME, hWnd, wMsg, buf, buflen,
                          (PVOID)name, 0, 0, 0);
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION7(LHANDLE,WSAAsyncGetHostByAddr,
              HWND,hWnd,
              u_int,wMsg,
              const char *,addr,
              int,len,
              int,type,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetHostByAddr %s", addr));

   return WSAAsyncRequest(ASYNC_GETHOSTBYADDR, hWnd, wMsg, buf, buflen,
                          (PVOID)addr, (PVOID)len, (PVOID)type, 0);
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION5(LHANDLE,WSAAsyncGetProtoByName,
              HWND,hWnd,
              u_int,wMsg,
              const char *,name,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetProtoByName %s", name));

   return WSAAsyncRequest(ASYNC_GETPROTOBYNAME, hWnd, wMsg, buf, buflen,
                          (PVOID)name, 0, 0, 0);
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION5(LHANDLE,WSAAsyncGetProtoByNumber,
              HWND,hWnd,
              u_int,wMsg,
              int,number,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetProtoByNumber %d", number));

   return WSAAsyncRequest(ASYNC_GETPROTOBYNUMBER, hWnd, wMsg, buf, buflen,
                          (PVOID)number, 0, 0, 0);
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION6(LHANDLE,WSAAsyncGetServByName,
              HWND,hWnd,
              u_int,wMsg,
              const char *,name,
              const char *,proto,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetServByName %s", name));

   return WSAAsyncRequest(ASYNC_GETSERVBYNAME, hWnd, wMsg, buf, buflen,
                          (PVOID)name, (PVOID)proto, 0, 0);
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION6(LHANDLE,WSAAsyncGetServByPort,
              HWND,hWnd,
              u_int,wMsg,
              int,port,
              const char *,proto,
              char *,buf,
              int,buflen)
{
   dprintf(("WSAAsyncGetServByPort %d %s", port, proto));

   return WSAAsyncRequest(ASYNC_GETSERVBYPORT, hWnd, wMsg, buf, buflen,
                          (PVOID)port, (PVOID)proto, 0, 0);
}
//******************************************************************************
//******************************************************************************
void AsyncSelectNotifyEvent(PASYNCTHREADPARM pThreadParm, ULONG event, ULONG socket_error)
{
    pThreadParm->u.asyncselect.lEventsPending &= ~event;

    // @@@AH 20011019 this changes the event code. Don' think we can do this
    // for the semaphore notification...
    ULONG eventReply = WSAMAKESELECTREPLY(event, socket_error);

#ifdef DEBUG_LOGGING
    const char *pszEvent = NULL;

    switch(event) {
    case FD_READ:
        pszEvent = "FD_READ";
        break;
    case FD_WRITE:
        pszEvent = "FD_WRITE";
        break;
    case FD_OOB:
        pszEvent = "FD_OOB";
        break;
    case FD_ACCEPT:
        pszEvent = "FD_ACCEPT";
        break;
    case FD_CONNECT:
        pszEvent = "FD_CONNECT";
        break;
    case FD_CLOSE:
        pszEvent = "FD_CLOSE";
        break;
    case FD_QOS:
        pszEvent = "FD_QOS";
        break;
    case FD_GROUP_QOS:
        pszEvent = "FD_GROUP_QOS";
        break;
    case FD_ROUTING_INTERFACE_CHANGE:
        pszEvent = "FD_ROUTING_INTERFACE_CHANGE";
        break;
    case FD_ADDRESS_LIST_CHANGE:
        pszEvent = "FD_ADDRESS_LIST_CHANGE";
        break;
    }
#endif

    if (pThreadParm->u.asyncselect.mode == WSA_SELECT_HWND)
    {
        dprintf(("AsyncSelectNotifyEvent: WINDOW, socket: 0x%x, window handle: 0x%x, window message: 0x%x, event: %s (0x%x)", pThreadParm->u.asyncselect.s, pThreadParm->notifyHandle, pThreadParm->notifyData, pszEvent, eventReply));
        PostMessageA((HWND)pThreadParm->notifyHandle, (DWORD)pThreadParm->notifyData, (WPARAM)pThreadParm->u.asyncselect.s,
                     (LPARAM)eventReply);
    }
    else
    if (pThreadParm->u.asyncselect.mode == WSA_SELECT_HEVENT)
    {
        dprintf(("AsyncSelectNotifyEvent: SEM, socket: 0x%x, HEVENT: 0x%x, event: %s (0x%x)", pThreadParm->u.asyncselect.s, pThreadParm->notifyHandle, pszEvent, event));
        // the error code goes to the slot of the event's bit number (FD_READ_BIT = 0,
        // FD_CONNECT_BIT = 4, ...). It was written one slot too high: a failed connect
        // looked like a successful one (Chromium then failed in the TLS handshake)
        int slot = 0;
        ULONG eventValue = event;
        while (eventValue > 1)
        {
            slot++;
            eventValue = eventValue >> 1;
        }
        if (slot < FD_MAX_EVENTS)
            pThreadParm->u.asyncselect.iErrorCode[slot] = socket_error;
        // set the event bit in the mask (after the error code: the reader takes both)
        __sync_fetch_and_or((volatile LONG *)&pThreadParm->u.asyncselect.lLastEvent, (LONG)event);
        // now post the semaphore so that the client can check the event
        SetEvent(pThreadParm->notifyHandle);
    }
    else
    {
        dprintf(("AsyncSelectNotifyEvent: error, unknown mode"));
    }
}
//******************************************************************************
/*
 * WSAAsyncSelect / WSAEventSelect: ONE thread watches all sockets.
 *
 * Before, every registered socket got its own thread blocked in select() without a
 * timeout (Chromium: 40+ of them after a few pages). Changing a socket's event mask,
 * or every recv/send (which re-enable FD_READ/FD_WRITE), did so_cancel() on the
 * socket to get its thread out of select. so_cancel() also breaks every other
 * blocking call on that socket, e.g. the select of the helper thread that completes
 * an overlapped WSASend: the write failed and the TLS handshake with it
 * ("handshake failed ... net_error -100", "site not reachable"). And threads
 * blocked in the TCP/IP driver kept PE.EXE alive after the program had ended.
 *
 * Now one poller thread selects on all sockets at once. Changes wake it through a
 * byte sent to a loopback UDP socket it also selects on (no so_cancel at all). The
 * per-socket logic is the old one (AsyncSelectProcess).
 */
#define POLL_MAXS   500

static volatile int   pollStarted  = 0;
static int            pollWakeSock = -1;
static struct sockaddr_in pollWakeAddr;
static volatile ULONG pollGen      = 0;
static volatile int   pollInSelect = 0;

static ULONG pollNow(void)
{
    ULONG ms = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
    return ms;
}

void AsyncSelectWake(void)
{
    if(pollWakeSock >= 0) {
        char c = 0;
        sendto(pollWakeSock, &c, 1, 0, (struct sockaddr *)&pollWakeAddr, sizeof(pollWakeAddr));
    }
}

/* The caller is about to close a socket: make sure the poller is not inside a
 * select that still uses it (wait at most 100 ms). */
void AsyncSelectSync(void)
{
    ULONG gen, start;
    if(!pollInSelect) return;
    gen = pollGen;
    AsyncSelectWake();
    start = pollNow();
    while(pollGen == gen && pollInSelect && pollNow() - start < 100)
        DosSleep(0);
}

/* One socket: what the old per-socket thread did after its select returned.
 * rd/wr/ex: ready flags; selerr: error of select for this socket (0 = none).
 * Called with asyncThreadMutex held. */
static void AsyncSelectProcess(PASYNCTHREADPARM pThreadParm, int rd, int wr, int ex, int selerr)
{
    SOCKET s = pThreadParm->u.asyncselect.s;
    int    state, tmp, sockoptlen, sockoptval, ret, bytesread;
    int    lEventsPending = pThreadParm->u.asyncselect.lEventsPending;

    if(selerr) {
        if(selerr < SOCBASEERR) selerr += SOCBASEERR;
        switch(selerr) {
        case SOCEINTR:
            return;
        case SOCECONNRESET:
        case SOCEPIPE:
            if(lEventsPending & FD_CLOSE)
                AsyncSelectNotifyEvent(pThreadParm, FD_CLOSE, WSAECONNRESET);
            pThreadParm->u.asyncselect.lEventsPending &= ~(FD_READ | FD_ACCEPT);
            return;
        case SOCEINVAL:
            if(lEventsPending & FD_CLOSE)
                AsyncSelectNotifyEvent(pThreadParm, FD_CLOSE, selerr);
            pThreadParm->fCancelled = TRUE;
            return;
        default:
            dprintf(("AsyncSelectProcess %x: select error %d -> stop", s, selerr));
            pThreadParm->fCancelled = TRUE;
            return;
        }
    }

    if(wr) {
        state = ioctl(s, FIOBSTATUS, (char *)&tmp, sizeof(tmp));
        //Don't send FD_CONNECT is socket was already connected (accept returns connected socket)
        if(!pThreadParm->fConnected && (lEventsPending & FD_CONNECT)) {
            if(state & SS_ISCONNECTED) {
                AsyncSelectNotifyEvent(pThreadParm, FD_CONNECT, NO_ERROR);
                pThreadParm->fConnected = TRUE;
            }
            else {
                sockoptlen = sizeof(int);
                sockoptval = 0;
                ret = getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&sockoptval, &sockoptlen);
                if(sockoptval == SOCECONNREFUSED || sockoptval == (SOCECONNREFUSED - SOCBASEERR)) {
                    AsyncSelectNotifyEvent(pThreadParm, FD_CONNECT, WSAECONNREFUSED);
                }
                else if(ret != SOCKET_ERROR && sockoptval != 0) {
                    //any other failure (timed out, unreachable, reset)
                    if(sockoptval < SOCBASEERR) sockoptval += SOCBASEERR;
                    AsyncSelectNotifyEvent(pThreadParm, FD_CONNECT, sockoptval);
                }
            }
        }
        else
        if(!(state & SS_CANTSENDMORE) && (lEventsPending & FD_WRITE)) {
            AsyncSelectNotifyEvent(pThreadParm, FD_WRITE, NO_ERROR);
        }
    }
    if(rd) {
        bytesread = 0;
        state = ioctl(s, FIONREAD, (CHAR *) &bytesread, sizeof(bytesread));
        if(state == SOCKET_ERROR) {
            if(lEventsPending & FD_CLOSE) {
                AsyncSelectNotifyEvent(pThreadParm, FD_CLOSE, NO_ERROR);
                //remote connection broken (so can't receive data anymore), but can still send
                pThreadParm->u.asyncselect.lEventsPending &= ~(FD_READ | FD_ACCEPT);
                return;
            }
            pThreadParm->fCancelled = TRUE;
            return;
        }
        if(lEventsPending & FD_ACCEPT) {
            sockoptlen = sizeof(sockoptlen);
            ret = getsockopt(s, SOL_SOCKET, SO_OPTIONS, (char *) &sockoptval, &sockoptlen);
            if(ret == SOCKET_ERROR) {
                pThreadParm->fCancelled = TRUE;
                return;
            }
            if((sockoptval & SO_ACCEPTCONN) == SO_ACCEPTCONN) {
                AsyncSelectNotifyEvent(pThreadParm, FD_ACCEPT, NO_ERROR);
            }
        }
        if((lEventsPending & FD_READ) && bytesread > 0) {
            AsyncSelectNotifyEvent(pThreadParm, FD_READ, NO_ERROR);
        }
        else
        if((lEventsPending & FD_CLOSE) && (state == 0 && bytesread == 0)) {
            state = ioctl(s, FIOBSTATUS, (char *)&tmp, sizeof(tmp));
            //Have to make sure this doesn't generate FD_CLOSE messages when the connection
            //is just fine (recv executed in another thread when select returns)
            if(state & (SS_CANTRCVMORE|SS_CANTSENDMORE|SS_ISDISCONNECTING|SS_ISDISCONNECTED)) {
                AsyncSelectNotifyEvent(pThreadParm, FD_CLOSE, NO_ERROR);
            }
        }
    }
    if(ex) {
        if(lEventsPending & FD_OOB) {
            AsyncSelectNotifyEvent(pThreadParm, FD_OOB, NO_ERROR);
        }
    }
}

/* which sets a socket goes into, from its pending events */
static void AsyncSelectSets(PASYNCTHREADPARM p, int *pr, int *pw, int *pe)
{
    int tmp;
    int pend = p->u.asyncselect.lEventsPending;
    *pr = (pend & (FD_READ | FD_CLOSE | FD_ACCEPT)) != 0;
    *pw = (pend & FD_CONNECT) ||
          ((pend & FD_WRITE) &&
           !(ioctl(p->u.asyncselect.s, FIOBSTATUS, (char *)&tmp, sizeof(tmp)) & SS_CANTSENDMORE));
    *pe = (pend & FD_OOB) != 0;
}

static void ASYNCCNV AsyncSelectPoller(void *unused)
{
    static PASYNCTHREADPARM ents[POLL_MAXS];
    static int    rdi[POLL_MAXS], wri[POLL_MAXS], exi[POLL_MAXS];   /* positions in socks, -1 = not in set */
    static int    socks[POLL_MAXS * 3 + 1];
    static ULONG  pend0[POLL_MAXS];
    static char   wantR[POLL_MAXS], wantW[POLL_MAXS], wantE[POLL_MAXS];

    for(;;) {
        PASYNCTHREADPARM p, *pp;
        int   n = 0, nr = 0, nw = 0, ne = 0, i, pos, ret, wakePos = -1, anyQuiet = 0;
        ULONG now = pollNow(), timeout = 100;   /* safety net if a wake gets lost */

        asyncThreadMutex.enter();
        /* drop finished registrations (closed, mask 0, cancelled) */
        pp = AsyncSelectListHead();
        while(*pp) {
            p = *pp;
            if(p->request == ASYNC_SELECT && p->asyncProc == NULL &&
               (p->fRemoved || p->fCancelled || p->u.asyncselect.lEvents == 0)) {
                *pp = p->next;
                p->fActive = FALSE;
                if(p->u.asyncselect.asyncSem) delete p->u.asyncselect.asyncSem;
                free(p);
                continue;
            }
            pp = &p->next;
        }
        /* the sockets to watch */
        for(p = *AsyncSelectListHead(); p && n < POLL_MAXS; p = p->next) {
            if(p->request != ASYNC_SELECT || p->asyncProc != NULL) continue;
            if(p->u.asyncselect.lEventsPending == 0) continue;
            if((LONG)(p->dwQuietUntil - now) > 0) {      /* ready but nothing to report: rest a bit */
                anyQuiet = 1;
                continue;
            }
            ents[n++] = p;
        }
        pos = 0;
        if(pollWakeSock >= 0) { wakePos = pos; socks[pos++] = pollWakeSock; nr++; }
        for(i = 0; i < n; i++) {
            int r, w, e;
            AsyncSelectSets(ents[i], &r, &w, &e);
            wantR[i] = (char)r; wantW[i] = (char)w; wantE[i] = (char)e;
            pend0[i] = ents[i]->u.asyncselect.lEventsPending;
        }
        /* select wants the read sockets first, then the write ones, then the others */
        for(i = 0; i < n; i++) {
            rdi[i] = wantR[i] ? pos : -1;
            if(wantR[i]) { socks[pos++] = ents[i]->u.asyncselect.s; nr++; }
        }
        for(i = 0; i < n; i++) {
            wri[i] = wantW[i] ? pos : -1;
            if(wantW[i]) { socks[pos++] = ents[i]->u.asyncselect.s; nw++; }
        }
        for(i = 0; i < n; i++) {
            exi[i] = wantE[i] ? pos : -1;
            if(wantE[i]) { socks[pos++] = ents[i]->u.asyncselect.s; ne++; }
        }
        asyncThreadMutex.leave();

        if(anyQuiet || pollWakeSock < 0) timeout = 10;
        if(pos == 0) {                      /* nothing to watch and no wake socket */
            DosSleep(timeout);
            pollGen++;
            continue;
        }
        pollInSelect = 1;
        ret = select(socks, nr, nw, ne, timeout);
        pollInSelect = 0;
        pollGen++;

        if(ret == SOCKET_ERROR) {
            int err = sock_errno();
            if(err && err < SOCBASEERR) err += SOCBASEERR;
            if(err == SOCEINTR) continue;
            /* one of the sockets is bad (closed meanwhile?): look at each on its own */
            asyncThreadMutex.enter();
            for(i = 0; i < n; i++) {
                int one[3], k = 0, r = rdi[i] >= 0, w = wri[i] >= 0, e = exi[i] >= 0, rr;
                if(ents[i]->fRemoved || ents[i]->fCancelled) continue;
                if(r) one[k++] = ents[i]->u.asyncselect.s;
                if(w) one[k++] = ents[i]->u.asyncselect.s;
                if(e) one[k++] = ents[i]->u.asyncselect.s;
                rr = select(one, r, w, e, 0);
                if(rr == SOCKET_ERROR) {
                    int se = sock_errno();
                    AsyncSelectProcess(ents[i], 0, 0, 0, se ? se : SOCEINVAL);
                }
                else if(rr > 0) {
                    k = 0;
                    int rd = r && one[k++] != -1;
                    int wr = w && one[k++] != -1;
                    int ex = e && one[k++] != -1;
                    AsyncSelectProcess(ents[i], rd, wr, ex, 0);
                }
            }
            asyncThreadMutex.leave();
            DosSleep(1);
            continue;
        }

        if(wakePos >= 0 && socks[wakePos] != -1) {
            char buf[64];
            while(recv(pollWakeSock, buf, sizeof(buf), 0) > 0) ;
        }
        if(ret <= 0) continue;

        asyncThreadMutex.enter();
        now = pollNow();
        for(i = 0; i < n; i++) {
            PASYNCTHREADPARM e = ents[i];
            int rd = rdi[i] >= 0 && socks[rdi[i]] != -1;
            int wr = wri[i] >= 0 && socks[wri[i]] != -1;
            int ex = exi[i] >= 0 && socks[exi[i]] != -1;
            if(!(rd || wr || ex)) continue;
            if(e->fRemoved || e->fCancelled) continue;
            AsyncSelectProcess(e, rd, wr, ex, 0);
            /* ready but nothing reported (e.g. readable while FD_READ is not
             * re-enabled yet): leave it out for 10 ms instead of spinning */
            if(e->u.asyncselect.lEventsPending == pend0[i] && e->u.asyncselect.lEventsPending)
                e->dwQuietUntil = now + 10;
        }
        asyncThreadMutex.leave();
    }
}

/* does a byte sent to the wake socket arrive? (no loopback interface: it does not,
 * and every change would wait for the select timeout) */
static int AsyncSelectWakeTest(int s)
{
    char c = 0, buf[16];
    int  one[1], i;
    if(sendto(s, &c, 1, 0, (struct sockaddr *)&pollWakeAddr, sizeof(pollWakeAddr)) != 1)
        return 0;
    for(i = 0; i < 20; i++) {           /* up to 200 ms */
        one[0] = s;
        if(select(one, 1, 0, 0, 10) > 0 && recv(s, buf, sizeof(buf), 0) > 0)
            return 1;
    }
    return 0;
}

/* start the poller once (with its loopback wake socket) */
void AsyncSelectStartPoller(void)
{
    if(__sync_lock_test_and_set(&pollStarted, 1)) return;
    {
        int s = socket(AF_INET, SOCK_DGRAM, 0);
        if(s >= 0) {
            int len = sizeof(pollWakeAddr), nonblock = 1;
            memset(&pollWakeAddr, 0, sizeof(pollWakeAddr));
            pollWakeAddr.sin_family      = AF_INET;
            pollWakeAddr.sin_addr.s_addr = 0x0100007F;      //127.0.0.1 in network order;
            pollWakeAddr.sin_port        = 0;
            if(bind(s, (struct sockaddr *)&pollWakeAddr, sizeof(pollWakeAddr)) == 0 &&
               getsockname(s, (struct sockaddr *)&pollWakeAddr, &len) == 0 &&
               ioctl(s, FIONBIO, (char *)&nonblock, sizeof(nonblock)) == 0 &&
               AsyncSelectWakeTest(s)) {
                pollWakeSock = s;
            }
            else soclose(s);    //no working loopback: the poller looks every 10 ms instead
        }
    }
    {
        USHORT sel = GetFS();
        _beginthread(AsyncSelectPoller, NULL, 65536, NULL);
        SetFS(sel);
    }
}
//******************************************************************************
//******************************************************************************
ODINFUNCTION4(int,WSAAsyncSelect,
              SOCKET,s,
              HWND,hWnd,
              u_int,wMsg,
              long,lEvent)
{
   /* just forward call to worker method */
   return WSAAsyncSelectWorker(s, WSA_SELECT_HWND, (int)hWnd, (int)wMsg, lEvent);
}
//******************************************************************************
//******************************************************************************
int WSAAsyncSelectWorker(SOCKET s, int mode, DWORD notifyHandle, DWORD notifyData, DWORD lEventMask)
{
  PASYNCTHREADPARM pThreadParm;
  int              nonblock = 1;
  int              ret;

#ifdef DEBUG
    // log all event bits that are set
    char tmpbuf[300];
    strcpy(tmpbuf, "");
    if (lEventMask & FD_READ)
        strcat(tmpbuf, " FD_READ");
    if (lEventMask & FD_WRITE)
        strcat(tmpbuf, " FD_WRITE");
    if (lEventMask & FD_OOB)
        strcat(tmpbuf, " FD_OOB");
    if (lEventMask & FD_ACCEPT)
        strcat(tmpbuf, " FD_ACCEPT");
    if (lEventMask & FD_CONNECT)
        strcat(tmpbuf, " FD_CONNECT");
    if (lEventMask & FD_CLOSE)
        strcat(tmpbuf, " FD_CLOSE");
    if (lEventMask & FD_QOS)
        strcat(tmpbuf, " FD_QOS");
    if (lEventMask & FD_GROUP_QOS)
        strcat(tmpbuf, " FD_GROUP_QOS");
    if (lEventMask & FD_ROUTING_INTERFACE_CHANGE)
        strcat(tmpbuf, " FD_ROUTING_INTERFACE_CHANGE");
    if (lEventMask & FD_ADDRESS_LIST_CHANGE)
        strcat(tmpbuf, " FD_ADDRESS_LIST_CHANGE");
    dprintf(("event bits:%s", tmpbuf));
#endif

   if(!fWSAInitialized)
   {
        dprintf(("WSA sockets not initialized"));
      	WSASetLastError(WSANOTINITIALISED);
	return SOCKET_ERROR;
   }
   else
   if(WSAIsBlocking())
   {
        dprintf(("blocking call in progress"));
        WSASetLastError(WSAEINPROGRESS);      	// blocking call in progress
	return SOCKET_ERROR;
   }
   else
   if((mode == WSA_SELECT_HWND) && (HWND)notifyHandle && !IsWindow((HWND)notifyHandle))
   {
        dprintf(("invalid window handle"));
        WSASetLastError(WSAEINVAL);           	// invalid parameter
	return SOCKET_ERROR;
   }

   // Set socket to non-blocking mode
   ret = ioctl(s, FIONBIO, (char *)&nonblock, sizeof(nonblock));
   if(ret == SOCKET_ERROR) {
        dprintf(("setting socket to non blocking mode failed"));
 	WSASetLastError(wsaErrno());
	return SOCKET_ERROR;
   }
   if(FindAndSetAsyncEvent(s, mode, notifyHandle, notifyData, lEventMask) == TRUE)
   {
        dprintf(("already got socket, just changing event mask"));
	//found and changed active async event
	WSASetLastError(NO_ERROR);
	return NO_ERROR;
   }
   if(lEventMask == 0) {
     // it's a call to cancel the non-existing association on this socket,
     // return shortly (existing associations are canceled by the "if" above)
     WSASetLastError(NO_ERROR);
     return NO_ERROR;
   }

   pThreadParm = (PASYNCTHREADPARM)malloc(sizeof(ASYNCTHREADPARM));
   if(pThreadParm == NULL) {
	dprintf(("WSAAsyncSelect: malloc failure!"));
	DebugInt3();
	WSASetLastError(WSAEFAULT);
 	return SOCKET_ERROR;
   }
   memset(pThreadParm, 0, sizeof(*pThreadParm));
   pThreadParm->request                      = ASYNC_SELECT;
   pThreadParm->notifyHandle                 = notifyHandle;
   pThreadParm->notifyData                   = notifyData;
   pThreadParm->u.asyncselect.mode           = mode;
   pThreadParm->u.asyncselect.lEvents        = lEventMask;
   pThreadParm->u.asyncselect.lEventsPending = lEventMask;
   pThreadParm->u.asyncselect.s              = s;
   // reset all event bits
   pThreadParm->u.asyncselect.lLastEvent     = 0;
   // reset all error bits
   memset(pThreadParm->u.asyncselect.iErrorCode, 0, sizeof(pThreadParm->u.asyncselect.iErrorCode));
   pThreadParm->u.asyncselect.asyncSem       = new VSemaphore;
   if(pThreadParm->u.asyncselect.asyncSem == NULL) {
	dprintf(("WSAAsyncSelect: VSemaphore alloc failure!"));
	DebugInt3();
	WSASetLastError(WSAEFAULT);
 	return SOCKET_ERROR;
   }

   int size, state, tmp;
   state = ioctl(s, FIOBSTATUS, (char *)&tmp, sizeof(tmp));
   dprintf(("QueueAsyncJob: state %x", state));

   //Don't send FD_CONNECT is socket was already connected (accept returns connected socket)
   if(state & SS_ISCONNECTED) {
        pThreadParm->fConnected = TRUE;
   }
   else pThreadParm->fConnected = FALSE;

   if(QueueAsyncSelect(pThreadParm) == 0) {
	delete pThreadParm->u.asyncselect.asyncSem;
	free(pThreadParm);
	dprintf(("WSAAsyncSelect: QueueAsyncJob failure!"));
	DebugInt3();
	WSASetLastError(WSAEFAULT);
 	return SOCKET_ERROR;
   }
   WSASetLastError(NO_ERROR);
   return NO_ERROR;
}
//******************************************************************************
//******************************************************************************
int WSAEnumNetworkEventsWorker(SOCKET s, WSAEVENT hEvent, LPWSANETWORKEVENTS lpEvent)
{
   PASYNCTHREADPARM pThreadInfo;

   // Reset the event first, then take the events: an event that arrives in
   // between sets it again. The other way round (take, then reset) lost an
   // event arriving in between for good, and the caller waited forever.
   if (hEvent)
      ResetEvent(hEvent);

   asyncThreadMutex.enter();
   pThreadInfo = FindAsyncEvent(s);
   if (pThreadInfo)
   {
        // return our internal error bit representation
	memcpy(&lpEvent->iErrorCode, &pThreadInfo->u.asyncselect.iErrorCode, sizeof(int) * FD_MAX_EVENTS);
	// return our internal event bit representation
        lpEvent->lNetworkEvents = InterlockedExchange((LPLONG)&pThreadInfo->u.asyncselect.lLastEvent, 0);
   }
   else
   {
      asyncThreadMutex.leave();
      dprintf(("no async registration for socket %x", s));
      // TODO: correct behavior?
      WSASetLastError(WSAEINVAL);
      return SOCKET_ERROR;
   }
   asyncThreadMutex.leave();

   WSASetLastError(NO_ERROR);
   return NO_ERROR;
}
//******************************************************************************
//******************************************************************************
