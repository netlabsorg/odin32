/* $Id: os2mewrap.h,v 1.1 1999-12-29 10:42:23 sandervl Exp $ */
/*
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#ifndef __OS2MEWRAP_H__
#define __OS2MEWRAP_H__

/* The OS/2 Toolkit 4.5 ssm.h uses PACB before it is declared on
 * some toolkit/header combinations.  A forward declaration is
 * sufficient for the pointer-only declarations in ssm.h.
 */
typedef struct _ACB *PACB;

#include <os2me.h>

// VAC: inline is a C++ keyword, must be translated to _Inline in C code
#if (defined(__IBMCPP__) || defined(__IBMC__))
#ifndef __cplusplus
#define inline  _Inline
#endif
#endif

#ifdef INCL_MCIOS2

inline ULONG _mciSendCommand(USHORT a, USHORT b, ULONG c, PVOID d, USHORT e)
{
 ULONG yyrc;
 USHORT sel = RestoreOS2FS();

    yyrc = mciSendCommand(a, b, c, d, e);
    SetFS(sel);

    return yyrc;
} 

#undef  mciSendCommand
#define mciSendCommand _mciSendCommand
      
inline ULONG _mciSendString(PSZ a, PSZ b, USHORT c, HWND d, USHORT e)
{
 ULONG yyrc;
 USHORT sel = RestoreOS2FS();

    yyrc = mciSendString(a, b, c, d, e);
    SetFS(sel);

    return yyrc;
} 

#undef  mciSendString
#define mciSendString _mciSendString
      
inline ULONG _mciGetErrorString(ULONG a, PSZ b, USHORT c)
{
 ULONG yyrc;
 USHORT sel = RestoreOS2FS();

    yyrc = mciGetErrorString(a, b, c);
    SetFS(sel);

    return yyrc;
} 

#undef  mciGetErrorString
#define mciGetErrorString _mciGetErrorString

/*      
      ULONG APIENTRY mciMakeGroup     (PUSHORT pusDeviceGroupID,
                                       USHORT  usDeviceCount,
                                       PUSHORT pausDeviceList,
                                       ULONG   ulFlags,
                                       ULONG   ulMMTime);
      
      
      ULONG APIENTRY mciDeleteGroup   (USHORT   usGroupID);
      
      
      
      BOOL APIENTRY mciSetSysValue (USHORT iSysValue,
                                    PVOID pValue);
      
      BOOL  APIENTRY mciQuerySysValue (USHORT iSysValue,
                                       PVOID pValue);
      
      ULONG  APIENTRY mciGetDeviceID  (PSZ  pszName);

ULONG APIENTRY mdmDriverNotify (USHORT  usDeviceID,
                                HWND    hwnd,
                                USHORT  usMsgType,
                                USHORT  usUserParm,
                                ULONG   ulMsgParm);

*/
#endif // INCL_MCIOS2

#endif //__OS2MEWRAP_H__
