/*
 * Odin: first header of every source file here, for the port of Wine 3.0
 * dlls/avifil32. Like msi, the module uses plain COM vtable names (not the
 * old fn-prefixed ones), therefore __WINE__ is undefined.
 *
 * License: GNU Lesser General Public License 2.1 or later, see COPYING.LIB.
 */
#ifndef __ODIN_AVI_H
#define __ODIN_AVI_H

#undef  COBJMACROS
#define COBJMACROS
#include <string.h>
#include <stdlib.h>
#undef  __WINE__

#ifndef DECLSPEC_HIDDEN
#define DECLSPEC_HIDDEN
#endif

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "debugtools.h"

#undef  WINE_DEFAULT_DEBUG_CHANNEL
#define WINE_DEFAULT_DEBUG_CHANNEL(ch)
#undef  debugstr_w
#undef  debugstr_a
#undef  debugstr_guid
#define debugstr_w(s)      ""
#define debugstr_a(s)      ""
#define debugstr_guid(g)   ""
/* nothing in the release build, and the format strings are for Wine's functions */
#undef  TRACE
#undef  WARN
#undef  ERR
#undef  FIXME
#define TRACE(...)  do { } while(0)
#define WARN(...)   do { } while(0)
#define ERR(...)    do { } while(0)
#define FIXME(...)  do { } while(0)

/* C versions of the interface macros used by Wine's vfw.h (after the COM headers of Odin) */
#include "objbase.h"
#undef  DECLARE_INTERFACE
#undef  DECLARE_INTERFACE_
#undef  STDMETHOD
#undef  STDMETHOD_
#undef  PURE
#undef  THIS
#undef  THIS_
#undef  BEGIN_INTERFACE
#undef  END_INTERFACE
#define STDMETHOD(method)          HRESULT (WINAPI *method)
#define STDMETHOD_(type, method)   type (WINAPI *method)
#define PURE
#define THIS_                      INTERFACE *This,
#define THIS                       INTERFACE *This
#define DECLARE_INTERFACE(iface) \
    typedef struct iface { const struct iface##Vtbl *lpVtbl; } iface; \
    typedef const struct iface##Vtbl iface##Vtbl; \
    const struct iface##Vtbl
#define DECLARE_INTERFACE_(iface, base)  DECLARE_INTERFACE(iface)

/* used by the constants in Wine's vfw.h */
#ifndef __MSABI_LONG
#define __MSABI_LONG(x)            x ## L
#endif

/* missing in Odin's mmreg.h */
#include "mmsystem.h"
#include "mmreg.h"
#ifndef WAVE_FORMAT_G723_ADPCM
#define WAVE_FORMAT_G723_ADPCM     0x0014
#endif
#ifndef WAVE_FORMAT_G721_ADPCM
#define WAVE_FORMAT_G721_ADPCM     0x0040
#endif
#pragma pack(1)
typedef struct { WAVEFORMATEX wfx; WORD nAuxBlockSize; } G721_ADPCMWAVEFORMAT, *LPG721_ADPCMWAVEFORMAT;
typedef struct { WAVEFORMATEX wfx; WORD cbExtraSize, nAuxBlockSize; } G723_ADPCMWAVEFORMAT, *LPG723_ADPCMWAVEFORMAT;
#pragma pack()

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) \
    ((type *)((char *)(address) - (char *)(&((type *)0)->field)))
#endif

/* factory.c: create one of our own classes without the registry, any other one with it */
HRESULT AVIFILE_CreateHandler(const CLSID *clsid, const IID *riid, void **ppv);

#endif
