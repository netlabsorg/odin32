/*
 * Odin: the GUIDs used by avifil32 (IID_IUnknown, IID_IClassFactory and
 * IID_IPersistFile come from objbase.h with INITGUID).
 */
#include <string.h>
#define INITGUID
#include "odinavi.h"
#include "ole2.h"
#include "vfw.h"
#include "avifile_private.h"

/* editstream.c */
DEFINE_AVIGUID(IID_IEditStreamInternal, 0x0002000A,0,0);
