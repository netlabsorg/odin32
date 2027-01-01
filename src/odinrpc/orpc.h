#ifndef ORPC_H
#define ORPC_H
/* functions that Odin's ole32 calls */
HRESULT WINAPI OrpcMarshalInterface(IStream *stm, REFIID riid, IUnknown *unk, DWORD destctx, void *pv, DWORD mshlflags);
HRESULT WINAPI OrpcUnmarshalInterface(IStream *stm, REFIID riid, void **ppv);
HRESULT WINAPI OrpcReleaseMarshalData(IStream *stm);
HRESULT WINAPI OrpcGetMarshalSizeMax(ULONG *size, REFIID riid, IUnknown *unk, DWORD destctx, void *pv, DWORD mshlflags);
HRESULT WINAPI OrpcRegisterClass(REFCLSID clsid, IUnknown *obj, DWORD regcls, DWORD *cookie);
HRESULT WINAPI OrpcRevokeClass(DWORD cookie);
HRESULT WINAPI OrpcGetClassObject(REFCLSID clsid, REFIID riid, void **ppv, DWORD wait);
HRESULT WINAPI OrpcGetServer(REFCLSID clsid, REFIID riid, void **ppv);        /* starts the program if need be */
HRESULT WINAPI OrpcCreateInstance(REFCLSID clsid, REFIID riid, void **ppv);
HRESULT WINAPI OrpcDisconnectObject(IUnknown *obj);
typedef struct { DWORD size; BOOL (WINAPI *isMTA)(void); } ORPC_HOST;
void WINAPI OrpcSetHost(const ORPC_HOST *host);
#endif
