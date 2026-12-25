/* $Id: waveout.cpp,v 1.27 2003-07-16 15:47:24 sandervl Exp $ */

/*
 * Wave out MM apis
 *
 * Copyright 1998-2000 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * waveOutGetPosition partly based on Wine code (dll\winmm\wineoss\audio.c)
 * Copyright 1994 Martin Ayotte
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

/******************************************************************************/
// Includes
/******************************************************************************/

#include <os2win.h>
#include <mmsystem.h>
#include <odinwrap.h>

#include <string.h>
#include <stdio.h>
#include <string.h>
#include <unicode.h>

#include "waveoutdart.h"
#include "waveoutdaud.h"
#include "waveoutflash.h"
#include "waveoutnull.h"
#include "misc.h"
#include "winmm.h"
#include "initterm.h"

#define DBG_LOCALLOG    DBG_waveout
#include "dbglocal.h"

void wmlog(const char *fmt, ...);   // mci.cpp (WINMM_LOG)

/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutOpen(LPHWAVEOUT phwo, UINT uDeviceID, const LPWAVEFORMATEX pwfxIn,
                            DWORD dwCallback, DWORD dwInstance, DWORD fdwOpen)
{
    MMRESULT rc;
    LPWAVEFORMATEX pwfx = pwfxIn;

    BOOL audio416=OdinAudio416Enabled();
    BOOL fNull=audio416 ? FALSE : (fMMPMAvailable == FALSE);

    if (pwfx)
        wmlog("WINMM: waveOutOpen device %x flags %lx: %d bit %lu Hz %d ch", uDeviceID, fdwOpen,
              pwfx->wBitsPerSample, pwfx->nSamplesPerSec, pwfx->nChannels);

    if (pwfx == NULL)
        return(WAVERR_BADFORMAT);

    // WAVE_FORMAT_EXTENSIBLE (0xFFFE) with PCM samples is plain PCM for DART. Chromium's
    // waveOut path (used when Core Audio is missing) only opens this format; refusing it
    // gave "Fehler bei der Audiowiedergabe" on every video.
    WAVEFORMATEX wfxPcm;
    if (pwfx->wFormatTag == 0xFFFE && pwfx->cbSize >= 22) {
        const BYTE *sub = (const BYTE *)pwfx + sizeof(WAVEFORMATEX) + 6;  // SubFormat GUID
        wmlog("WINMM: waveOutOpen extensible, subformat %08lx", *(const DWORD *)sub);
        if (*(const DWORD *)sub == 1 /*KSDATAFORMAT_SUBTYPE_PCM*/) {
            memcpy(&wfxPcm, pwfx, sizeof(WAVEFORMATEX));
            wfxPcm.wFormatTag = 1 /*WAVE_FORMAT_PCM*/;
            wfxPcm.cbSize     = 0;
            pwfx = &wfxPcm;
        }
    }
    else wmlog("WINMM: waveOutOpen format tag %x", pwfx->wFormatTag);

    if (fdwOpen & WAVE_FORMAT_QUERY) {
        if(audio416)
            return (pwfx->wFormatTag==1 && (pwfx->nChannels==1 || pwfx->nChannels==2) &&
                    (pwfx->wBitsPerSample==8 || pwfx->wBitsPerSample==16) &&
                    pwfx->nSamplesPerSec>=8000 && pwfx->nSamplesPerSec<=48000)
                   ? MMSYSERR_NOERROR : WAVERR_BADFORMAT;
        if (fNull)
            return NullWaveOut::queryFormat(pwfx->wFormatTag, pwfx->nChannels,
                                            pwfx->nSamplesPerSec,
                                            pwfx->wBitsPerSample) ? MMSYSERR_NOERROR : WAVERR_BADFORMAT;
        if (WaveOut::queryFormat(pwfx->wFormatTag, pwfx->nChannels,
                                 pwfx->nSamplesPerSec,
                                 pwfx->wBitsPerSample) == TRUE) {
            return (MMSYSERR_NOERROR);
        }
        return (WAVERR_BADFORMAT);
    }

    if (phwo == NULL)
        return(MMSYSERR_INVALPARAM);

    if(audio416) {
        wmlog("AUDIO416 playback init begin");
        fNull=!MMPMEnsure();
        wmlog("AUDIO416 playback init end null %d",fNull);
    }
    if (fNull)
        *phwo = (HWAVEOUT)new NullWaveOut(pwfx, fdwOpen, dwCallback, dwInstance);
    else if(audio416)
        *phwo = (HWAVEOUT)new DartWaveOut(pwfx,fdwOpen,dwCallback,dwInstance);
    else
    if (ODIN_IsFlashAudioEnabled())
        *phwo = (HWAVEOUT)new FlashWaveOut(pwfx, fdwOpen, dwCallback, dwInstance);
    else
    if (DAudioWaveOut::isDirectAudioAvailable())
        *phwo = (HWAVEOUT)new DAudioWaveOut(pwfx, fdwOpen, dwCallback, dwInstance);
    else
        *phwo = (HWAVEOUT)new DartWaveOut(pwfx, fdwOpen, dwCallback, dwInstance);

    if(*phwo == NULL)
        return(MMSYSERR_NODRIVER);

    rc = ((WaveOut *)*phwo)->open();
    wmlog("WINMM: waveOutOpen -> %p rc %d (%s)", *phwo, rc,
          fNull ? "null device" : audio416 ? "DART416" : ODIN_IsFlashAudioEnabled() ? "flash" :
          DAudioWaveOut::isDirectAudioAvailable() ? "DirectAudio" : "DART");
    if (rc != MMSYSERR_NOERROR) {
        delete (WaveOut *)*phwo;
        *phwo = 0;
        // No usable audio device (a VM without sound, a busy or broken driver):
        // play silently instead of failing. Chromium shows "Fehler bei der
        // Audiowiedergabe" and stops the video when the open fails.
        if (!fNull) {
            *phwo = (HWAVEOUT)new NullWaveOut(pwfx, fdwOpen, dwCallback, dwInstance);
            if (*phwo) {
                rc = ((WaveOut *)*phwo)->open();
                wmlog("WINMM: waveOutOpen fallback to null device rc %d", rc);
                if (rc != MMSYSERR_NOERROR) { delete (WaveOut *)*phwo; *phwo = 0; }
            }
            else rc = MMSYSERR_NODRIVER;
        }
    }

    return rc;
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutWrite(HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh)
{
    WaveOut *dwave = (WaveOut *)hwo;

    if(WaveOut::find(dwave) == TRUE)
    {
        if(!(pwh->dwFlags & WHDR_PREPARED) || pwh->lpData == NULL) {
            dprintf(("waveOutWrite: WAVERR_UNPREPARED!!"));
            return WAVERR_UNPREPARED;
        }
        if(pwh->dwFlags & WHDR_INQUEUE) {
            dprintf(("waveOutWrite: WAVERR_STILLPLAYING!!"));
            return WAVERR_STILLPLAYING;
        }
        pwh->dwFlags |= WHDR_INQUEUE;
        pwh->dwFlags &= ~WHDR_DONE;

        dprintf(("waveOutWrite ptr %x size %d %x %x %x %x %x %x", pwh->lpData, pwh->dwBufferLength, pwh->dwBytesRecorded, pwh->dwUser, pwh->dwFlags, pwh->dwLoops, pwh->lpNext, pwh->reserved));
        // Snapshot before callbacks can return/reuse the caller's header.
        static volatile ULONG pcm418=0;
        ULONG seq418=__sync_fetch_and_add(&pcm418,1)+1;
        ULONG len418=pwh->dwBufferLength, flags418=pwh->dwFlags, loops418=pwh->dwLoops;
        if(OdinAudio416Enabled() && (seq418<=20 || seq418%200==0)) {
            ULONG nonzero=0, peak=0;
            const BYTE *p=(const BYTE *)pwh->lpData;
            ULONG count=len418<65536UL ? len418 : 65536UL;
            for(ULONG i=0;i<count;i++) if(p[i]) nonzero++;
            for(ULONG j=0;j+1<count;j+=2) {
                LONG v=(short)(p[j]|((ULONG)p[j+1]<<8));
                ULONG a=(ULONG)(v<0 ? -v : v);
                if(a>peak) peak=a;
            }
            wmlog("AUDIO418 PCM tick %lu write %lu len %lu checked %lu nonzeroBytes %lu peak16 %lu",GetTickCount(),seq418,len418,count,nonzero,peak);
        }
        MMRESULT rcw = dwave->write(pwh, cbwh);
        {
            ULONG c=seq418;
            if(c <= 20 || (c % 200) == 0 || rcw)
                wmlog("WINMM: waveOutWrite #%lu %p: %lu bytes, loops %lu, flags %lx -> rc %d",
                      c, hwo, len418, loops418, flags418, rcw);
        }
        return rcw;
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutReset(HWAVEOUT hwaveout)
{
  WaveOut *dwave = (WaveOut *)hwaveout;

  if(WaveOut::find(dwave) == TRUE)
  {
        wmlog("AUDIO418 reset begin tick %lu handle %p position %lu",GetTickCount(),hwaveout,dwave->getPosition());
        MMRESULT rcr = dwave->reset();
        static ULONG c = 0;
        if(++c <= 20 || (c % 200) == 0 || rcr)
            wmlog("WINMM: waveOutReset #%lu %p -> rc %d", c, hwaveout, rcr);
        return rcr;
  }
  else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutBreakLoop(HWAVEOUT hwaveout)
{
    WaveOut *dwave = (WaveOut *)hwaveout;

    dprintf(("WINMM:waveOutBreakLoop (implemented as reset) %X\n", hwaveout));
    if(WaveOut::find(dwave) == TRUE)
         return(dwave->reset());
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutClose(HWAVEOUT hwaveout)
{
    WaveOut *dwave = (WaveOut *)hwaveout;

    wmlog("WINMM: waveOutClose %p", hwaveout);

    if(WaveOut::find(dwave) == TRUE)
    {
        if(dwave->getState() == STATE_PLAYING)
            return(WAVERR_STILLPLAYING);

        delete dwave;
        return(MMSYSERR_NOERROR);
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutPause(HWAVEOUT hwaveout)
{
    WaveOut *dwave = (WaveOut *)hwaveout;

    if(WaveOut::find(dwave) == TRUE) {
        wmlog("AUDIO419 pause tick %lu handle %p",GetTickCount(),hwaveout);
        return(dwave->pause());
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutRestart(HWAVEOUT hwaveout)
{
    WaveOut *dwave = (WaveOut *)hwaveout;

    if(WaveOut::find(dwave) == TRUE) {
        wmlog("AUDIO419 restart tick %lu handle %p",GetTickCount(),hwaveout);
        return(dwave->resume());
    }
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutPrepareHeader(HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh)
{
    WaveOut *dwave = (WaveOut *)hwo;

    if(WaveOut::find(dwave) == TRUE)
    {
        if(pwh->dwFlags & WHDR_INQUEUE)
            return WAVERR_STILLPLAYING;

        pwh->dwFlags |= WHDR_PREPARED;
        pwh->dwFlags &= ~WHDR_DONE;
        pwh->lpNext   = NULL;
        return(MMSYSERR_NOERROR);
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutUnprepareHeader(HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh)
{
    WaveOut *dwave = (WaveOut *)hwo;

    if(WaveOut::find(dwave) == TRUE)
    {
        if(pwh->dwFlags & WHDR_INQUEUE)
            return WAVERR_STILLPLAYING;

        pwh->dwFlags &= ~WHDR_PREPARED;
        pwh->dwFlags |= WHDR_DONE;
        return(MMSYSERR_NOERROR);
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetPosition(HWAVEOUT hwo, LPMMTIME pmmt, UINT cbmmt)
{
  WaveOut *dwave = (WaveOut *)hwo;

    if(pmmt == NULL)
        return MMSYSERR_INVALPARAM;

    if(WaveOut::find(dwave) == TRUE)
    {
        ULONG position;

        position = dwave->getPosition();
        static volatile ULONG pos419=0;
        ULONG call419=__sync_fetch_and_add(&pos419,1)+1;
        if(OdinAudio416Enabled() && (call419<=24 || call419%200==0))
            wmlog("AUDIO419 position tick %lu handle %p type %u bytes %lu",GetTickCount(),hwo,pmmt->wType,position);
        if(position == -1) {
            return MMSYSERR_HANDLEBUSY; //todo correct error value
        }
        switch (pmmt->wType) {
        case TIME_BYTES:
            pmmt->u.cb = position;
            dprintf2(("WINMM:waveOutGetPosition: TIME_BYTES %d (%x)", position, GetCurrentTime()));
            break;
        case TIME_SAMPLES:
        {
            // Windows TIME_SAMPLES is measured in sample frames, not in
            // interleaved channel samples. Avoid 32-bit multiplication.
            ULONG frameBytes419=(dwave->getBitsPerSample()/8)*dwave->getnumChannels();
            if(!frameBytes419) return MMSYSERR_INVALPARAM;
            pmmt->u.sample = position / frameBytes419;
            dprintf2(("WINMM:waveOutGetPosition: TIME_SAMPLES %d", pmmt->u.sample));
            break;
        }
        case TIME_SMPTE:
        {
            ULONG timeval = position / (dwave->getAvgBytesPerSecond() / 1000);
            pmmt->u.smpte.hour = timeval / 108000;
            timeval -= pmmt->u.smpte.hour * 108000;
            pmmt->u.smpte.min = timeval / 1800;
            timeval -= pmmt->u.smpte.min * 1800;
            pmmt->u.smpte.sec = timeval / 30;
            timeval -= pmmt->u.smpte.sec * 30;
            pmmt->u.smpte.frame = timeval;
            pmmt->u.smpte.fps = 30;
            dprintf2(("WINMM:waveOutGetPosition: TIME_SAMPLES %d", position));
            break;
        }
        default:
            dprintf(("waveOutGetPosition: Format %d not supported ! use TIME_MS !\n", pmmt->wType));
            pmmt->wType = TIME_MS;
        case TIME_MS:
            pmmt->u.ms = position / (dwave->getAvgBytesPerSecond() / 1000);
            dprintf2(("WINMM:waveOutGetPosition: TIME_MS pos=%d ms=%d time=%d", position, pmmt->u.ms, GetCurrentTime()));
            break;
        }
        return MMSYSERR_NOERROR;
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetDevCapsA(UINT uDeviceID, LPWAVEOUTCAPSA pwoc, UINT cbwoc)
{
  { static ULONG c = 0; if(++c <= 10 || (c % 100) == 0) wmlog("WINMM: %s #%lu", "waveOutGetDevCapsA", c); }
    BOOL audio416=OdinAudio416Enabled();
    BOOL fNull=audio416 ? FALSE : (fMMPMAvailable == FALSE);

    if(!audio416 && !fNull && WaveOut::getNumDevices() == 0) {
        memset(pwoc, 0, sizeof(*pwoc));
        return MMSYSERR_NODRIVER;
    }

    // we have to fill in this thing
    pwoc->wMid = 0;                  /* manufacturer ID */
    pwoc->wPid = 0;                  /* product ID */
    pwoc->vDriverVersion = 0x0001;        /* version of the driver */
    strcpy( pwoc->szPname, fNull ? "Odin Null Audio" : "OS/2 DART Wave Out" ); /* product name */
    pwoc->dwFormats = WAVE_FORMAT_1M08 | WAVE_FORMAT_1S08 |
                      WAVE_FORMAT_1M16 | WAVE_FORMAT_1S16 |
                      WAVE_FORMAT_2M08 | WAVE_FORMAT_2S08 |
                      WAVE_FORMAT_2M16 | WAVE_FORMAT_2S16 |
                      WAVE_FORMAT_4M08 | WAVE_FORMAT_4S08 |
                      WAVE_FORMAT_4M16 | WAVE_FORMAT_4S16;

    pwoc->wChannels  = 2;             /* number of sources supported */
    pwoc->wReserved1 = 0;             /* packing */
    pwoc->dwSupport  = WAVECAPS_LRVOLUME | WAVECAPS_VOLUME;

    return MMSYSERR_NOERROR;
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetDevCapsW(UINT uDeviceID, LPWAVEOUTCAPSW pwoc, UINT cbwoc)
{
    BOOL audio416=OdinAudio416Enabled();
    BOOL fNull=audio416 ? FALSE : (fMMPMAvailable == FALSE);

    if(!audio416 && !fNull && WaveOut::getNumDevices() == 0) {
        memset(pwoc, 0, sizeof(*pwoc));
        return MMSYSERR_NODRIVER;
    }
    // we have to fill in this thing
    pwoc->wMid = 0;                  /* manufacturer ID */
    pwoc->wPid = 0;                  /* product ID */
    pwoc->vDriverVersion = 0x0001;        /* version of the driver */
    lstrcpyW(pwoc->szPname, fNull ? (LPCWSTR)L"Odin Null Audio" : (LPCWSTR)L"OS/2 DART Wave Out"); /* product name */
    pwoc->dwFormats = WAVE_FORMAT_1M08 | WAVE_FORMAT_1S08 |
                      WAVE_FORMAT_1M16 | WAVE_FORMAT_1S16 |
                      WAVE_FORMAT_2M08 | WAVE_FORMAT_2S08 |
                      WAVE_FORMAT_2M16 | WAVE_FORMAT_2S16 |
                      WAVE_FORMAT_4M08 | WAVE_FORMAT_4S08 |
                      WAVE_FORMAT_4M16 | WAVE_FORMAT_4S16;

    pwoc->wChannels  = 2;             /* number of sources supported */
    pwoc->wReserved1 = 0;             /* packing */
    pwoc->dwSupport  = WAVECAPS_LRVOLUME | WAVECAPS_VOLUME;

    return MMSYSERR_NOERROR;
}
/******************************************************************************/
/******************************************************************************/
UINT WINAPI waveOutGetNumDevs()
{
  { static ULONG c = 0; if(++c <= 10 || (c % 100) == 0) wmlog("WINMM: %s #%lu", "waveOutGetNumDevs", c); }
  if(OdinAudio416Enabled()) return 1;    // defer native probe until playback
  if(fMMPMAvailable == FALSE) return 1;    // silent null device

  return WaveOut::getNumDevices();
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetErrorTextA(MMRESULT wError, LPSTR lpText, UINT cchText)
{
    const char * theMsg = getWinmmMsg( wError );
    if(theMsg) {
        strncpy( lpText, theMsg, cchText );
    }
    else
    {
        char errMsg[100];
        sprintf( errMsg, "Unknown error number %d", wError );
        strncpy( lpText, errMsg, cchText );
    }
    return MMSYSERR_NOERROR;
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetErrorTextW(MMRESULT wError, LPWSTR lpText, UINT cchText)
{
    const char * theMsg = getWinmmMsg( wError );
    if(theMsg) {
        AsciiToUnicodeN( theMsg, lpText, cchText );
    }
    else
    {
        char errMsg[100];
        sprintf( errMsg, "Unknown error number %d", wError );
        AsciiToUnicodeN( errMsg, lpText, cchText );
    }
    return MMSYSERR_NOERROR;
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetID(HWAVEOUT hwo, LPUINT puDeviceID)
{
    WaveOut *dwave = (WaveOut *)hwo;
    if(WaveOut::find(dwave) == TRUE)
    {
        *puDeviceID = 1;
        return MMSYSERR_NOERROR;
    }
    else  return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetPitch(HWAVEOUT hwo, LPDWORD pdwPitch)
{
    WaveOut *dwave = (WaveOut *)hwo;
    if(WaveOut::find(dwave) == TRUE)
        return MMSYSERR_NOTSUPPORTED;
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutSetPitch(HWAVEOUT hwo, DWORD dwPitch)
{
    WaveOut *dwave = (WaveOut *)hwo;
    if(WaveOut::find(dwave) == TRUE)
         return MMSYSERR_NOTSUPPORTED;
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetVolume(HWAVEOUT hwo, LPDWORD pdwVolume)
{
  { static ULONG c = 0; if(++c <= 10 || (c % 100) == 0) wmlog("WINMM: %s #%lu", "waveOutGetVolume", c); }
    WaveOut *dwave = (WaveOut *)hwo;
    if(WaveOut::find(dwave) == TRUE)
    {
        if(pdwVolume!=NULL)
            *pdwVolume=dwave->getVolume();
        return MMSYSERR_NOERROR;
    }
    else return MMSYSERR_NOERROR;
//    return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutSetVolume(HWAVEOUT hwo, DWORD dwVolume)
{
  { static ULONG c = 0; if(++c <= 10 || (c % 100) == 0) wmlog("WINMM: %s #%lu", "waveOutSetVolume", c); }
    WaveOut *dwave = (WaveOut *)hwo;
    if(WaveOut::find(dwave) == TRUE)
    {
        return(dwave->setVolume(dwVolume));
    }
    if(hwo == NULL) {
        WaveOut::setDefaultVolume(dwVolume);
    }
    return MMSYSERR_NOERROR;
//    return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutGetPlaybackRate(HWAVEOUT hwo, LPDWORD pdwRate)
{
    WaveOut *dwave = (WaveOut *)hwo;

    dprintf(("waveOutGetPlaybackRate: NOT IMPLEMENTED!!"));
    if(WaveOut::find(dwave) == TRUE)
    {
        return MMSYSERR_NOTSUPPORTED;
    }
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutSetPlaybackRate(HWAVEOUT hwo, DWORD dwRate)
{
    WaveOut *dwave = (WaveOut *)hwo;

    dprintf(("waveOutSetPlaybackRate: NOT IMPLEMENTED!!"));
    if(WaveOut::find(dwave) == TRUE)
    {
        return MMSYSERR_NOTSUPPORTED;
    }
    else return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/
MMRESULT WINAPI waveOutMessage(HWAVEOUT hwo, UINT uMsg, DWORD dw1, DWORD dw2)
{
    WaveOut *dwave = (WaveOut *)hwo;

    dprintf(("waveOutMessage: NOT IMPLEMENTED!!"));
    if(WaveOut::find(dwave) == TRUE)
    {
        return MMSYSERR_NOTSUPPORTED;
    }
    else
        return(MMSYSERR_INVALHANDLE);
}
/******************************************************************************/
/******************************************************************************/


