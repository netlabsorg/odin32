/* $Id: mem.cpp,v 1.1 2001-09-06 22:23:39 phaller Exp $ */

/*
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
/*
 * NETAPI32 stubs
 *
 * Copyright 1998 Patrick Haller
 *
 * Note: functions that return structures/buffers seem to append strings
 * at the end of the buffer. Currently, we just allocate the strings
 * "normally". Therefore a caller that just does a NetApiBufferFree() on the
 * returned buffer will leak all allocated strings.
 *
 */


/****************************************************************************
 * Includes                                                                 *
 ****************************************************************************/

#include <odin.h>
#include <odinwrap.h>
#include <os2win.h>
#include <misc.h>
#include <string.h>
#include <unicode.h>
#include <heapstring.h>
#include <winconst.h>

#include "oslibnet.h"
#include "lanman.h"

ODINDEBUGCHANNEL(WNETAP32-BUFFER)


/****************************************************************************
 * Module Global Variables                                                  *
 ****************************************************************************/


/*****************************************************************************
 * Name      : NET_API_STATUS NetApiBufferAllocate
 * Purpose   :
 * Parameters: DWORD ByteCount
 *             LPVOID *Buffer
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Stub Generated through PE2LX Stubwizard 0.02 from Markus Montkowski
 *
 * Author    : Markus Montkowski [09.07.98 19:46:46]
 *****************************************************************************/

ODINFUNCTION2(NET_API_STATUS, OS2NetApiBufferAllocate,
              DWORD, ByteCount,
              LPVOID *, Buffer)

{
  *Buffer = HEAP_malloc(ByteCount);
  return (NERR_OK);
}


/*****************************************************************************
 * Name      : NET_API_STATUS NetApiBufferFree
 * Purpose   :
 * Parameters: LPVOID Buffer
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Stub Generated through PE2LX Stubwizard 0.02 from Markus Montkowski
 *
 * Author    : Markus Montkowski [09.07.98 19:47:21]
 *****************************************************************************/

ODINFUNCTION1(NET_API_STATUS, OS2NetApiBufferFree,
              LPVOID, Buffer)

{
  HEAP_free(Buffer);
  return (NERR_OK);
}


/*****************************************************************************
 * Name      : NET_API_STATUS NetApiBufferReallocate
 * Purpose   :
 * Parameters: LPVOID OldBuffer
 *             DWORD NewByteCount
 *             LPVOID NewBuffer
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Stub Generated through PE2LX Stubwizard 0.02 from Markus Montkowski
 *
 * Author    : Markus Montkowski [09.07.98 21:25:21]
 *****************************************************************************/

ODINFUNCTION3(NET_API_STATUS, OS2NetApiBufferReallocate,
              LPVOID, OldBuffer,
              DWORD, NewByteCount,
              LPVOID*, NewBuffer)
{
  *NewBuffer = HEAP_realloc(OldBuffer, NewByteCount);
  return (NERR_OK);
}


/*****************************************************************************
 * Name      : NET_API_STATUS NetApiBufferSize
 * Purpose   :
 * Parameters: LPVOID buffer
 *             DWORD ByteCount
 * Variables :
 * Result    :
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Stub Generated through PE2LX Stubwizard 0.02 from Markus Montkowski
 *
 * Author    : Markus Montkowski [09.07.98 21:25:44]
 *****************************************************************************/

ODINFUNCTION2(NET_API_STATUS, OS2NetApiBufferSize,
              LPVOID, buffer,
              LPDWORD, lpByteCount)
{
  *lpByteCount = HEAP_size(buffer);
  return (NERR_OK);
}


/*****************************************************************************
 * NetGetJoinInformation: the machine is never in a domain. Reported as member
 * of the workgroup "WORKGROUP" (Supermium/Chromium delay-loads it and aborts
 * when it is missing). The name is freed with NetApiBufferFree.
 *****************************************************************************/
extern "C" NET_API_STATUS WIN32API OS2NetGetJoinInformation(LPCWSTR lpServer,
                                                          LPWSTR *lpNameBuffer,
                                                          DWORD *BufferType)
{
  static const WCHAR wg[] = { 'W','O','R','K','G','R','O','U','P',0 };

  if(!lpNameBuffer || !BufferType)
      return ERROR_INVALID_PARAMETER;
  *lpNameBuffer = (LPWSTR)HEAP_malloc(sizeof(wg));
  if(!*lpNameBuffer)
      return ERROR_NOT_ENOUGH_MEMORY;
  memcpy(*lpNameBuffer, wg, sizeof(wg));
  *BufferType = 2;                  /* NetSetupWorkgroupName */
  return (NERR_OK);
}
