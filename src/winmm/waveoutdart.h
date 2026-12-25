/* $Id: waveoutdart.h,v 1.4 2003-04-03 14:04:50 sandervl Exp $ */

/*
 * Wave playback class (DART)
 *
 * Copyright 1998-2001 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */

#ifndef __DWAVEOUT_H__
#define __DWAVEOUT_H__

#include "waveoutbase.h"

#ifdef OS2_ONLY
#include "winmmtype.h"
#endif
#include "vmutex.h"

#ifdef _OS2WIN_H
#define MCI_MIX_BUFFER      DWORD
#define PMCI_MIX_BUFFER     MCI_MIX_BUFFER *
#define MCI_MIXSETUP_PARMS  DWORD
#define MCI_BUFFER_PARMS    DWORD
#define MCI_PLAY_PARMS      DWORD
#endif

// this should be defined in some #included .h file, but it isn't
typedef LONG (APIENTRY MIXERPROC)(ULONG ulHandle, PMCI_MIX_BUFFER pBuffer, ULONG ulFlags);

class DartWaveOut : public WaveOut
{
public:
                    DartWaveOut(LPWAVEFORMATEX pwfx, DWORD fdwOpen,
                                ULONG nCallback, ULONG dwInstance);
  virtual           ~DartWaveOut();

  virtual MMRESULT  open();
  virtual MMRESULT  write(LPWAVEHDR pwh, UINT cbwh);
  virtual MMRESULT  pause();
  virtual MMRESULT  stop();
  virtual MMRESULT  resume();
  virtual MMRESULT  setVolume(ULONG ulVol);
  virtual MMRESULT  reset();
  virtual ULONG     getPosition();

protected:
          MMRESULT  initBuffers();
          void      writeBuffer();
   static void      mciError(ULONG rc);
          void      handler(ULONG ulStatus, PMCI_MIX_BUFFER pBuffer, ULONG ulFlags);

private:
          USHORT    DeviceId;
          BOOL      fMixerSetup;
          BOOL      fShared422;
          BOOL      fAcquired422;
          BOOL      fOpened422;
          BOOL      fUnderrun;
          int       curFillBuf;
          int       curPlayBuf;
          ULONG     curFillPos;
          ULONG     curPlayPos;
          ULONG     ulBufSize;
          ULONG     ulBufCount;
          ULONG     bytesPlayed;
          ULONG     bytesCopied;
          ULONG     bytesReturned;
          ULONG     ulUnderrunBase;
          ULONG     mixHandle;
          WAVEHDR * curhdr;
          // continuous stream (patch 125): DART never stops while the device
          // is open and not reset; missing data is played as silence
          BOOL      fStreaming;
          BOOL      fPlayedDone418;  // completion only after real DART playback for event clients
          volatile ULONG probeActive419;
          volatile ULONG probeDone419;
          volatile ULONG probeErrors419;
          volatile ULONG probeDuplicate419;
          volatile ULONG probeSeen419[64];
          ULONG     probeCount419;
          MMRESULT  probe419();
          ULONG     ulInFlight;        // DART buffers circulating
          ULONG     ulHdrsFilled;      // headers completely copied so far
          ULONG     ulHdrsReturned;    // headers given back (WOM_DONE)
          ULONG     aFillCnt[64];      // ulHdrsFilled after filling buffer i
          ULONG     aRealBytes[64];    // game bytes (no silence) in buffer i
          ULONG     ulSilentBufs;      // buffers that were (partly) silence
          ULONG     ulGen;             // stream generation (reset/stop)
          ULONG     ulHandlerCalls;    // DART buffer done callbacks
          ULONG     ulUnderruns;       // DART underrun events
          ULONG     ulStarts;          // stream (re)starts
          ULONG     ulLastErr;         // last DART stream error status
          void      logStats(const char *where);
          ULONG     ulInDart;          // buffers handed to DART, not back yet
          ULONG     ulBytesQueued;     // game bytes written (since reset)
          ULONG     ulMaxDepth;        // at most this many buffers in DART
          ULONG     topUp(ULONG *pFirst);
          void      writeBufs(ULONG first, ULONG n);
          void      fillMixBuffer(ULONG i);
          void      returnHeaders(ULONG upTo);
        MIXERPROC * pmixWriteProc;
   MCI_MIX_BUFFER * MixBuffer;
 MCI_BUFFER_PARMS * BufferParms;

  friend LONG APIENTRY WaveOutHandler(ULONG ulStatus, PMCI_MIX_BUFFER pBuffer,
                                      ULONG ulFlags);
};

#endif
