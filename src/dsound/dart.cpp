/* $Id: dart.cpp,v 1.6 2002-09-14 08:31:24 sandervl Exp $ */
/*
 *  Dart Interface..
 *
 *  Kevin Langman
 *
 *  Project Odin Software License can be found in LICENSE.TXT
 *
 */

#define INCL_DOS
#define INCL_OS2MM
#include <os2wrap.h>
#include <os2mewrap.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DART_DSOUND
#include "dart.h"
#include "dsmixer.h"

#include "initdsound.h"

#include <misc.h>

static MCI_MIXSETUP_PARMS *MixSetup_Global;
static long               lLastBuff;
static char               *pDSoundBuff;
static BOOL               fIsPlaying = FALSE;

USHORT               usDeviceID;                 /* Amp Mixer device id          */

/* TODO: scrap this variable! */
MCI_MIX_BUFFER       *pMixBuffers;               /* Device buffers               */

MCI_MIXSETUP_PARMS   MixSetupParms;              /* Mixer parameters             */
MCI_BUFFER_PARMS     BufferParms;                /* Device buffer parms          */
ULONG                ulNumDartBuffs;             /* # of DART buffers            */

#define ULONG_LOWD(ul)  (*(USHORT *)((ULONG *)(&ul)))     /* Low  Word */

// DART plays from a queue of small buffers. DART_QUEUED of the ulNumDartBuffs
// buffers are queued at any time; a buffer is filled and written again only
// after DART reported it played (writing a still queued buffer stalls DART).
// all but one buffer queued: about 300 ms of sound, so a late worker thread
// does not drain the queue (an underrun stalls some DART drivers for good)
#define DART_QUEUED (ulNumDartBuffs > 1 ? ulNumDartBuffs - 1 : 1)
static LONG lLastBPS = 0, lLastSPS = 0, lLastCh = 0;   /* format the device has */
#ifndef MCIERR_INSTANCE_INACTIVE
#define MCIERR_INSTANCE_INACTIVE 5034
#endif
static volatile BOOL  fDeviceLost  = FALSE; /* another instance took the device  */
static volatile ULONG ulGeneration = 1;     /* events of older buffers are ignored */
static volatile BOOL  fRestart     = FALSE; /* underrun/stall: worker restarts     */
static volatile ULONG ulLastEventMs = 0;
static volatile ULONG ulQueued  = 0;        /* buffers currently queued in DART  */
static ULONG ulFillIdx = 0;                 /* next DART buffer to fill          */
// Games probe formats: NFS3 sets 11025, 16000, 22050, 32000, 44100 Hz on the
// primary buffer in a row and creates/releases the primary three times.
// Every SetFormat closed and reopened the amp mixer, every release closed it.
// Done back to back this hung UNIAUD (no sound) and later trapped it.
// So: a SetFormat while the primary is stopped is only remembered and done
// at the next Play, and a released primary keeps the device open for the
// next one (MMPM closes it when the process ends).
static BOOL  fFmtPending = FALSE;
static LONG  lPendBPS = 0, lPendSPS = 0, lPendCh = 0;
static BOOL  fDevOpen   = FALSE;            /* amp mixer open (cached on close)  */
static HEV   hevRefill = 0;                 /* posted by the DART event routine  */
static HMTX  hmtxFill  = 0;                 /* serializes DartFillAndWrite       */
static BOOL  fStopSent = TRUE;              /* MCI_STOP sent after the last buffer */

// mix the next chunk, copy it into the next free DART buffer and queue it
// (called with hmtxFill held, or before the worker can run)
static ULONG DartFillAndWrite(MCI_MIX_BUFFER *pBufs)
{
   ULONG cbChunk = BUFFER_SIZE / ulNumDartBuffs;
   ULONG start, first, rc;
   char *dst;

   if (ulFillIdx >= ulNumDartBuffs) ulFillIdx = 0;
   dst = (char *)pBufs[ulFillIdx].pBuffer;

   /* mix sound from all playing secondary SoundBuffers into the primary buffer */
   start = MixCallback(cbChunk) % BUFFER_SIZE;
   first = cbChunk;
   if (start + first > BUFFER_SIZE) first = BUFFER_SIZE - start;
   memcpy(dst, &pDSoundBuff[start], first);
   if (first < cbChunk)
      memcpy(dst + first, &pDSoundBuff[0], cbChunk - first);

   pBufs[ulFillIdx].ulBufferLength = cbChunk;
   pBufs[ulFillIdx].ulUserParm     = ulGeneration;
   {
      /* Note: the call to pmixWrite trashes the FS selector, we have to save */
      /* and then restore FS!!! Otherwise exception handling will be broken.  */
      USHORT sel = RestoreOS2FS();
      __sync_fetch_and_add(&ulQueued, 1);     // before: the event may come at once
      rc = MixSetup_Global->pmixWrite(MixSetup_Global->ulMixHandle, &pBufs[ulFillIdx], 1);
      if (rc != 0) __sync_fetch_and_sub(&ulQueued, 1);
      SetFS(sel);
   }
   {
      static ULONG cWrites = 0;
      if (++cWrites <= 12 || (cWrites % 200) == 0 || rc != 0)
         dslog("DSOUND-DART: write #%lu buffer %lu -> %lu, queued %lu", cWrites, ulFillIdx, rc, ulQueued);
   }
   if (rc != 0) {
      // the instance is no longer ours (or broken): stop writing until it is back
      fDeviceLost = TRUE;
   }
   if (rc == 0) {
      fStopSent = FALSE;
      ulFillIdx++;
      if (ulFillIdx >= ulNumDartBuffs) ulFillIdx = 0;
   }
   return rc;
}

static void DartLock(void)
{
   USHORT sel = RestoreOS2FS();
   if (hmtxFill == 0) DosCreateMutexSem(NULL, &hmtxFill, 0, FALSE);
   DosRequestMutexSem(hmtxFill, SEM_INDEFINITE_WAIT);
   SetFS(sel);
}
static void DartUnlock(void)
{
   USHORT sel = RestoreOS2FS();
   DosReleaseMutexSem(hmtxFill);
   SetFS(sel);
}
// keep DART_QUEUED buffers queued (worker thread, Play, SetFormat)
// At most one round of buffers per call: if the driver hands buffers back at
// once (stopped or hung stream) the loop would never end, and the worker runs
// TIME_CRITICAL, so it starved the whole program (black screen).
static ULONG ulInstantRounds = 0;
static void DartTopUp(MCI_MIX_BUFFER *pBufs)
{
   ULONG cWritten = 0;
   while (fIsPlaying && !fDeviceLost && ulQueued < DART_QUEUED && ulQueued < ulNumDartBuffs) {
      if (cWritten >= ulNumDartBuffs) {
         static ULONG cHit = 0;
         ulInstantRounds++;
         if (++cHit <= 20 || (cHit % 500) == 0)
            dslog("DSOUND-DART: driver returns buffers at once (%lu, queued %lu)", cHit, ulQueued);
         break;
      }
      if (DartFillAndWrite(pBufs) != 0)
         break;
      cWritten++;
   }
}
// worker: back off when the driver does not play the buffers in real time
BOOL Dart_ShouldBackOff(void)
{
   if (ulInstantRounds == 0) return FALSE;
   ulInstantRounds = 0;
   return TRUE;
}
//******************************************************************************
long Dart_WaitRefill(ULONG ulTimeoutMs)
{
   ULONG  cPosts = 0;
   USHORT sel = RestoreOS2FS();
   if (hevRefill == 0) DosCreateEventSem(NULL, &hevRefill, 0, FALSE);
   DosWaitEventSem(hevRefill, ulTimeoutMs);
   DosResetEventSem(hevRefill, &cPosts);
   SetFS(sel);
   return (long)cPosts;
}
void Dart_WakeWorker(void)
{
   USHORT sel = RestoreOS2FS();
   if (hevRefill) DosPostEventSem(hevRefill);
   SetFS(sel);
}
static ULONG DartMsCount(void)
{
   ULONG ms = 0;
   DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
   return ms;
}
// keep the amp-mixer instance active: after the open, and to get it back
// after another program, or Odin's own winmm, acquired the device
static ULONG DartAcquire(void)
{
   MCI_GENERIC_PARMS gp;
   memset(&gp, 0, sizeof(gp));
   USHORT sel = RestoreOS2FS();
   // MCI_EXCLUSIVE_INSTANCE: other MMPM/2 instances opened later (volume
   // queries, waveOut probes...) can no longer make this instance inactive.
   // Odin's own waveOut does the same.
   ULONG rc = dsmciSendCommand(usDeviceID, MCI_ACQUIREDEVICE, MCI_WAIT | MCI_EXCLUSIVE_INSTANCE, (PVOID)&gp, 0);
   SetFS(sel);
   return rc;
}
void Dart_Refill(void)
{
   DartLock();
   if (pMixBuffers == NULL || MixSetup_Global == NULL || MixSetup_Global->pmixWrite == NULL ||
       pMixBuffers[0].pBuffer == NULL) {
      DartUnlock();
      return;
   }
   if (fIsPlaying && !fRestart && ulQueued > 0 && ulLastEventMs &&
       DartMsCount() - ulLastEventMs > 1000) {
      static ULONG cStall = 0;
      if (++cStall <= 20) dslog("DSOUND-DART: no event for 1 s, %lu queued: restart", ulQueued);
      fRestart = TRUE;
   }
   if (fDeviceLost) {
      // no pmixWrite on an inactive instance (that crashed in MMPM):
      // try to get the device back every 250 ms
      static ULONG ulLastTry = 0, cTries = 0;
      ULONG now = DartMsCount();
      if (now - ulLastTry < 250) {
         DartUnlock();
         return;
      }
      ulLastTry = now;
      ULONG rc = DartAcquire();
      if (++cTries <= 20 || (cTries % 100) == 0)
         dslog("DSOUND-DART: device lost, MCI_ACQUIREDEVICE #%lu -> %lu", cTries, rc);
      if ((rc & 0xFFFF) != 0) {
         DartUnlock();
         return;
      }
      fDeviceLost = FALSE;
      fRestart    = TRUE;
   }
   if (fRestart) {
      // stream ran dry or stalled: stop it and start again with fresh buffers
      static ULONG cRestart = 0;
      USHORT sel = RestoreOS2FS();
      ULONG rc = dsmciSendCommand(usDeviceID, MCI_STOP, MCI_WAIT, NULL, 0);
      SetFS(sel);
      if (++cRestart <= 20) dslog("DSOUND-DART: restart #%lu (MCI_STOP -> %lu)", cRestart, rc);
      if ((rc & 0xFFFF) != 0) {      /* e.g. MCIERR_INSTANCE_INACTIVE */
         fDeviceLost = TRUE;
         ulQueued    = 0;
         ulGeneration++;
         DartUnlock();
         return;
      }
      ulGeneration++;
      ulQueued      = 0;
      fRestart      = FALSE;
      ulLastEventMs = DartMsCount();
   }
   if (fIsPlaying)
      DartTopUp(pMixBuffers);
   else if (ulQueued == 0 && !fStopSent) {
      fStopSent = TRUE;
      dsmciSendCommand(usDeviceID, MCI_STOP, MCI_WAIT, NULL, 0);
   }
   DartUnlock();
}

//******************************************************************************
//******************************************************************************
LONG APIENTRY OS2_Dart_Update(ULONG ulStatus, PMCI_MIX_BUFFER pBuffer, ULONG ulFlags)
{
   ULONG           rc;

   {
      static ULONG cEvents = 0;
      cEvents++;
      if(cEvents <= 12 || (cEvents % 200) == 0)
         dslog("DSOUND-DART: event #%lu status=%lu flags=%lx playing=%d buf=%ld/%lu",
               cEvents, ulStatus, ulFlags, (int)fIsPlaying, lLastBuff, ulNumDartBuffs);
   }
   if(pBuffer && pBuffer->ulUserParm != ulGeneration)
      return TRUE;                      // buffer from before a restart
   if(ulFlags & MIX_WRITE_COMPLETE)
   {
     // one buffer has been played: the next queued one plays now
     lLastBuff++;
     if (lLastBuff >= ulNumDartBuffs)
       lLastBuff = 0;
     if (ulQueued) __sync_fetch_and_sub(&ulQueued, 1);
     DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, (PVOID)&ulLastEventMs, sizeof(ULONG));
     if (ulQueued == 0 && fIsPlaying) {
       static ULONG cUnder = 0;
       if (++cUnder <= 20) dslog("DSOUND-DART: underrun (queue empty)");
       fRestart = TRUE;
     }
     // the worker thread mixes and queues the next buffer
     if (hevRefill) DosPostEventSem(hevRefill);
   }
   else if (ulFlags & MIX_STREAM_ERROR)
   {
     static ULONG cErr = 0;
     if (++cErr <= 10)
       dslog("DSOUND-DART: stream error status=%lu flags=%lx queued=%lu", ulStatus, ulFlags, ulQueued);
     fRestart = TRUE;
     if (hevRefill) DosPostEventSem(hevRefill);
   }

   return TRUE;
}


long Dart_Open_Device(USHORT *pusDeviceID, void **vpMixBuffer, void **vpMixSetup,
                      void **vpBuffParms,  void **ppvBuffer)
{

   MCI_AMP_OPEN_PARMS  AmpOpenParms;
   ULONG   rc, ulNew;
   LONG    lAdd = 5;
   short   device = 0;

   dprintf(("DSOUND-DART: Dart_Open_Device"));

   if (fDevOpen && pMixBuffers && pDSoundBuff) {
      // device still open from the last primary buffer: reuse it
      DartLock();
      *pusDeviceID    = usDeviceID;
      *vpMixBuffer    = pMixBuffers;
      *vpMixSetup     = &MixSetupParms;
      *vpBuffParms    = &BufferParms;
      *(char**)ppvBuffer = pDSoundBuff;
      memset(pDSoundBuff, 0, BUFFER_SIZE);
      MixSetup_Global = &MixSetupParms;
      lPendBPS = 16; lPendSPS = 22050; lPendCh = 2;
      fFmtPending = !(lLastBPS == 16 && lLastSPS == 22050 && lLastCh == 2);
      DartUnlock();
      dslog("DSOUND-DART: open: device %u reused (%ld bit, %ld Hz, %ld ch)",
            usDeviceID, lLastBPS, lLastSPS, lLastCh);
      return DS_OK;
   }
   lLastBPS = lLastSPS = lLastCh = 0;
   fFmtPending = FALSE;

   /* TODO: remove eventually... */
   DosSetRelMaxFH(&lAdd, &ulNew);

   ulNumDartBuffs = BUFFER_SIZE * 44100 / (2 * 2 * 2048 * 22050);

   pMixBuffers = (MCI_MIX_BUFFER*)malloc(sizeof(MCI_MIX_BUFFER) * ulNumDartBuffs);

   *vpMixBuffer    = pMixBuffers;
   *vpMixSetup     = &MixSetupParms;
   *vpBuffParms    = &BufferParms;

   lLastBuff = 0;

   /* Is there a way to avoid the use of the MixSetup_Global ????? */
   MixSetup_Global = &MixSetupParms;
   /****************************************************************/

   // If the DSOUND_DEVICE is set then use that number as the device for DART.
   // this will allow people with many sound cards to use the card of their choice
   // for an instance of a DSOUND enabled app!
   if (getenv("DSOUND_DEVICE") != NULL) {
      device = atoi(getenv("DSOUND_DEVICE"));
   }

   /* Open the AmpMix Device and start processing the buffer! */
   memset(&AmpOpenParms, 0, sizeof(MCI_AMP_OPEN_PARMS));
   AmpOpenParms.usDeviceID    = 0;
   //AmpOpenParms.pszDeviceType = (PSZ)MCI_DEVTYPE_AUDIO_AMPMIX;
   AmpOpenParms.pszDeviceType = (PSZ)MAKEULONG(MCI_DEVTYPE_AUDIO_AMPMIX, (USHORT)device);

   rc = dsmciSendCommand(0, MCI_OPEN, MCI_WAIT | MCI_OPEN_TYPE_ID | MCI_OPEN_SHAREABLE, (PVOID)&AmpOpenParms, 0);
   dslog("DSOUND-DART: MCI_OPEN(AMPMIX device %d) -> %lu", (int)device, rc);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_OPEN %d", rc));
      return DSERR_GENERIC;
   }
   *pusDeviceID = AmpOpenParms.usDeviceID;
   usDeviceID   = AmpOpenParms.usDeviceID;

   /* setup playback parameters */
   memset(&MixSetupParms, 0, sizeof(MCI_MIXSETUP_PARMS));
   MixSetupParms.ulBitsPerSample  = 16;
   MixSetupParms.ulFormatTag      = MCI_WAVE_FORMAT_PCM;
   MixSetupParms.ulSamplesPerSec  = 22050;
   MixSetupParms.ulChannels       = 2;
   MixSetupParms.ulFormatMode     = MCI_PLAY;
   MixSetupParms.ulDeviceType     = MCI_DEVTYPE_WAVEFORM_AUDIO;
   MixSetupParms.pmixEvent        = OS2_Dart_Update;

   rc = dsmciSendCommand(usDeviceID, MCI_MIXSETUP, MCI_WAIT | MCI_MIXSETUP_INIT,
                      (PVOID)&MixSetupParms, 0);
   dslog("DSOUND-DART: MCI_MIXSETUP -> %lu (pmixWrite %p, recommended %lu x %lu bytes)", rc,
         MixSetupParms.pmixWrite, MixSetupParms.ulNumBuffers, MixSetupParms.ulBufferSize);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_MIXSETUP (Constructor) %d", rc));
      return DSERR_GENERIC;
   }

   /* Create the Audio Buffer */
   // OK... Since DSound only uses 1 buffer and uses the GetPosition API to
   // figure out where it can and can't write. I have emulating this by
   // using many smaller buffers and do locking by tracking what buffer that is
   // currently playing. This maybe less CPU friendly then other methods but
   // it's the best my little brain could come up with!!

   MixSetupParms.ulBufferSize = BUFFER_SIZE / ulNumDartBuffs;

   BufferParms.ulNumBuffers   = ulNumDartBuffs;
   BufferParms.ulBufferSize   = MixSetupParms.ulBufferSize;
   BufferParms.pBufList       = pMixBuffers;

   rc = dsmciSendCommand(usDeviceID, MCI_BUFFER, MCI_WAIT | MCI_ALLOCATE_MEMORY,
                                (PVOID)&BufferParms, 0);
   dslog("DSOUND-DART: MCI_BUFFER allocate -> %lu", rc);
   fDeviceLost = FALSE;
   dslog("DSOUND-DART: MCI_ACQUIREDEVICE -> %lu", DartAcquire());
   if ( ULONG_LOWD(rc) != MCIERR_SUCCESS ) {
      dprintf(("DSOUND-DART: MCI_BUFFER (Alloc) %d", rc));
      dsmciSendCommand(*pusDeviceID, MCI_CLOSE, MCI_WAIT, NULL, 0);
      return DSERR_OUTOFMEMORY;
   }

   /* Clear the Buffer */
   // Set initial values to 32767 to avoid clicks on start of playback.
   for (device = 0; device < ulNumDartBuffs; device++) {
      memset(pMixBuffers[device].pBuffer, 32767, BUFFER_SIZE/ulNumDartBuffs);
   }

   // Allocate memory for the DSound "Holder" buffer.
   // TODO: Move this to the Constructor for OS2PrimBuff
   //       so that the Deconstructor can be used to free the memory!
   *(char**)ppvBuffer = (char*)malloc(BUFFER_SIZE);
   if (*ppvBuffer == NULL) {
      return DSERR_OUTOFMEMORY;
   }
   pDSoundBuff = (char*)(*ppvBuffer);
   lLastBPS = 16; lLastSPS = 22050; lLastCh = 2;   /* what MCI_MIXSETUP got */
   fDevOpen = TRUE;

   dprintf(("DSOUND-DART: Dart_Open_Device Exiting"));

   return DS_OK;
}

long Dart_Close_Device(USHORT usDeviceID, void *vpMixBuffer, void *vpMixSetup,
                       void *vpBuffParms )
{
   MCI_MIX_BUFFER      *MixBuffer;
   MCI_MIXSETUP_PARMS  *MixSetup;
   MCI_BUFFER_PARMS    *BufferParms;
   ULONG               rc;

   dprintf(("DSOUND-DART: Dart_Close_Device"));

   if (fDevOpen) {
      // keep the device for the next primary buffer, only end the stream
      DartLock();
      fIsPlaying = FALSE;
      ULONG rcs = dsmciSendCommand(::usDeviceID, MCI_STOP, MCI_WAIT, NULL, 0);
      ulGeneration++;
      ulQueued  = 0;
      fStopSent = TRUE;
      fRestart  = FALSE;
      DartUnlock();
      dslog("DSOUND-DART: close: device %u kept open (MCI_STOP -> %lu)", ::usDeviceID, rcs);
      return DS_OK;
   }

   MixBuffer   = (MCI_MIX_BUFFER*)vpMixBuffer;
   MixSetup    = (MCI_MIXSETUP_PARMS*)vpMixSetup;
   BufferParms = (MCI_BUFFER_PARMS*)vpBuffParms;

   rc = dsmciSendCommand(usDeviceID, MCI_BUFFER, MCI_WAIT | MCI_DEALLOCATE_MEMORY, BufferParms, 0);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_BUFFER (Close) %d", rc));
   }
   rc = dsmciSendCommand(usDeviceID, MCI_CLOSE, MCI_WAIT, NULL, 0);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_CLOSE (Close) %d", rc));
   }

   dprintf(("DSOUND-DART: Dart_Close_Device returning DS_OK"));
   return DS_OK;
}


long Dart_GetPosition(USHORT usDeviceID, LONG *pulPosition)
{
   dprintf(("DSOUND-DART: Dart_GetPosition"));

   *pulPosition = (lLastBuff * (BUFFER_SIZE/ulNumDartBuffs)) + (BUFFER_SIZE/ulNumDartBuffs);
   if (*pulPosition > BUFFER_SIZE)
      *pulPosition = 0;

   dprintf(("DSOUND-DART: Returning %d", *pulPosition));

   return DS_OK;
}

static long Dart_SetFormatInt(USHORT *pusDeviceID, void *vpMixSetup, void *vpBufferParms, void **vpMixBuffer, LONG lBPS, LONG lSPS, LONG lChannels );

// The device is closed and reopened here: the worker thread must not write
// buffers meanwhile (it crashed in pmixWrite when AoE started a game).
long Dart_SetFormat(USHORT *pusDeviceID, void *vpMixSetup, void *vpBufferParms, void **vpMixBuffer, LONG lBPS, LONG lSPS, LONG lChannels )
{
   long rc;

   DartLock();
   if (lBPS == lLastBPS && lSPS == lLastSPS && lChannels == lLastCh) {
      // same format again: nothing to reopen
      fFmtPending = FALSE;
      DartUnlock();
      dslog("DSOUND-DART: SetFormat %ld bit, %ld Hz, %ld ch: unchanged", lBPS, lSPS, lChannels);
      return DS_OK;
   }
   if (!fIsPlaying) {
      // stopped: remember it, Dart_Play applies the last one
      lPendBPS = lBPS; lPendSPS = lSPS; lPendCh = lChannels;
      fFmtPending = TRUE;
      DartUnlock();
      dslog("DSOUND-DART: SetFormat %ld bit, %ld Hz, %ld ch: deferred to Play", lBPS, lSPS, lChannels);
      return DS_OK;
   }
   fFmtPending = FALSE;
   ulGeneration++;
   rc = Dart_SetFormatInt(pusDeviceID, vpMixSetup, vpBufferParms, vpMixBuffer, lBPS, lSPS, lChannels);
   if (rc == DS_OK) {
      lLastBPS = lBPS; lLastSPS = lSPS; lLastCh = lChannels;
   }
   else {
      lLastBPS = lLastSPS = lLastCh = 0;
      fIsPlaying = FALSE;        // device unusable: the worker leaves it alone
   }
   DartUnlock();
   return rc;
}

static long Dart_SetFormatInt(USHORT *pusDeviceID, void *vpMixSetup, void *vpBufferParms, void **vpMixBuffer, LONG lBPS, LONG lSPS, LONG lChannels )
{
   if (fIsPlaying)    /* stop the stream before its buffers are freed */
      dsmciSendCommand(*pusDeviceID, MCI_STOP, MCI_WAIT, NULL, 0);

   ULONG   rc;
   MCI_MIXSETUP_PARMS  *MixSetup;
   MCI_BUFFER_PARMS    *BufferParms;
   MCI_AMP_OPEN_PARMS  AmpOpenParms;
   short               device = 0;

   /* Recalculate the number of DART buffers based on the new data rate      */
   /* Note: the factor 2048 means a 2K buffer, 1024 = 4K, 512 = 8K and so on */
   ulNumDartBuffs = BUFFER_SIZE * 44100 / ((lBPS / 8) * lChannels * 2048 * lSPS);

   /* Reallocate the MCI_MIX_BUFFER array */
   free(pMixBuffers);
   pMixBuffers = (MCI_MIX_BUFFER*)malloc(sizeof(MCI_MIX_BUFFER) * ulNumDartBuffs);

   MixSetup     = (MCI_MIXSETUP_PARMS*)vpMixSetup;
   BufferParms  = (MCI_BUFFER_PARMS*)vpBufferParms;
   *vpMixBuffer = pMixBuffers;


   dprintf(("DSOUND-DART: Dart_SetFormat"));
   dslog("DSOUND-DART: SetFormat %ld bit, %ld Hz, %ld ch -> %lu DART buffers, playing=%d",
         lBPS, lSPS, lChannels, ulNumDartBuffs, (int)fIsPlaying);

   // If the DSOUND_DEVICE is set then use that number as the device for DART.
   // this will allow people with many sound cards to use the card of there choice
   // for an instance of a DSOUND enabled app!
   if (getenv("DSOUND_DEVICE") != NULL) {
      device = atoi(getenv( "DSOUND_DEVICE" ));
   }

   /* Dealloc to avoid the 5511 error */
   rc = dsmciSendCommand(*pusDeviceID, MCI_BUFFER, MCI_WAIT | MCI_DEALLOCATE_MEMORY,
                       BufferParms, 0);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_DEALLOCATE_MEMORY (SetFormat) %d", rc));
      return DSERR_GENERIC;
   }

   rc = dsmciSendCommand(*pusDeviceID, MCI_CLOSE, MCI_WAIT, NULL, 0);
   fDevOpen = FALSE;
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_CLOSE (SetFormat) %d", rc));
      return(DSERR_GENERIC);
   }

   /* Reopen the MixAmp Device and start processing the buffer! */
   memset(&AmpOpenParms,0,sizeof(MCI_AMP_OPEN_PARMS));
   AmpOpenParms.usDeviceID    = 0;
   AmpOpenParms.pszDeviceType = (PSZ)MAKEULONG(MCI_DEVTYPE_AUDIO_AMPMIX, (USHORT)device);

   rc = dsmciSendCommand(0, MCI_OPEN, MCI_WAIT | MCI_OPEN_TYPE_ID | MCI_OPEN_SHAREABLE, (PVOID)&AmpOpenParms, 0);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_OPEN %d", rc));
      return DSERR_GENERIC;
   }
   *pusDeviceID = AmpOpenParms.usDeviceID;
   usDeviceID   = AmpOpenParms.usDeviceID;   /* used by the worker and the event routine */
   fDevOpen     = TRUE;

   /* setup playback parameters */
   memset(MixSetup, 0, sizeof(MCI_MIXSETUP_PARMS));
   MixSetup->ulBitsPerSample  = lBPS;
   MixSetup->ulFormatTag      = MCI_WAVE_FORMAT_PCM;
   MixSetup->ulSamplesPerSec  = lSPS;
   MixSetup->ulChannels       = lChannels;
   MixSetup->ulFormatMode     = MCI_PLAY;
   MixSetup->ulDeviceType     = MCI_DEVTYPE_WAVEFORM_AUDIO;
   MixSetup->pmixEvent        = OS2_Dart_Update;

   rc = dsmciSendCommand(*pusDeviceID, MCI_MIXSETUP, MCI_WAIT | MCI_MIXSETUP_INIT,
                       (PVOID)MixSetup, 0);
   dslog("DSOUND-DART: SetFormat MCI_MIXSETUP -> %lu (pmixWrite %p)", rc, MixSetup->pmixWrite);
   if (rc != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_MIXSETUP (SetFormat) %d", rc));
      return DSERR_GENERIC;
   }

   memset(BufferParms, 0, sizeof(MCI_BUFFER_PARMS));
   memset(pMixBuffers, 0, sizeof(MCI_MIX_BUFFER) * ulNumDartBuffs);
   BufferParms->ulStructLength = sizeof(MCI_BUFFER_PARMS);
   BufferParms->ulNumBuffers   = ulNumDartBuffs;
   BufferParms->ulBufferSize   = BUFFER_SIZE/ulNumDartBuffs;
   BufferParms->pBufList       = pMixBuffers;
   pMixBuffers->pBuffer        = NULL;

   rc = dsmciSendCommand(*pusDeviceID, MCI_BUFFER, MCI_WAIT | MCI_ALLOCATE_MEMORY,
                       (PVOID)BufferParms, 0);
   dslog("DSOUND-DART: SetFormat MCI_BUFFER allocate -> %lu", rc);
   fDeviceLost = FALSE;
   dslog("DSOUND-DART: SetFormat MCI_ACQUIREDEVICE -> %lu", DartAcquire());
   if (ULONG_LOWD(rc) != MCIERR_SUCCESS) {
      dprintf(("DSOUND-DART: MCI_BUFFER_ALLOCATE_MEMORY (SetFormat) %d", rc));
      dsmciSendCommand(*pusDeviceID, MCI_CLOSE, MCI_WAIT, NULL, 0);
      fDevOpen = FALSE;
      memset(pMixBuffers, 0, sizeof(MCI_MIX_BUFFER) * ulNumDartBuffs);
      return DSERR_OUTOFMEMORY;
   }

   /* Clear the Buffer */
   // If the data is 8bit  then set values to 127
   // If the data is 16bit then set values to 32767
   // Doing this will avoid the clicks at the beging of playback! :)
   for (int i=0; i<ulNumDartBuffs; i++) {
      memset(pMixBuffers[i].pBuffer, lBPS == 8 ? 127 : 32767, BUFFER_SIZE / ulNumDartBuffs);
   }

   lLastBuff = 0; /* we have to reset this, the number of buffers probably changed! */
   ulQueued  = 0;
   ulFillIdx = 0;

   /* If the primary buffer was playing, we have to restart it!! */
   if (fIsPlaying) {
      dprintf(("DSOUND-DART: Restarting playback!!!!"));

      DartTopUp(pMixBuffers);
      dslog("DSOUND-DART: SetFormat restart, %lu buffers queued", ulQueued);
   }

   return DS_OK;
}


long Dart_Stop(USHORT usDeviceID)
{
   dprintf(("DSOUND-DART: Dart_Stop"));

   if (!fIsPlaying)
      return DS_OK;

   fIsPlaying = FALSE;

   // The OS2_Dart_Update function is now used to send the MCI_STOP!!
   // Doing this fixes a bug where after a Dart_Stop call the sound would
   // continue to loop because the OS2_Dart_Update would send the next
   // buffer causing Dart to start again..

   //rc = dsmciSendCommand(usDeviceID, MCI_STOP, MCI_WAIT, NULL, 0);
   //if (rc != MCIERR_SUCCESS) {
   //   { FILE *dbf; dbf=fopen("log.log", "a"); fprintf( dbf, "Error in MCI_STOP...\n"); fclose(dbf); }
   //   dprintf(("DSOUND-DART: MCI_PAUSE %d", rc));
   //   return DSERR_GENERIC;
   //}


   return DS_OK;
}

// apply a SetFormat that came while stopped (called with hmtxFill held)
static void DartApplyPendingFormat(void)
{
   void *pv;
   long  rc;

   if (!fFmtPending) return;
   fFmtPending = FALSE;
   if (lPendBPS == lLastBPS && lPendSPS == lLastSPS && lPendCh == lLastCh)
      return;
   ulGeneration++;
   rc = Dart_SetFormatInt(&usDeviceID, &MixSetupParms, &BufferParms, &pv,
                          lPendBPS, lPendSPS, lPendCh);
   if (rc == DS_OK) {
      lLastBPS = lPendBPS; lLastSPS = lPendSPS; lLastCh = lPendCh;
   }
   else lLastBPS = lLastSPS = lLastCh = 0;
   dslog("DSOUND-DART: Play: format %ld bit, %ld Hz, %ld ch applied -> %ld",
         lPendBPS, lPendSPS, lPendCh, rc);
}

long Dart_Play(USHORT usDevIDUnused, void *vpMixSetup, void *vpMixBuffer, long playing)
{
  ULONG   rc;
  MCI_MIXSETUP_PARMS  *MixSetup;
  MCI_MIX_BUFFER      *MixBuffer;

  MixSetup  = (MCI_MIXSETUP_PARMS*)vpMixSetup;
  MixBuffer = (MCI_MIX_BUFFER*)vpMixBuffer;

  dprintf(("DSOUND-DART: Dart_Play"));
  dslog("DSOUND-DART: Play (playing=%ld) pmixWrite %p buffers %lu", playing,
        MixSetup->pmixWrite, ulNumDartBuffs);

  if (playing == TRUE) 
  {
    rc = dsmciSendCommand(usDeviceID, MCI_RESUME, MCI_WAIT, NULL, 0);
    dslog("DSOUND-DART: MCI_RESUME -> %lu", rc);
    if (rc != MCIERR_SUCCESS) 
    {
      dprintf(("DSOUND-DART: MCI_RESUME %d", rc));
      return DSERR_GENERIC;
    }
  }
  else
  { //if (playing==FALSE)
    dprintf(("DSOUND-DART: Playback started!!!!"));
    
    // verify if buffers have actually been allocated
    // PH 2001-04-20 Power DVD 3 seens to come in here
    // with ulNumDartBuffs == 0 and also pmixWrite==NULL.
    // However pmixEvent is != NULL. So I assume (!)
    // this might fix the cause.
    //
    // Does fix the crash actually. I suspect DART cannot
    // deliver mixing functions for the requested sound format:
    // 16-Bit, 4-channel?, 48kHz.
    if( (MixSetup->pmixWrite != NULL) &&
        (ulNumDartBuffs > 0) )
    {

      DartLock();
      DartApplyPendingFormat();     // may reopen the device: use the globals
      fIsPlaying = TRUE;
      if (ulQueued == 0) lLastBuff = 0;
      DartTopUp(pMixBuffers);
      ulLastEventMs = DartMsCount();    // watchdog: the first event must come
      DartUnlock();
      dslog("DSOUND-DART: start, %lu buffers queued", ulQueued);
    }
    else dslog("DSOUND-DART: Play NOT started (no pmixWrite or no buffers)");
  }

  return DS_OK;
}
