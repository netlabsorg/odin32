/*
 * Temporary place for ole2 stubs.
 *
 * Copyright (C) 1999 Corel Corporation
 * Move these functions to dlls/ole32/ole2impl.c when you implement them.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

VOID WINAPI OdinTraceExt(const char *tag, DWORD a, DWORD b);

/******************************************************************************
 *               OleCreateLinkToFile        [OLE32.@]
 */
HRESULT WINAPI  OleCreateLinkToFile(LPCOLESTR lpszFileName, REFIID riid,
	  		DWORD renderopt, LPFORMATETC lpFormatEtc,
			LPOLECLIENTSITE pClientSite, LPSTORAGE pStg, LPVOID* ppvObj)
{
    FIXME("(%p,%p,%li,%p,%p,%p,%p), stub!\n",lpszFileName, riid, renderopt, lpFormatEtc, pClientSite, pStg, ppvObj);
    return E_NOTIMPL;
}


/******************************************************************************
 *              OleDuplicateData        [OLE32.@]
 */
HRESULT WINAPI OleDuplicateData(HANDLE hSrc, CLIPFORMAT cfFormat,
	                          UINT uiFlags)
{
    FIXME("(%x,%x,%x), stub!\n", hSrc, cfFormat, uiFlags);
    return E_NOTIMPL;
}


/***********************************************************************
 *               WriteFmtUserTypeStg (OLE32.160)
 */
HRESULT WINAPI WriteFmtUserTypeStg(
	  LPSTORAGE pstg, CLIPFORMAT cf, LPOLESTR lpszUserType)
{
    /* 726: write the "\1CompObj" stream (MS-OLEDS 2.3.8). Word calls this at
     * the end of every save; the old stub (E_NOTIMPL) made it say "The disk is
     * full or too many files are open" and Normal.dot was never written. */
    static const WCHAR szCompObj[] = {1,'C','o','m','p','O','b','j',0};
    DWORD     head[3];
    DWORD     tail[4];
    DWORD     len;
    CLSID     clsid;
    IStream  *pstm = NULL;
    LPSTR     ansi = NULL;
    CHAR      fmtname[256];
    HRESULT   hr;

    TRACE("(%p,%x,%s)\n",pstg,cf,debugstr_w(lpszUserType));

    if (!pstg)
        return E_INVALIDARG;

    memset(&clsid, 0, sizeof(clsid));
    ReadClassStg(pstg, &clsid);

    hr = IStorage_CreateStream(pstg, szCompObj,
                               STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &pstm);
    if (FAILED(hr)) {
        OdinTraceExt("STG726-compobj-create", (DWORD)hr, cf);
        return hr;
    }

    head[0] = 0xFFFE0001;
    head[1] = 0x00000A03;
    head[2] = 0xFFFFFFFF;
    hr = IStream_Write(pstm, head, sizeof(head), NULL);
    if (SUCCEEDED(hr))
        hr = IStream_Write(pstm, &clsid, sizeof(clsid), NULL);

    /* user type, length includes the terminating zero */
    len = lpszUserType ? WideCharToMultiByte(CP_ACP, 0, lpszUserType, -1, NULL, 0, NULL, NULL) : 0;
    if (len) {
        ansi = HeapAlloc(GetProcessHeap(), 0, len);
        if (ansi) WideCharToMultiByte(CP_ACP, 0, lpszUserType, -1, ansi, len, NULL, NULL);
        else      len = 0;
    }
    if (SUCCEEDED(hr))
        hr = IStream_Write(pstm, &len, sizeof(len), NULL);
    if (SUCCEEDED(hr) && len)
        hr = IStream_Write(pstm, ansi, len, NULL);
    if (ansi)
        HeapFree(GetProcessHeap(), 0, ansi);

    /* clipboard format: name of a registered one, number of a predefined one */
    fmtname[0] = 0;
    if (cf >= 0xC000 && GetClipboardFormatNameA(cf, fmtname, sizeof(fmtname)) > 0) {
        len = strlen(fmtname) + 1;
        if (SUCCEEDED(hr))
            hr = IStream_Write(pstm, &len, sizeof(len), NULL);
        if (SUCCEEDED(hr))
            hr = IStream_Write(pstm, fmtname, len, NULL);
    }
    else {
        DWORD mark[2];

        mark[0] = (cf && cf < 0xC000) ? 0xFFFFFFFF : 0;
        mark[1] = cf;
        if (SUCCEEDED(hr))
            hr = IStream_Write(pstm, mark, mark[0] ? 8 : 4, NULL);
    }

    /* no reserved string (prog id), then the empty unicode part */
    len = 0;
    if (SUCCEEDED(hr))
        hr = IStream_Write(pstm, &len, sizeof(len), NULL);
    tail[0] = 0x71B239F4;
    tail[1] = tail[2] = tail[3] = 0;
    if (SUCCEEDED(hr))
        hr = IStream_Write(pstm, tail, sizeof(tail), NULL);

    IStream_Release(pstm);
    OdinTraceExt("STG726-compobj", (DWORD)hr, cf);
    return FAILED(hr) ? hr : S_OK;
}


/******************************************************************************
 *              SetConvertStg        [OLE32.@]
 */
HRESULT WINAPI SetConvertStg(LPSTORAGE pStg, BOOL fConvert)
{
  FIXME("(%p,%x), stub!\n", pStg, fConvert);
  return E_NOTIMPL;
}

/******************************************************************************
 *              OleCreateLink        [OLE32.@]
 */
HRESULT WINAPI OleCreateLink(LPMONIKER pmkLinkSrc, REFIID riid, DWORD renderopt, LPFORMATETC lpFormatEtc,
                LPOLECLIENTSITE pClientSite, LPSTORAGE pStg, LPVOID* ppvObj)
{
  FIXME("(not shown), stub!\n");
  return E_NOTIMPL;
}

/******************************************************************************
 *              OleCreateFromFile        [OLE32.@]
 */
HRESULT WINAPI OleCreateFromFile(REFCLSID rclsid, LPCOLESTR lpszFileName, REFIID riid,
            DWORD renderopt, LPFORMATETC lpFormatEtc, LPOLECLIENTSITE pClientSite, LPSTORAGE pStg, LPVOID* ppvObj)
{
  FIXME("(not shown), stub!\n");
  return E_NOTIMPL;
}


/******************************************************************************
 *              OleGetIconOfClass        [OLE32.@]
 */
HGLOBAL WINAPI OleGetIconOfClass(REFCLSID rclsid, LPOLESTR lpszLabel, BOOL fUseTypeAsLabel)
{
  FIXME("(%p,%p,%x), stub!\n", rclsid, lpszLabel, fUseTypeAsLabel);
  return (HGLOBAL)NULL;
}

/******************************************************************************
 *              ReadFmtUserTypeStg        [OLE32.136]
 */
HRESULT WINAPI ReadFmtUserTypeStg (LPSTORAGE pstg, CLIPFORMAT* pcf, LPOLESTR* lplpszUserType)
{
  FIXME("(%p,%p,%p), stub!\n", pstg, pcf, lplpszUserType);
  return E_NOTIMPL;
}

/******************************************************************************
 *              OleCreateStaticFromData        [OLE32.@]
 */
HRESULT     WINAPI OleCreateStaticFromData(LPDATAOBJECT pSrcDataObj, REFIID iid,
                DWORD renderopt, LPFORMATETC pFormatEtc, LPOLECLIENTSITE pClientSite,
                LPSTORAGE pStg, LPVOID* ppvObj)
{
  FIXME("(not shown), stub!\n");
  return E_NOTIMPL;
}

/******************************************************************************
 *              OleCreateLinkFromData        [OLE32.@]
 */

HRESULT WINAPI  OleCreateLinkFromData(LPDATAOBJECT pSrcDataObj, REFIID riid,
                DWORD renderopt, LPFORMATETC pFormatEtc,
                LPOLECLIENTSITE pClientSite, LPSTORAGE pStg,
                LPVOID* ppvObj)
{
  FIXME("(not shown), stub!\n");
  return E_NOTIMPL;
}

/******************************************************************************
 *              OleIsRunning        [OLE32.@]
 */
BOOL WINAPI OleIsRunning(LPOLEOBJECT pObject)
{
  FIXME("(%p), stub!\n", pObject);
  return TRUE;
}

/***********************************************************************
 *           OleRegEnumVerbs    [OLE32.@]
 */
HRESULT WINAPI OleRegEnumVerbs (REFCLSID clsid, LPENUMOLEVERB* ppenum)
{
    FIXME("(%p,%p), stub!\n", clsid, ppenum);
    return OLEOBJ_E_NOVERBS;
}

/***********************************************************************
 *           OleRegEnumFormatEtc    [OLE32.@]
 */
HRESULT     WINAPI OleRegEnumFormatEtc (
  REFCLSID clsid,
  DWORD    dwDirection,
  LPENUMFORMATETC* ppenumFormatetc)
{
    FIXME("(%p, %ld, %p), stub!\n", clsid, dwDirection, ppenumFormatetc);

    return E_NOTIMPL;
}

/***********************************************************************
 *           CoIsOle1Class                              [OLE32.@]
 */
BOOL WINAPI CoIsOle1Class(REFCLSID clsid)
{
  FIXME("%s\n", debugstr_guid(clsid));
  return FALSE;
}

/******************************************************************************
 * CoWaitForMultipleHandles (patch 347, imported by LibreOffice sal3.dll)
 * Waits like Windows does in a single-threaded apartment: sent and posted
 * messages are dispatched while waiting.
 */
DWORD WINAPI MsgWaitForMultipleObjectsEx(DWORD, CONST HANDLE*, DWORD, DWORD, DWORD);

HRESULT WINAPI CoWaitForMultipleHandles(DWORD dwFlags, DWORD dwTimeout, ULONG cHandles,
                                        LPHANDLE pHandles, LPDWORD lpdwindex)
{
    DWORD start = GetTickCount(), elapsed, wait, res;
    DWORD mwflags = ((dwFlags & 1) ? 0x0001 : 0) | ((dwFlags & 2) ? 0x0002 : 0); /* MWMO_WAITALL, MWMO_ALERTABLE */
    MSG   msg;

    if (!lpdwindex) return E_INVALIDARG;
    *lpdwindex = 0;
    if (!pHandles || !cHandles) return E_INVALIDARG;
    for (;;)
    {
        if (dwTimeout == INFINITE) wait = INFINITE;
        else {
            elapsed = GetTickCount() - start;
            wait = (elapsed >= dwTimeout) ? 0 : dwTimeout - elapsed;
        }
        res = MsgWaitForMultipleObjectsEx(cHandles, pHandles, wait, QS_ALLINPUT, mwflags);
        if (res == WAIT_OBJECT_0 + cHandles)
        {
            while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            continue;
        }
        if (res < WAIT_OBJECT_0 + cHandles) {
            *lpdwindex = res - WAIT_OBJECT_0;
            return S_OK;
        }
        if (res >= WAIT_ABANDONED_0 && res < WAIT_ABANDONED_0 + cHandles) {
            *lpdwindex = res - WAIT_ABANDONED_0;
            return S_OK;
        }
        if (res == WAIT_IO_COMPLETION) {
            *lpdwindex = WAIT_IO_COMPLETION;
            return S_OK;
        }
        if (res == WAIT_TIMEOUT) return RPC_S_CALLPENDING;
        return HRESULT_FROM_WIN32(GetLastError());
    }
}
