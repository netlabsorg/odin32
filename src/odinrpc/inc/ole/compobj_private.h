/* what Wine's defaulthandler.c, datacache.c, oleobj.c and parts of ole2.c want from ole32 */
#ifndef ORPC_COMPOBJ_PRIVATE_H
#define ORPC_COMPOBJ_PRIVATE_H
#include <ole2.h>
#include <assert.h>
HRESULT COM_OpenKeyForCLSID(REFCLSID clsid, LPCWSTR keyname, REGSAM access, HKEY *subkey);
HRESULT DataAdviseHolder_OnConnect(IDataAdviseHolder *iface, IDataObject *pDelegate);
void DataAdviseHolder_OnDisconnect(IDataAdviseHolder *iface);
HRESULT STORAGE_CreateOleStream(IStorage *storage, DWORD flags);
#define CHARS_IN_GUID 39
HRESULT EnumSTATDATA_Construct(IUnknown *holder, ULONG index, DWORD array_len, STATDATA *data, BOOL copy, IEnumSTATDATA **ppenum);
HRESULT copy_formatetc(FORMATETC *dst, const FORMATETC *src);
int atolW(const WCHAR *s);
int strncmpW(const WCHAR *a, const WCHAR *b, int n);
WCHAR *strchrW(const WCHAR *s, WCHAR c);
LONG open_classes_key(HKEY k, const WCHAR *name, REGSAM a, HKEY *out);
BOOL actctx_get_miscstatus(const CLSID *c, DWORD aspect, DWORD *st);
LONG OLEUTL_ReadRegistryDWORDValue(HKEY key, DWORD *out);
#endif
