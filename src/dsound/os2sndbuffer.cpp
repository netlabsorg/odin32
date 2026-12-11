/* $Id: OS2SNDBUFFER.CPP,v 1.11 2001-03-19 18:56:57 mike Exp $ */

/*
 * DirectSound SoundBuffer class
 *
 * Copyright 1998 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 2001 Michal Necasek
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */


/*@Header***********************************************************************
*   Header Files                                                               *
*******************************************************************************/
#define INCL_DOSMISC
#include <os2win.h>

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define CINTERFACE
#include <dsound.h>

#include "OS2DSound.h"
#include "OS2SndBuffer.h"
#include "OS2PrimBuff.h"
#include "OS23DListener.h"
#include "OS23DBuffer.h"
#include "OS2Notify.h"
#include <misc.h>

#include "DSVolume.h"

void dslog(const char *fmt, ...);   // initterm.cpp (DSOUND_LOG)

WAVEFORMATEX wfxDefaultPrimaryBuf = { WAVE_FORMAT_PCM,
                                      2,
                                      22050,
                                      44100,
                                      2,
                                      8,
                                      0};

OS2IDirectSoundBuffer *OS2IDirectSoundBuffer::dsbroot = NULL;
OS2IDirectSoundBuffer *OS2IDirectSoundBuffer::primary = NULL;

//******************************************************************************
//******************************************************************************
OS2IDirectSoundBuffer::OS2IDirectSoundBuffer(OS2IDirectSound *DSound, const DSBUFFERDESC *lpDSBufferDesc)
        : Referenced(0), lastError(DS_OK)
{
   //This is the "normal" constructor
   lpVtbl = &Vtbl;
   Vtbl.fnAddRef               = SoundBufAddRef;
   Vtbl.fnRelease              = SoundBufRelease;
   Vtbl.fnQueryInterface       = SoundBufQueryInterface;
   Vtbl.fnGetCaps              = SoundBufGetCaps;
   Vtbl.fnGetFormat            = SoundBufGetFormat;
   Vtbl.fnGetVolume            = SoundBufGetVolume;
   Vtbl.fnGetStatus            = SoundBufGetStatus;
   Vtbl.fnGetCurrentPosition   = SoundBufGetCurrentPosition;
   Vtbl.fnGetPan               = SoundBufGetPan;
   Vtbl.fnGetFrequency         = SoundBufGetFrequency;
   Vtbl.fnInitialize           = SoundBufInitialize;
   Vtbl.fnRestore              = SoundBufRestore;
   Vtbl.fnSetFormat            = SoundBufSetFormat;
   Vtbl.fnSetVolume            = SoundBufSetVolume;
   Vtbl.fnSetCurrentPosition   = SoundBufSetCurrentPosition;
   Vtbl.fnSetPan               = SoundBufSetPan;
   Vtbl.fnSetFrequency         = SoundBufSetFrequency;
   Vtbl.fnLock                 = SoundBufLock;
   Vtbl.fnUnlock               = SoundBufUnlock;
   Vtbl.fnStop                 = SoundBufStop;
   Vtbl.fnPlay                 = SoundBufPlay;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::OS2IDirectSoundBuffer (buf=%X)", this));

   // get the primary buffer from the DSound instance.
   primary = DSound->primary;

   // We can still to the below logic just in case!!  Should not be required thow!
   // If the primary SoundBuffer doesn't exist by now, we have to create it!
   if (primary == NULL) {
      OS2PrimBuff *primbuff;
      primbuff = new OS2PrimBuff(DSound, lpDSBufferDesc);

      if (primary == NULL) {
         lastError = DSERR_OUTOFMEMORY;
         return;
      }
   }
   // Add a reference to the primary buffer for _every_ secondary buffer; this makes
   // sure that as long as a secondary buffer exists the primary buffer won't get
   // destroyed; moreover if the user didn't create  a primary buffer himself/herself,
   // it will automatically get created and destroyed with the last secondary buffer
   primary->Vtbl.fnAddRef(primary);

   // Start playing the primary buffer
   // TODO: only start playing the primary buffer when necessary!
   OS2IDirectSoundBuffer::primary->Vtbl.fnPlay(OS2IDirectSoundBuffer::primary, 0, 0, DSBPLAY_LOOPING);

   parentDS  = DSound;
   writepos  = 0;
   playpos   = 0;
   status    = 0;
   fLocked   = FALSE;
   fPrimary  = FALSE;
   volume    = 255;
   DSvolume  = 0;
   pan       = 0;
   DSpan     = 0;
   lpfxFormat= NULL;
   fPlaying  = FALSE;
   fLoop     = FALSE;
   notify    = NULL;
   memcpy(&bufferdesc, lpDSBufferDesc, sizeof(DSBUFFERDESC));

   // Note: this cannot be a primary buffer - those take a different route

   // frequency has to be set according to the bufer format
   frequency = bufferdesc.lpwfxFormat->nSamplesPerSec;

   if (bufferdesc.lpwfxFormat == NULL || bufferdesc.dwBufferBytes == 0) {
      dprintf(("bufferdesc not valid!"));
      lastError = DSERR_INVALIDPARAM;
      return;
   }

   // Some apps pass trash in cbSize, can't rely on that!
   lpfxFormat = (WAVEFORMATEX *)malloc(/*bufferdesc.lpwfxFormat->cbSize +*/ sizeof(WAVEFORMATEX));
   memcpy(lpfxFormat,
          bufferdesc.lpwfxFormat,
          /*bufferdesc.lpwfxFormat->cbSize + */sizeof(WAVEFORMATEX));

   dprintf((" Buffer format: %dHz, %dbit, %d channels", lpfxFormat->nSamplesPerSec, lpfxFormat->wBitsPerSample, lpfxFormat->nChannels));

   lpSndBuffer = (SOUNDBUF*)VirtualAlloc(0, bufferdesc.dwBufferBytes + sizeof(DWORD), MEM_COMMIT, PAGE_READWRITE);
   if (lpSndBuffer == NULL) {
      dprintf(("VirtualAlloc failed"));
      lpSndBuffer  = NULL;
      lastError = DSERR_OUTOFMEMORY;
      return;
   }
   lpBuffer = &(lpSndBuffer->pData[0]);
   lpSndBuffer->dwReferences = 1;

   next = dsbroot;
   dsbroot = this;
}

//******************************************************************************
//******************************************************************************
OS2IDirectSoundBuffer::OS2IDirectSoundBuffer(OS2IDirectSound *DSound, OS2IDirectSoundBuffer *srcBuf)
        : Referenced(0), lastError(DS_OK)
{
   //This is the constructor used for duplicating sound buffers
   lpVtbl = &Vtbl;
   Vtbl.fnAddRef               = SoundBufAddRef;
   Vtbl.fnRelease              = SoundBufRelease;
   Vtbl.fnQueryInterface       = SoundBufQueryInterface;
   Vtbl.fnGetCaps              = SoundBufGetCaps;
   Vtbl.fnGetFormat            = SoundBufGetFormat;
   Vtbl.fnGetVolume            = SoundBufGetVolume;
   Vtbl.fnGetStatus            = SoundBufGetStatus;
   Vtbl.fnGetCurrentPosition   = SoundBufGetCurrentPosition;
   Vtbl.fnGetPan               = SoundBufGetPan;
   Vtbl.fnGetFrequency         = SoundBufGetFrequency;
   Vtbl.fnInitialize           = SoundBufInitialize;
   Vtbl.fnRestore              = SoundBufRestore;
   Vtbl.fnSetFormat            = SoundBufSetFormat;
   Vtbl.fnSetVolume            = SoundBufSetVolume;
   Vtbl.fnSetCurrentPosition   = SoundBufSetCurrentPosition;
   Vtbl.fnSetPan               = SoundBufSetPan;
   Vtbl.fnSetFrequency         = SoundBufSetFrequency;
   Vtbl.fnLock                 = SoundBufLock;
   Vtbl.fnUnlock               = SoundBufUnlock;
   Vtbl.fnStop                 = SoundBufStop;
   Vtbl.fnPlay                 = SoundBufPlay;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::OS2IDirectSoundBuffer/Duplicate (buf=%X)", this));

   if (srcBuf->fPrimary) {
      dprintf(("Error: Cannot duplicate primary sound buffer!"));
      lpBuffer  = NULL;
      lastError = DSERR_INVALIDPARAM;
      return;
   }

   // get the primary buffer from the DSound instance.
   primary = DSound->primary;

   // No need to check if primary exists - it has to (this can't be the first
   // secondary buffer being created)

   // Add a reference to the primary buffer for _every_ secondary buffer; this makes
   // sure that as long as a secondary buffer exists the primary buffer won't get
   // destroyed; moreover if the user didn't create  a primary buffer himself/herself,
   // it will automatically get created and destroyed with the last secondary buffer
   primary->Vtbl.fnAddRef(primary);

   parentDS  = DSound;
   writepos  = 0;
   playpos   = 0;
   status    = 0;
   fLocked   = FALSE;
   fPrimary  = FALSE;
   volume    = srcBuf->volume;
   DSvolume  = srcBuf->DSvolume;
   pan       = srcBuf->pan;
   DSpan     = srcBuf->DSpan;
   lpBuffer  = srcBuf->lpBuffer;
   fPlaying  = FALSE;
   fLoop     = srcBuf->fLoop;
   notify    = NULL;
   memcpy(&bufferdesc, &(srcBuf->bufferdesc), sizeof(DSBUFFERDESC));

   // Note: this cannot be a primary buffer - those take a different route

   // frequency has to be set according to the bufer format
   frequency = srcBuf->frequency;

   lpfxFormat = (WAVEFORMATEX *)malloc(sizeof(WAVEFORMATEX));
   memcpy(lpfxFormat,srcBuf->lpfxFormat,
          sizeof(WAVEFORMATEX));

   dprintf((" Buffer format: %dHz, %dbit, %d channels", lpfxFormat->nSamplesPerSec, lpfxFormat->wBitsPerSample, lpfxFormat->nChannels));

   // Increment reference count for the buffer memory
   lpSndBuffer  = srcBuf->lpSndBuffer;
   lpSndBuffer->dwReferences++;

   next = dsbroot;
   dsbroot = this;
}

//******************************************************************************
//******************************************************************************
OS2IDirectSoundBuffer::~OS2IDirectSoundBuffer()
{
   /* We must not run this destructor on the primary buffer! */
   if (fPrimary)
      return;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::~OS2IDirectSoundBuffer (buf=%X)", this));

   // free allocted memory - unless it's shared by a duplicated buffer
   if (lpSndBuffer) {
      lpSndBuffer->dwReferences--;
      if (lpSndBuffer->dwReferences == 0)
         VirtualFree(lpSndBuffer, 0, MEM_RELEASE);
   }

   if (lpfxFormat)
      free(lpfxFormat);

   // remove ourselves from the linked list
   OS2IDirectSoundBuffer *cur  = dsbroot;
   OS2IDirectSoundBuffer *prev = NULL;

   // release the primary buffer too
   primary->Vtbl.fnRelease(primary);

   if (this == dsbroot)  // is this the first SoundBuffer?
      dsbroot = next;
   else {                // walk the chain
      while (cur->next != this)
         cur  = cur->next;

      cur->next = next;
   }

}

//******************************************************************************
//******************************************************************************
void OS2IDirectSoundBuffer::DestroyAllBuffers()
{
   dprintf(("DSOUND-OS2IDirectSoundBuffer::DestroyAllBuffers"));

   // if any SoundBuffers still exist when the OS2IDirectSound object is
   // being closed, just kill them all
   OS2IDirectSoundBuffer *cur  = dsbroot;
   OS2IDirectSoundBuffer *tmp;

   if (primary != NULL)
      primary->Vtbl.fnStop(primary);

   while (cur != NULL) {
      tmp = cur->next;
      delete cur;
      cur = tmp;
   }
   dprintf(("DSOUND-OS2IDirectSoundBuffer::DestroyAllBuffers - %X", primary));
   if (primary != NULL)
      primary->Vtbl.fnRelease(primary);
}

//******************************************************************************
//******************************************************************************
HRESULT WIN32API SoundBufQueryInterface(THIS, REFIID riid, LPVOID * ppvObj)
{
   dprintf(("DSOUND-OS2IDirectSoundBuffer::QueryInterface"));
   if (This == NULL) {
      return DSERR_INVALIDPARAM;
   }
   *ppvObj = NULL;

   if (IsEqualGUID(riid, &IID_IDirectSoundBuffer)) {
      *ppvObj = This;

      SoundBufAddRef(This);
      return DS_OK;
   }

   if (IsEqualGUID(riid, &IID_IDirectSoundNotify)) {
      OS2IDirectSoundBuffer  *me     = (OS2IDirectSoundBuffer *)This;
      OS2IDirectSoundNotify  *notify;

      notify     = new OS2IDirectSoundNotify(me);
      *ppvObj    = notify;
      notify->Vtbl.fnAddRef(notify);
      return DS_OK;
   }

   if (IsEqualGUID(riid, &IID_IDirectSound3DBuffer)) {
      OS2IDirectSoundBuffer   *me     = (OS2IDirectSoundBuffer *)This;
      OS2IDirectSound3DBuffer *buffer3D;

      buffer3D   = new OS2IDirectSound3DBuffer(me);
      *ppvObj    = buffer3D;
      buffer3D->Vtbl.fnAddRef((IDirectSound3DBuffer *)buffer3D);
      return DS_OK;
   }

   return E_NOINTERFACE;
}
//******************************************************************************
//******************************************************************************
ULONG WIN32API SoundBufAddRef(THIS)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::AddRef (buf=%X) %d", me, me->Referenced+1));
   if (me == NULL) {
      return 0;
   }
   return ++me->Referenced;
}
//******************************************************************************
//******************************************************************************
ULONG WIN32API SoundBufRelease(THIS)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::Release (buf=%X) %d", me, me->Referenced-1));
   if (me == NULL) {
      return 0;
   }
   if (me->Referenced) {
      me->Referenced--;
      if (me->Referenced == 0) {
         delete me;
         return 0;
      }
      else
         return me->Referenced;
   }
   else
      return 0;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetCaps(THIS_ LPDSBCAPS lpDSCaps)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetCaps (buf=%X)", me));
   if (me == NULL || lpDSCaps == NULL) {
      return DSERR_INVALIDPARAM;
   }
   /* FIXME: fill with more realistic values */
   lpDSCaps->dwSize               = sizeof(DSBCAPS);
   lpDSCaps->dwFlags              = me->bufferdesc.dwFlags | DSBCAPS_LOCSOFTWARE;
   lpDSCaps->dwBufferBytes        = me->bufferdesc.dwBufferBytes;
   lpDSCaps->dwUnlockTransferRate = 0;     /* in KB/sec - 0 == no transfer needed */
   lpDSCaps->dwPlayCpuOverhead    = 0;     /* % CPU time - let's lie */

   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetCurrentPosition(THIS_ LPDWORD lpdwCurrentPlayCursor,
                         LPDWORD lpdwCurrentWriteCursor)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetCurrentPosition (buf=%X)", me));
   // Windows accepts NULL for either cursor (EACSND.DLL of Need for Speed 3
   // asks for the play cursor only); answering DSERR_INVALIDPARAM left its
   // mixer without a position, so it never wrote any sound.
   DWORD dwDummyPlay, dwDummyWrite;
   if (lpdwCurrentPlayCursor  == NULL) lpdwCurrentPlayCursor  = &dwDummyPlay;
   if (lpdwCurrentWriteCursor == NULL) lpdwCurrentWriteCursor = &dwDummyWrite;
   if ( me == NULL || lpdwCurrentPlayCursor == NULL || lpdwCurrentWriteCursor == NULL) {
     dprintf(("  Invalid parameters %d %d %d",me,lpdwCurrentPlayCursor,lpdwCurrentWriteCursor));
     return DSERR_INVALIDPARAM;
   }

   dprintf(("  PlayPos %d, WritePos %d", me->playpos, me->writepos));
   {
      static ULONG c = 0;
      if (++c <= 30 || (c % 2000) == 0)
      {
         dslog("DSOUND: buffer %p GetCurrentPosition #%lu -> play %lu write %lu (%s)", me, c,
               me->playpos, me->writepos, me->fPlaying ? "playing" : "stopped");
         // diagnostics for RA95's VQA player (DSOUND_LOG only): its audio
         // state hangs off the global at 0x69c450
         if (getenv("DSOUND_RA95"))
         {
            ULONG *g = (ULONG *)0x69c450;
            if (!IsBadReadPtr(g, 4) && *g && !IsBadReadPtr((void *)(*g + 8), 4))
            {
               ULONG  p  = *(ULONG *)(*g + 8);
               ULONG *b  = (ULONG *)(p + 0x14);
               if (p && !IsBadReadPtr(b, 0xd0))
               {
                  dslog("RA95-VQA: played(b4) %lu next(b0) %lu last(b8) %lu cur %lu nxt %lu cnt %lu rd %lu under %lu wpos(c4) %lu",
                        b[0xb4/4], b[0xb0/4], b[0xb8/4], b[0x10/4], b[0x14/4], b[0x0c/4], b[0x28/4], b[0x30/4], b[0xc4/4]);
                  short *fl = (short *)b[0x08/4];
                  if (fl && !IsBadReadPtr(fl, 32))
                     dslog("RA95-VQA: flags %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", fl[0], fl[1], fl[2], fl[3],
                           fl[4], fl[5], fl[6], fl[7], fl[8], fl[9], fl[10], fl[11], fl[12], fl[13], fl[14], fl[15]);
                  if (!IsBadReadPtr((void *)p, 0x6a0))
                  {
                     // frame buffer ring of the loader/drawer
                     char  line[256];
                     int   n = 0, i;
                     ULONG fb = *(ULONG *)(p + 0x110);
                     for(i = 0; i < 12 && fb && !IsBadReadPtr((void *)fb, 0x18); i++)
                     {
                        n += sprintf(line + n, " [%lu:%x]", *(ULONG *)(fb + 0x14), *(BYTE *)(fb + 0x10));
                        fb = *(ULONG *)(fb + 0x0c);
                        if(fb == *(ULONG *)(p + 0x110)) break;
                     }
                     line[n] = 0;
                     dslog("RA95-VQA: frames%s drawn %ld f548 %ld c560 %lu ld %lu dr %lu fl %lx",
                           line, *(LONG *)(p + 0x110 + 0x54c), *(LONG *)(p + 0x110 + 0x548),
                           *(ULONG *)(p + 0x110 + 0x560), *(ULONG *)(p + 0x694), *(ULONG *)(p + 0x698),
                           *(ULONG *)(p + 0x67c));
                  }
                  {
                     // values GetTime (0x5b08f0) computed last time, and the
                     // player config it scales with
                     ULONG *gt = (ULONG *)0x69c420;
                     ULONG  a  = *g;
                     dslog("RA95-VQA: gettime prev %lu raw %ld time %ld last %ld play %lu cs %lu b8 %lu | g420 %lu g424 %ld",
                           gt[(0x438-0x420)/4], (LONG)gt[(0x43c-0x420)/4], (LONG)gt[(0x440-0x420)/4],
                           (LONG)gt[(0x428-0x420)/4], gt[(0x444-0x420)/4], gt[(0x448-0x420)/4],
                           gt[(0x44c-0x420)/4], gt[0], (LONG)gt[1]);
                     if (!IsBadReadPtr((void *)a, 0x80))
                        dslog("RA95-VQA: cfg a34 %lu a38 %lu a3c %lx a40 %lx a44 %lx a6c %lu | wf ch %u bits %u rate %u ac %lu",
                              *(ULONG *)(a + 0x34), *(ULONG *)(a + 0x38), *(ULONG *)(a + 0x3c),
                              *(ULONG *)(a + 0x40), *(ULONG *)(a + 0x44), *(ULONG *)(a + 0x6c),
                              *(USHORT *)((ULONG)b + 0x86), *(USHORT *)((ULONG)b + 0x92),
                              *(USHORT *)((ULONG)b + 0x34), b[0xac/4]);
                  }
                  dslog("RA95-VQA: g41c %lu method %lu ofs %ld g468 %lu g470 %lu g474 %lu",
                        *(ULONG *)0x69c41c, *(ULONG *)0x69c464, *(LONG *)0x69c46c, *(ULONG *)0x69c468,
                        *(ULONG *)0x69c470, *(ULONG *)0x69c474);
               }
            }
         }
      }
   }
   *lpdwCurrentPlayCursor  = me->playpos;
   *lpdwCurrentWriteCursor = me->writepos;
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetFormat(THIS_ LPWAVEFORMATEX lpwfxFormat,
                    DWORD ddwSizeAllocated, LPDWORD lpdwSizeWritten)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;
   int copysize;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetFormat (buf=%X)", me));
   if (me == NULL || lpwfxFormat == NULL || ddwSizeAllocated == 0) {
      return DSERR_INVALIDPARAM;
   }
   copysize = min(ddwSizeAllocated, (me->lpfxFormat->cbSize + sizeof(WAVEFORMATEX)));
   memcpy(lpwfxFormat, me->lpfxFormat, copysize);

   if (lpdwSizeWritten) {
      *lpdwSizeWritten = copysize;
   }
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetVolume(THIS_ LPLONG lplVolume)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetVolume (buf=%X)", me));
   if (me == NULL || lplVolume == NULL) {
      return DSERR_INVALIDPARAM;
   }
   *lplVolume = me->DSvolume;
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetPan(THIS_ LPLONG lplPan)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetPan (buf=%X)", me));
   if (me == NULL || lplPan == NULL) {
      return DSERR_INVALIDPARAM;
   }
   *lplPan = me->DSpan;
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetFrequency(THIS_ LPDWORD lpdwFrequency)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetFrequency (buf=%X)", me));
   if (me == NULL || lpdwFrequency == NULL) {
      return DSERR_INVALIDPARAM;
   }
   *lpdwFrequency = me->frequency;
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufGetStatus(THIS_ LPDWORD lpdwStatus)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufGetStatus (buf=%X)", me));
   if (me == NULL || lpdwStatus == NULL) {
      return DSERR_INVALIDPARAM;
   }

   {
      static ULONG c = 0;
      if (++c <= 40 || (c % 500) == 0)
         dslog("DSOUND: buffer %p GetStatus #%lu -> %s", me, c, me->fPlaying ? "playing" : "stopped");
   }
   if (me->fPlaying)
      if (me->fLoop)
         me->status |= DSBSTATUS_PLAYING | DSBSTATUS_LOOPING;
      else
         me->status |= DSBSTATUS_PLAYING;
   else
      me->status  &= ~(DSBSTATUS_PLAYING | DSBSTATUS_LOOPING);

   *lpdwStatus = me->status;
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufInitialize(THIS_ LPDIRECTSOUND, LPDSBUFFERDESC )
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-SoundBufInitialize (buf=%X)", me));
   if (me == NULL) {
      return DSERR_INVALIDPARAM;
   }
   return DSERR_ALREADYINITIALIZED;  //todo: for future extensions (dx5/6 ??)
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufLock(THIS_ DWORD dwWriteCursor, DWORD dwWriteBytes,
                   LPVOID lplpvAudioPtr1, LPDWORD lpdwAudioBytes1,
                   LPVOID lplpvAudioPtr2, LPDWORD lpdwAudioBytes2,
                   DWORD dwFlags)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufLock (buf=%X, %d bytes of %d)", me, dwWriteBytes, me->bufferdesc.dwBufferBytes));
   if (me == NULL || !lplpvAudioPtr1 || !lpdwAudioBytes1)
      return DSERR_INVALIDPARAM;

   //not sure if this is an error, but it's certainly a smart thing to do (cond. == true)
   if(dwWriteBytes > me->bufferdesc.dwBufferBytes) {
      dprintf(("SoundBufLock: dwWriteBytes > me->bufferdesc.dwBufferBytes"));
      return DSERR_INVALIDPARAM;
   }
   if (dwFlags & DSBLOCK_FROMWRITECURSOR) {
      dwWriteCursor = me->writepos;
   }
   if (dwWriteCursor + dwWriteBytes > me->bufferdesc.dwBufferBytes) {
      *(DWORD *)lplpvAudioPtr1  = (DWORD)(me->lpBuffer + dwWriteCursor);
      *lpdwAudioBytes1          = me->bufferdesc.dwBufferBytes - dwWriteCursor;
      if (lplpvAudioPtr2 && lpdwAudioBytes2) {
         *(DWORD *)lplpvAudioPtr2   = (DWORD)me->lpBuffer;
         *lpdwAudioBytes2           = dwWriteBytes - *lpdwAudioBytes1;
      }
   }
   else {
      *(DWORD *)lplpvAudioPtr1  = (DWORD)(me->lpBuffer + dwWriteCursor);
      *lpdwAudioBytes1          = dwWriteBytes;
      if (lplpvAudioPtr2 && lpdwAudioBytes2) {
         *(DWORD *)lplpvAudioPtr2   = 0;
         *lpdwAudioBytes2           = 0;
      }
   }

   me->fLocked = TRUE;
   {
      static ULONG c = 0;
      if (++c <= 40 || (c % 200) == 0)
         dslog("DSOUND: buffer %p Lock #%lu at %lu, %lu bytes, flags %lx (play %lu)", me, c,
               dwWriteCursor, dwWriteBytes, dwFlags, me->playpos);
   }

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufPlay(THIS_ DWORD dwRes1, DWORD dwRes2, DWORD dwFlags)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufPlay (buf=%X)", me));
   if (me == NULL) {
      dprintf(("  Invalid parms - me is NULL"));
      return DSERR_INVALIDPARAM;
   }

   {
      static ULONG cPlays = 0;
      if(++cPlays <= 60 || (cPlays % 100) == 0)
         dslog("DSOUND: buffer %p Play #%lu flags %lx (%d bit %lu Hz %d ch, %lu bytes)", me, cPlays, dwFlags,
               me->lpfxFormat->wBitsPerSample, me->lpfxFormat->nSamplesPerSec,
               me->lpfxFormat->nChannels, me->bufferdesc.dwBufferBytes);
   }
   // the mixer runs while the primary buffer plays: make sure it does
   if (OS2IDirectSoundBuffer::primary)
      OS2IDirectSoundBuffer::primary->Vtbl.fnPlay(OS2IDirectSoundBuffer::primary, 0, 0, DSBPLAY_LOOPING);

   if (!me->fPlaying) {
      me->frac     = 0;
      me->fPlaying = TRUE;
      me->status   = DSBSTATUS_PLAYING;
      me->fLoop = dwFlags == DSBPLAY_LOOPING;
      if (me->fLoop)
         me->status |= DSBSTATUS_LOOPING;

      dprintf(("  Buffer %X: start at pos %d, loop %s",me, me->playpos, me->fLoop?"YES":"NO"));
   }
   else {
      me->fLoop = dwFlags == DSBPLAY_LOOPING;
      if (me->fLoop)
         me->status |= DSBSTATUS_LOOPING;

      dprintf(("  Buffer %X: already playing, loop %s",me, me->fLoop?"YES":"NO"));
   }

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufSetCurrentPosition(THIS_ DWORD dwNewPosition)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufSetCurrentPosition (buf=%X) to %d", me, dwNewPosition));
   if (me == NULL) {
      return DSERR_INVALIDPARAM;
   }
   {
      static ULONG c = 0;
      if (++c <= 40 || (c % 500) == 0)
         dslog("DSOUND: buffer %p SetCurrentPosition #%lu %lu (%s)", me, c, dwNewPosition,
               me->fPlaying ? "playing" : "stopped");
   }
   me->playpos   = dwNewPosition;

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufSetFormat(THIS_ LPWAVEFORMATEX lpWaveFormatEx)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   // Note: this sets the format of the _primary_ buffer;
   // since this class only handles secondary buffers, we just return error
   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufSetFormat (buf=%X)", me));

   return DSERR_UNSUPPORTED;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufSetVolume(THIS_ LONG lVolume)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufSetVolume (%d, buf=%X)", lVolume, me));
   if (me == NULL || lVolume < -10000) {
      return DSERR_INVALIDPARAM;
   }
   // some apps pass positive values in lVolume, that's wrong right?!?
   me->DSvolume = (lVolume > 0) ? 0 : lVolume;

   /* = (10 ^ (1/10)) = 1dB - but the formula below gives results _very_ similar */
   /* to 'real' DirectSound, indistinguishable for all practical purposes        */
   //me->volume = 255.0 * pow(4, me->DSvolume / 1000.0);

   /* Note: for some strange reason the above code sometimes gives erroneous     */
   /* results, hence we now use a simple conversion table (in steps of 4/100 dB) */

   if (me->DSvolume < -4000)
      me->volume = 0;
   else
      me->volume = VolTable[-me->DSvolume / 4];

   dprintf(("  New volume: %d", me->volume));

   return DS_OK;
}
//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufSetPan(THIS_ LONG lPan)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufSetPan (%d, buf=%X)", lPan, me));
   if (me == NULL || lPan < -10000 || lPan > 10000) {
      return DSERR_INVALIDPARAM;
   }
   me->DSpan = lPan;
   if (lPan == 0) {
      me->pan = 0;
      return DS_OK;
   }

   /* Note: we use very similar code as for volume above   */
   if (lPan < 0)
      if (lPan < -4000)
         me->pan = -255;
      else
         me->pan = VolTable[-lPan / 4] - 255;
   else
      if (lPan > 4000)
         me->pan = 255;
      else
         me->pan = 255 - VolTable[lPan / 4];

   dprintf(("  New pan: %d", me->pan));

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufSetFrequency(THIS_ DWORD dwFrequency)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufSetFrequency (buf=%X)", me));
   if (me == NULL) {
     return DSERR_INVALIDPARAM;
   }

   // zero means default (buffer format) frequency
   if (dwFrequency)
      me->frequency = dwFrequency;
   else
     me->frequency = me->lpfxFormat->nSamplesPerSec;

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufStop(THIS  )
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufStop (buf=%X)", me));
   if (me == NULL) {
      return DSERR_INVALIDPARAM;
   }

   {
      static ULONG c = 0;
      if (++c <= 40 || (c % 500) == 0)
         dslog("DSOUND: buffer %p Stop #%lu", me, c);
   }
   me->fPlaying = FALSE;
   me->status  &= ~(DSBSTATUS_PLAYING | DSBSTATUS_LOOPING);

   if (me->notify != NULL)
      me->notify->CheckStop();

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufUnlock(THIS_
                                 LPVOID lpvAudioPtr1, DWORD dwAudioBytes1,
                                 LPVOID lpvAudioPtr2, DWORD dwAudioBytes2)
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufUnlock (buf=%X)", me));
   if (me == NULL) {
      return DSERR_INVALIDPARAM;
   }

   me->fLocked = TRUE;

   return DS_OK;
}

//******************************************************************************
//******************************************************************************
HRESULT __stdcall SoundBufRestore(THIS  )
{
   OS2IDirectSoundBuffer *me = (OS2IDirectSoundBuffer *)This;

   dprintf(("DSOUND-OS2IDirectSoundBuffer::SoundBufRestore (buf=%X)", me));
   if (me == NULL) {
      return DSERR_INVALIDPARAM;
   }
   return DS_OK;
}
//******************************************************************************
//******************************************************************************
