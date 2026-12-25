/* $Id: waveoutdart.cpp,v 1.24 2004-03-16 11:20:40 sandervl Exp $ */

/*
 * Wave playback class (DART)
 *
 * Copyright 1998-2001 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 * Note:
 * 2000/11/24 PH MCI_MIXSETUP_PARMS->pMixWrite does alter FS: selector!
 * TODO: mulaw, alaw & adpcm
 *
 */

/******************************************************************************/
// Includes
/******************************************************************************/

#define  INCL_BASE
#define  INCL_OS2MM
#define  INCL_DOSPROCESS
#define  INCL_DOSMISC
#include <os2wrap.h>   //Odin32 OS/2 api wrappers
#include <os2mewrap.h> //Odin32 OS/2 MMPM/2 api wrappers
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#define  OS2_ONLY
#include <win32api.h>
#include <wprocess.h>

#include "misc.h"
#include "waveoutdart.h"
#include "initterm.h"

#define DBG_LOCALLOG    DBG_waveoutdart
#include "dbglocal.h"

/******************************************************************************/

#ifndef min
#define min(a, b) ((a > b) ? b : a)
#endif

#ifndef max
#define max(a, b) ((a > b) ? a : b)
#endif

LONG APIENTRY WaveOutHandler(ULONG ulStatus, PMCI_MIX_BUFFER pBuffer, ULONG ulFlags);

#define DART_BUFCNT     64
#define DART_BUFSIZE    4096

/******************************************************************************/

//#define DEBUG_DUMP_PCM
#ifdef DEBUG_DUMP_PCM
#include <stdio.h>

typedef struct {
	int bits;
	int rate;
	int format;
	int numchan;
} REC_STRUCT;

FILE *pcmfile = NULL;
#endif

/******************************************************************************/

void wmlog(const char *fmt, ...);   // mci.cpp (WINMM_LOG)

static BOOL fFixedWaveBufferSize = FALSE;
static ULONG dartTick418()
{
    ULONG tick=0;
    DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&tick,sizeof(tick));
    return tick;
}

/* Patch 585 (only with ODIN_VIZSTAT=1): Z:\\ODINAUD.LOG, every 5 s while sound is played.
 * wall: ms since the last line, played: ms of program data that DART has finished in that time,
 * silent: buffers with silence, late: DART stream errors, wait: ms of program data not yet played (least, most),
 * gap: longest time between two finished DART buffers, len/dart: bytes of a header and of a DART buffer */
struct Aud585 { void *who; ULONG t0, played, silent, late, minQ, maxQ, gap, lastDone, writes; };
static Aud585 aud585;
static int aud585On()
{
    static int on=-1;
    if(on<0) {
        USHORT sel=RestoreOS2FS();
        const char *e=getenv("ODIN_VIZSTAT");
        on=(e && *e=='1') ? 1 : 0;
        SetFS(sel);
    }
    return on;
}
static ULONG aud585Num(char *b, ULONG n, const char *name, ULONG v)
{
    char d[12]; int k=0;
    while(*name) b[n++]=*name++;
    b[n++]=' ';
    do { d[k++]=(char)('0'+v%10); v/=10; } while(v);
    while(k) b[n++]=d[--k];
    b[n++]=' ';
    return n;
}
static void aud585Write(char *b, ULONG n)
{
    HFILE hf; ULONG act=0, at=0, wr=0;
    if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINAUD.LOG",&hf,&act,0,0,OPEN_ACTION_OPEN_IF_EXISTS|OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY|OPEN_SHARE_DENYNONE,NULL)) return;
    DosSetFilePtr(hf,0,FILE_END,&at);
    DosWrite(hf,b,n,&wr);
    DosClose(hf);
}

/******************************************************************************/
// ODIN_waveOutSetFixedBuffers
//
// Tell WINMM to use DART buffers of the same size as the first buffer delivered
// by waveOutWrite
//
// NOTE: This will only work in very specific cases; it is not a good general
//       purpose solution.
// 
/******************************************************************************/

void WIN32API ODIN_waveOutSetFixedBuffers()
{
    fFixedWaveBufferSize = TRUE;
}

/******************************************************************************/
/******************************************************************************/

DartWaveOut::DartWaveOut(LPWAVEFORMATEX pwfx, ULONG fdwOpen, ULONG nCallback, ULONG dwInstance)
                  : WaveOut(pwfx, fdwOpen, nCallback, dwInstance)
{
    DeviceId        = 0;
    fMixerSetup     = FALSE;
    fShared422      = FALSE;
    fAcquired422    = FALSE;
    fOpened422      = FALSE;
    fUnderrun       = FALSE;
    curFillBuf      = 0;
    curPlayBuf      = 0;
    curFillPos      = 0;
    curPlayPos      = 0;
    ulBufSize       = DART_BUFSIZE;
    ulBufCount      = DART_BUFCNT;
    bytesPlayed     = 0;
    bytesCopied     = 0;
    bytesReturned   = 0;
    ulUnderrunBase  = 0;
    mixHandle       = 0;
    curhdr          = NULL;
    pmixWriteProc   = 0;
    MixBuffer       = 0;
    BufferParms     = 0;
    fStreaming      = FALSE;
    probeActive419=probeDone419=probeErrors419=probeDuplicate419=0;
    probeCount419=0;
    memset((void*)probeSeen419,0,sizeof(probeSeen419));
    USHORT fs418=RestoreOS2FS();
    const char *mode418=getenv("ODIN_AUDIO418");
    BOOL disable418=mode418 && !strcmp(mode418,"0");
    SetFS(fs418);
    fPlayedDone418=OdinAudio416Enabled() && !disable418 && ((fdwOpen & 0x00070000UL)==0x00050000UL);
    wmlog("AUDIO418 event playback completion %d flags %lx",fPlayedDone418,fdwOpen);
    ulInFlight      = 0;
    ulHdrsFilled    = 0;
    ulHdrsReturned  = 0;
    ulSilentBufs    = 0;
    ulGen           = 0;
    ulHandlerCalls  = 0;
    ulUnderruns     = 0;
    ulStarts        = 0;
    ulLastErr       = 0;
    ulInDart        = 0;
    ulBytesQueued   = 0;
    ulMaxDepth      = 0;
    memset(aFillCnt, 0, sizeof(aFillCnt));
    memset(aRealBytes, 0, sizeof(aRealBytes));
}

/******************************************************************************/
/******************************************************************************/

DartWaveOut::~DartWaveOut()
{
    MCI_GENERIC_PARMS GenericParms = {0};

    logStats("close");
    // waveOutClose after the last WOM_DONE: the data is still in the DART
    // queue (headers go back when queued), let it play out (max 0.5 s)
    for (int w = 0; w < 25 && fStreaming && bytesPlayed < bytesCopied; w++)
        DosSleep(20);
    State = STATE_STOPPED;
    wmutex.enter();
    fStreaming = FALSE;          // the DART handler must not refill any more
    ulGen++;
    wmutex.leave();

#ifdef DEBUG_DUMP_PCM
    if (pcmfile) fclose(pcmfile);
#endif

    if (DeviceId) {
        // Do not stop a device on which this instance never allocated buffers:
        // in particular an unsuccessful open must not disturb another stream.
        if (fMixerSetup) {
            APIRET stopRc = mymciSendCommand(DeviceId, MCI_STOP,
                                MCI_WAIT, (PVOID)&GenericParms, 0);
            APIRET freeRc = mymciSendCommand(DeviceId, MCI_BUFFER,
                                MCI_WAIT | MCI_DEALLOCATE_MEMORY,
                                (PVOID)BufferParms, 0);
            wmlog("AUDIO422 cleanup device %u this %p stop %lu free %lu",
                  (unsigned)DeviceId, this, stopRc, freeRc);
        }

        APIRET closeRc = mymciSendCommand(DeviceId, MCI_CLOSE,
                            MCI_WAIT, (PVOID)&GenericParms, 0);
        wmlog("AUDIO422 close device %u this %p shared %d rc %lu",
              (unsigned)DeviceId, this, fShared422, closeRc);

        if (fOpened422)
            callback(WOM_CLOSE, 0, 0);
    }

    if (MixBuffer)
        free(MixBuffer);
    if (BufferParms)
        free(BufferParms);
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::open()
{
    MCI_AMP_OPEN_PARMS AmpOpenParms;
    MCI_GENERIC_PARMS  GenericParms = {0};
    MCI_MIXSETUP_PARMS MixSetupParms;
    APIRET rc;

    MixBuffer     = (MCI_MIX_BUFFER *)malloc(ulBufCount*sizeof(MCI_MIX_BUFFER));
    BufferParms   = (MCI_BUFFER_PARMS *)malloc(sizeof(MCI_BUFFER_PARMS));
    if (!MixBuffer || !BufferParms) {
        dprintf(("ERROR: malloc failed!!"));
        return MMSYSERR_NOMEM;
    }

    // Setup the open structure, then open the device
    memset(&AmpOpenParms, 0, sizeof(AmpOpenParms));
    AmpOpenParms.usDeviceID = 0;
    AmpOpenParms.pszDeviceType = (PSZ)MCI_DEVTYPE_AUDIO_AMPMIX;

    wmlog("AUDIO416 DART MCI_OPEN begin");
    rc = mymciSendCommand(0, MCI_OPEN,
                          MCI_WAIT | MCI_OPEN_TYPE_ID | MCI_OPEN_SHAREABLE,
                          (PVOID)&AmpOpenParms, 0);
    wmlog("AUDIO416 DART MCI_OPEN end rc %lu",rc);
    if (LOUSHORT(rc) != MCIERR_SUCCESS) {
        dprintf(("MCI_OPEN failed\n"));
        mciError(rc);
        return MMSYSERR_NODRIVER;
    }
    DeviceId = AmpOpenParms.usDeviceID;

    // The GAMEPORT shared DART path performs MIXSETUP immediately after
    // MCI_OPEN_SHAREABLE. Do not exclusively acquire a browser audio stream:
    // other streams may be opened at the same time (even by a single tab).
    {
        USHORT sel = RestoreOS2FS();
        const char *opt = getenv("ODIN_DART_SHARED422");
        BOOL legacy = opt && !strcmp(opt, "0");
        SetFS(sel);
        fShared422 = OdinAudio416Enabled() && !legacy;
    }
    wmlog("AUDIO422 shared mode %d device %u this %p", fShared422,
          (unsigned)DeviceId, this);
    if (!fShared422) {
        wmlog("AUDIO416 DART ACQUIRE begin");
        rc = mymciSendCommand(DeviceId, MCI_ACQUIREDEVICE,
                              MCI_EXCLUSIVE_INSTANCE,
                              (PVOID)&GenericParms, 0);
        wmlog("AUDIO416 DART ACQUIRE end rc %lu",rc);
        if (LOUSHORT(rc) != MCIERR_SUCCESS) {
            dprintf(("MCI_ACQUIREDEVICE failed\n"));
            mciError(rc);
            return MMSYSERR_NOTENABLED;
        }
        fAcquired422 = TRUE;
    }
    dprintf(("bps %d, sps %d chan %d\n", BitsPerSample, SampleRate, nChannels));

    // Setup the mixer for playback of wave data
    memset(&MixSetupParms, 0, sizeof(MixSetupParms));
    MixSetupParms.ulBitsPerSample = BitsPerSample;
    MixSetupParms.ulSamplesPerSec = SampleRate;
    MixSetupParms.ulFormatTag     = MCI_WAVE_FORMAT_PCM;
    MixSetupParms.ulChannels      = nChannels;
    MixSetupParms.ulFormatMode    = MCI_PLAY;
    MixSetupParms.ulDeviceType    = MCI_DEVTYPE_WAVEFORM_AUDIO;
    MixSetupParms.pmixEvent       = WaveOutHandler;

    wmlog("AUDIO416 DART MIXSETUP begin %lu Hz %lu bits %lu channels",
          SampleRate,BitsPerSample,nChannels);
    rc = mymciSendCommand(DeviceId, MCI_MIXSETUP,
                          MCI_WAIT | MCI_MIXSETUP_INIT,
                          (PVOID)&MixSetupParms, 0);
    wmlog("AUDIO416 DART MIXSETUP end rc %lu",rc);

    if (LOUSHORT(rc) != MCIERR_SUCCESS) {
        mciError(rc);
        if (fAcquired422) {
            mymciSendCommand(DeviceId, MCI_RELEASEDEVICE,
                             MCI_WAIT,
                             (PVOID)&GenericParms, 0);
            fAcquired422 = FALSE;
        }
        return MMSYSERR_NOTSUPPORTED;
    }

    // Save the mixer handle & the ptr to the write proc.
    mixHandle     = MixSetupParms.ulMixHandle;
    wmlog("AUDIO422 mixer device %u this %p handle %lu shared %d",
          (unsigned)DeviceId, this, mixHandle, fShared422);
    pmixWriteProc = MixSetupParms.pmixWrite;
    if(!pmixWriteProc) {
        wmlog("AUDIO416 DART MIXSETUP missing write callback");
        return MMSYSERR_NOTSUPPORTED;
    }

#ifdef DEBUG_DUMP_PCM
    REC_STRUCT recinfo;

    pcmfile = fopen("dartpcm.dat", "wb");
    recinfo.bits = BitsPerSample;
    recinfo.rate = SampleRate;
    recinfo.format = MCI_WAVE_FORMAT_PCM;
    recinfo.numchan = nChannels;
    fwrite(&recinfo, sizeof(recinfo), 1, pcmfile);
#endif

    setVolume(volume);
    // Optional independent one-shot native probe. The client has not
    // received WOM_OPEN yet, so it cannot queue headers during the test.
    if(OdinAudio416Enabled()) {
        USHORT fs419=RestoreOS2FS();
        const char *opt419=getenv("ODIN_TONE419");
        BOOL want419=opt419 && !strcmp(opt419,"1");
        SetFS(fs419);
        static volatile ULONG once419=0;
        if(want419 && BitsPerSample==16 && (nChannels==1 || nChannels==2) &&
           SampleRate>=8000 && SampleRate<=48000 &&
           __sync_bool_compare_and_swap(&once419,0,1)) {
            MMRESULT probeResult419=probe419();
            if(probeResult419!=MMSYSERR_NOERROR) return probeResult419;
        }
    }
    fOpened422 = TRUE;
    callback(WOM_OPEN, 0, 0);

    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

// Generate a quiet 440 Hz triangle tone, fade in/out, directly into native
// DART buffers. No application PCM, WOM_DONE notifications or audio refill.
MMRESULT DartWaveOut::probe419()
{
    const ULONG oldSize=ulBufSize, oldCount=ulBufCount;
    ulBufSize=8192;
    MMRESULT rc=initBuffers();
    if(rc!=MMSYSERR_NOERROR) {
        wmlog("AUDIO419 PROBE buffer init failed rc %lu",(ULONG)rc);
        return rc;
    }
    fMixerSetup=TRUE;
    ULONG frames=0, wanted=(ULONG)SampleRate/4, frameBytes=(ULONG)nChannels*2;
    ULONG phase=0, ramp=(ULONG)SampleRate/100;
    probeDone419=probeErrors419=probeDuplicate419=0;
    memset((void*)probeSeen419,0,sizeof(probeSeen419));
    probeCount419=0;
    while(probeCount419<ulBufCount && frames<wanted) {
        PMCI_MIX_BUFFER b=&MixBuffer[probeCount419];
        unsigned char *p=(unsigned char*)b->pBuffer;
        ULONG len=b->ulBufferLength;
        if(!p || !len || len%frameBytes) break;
        memset(p,0,len);
        for(ULONG off=0;off<len && frames<wanted;off+=frameBytes,frames++) {
            LONG x=(LONG)((phase*12000UL)/(ULONG)SampleRate);
            LONG sample=x<6000 ? x-3000 : 9000-x;
            ULONG envelope=ramp;
            if(frames<envelope) envelope=frames;
            if(wanted-frames-1<envelope) envelope=wanted-frames-1;
            if(ramp) sample=sample*(LONG)envelope/(LONG)ramp;
            USHORT pcm=(USHORT)(short)sample;
            for(int ch=0;ch<nChannels;ch++) {
                p[off+2*ch]=(unsigned char)pcm;
                p[off+2*ch+1]=(unsigned char)(pcm>>8);
            }
            phase+=440; if(phase>=(ULONG)SampleRate) phase-=(ULONG)SampleRate;
        }
        probeCount419++;
    }
    wmlog("AUDIO419 PROBE begin tick %lu rate %d channels %d buffers %lu frames %lu",dartTick418(),SampleRate,nChannels,probeCount419,frames);
    LONG writeRc=-1;
    ULONG start=dartTick418();
    if(probeCount419) {
        __sync_lock_test_and_set(&probeActive419,1);
        USHORT sel=RestoreOS2FS();
        writeRc=pmixWriteProc(mixHandle,MixBuffer,probeCount419);
        RestoreOS2FS();
        SetFS(sel);
        // Bounded wait: no refill or silence loop in the independent probe.
        for(ULONG w=0;w<100 && !writeRc && probeDone419<probeCount419 && !probeErrors419;w++) DosSleep(10);
        // Some drivers return descriptors ahead of the actual speaker output.
        // Give the nominal tone duration time to elapse before issuing STOP.
        ULONG nominal=frames*1000UL/(ULONG)SampleRate+40;
        ULONG elapsed=dartTick418()-start;
        if(!writeRc && !probeErrors419 && elapsed<nominal) DosSleep(nominal-elapsed);
    }
    ULONG done=probeDone419, errors=probeErrors419;
    wmlog("AUDIO419 PROBE before stop tick %lu elapsed %lu submitRC %ld completed %lu/%lu errors %lu duplicates %lu",dartTick418(),dartTick418()-start,writeRc,done,probeCount419,errors,(ULONG)probeDuplicate419);
    MCI_GENERIC_PARMS gp={0};
    APIRET stopRc=mymciSendCommand(DeviceId,MCI_STOP,MCI_WAIT,&gp,0);
    __sync_lock_release(&probeActive419);
    if(LOUSHORT(stopRc)!=MCIERR_SUCCESS) {
        wmlog("AUDIO419 PROBE stop failed %lu",stopRc);
        return MMSYSERR_NOTSUPPORTED; // destructor owns the allocated buffers
    }
    APIRET freeRc=mymciSendCommand(DeviceId,MCI_BUFFER,MCI_WAIT|MCI_DEALLOCATE_MEMORY,BufferParms,0);
    wmlog("AUDIO419 PROBE end stopRC %lu freeRC %lu postStopDone %lu",stopRc,freeRc,(ULONG)probeDone419);
    if(LOUSHORT(freeRc)!=MCIERR_SUCCESS) return MMSYSERR_NOTSUPPORTED;
    fMixerSetup=FALSE;
    ulBufCount=oldCount; ulBufSize=oldSize;
    ulInDart=ulInFlight=ulMaxDepth=0;
    ulHandlerCalls=ulUnderruns=ulLastErr=0;
    memset(MixBuffer,0,oldCount*sizeof(*MixBuffer));
    memset(BufferParms,0,sizeof(*BufferParms));
    return MMSYSERR_NOERROR;
}

void DartWaveOut::logStats(const char *where)
{
    wmlog("WINMM: DART %s %p: %lu starts, %lu buffer callbacks, %lu underruns (last err %lx), "
          "%lu bufs with silence, headers filled %lu returned %lu, %d queued, streaming %d, state %d, "
          "%lu min / %lu max queued, %lu in DART x %lu bytes",
          where, this, ulStarts, ulHandlerCalls, ulUnderruns, ulLastErr, ulSilentBufs,
          ulHdrsFilled, ulHdrsReturned, queuedbuffers, fStreaming, State,
          ulInFlight, ulMaxDepth, ulInDart, (fMixerSetup && MixBuffer) ? MixBuffer[0].ulBufferLength : 0);
}

MMRESULT DartWaveOut::write(LPWAVEHDR pwh, UINT cbwh)
{
    APIRET rc;

    ULONG len585 = pwh->dwBufferLength;     // the program may reuse the header early
    pwh->lpNext = NULL;
    pwh->reserved = 0;

    // Set up the BufferParms data structure and allocate
    // device buffers from the Amp-Mixer
    if (fMixerSetup == FALSE)
    {
        ulBufSize = pwh->dwBufferLength;
        if (!ulBufSize || ulBufSize > 0x10000)
            return MMSYSERR_INVALPARAM;

        rc = initBuffers();
        if (rc != MMSYSERR_NOERROR)
            return rc;

        fMixerSetup = TRUE;
    }

    wmutex.enter();
    queuedbuffers++;

    if (wavehdr) {
        WAVEHDR *chdr = wavehdr;
        while (chdr->lpNext)
            chdr = chdr->lpNext;
        chdr->lpNext = pwh;
    }
    else wavehdr = pwh;
    if (curhdr == NULL)
        curhdr = pwh;
    ulBytesQueued += pwh->dwBufferLength;

    if (State == STATE_PAUSED) {     // waveOutPause: queue only
        wmutex.leave();
        return MMSYSERR_NOERROR;
    }
    {
        static ULONG c = 0;
        if ((++c % 100) == 0 || c <= 3) {
            wmutex.leave();
            logStats("write");
            wmutex.enter();
        }
    }
    State = STATE_PLAYING;

    if (!fStreaming) {
        // start the stream (no handler can run yet)
        curPlayBuf = curFillBuf = 0;
        ulInDart   = 0;
        fStreaming = TRUE;
        ulStarts++;
    }
    // hand the new data to DART right here: the header goes back in this
    // thread (patch 128 behaviour, FS98 setup and MTM sound fine with it)
    {
        ULONG first, n = topUp(&first);
        wmutex.leave();
        writeBufs(first, n);
    }
    if(aud585On()) {
        ULONG now=dartTick418(), bps=getAvgBytesPerSecond(), wait, n=0;
        char  b[320];
        if(!bps) bps=1;
        wmutex.enter();
        Aud585 *a=&aud585;
        wait=(ULONG)((double)(ulBytesQueued-bytesPlayed)*1000.0/bps);
        if(a->who!=this || bytesPlayed<a->played) {
            memset(a,0,sizeof(*a));
            a->who=this; a->t0=now; a->played=bytesPlayed; a->silent=ulSilentBufs; a->late=ulUnderruns;
            a->minQ=a->maxQ=wait;
        }
        a->writes++;
        if(wait<a->minQ) a->minQ=wait;
        if(wait>a->maxQ) a->maxQ=wait;
        if(now-a->t0>=5000) {
            n=aud585Num(b,n,"AUD tick",now);
            n=aud585Num(b,n,"wall",now-a->t0);
            n=aud585Num(b,n,"played",(ULONG)((double)(bytesPlayed-a->played)*1000.0/bps));
            n=aud585Num(b,n,"silent",ulSilentBufs-a->silent);
            n=aud585Num(b,n,"late",ulUnderruns-a->late);
            n=aud585Num(b,n,"waitmin",a->minQ);
            n=aud585Num(b,n,"waitmax",a->maxQ);
            n=aud585Num(b,n,"gap",a->gap);
            n=aud585Num(b,n,"writes",a->writes);
            n=aud585Num(b,n,"len",len585);
            n=aud585Num(b,n,"dart",MixBuffer[0].ulBufferLength);
            n=aud585Num(b,n,"depth",ulInFlight);
            n=aud585Num(b,n,"most",ulMaxDepth);
            n=aud585Num(b,n,"rate",bps);
            b[n++]=13; b[n++]=10;
            a->t0=now; a->played=bytesPlayed; a->silent=ulSilentBufs; a->late=ulUnderruns;
            a->minQ=a->maxQ=wait; a->gap=0; a->writes=0;
        }
        wmutex.leave();
        if(n) {
            USHORT sel=RestoreOS2FS();
            aud585Write(b,n);
            SetFS(sel);
        }
    }
    return MMSYSERR_NOERROR;
}

/******************************************************************************/
// Hand buffers to DART: every complete buffer of game data (up to all DART
// buffers, so long sounds are queued deep and VirtualBox audio does not run
// dry), and silence only as far as needed to keep ulInFlight buffers queued.
// DART on VirtualBox repeats old buffers when it runs dry, so it must never.
// wmutex held; buffers are written in ring order.
/******************************************************************************/
ULONG DartWaveOut::topUp(ULONG *pFirst)
{
    ULONG len, avail, n = 0;

    *pFirst = curFillBuf;
    if (!fStreaming || State == STATE_PAUSED)
        return 0;
    while (ulInDart < ulMaxDepth)
    {
        len   = MixBuffer[curFillBuf].ulBufferLength;
        avail = ulBytesQueued - bytesCopied;
        if (avail < len && ulInDart >= ulInFlight)
            break;                    // wait for more data, enough is queued
        fillMixBuffer(curFillBuf);
        ulInDart++;
        n++;
        if (++curFillBuf >= ulBufCount)
            curFillBuf = 0;
    }
    // A header goes back as soon as its data is in the DART queue: the program
    // keeps its own queue (Monster Truck Madness: 3 x 140 ms) and refills it
    // on WOM_DONE; waiting for the end of playback as well would add the
    // DART queue to that and starve it (gaps, stutter).
    if (!fPlayedDone418) returnHeaders(ulHdrsFilled);
    return n;
}

/******************************************************************************/
// Give filled buffers to DART. Never with wmutex held: DART may wait for its
// own thread, which can be waiting for wmutex in the handler (FS98 setup: the
// second sound hung in waveOutWrite). Two threads may hand over their buffers
// in swapped order now and then; that only swaps two 60 ms pieces.
/******************************************************************************/
void DartWaveOut::writeBufs(ULONG first, ULONG n)
{
    USHORT selTIB = RestoreOS2FS(); // save current FS selector
    while (n) {
        ULONG k = ulBufCount - first;   // contiguous up to the end of the ring
        if (k > n) k = n;
        LONG wr418=pmixWriteProc(mixHandle, &MixBuffer[first], k);
        static volatile ULONG calls418=0;
        ULONG call418=__sync_fetch_and_add(&calls418,1);
        RestoreOS2FS(); // pmixWriteProc may change FS
        if(call418<16 || call418%200==0)
            wmlog("AUDIO418 DART submit tick %lu first %lu count %lu rc %ld",dartTick418(),first,k,wr418);
        n -= k;
        first = 0;
    }
    SetFS(selTIB);
}

/******************************************************************************/
// Copy the next game data into DART buffer i, the rest is silence.
// wmutex held.
/******************************************************************************/
void DartWaveOut::fillMixBuffer(ULONG i)
{
    char  *pDst = (char *)MixBuffer[i].pBuffer;
    ULONG  len  = MixBuffer[i].ulBufferLength;
    ULONG  pos  = 0, cb;

    while (pos < len && curhdr) {
        cb = min(len - pos, (ULONG)curhdr->dwBufferLength - curFillPos);
        memcpy(pDst + pos, curhdr->lpData + curFillPos, cb);
        pos        += cb;
        curFillPos += cb;
        if (curFillPos >= curhdr->dwBufferLength) {
            curFillPos = 0;
            curhdr->reserved = WHDR_DONE;   // copied, returned once played
            ulHdrsFilled++;
            curhdr = curhdr->lpNext;
        }
    }
    if (pos < len) {
        memset(pDst + pos, (BitsPerSample == 8) ? 0x80 : 0, len - pos);
        ulSilentBufs++;
    }
    aRealBytes[i] = pos;
    aFillCnt[i]   = ulHdrsFilled;
    bytesCopied  += pos;
}

/******************************************************************************/
// Give the headers back whose data has been played completely. wmutex held
// on entry and exit; released around the callbacks.
/******************************************************************************/
void DartWaveOut::returnHeaders(ULONG upTo)
{
    WAVEHDR *whdr;

    while (wavehdr && (LONG)(upTo - ulHdrsReturned) > 0) {
        whdr    = wavehdr;
        wavehdr = whdr->lpNext;
        whdr->lpNext    = NULL;
        whdr->dwFlags  &= ~WHDR_INQUEUE;
        whdr->dwFlags  |= WHDR_DONE;
        whdr->reserved  = 0;
        ulHdrsReturned++;
        queuedbuffers--;
        bytesReturned += whdr->dwBufferLength;
        if (wavehdr == NULL)
            State = STATE_STOPPED;   // nothing queued: waveOutClose may close
        ULONG gen418=ulGen;
        if(fPlayedDone418) {
            // EVENT uses SetEvent, not arbitrary application code. Keep the
            // queue locked until the notification has been sent.
            static volatile ULONG done418=0;
            if(__sync_fetch_and_add(&done418,1)<16)
                wmlog("AUDIO418 WOM_DONE tick %lu played header %p bytes %lu",dartTick418(),whdr,bytesPlayed);
            callback(WOM_DONE, (ULONG)whdr, 0);
        } else {
            wmutex.leave();
            callback(WOM_DONE, (ULONG)whdr, 0);
            wmutex.enter();
            if(gen418!=ulGen) return;
        }
    }
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::initBuffers()
{
    APIRET rc;
    MCI_GENERIC_PARMS  GenericParms = {0};
    int orgbufsize = ulBufSize;  // on entry, ulBufSize == pwh->dwBufferLength

#if 1
    //by default we need to select a small enough buffer
    //to be able to signal buffer completion in time 
    if (fFixedWaveBufferSize == FALSE) 
    {
        int consumerate = getAvgBytesPerSecond();
        int minbufsize = consumerate/16;   // 62 ms

        ulBufSize /= 2;
        minbufsize &= ~3;            // whole sample frames
        ulBufSize  &= ~3;
        if (minbufsize < 256) minbufsize = 256;
        if (ulBufSize > minbufsize) {
            dprintf(("set buffer size to %d bytes (org size = %d)", minbufsize, orgbufsize));
            ulBufSize = minbufsize;
        }
    }
#else
    if (ulBufSize < 512 || ulBufSize > 1024)
        ulBufSize = 1024;
#endif

    dprintf(("buffer setup - WAVE size = %d, DART size = %d\n",
             orgbufsize, ulBufSize));

    // Initialize native structures like GAMEPORT; malloc does not zero them.
    memset(BufferParms, 0, sizeof(*BufferParms));
    memset(MixBuffer, 0, ulBufCount*sizeof(*MixBuffer));
    BufferParms->ulStructLength = sizeof(*BufferParms);
    for (ULONG i = 0; i < ulBufCount; i++)
        MixBuffer[i].ulStructLength = sizeof(*MixBuffer);
    BufferParms->ulNumBuffers = ulBufCount;
    BufferParms->ulBufferSize = ulBufSize;
    BufferParms->pBufList     = MixBuffer;

    wmlog("AUDIO416 DART BUFFER begin %lu x %lu",ulBufCount,ulBufSize);
    rc = mymciSendCommand(DeviceId, MCI_BUFFER,
                        MCI_WAIT | MCI_ALLOCATE_MEMORY,
                        (PVOID)BufferParms, 0);
    wmlog("AUDIO416 DART BUFFER end rc %lu",rc);
    wmlog("AUDIO422 buffer device %u this %p shared %d rc %lu",
          (unsigned)DeviceId, this, fShared422, rc);

    if (LOUSHORT(rc) != MCIERR_SUCCESS) {
        mciError(rc);
        if (fAcquired422) {
            mymciSendCommand(DeviceId, MCI_RELEASEDEVICE,
                             MCI_WAIT,
                             (PVOID)&GenericParms, 0);
            fAcquired422 = FALSE;
        }
        return MMSYSERR_NOTSUPPORTED;
    }

    // DART may not have allocated all the buffers requested.
    ulBufCount = BufferParms->ulNumBuffers;
    if (ulBufCount > 64) ulBufCount = 64;
    if (!ulBufCount) {
        wmlog("AUDIO416 DART BUFFER returned no buffers");
        return MMSYSERR_NOTSUPPORTED;
    }

    // DART queue: at least ~190 ms (silence if the program is late, DART
    // under VirtualBox repeats old buffers when it runs dry), at most ~380 ms
    // of program data (more would only add latency)
    {
        ULONG ulLen = MixBuffer[0].ulBufferLength ? MixBuffer[0].ulBufferLength : ulBufSize;
        ULONG bps   = getAvgBytesPerSecond();
        ULONG want  = (bps * 19 / 100 + ulLen - 1) / ulLen;
        ULONG most  = (bps * 38 / 100 + ulLen - 1) / ulLen;
        if (want < 3) want = 3;
        if (most < want + 2) most = want + 2;
        if (most > ulBufCount) most = ulBufCount;
        if (want > most) want = most;
        if(fPlayedDone418) {
            // Chromium maintains its own three-header queue. Do not put
            // ~190 ms of silence ahead of the subsequent real headers.
            want=2; most=6;
            if(most>ulBufCount) most=ulBufCount;
            if(want>most) want=most;
        }
        ulInFlight = want;
        ulMaxDepth = most;
        wmlog("AUDIO418 DART depth min %lu max %lu",want,most);
    }

    for (int i = 0; i < ulBufCount; i++) {
        MixBuffer[i].ulUserParm = (ULONG)this;
        memset(MixBuffer[i].pBuffer, 0, MixBuffer[i].ulBufferLength);
    }
    dprintf(("Dart opened, bufsize = %d\n", MixBuffer[0].ulBufferLength));

    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::pause()
{
    MCI_GENERIC_PARMS  GenericParms = {0};

    dprintf(("WINMM: DartWaveOut::pause"));

    wmutex.enter();
    State = STATE_PAUSED;
    BOOL fWasStreaming = fStreaming;
    wmutex.leave();

    if (fWasStreaming)
        mymciSendCommand(DeviceId, MCI_PAUSE, MCI_WAIT, (PVOID)&GenericParms, 0);

    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::resume()
{
    MCI_GENERIC_PARMS  GenericParms = {0};

    dprintf(("DartWaveOut::resume"));

    wmutex.enter();
    if (State != STATE_PAUSED) {
        wmutex.leave();
        return MMSYSERR_NOERROR;
    }
    State = wavehdr ? STATE_PLAYING : STATE_STOPPED;
    if (fStreaming) {
        wmutex.leave();
        mymciSendCommand(DeviceId, MCI_RESUME, MCI_WAIT, (PVOID)&GenericParms, 0);
        wmutex.enter();
        ULONG first, n = topUp(&first);   // data written while paused
        wmutex.leave();
        writeBufs(first, n);
        return MMSYSERR_NOERROR;
    }
    if (!fMixerSetup || wavehdr == NULL) {   // first write starts the stream
        wmutex.leave();
        return MMSYSERR_NOERROR;
    }
    // queued while paused before the stream ran: start it now
    curPlayBuf = curFillBuf = 0;
    ulInDart   = 0;
    fStreaming = TRUE;
    ulStarts++;
    {
        ULONG first, n = topUp(&first);
        wmutex.leave();
        writeBufs(first, n);
    }
    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::stop()
{
    MCI_GENERIC_PARMS  GenericParms = {0};

    dprintf(("DartWaveOut::stop"));
    wmutex.enter();
    BOOL fWasStreaming = fStreaming;
    fStreaming = FALSE;
    ulGen++;
    wmutex.leave();

    if (fWasStreaming)
        mymciSendCommand(DeviceId, MCI_STOP, MCI_WAIT, (PVOID)&GenericParms, 0);

    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::reset()
{
    LPWAVEHDR tmpwavehdr;

    dprintf(("DartWaveOut::reset"));
    logStats("reset");
    /* Windows: waveOutReset on a stopped or paused device is fine (it returns the
       queued buffers and succeeds); MMSYSERR_HANDLEBUSY here made Monster Truck
       Madness stop with "Wave out reset fail: 12" */
    stop();

    wmutex.enter();
    State = STATE_STOPPED;
    while (wavehdr)
    {
        wavehdr->dwFlags  |= WHDR_DONE;
        wavehdr->dwFlags  &= ~WHDR_INQUEUE;
        wavehdr->reserved  = 0;
        tmpwavehdr         = wavehdr;
        wavehdr            = wavehdr->lpNext;
        tmpwavehdr->lpNext = NULL;
        wmutex.leave();

        callback(WOM_DONE, (ULONG)tmpwavehdr, 0);
        wmutex.enter();
    }
    wavehdr        = NULL;
    curhdr         = NULL;
    fUnderrun      = FALSE;
    ulUnderrunBase = 0;

    curPlayBuf     = curFillBuf = curFillPos = curPlayPos = 0;
    bytesPlayed    = bytesCopied = bytesReturned = 0;
    queuedbuffers  = 0;
    ulHdrsFilled   = ulHdrsReturned = 0;
    ulInDart       = 0;
    ulBytesQueued  = 0;

    wmutex.leave();
    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

ULONG DartWaveOut::getPosition()
{
    // bytes of game data played (silence between does not count)
    return bytesPlayed;
}

/******************************************************************************/
/******************************************************************************/

MMRESULT DartWaveOut::setVolume(ULONG ulVol)
{
    APIRET  rc;
    ULONG   ulVolR   = ((ulVol >> 16)    * 100) / 0xFFFF;
    ULONG   ulVolL   = ((ulVol & 0xffff) * 100) / 0xFFFF;
    MCI_SET_PARMS SetParms = {0};

    dprintf(("DartWaveOut::setVolume %d %d", ulVolL, ulVolR));
    volume = ulVol;

// Some drivers can't set left & right volumes independently
#ifdef GOOD_AUDIO_CARD_DRIVER
    SetParms.ulAudio = MCI_SET_AUDIO_LEFT;
    SetParms.ulLevel = ulVolL;

    rc = mymciSendCommand(DeviceId, MCI_SET,
                          MCI_WAIT | MCI_SET_AUDIO | MCI_SET_VOLUME,
                          &SetParms, 0);
    if (LOUSHORT(rc) != MCIERR_SUCCESS)
        mciError(rc);

    SetParms.ulAudio = MCI_SET_AUDIO_RIGHT;
    SetParms.ulLevel = ulVolR;
#else
    SetParms.ulAudio = MCI_SET_AUDIO_ALL;
    SetParms.ulLevel = (ulVolR + ulVolL) / 2;
#endif

    rc = mymciSendCommand(DeviceId, MCI_SET,
                          MCI_WAIT | MCI_SET_AUDIO | MCI_SET_VOLUME,
                          &SetParms, 0);
    if (LOUSHORT(rc) != MCIERR_SUCCESS)
        mciError(rc);
    wmlog("AUDIO418 volume left %lu right %lu native rc %lu",ulVolL,ulVolR,rc);

    return MMSYSERR_NOERROR;
}

/******************************************************************************/
/******************************************************************************/

void DartWaveOut::mciError(ULONG rc)
{
#ifdef DEBUG
    char szError[256] = "";

    mymciGetErrorString(rc, szError, sizeof(szError));
    dprintf(("WINMM: DartWaveOut: %s\n", szError));
#endif
}

//******************************************************************************
//******************************************************************************

void DartWaveOut::handler(ULONG ulStatus, PMCI_MIX_BUFFER pBuffer, ULONG ulFlags)
{
    ULONG i, gen;

    if(probeActive419) {
        if(ulFlags==MIX_STREAM_ERROR) {
            __sync_fetch_and_add(&probeErrors419,1);
            return;
        }
        if(pBuffer>=MixBuffer && pBuffer<MixBuffer+probeCount419) {
            i=pBuffer-MixBuffer;
            // OS/2 MIX_WRITE_COMPLETE (0x2), verified in the 418 log.
            if(ulFlags&2UL) {
                if(__sync_bool_compare_and_swap(&probeSeen419[i],0,1))
                    __sync_fetch_and_add(&probeDone419,1);
                else __sync_fetch_and_add(&probeDuplicate419,1);
            }
        }
        return; // never notify browser or refill for the probe
    }
    if (ulFlags == MIX_STREAM_ERROR) {
        // the buffers came back too late; they are given back to DART anyway
        ulUnderruns++;
        ulLastErr = ulStatus;
        dprintf(("WINMM: WaveOut handler stream error %X", ulStatus));
        return;
    }
    ulHandlerCalls++;

    wmutex.enter();
    if (!fStreaming || pBuffer < MixBuffer || pBuffer >= MixBuffer + ulBufCount) {
        wmutex.leave();
        return;
    }
    gen = ulGen;
    i   = pBuffer - MixBuffer;

    // buffer i has been played: its game data counts, its headers are done
    if (ulInDart) ulInDart--;
    if (++curPlayBuf >= ulBufCount)
        curPlayBuf = 0;
    bytesPlayed += aRealBytes[i];
    if(aud585.who==this) {                      /* 585 */
        ULONG now585=dartTick418();
        if(aud585.lastDone && now585-aud585.lastDone>aud585.gap) aud585.gap=now585-aud585.lastDone;
        aud585.lastDone=now585;
    }
    if(fPlayedDone418) {
        if(ulHandlerCalls<=16 || ulHandlerCalls%200==0)
            wmlog("AUDIO418 DART done tick %lu index %lu real %lu total %lu flags %lx status %lx",dartTick418(),i,aRealBytes[i],bytesPlayed,ulFlags,ulStatus);
        returnHeaders(aFillCnt[i]);
    }

    if (!fStreaming || gen != ulGen) {   // reset or stop during the callbacks
        wmutex.leave();
        return;
    }
    // more data (or silence to keep the minimum) to DART
    {
        ULONG first, n = topUp(&first);
        wmutex.leave();
        writeBufs(first, n);
    }
}

/******************************************************************************/
/******************************************************************************/

void DartWaveOut::writeBuffer()
{
    // replaced by fillMixBuffer (continuous stream)
}

/******************************************************************************/
/******************************************************************************/

LONG APIENTRY WaveOutHandler(ULONG ulStatus,
                             PMCI_MIX_BUFFER pBuffer,
                             ULONG ulFlags)
{
    PTIB2 ptib2;
    DartWaveOut *dwave;

    dprintf2(("WaveOutHandler %x %x %x", ulStatus, pBuffer, ulFlags));

#ifdef __IBMC__
    ptib2 = (PTIB2)_getTIBvalue(offsetof(TIB, tib_ptib2));
#else
    PTIB ptib;
    DosGetInfoBlocks(&ptib, NULL);
    ptib2 = ptib->tib_ptib2;
#endif

    if (ptib2 && HIBYTE(ptib2->tib2_ulpri) != PRTYC_TIMECRITICAL && 
       LOBYTE(ptib2->tib2_ulpri) != PRTYD_MAXIMUM) 
    {
        dprintf(("Setting priority of DART thread to PRTYC_TIMECRITICAL/PRTYD_MAXIMUM"));
        DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, PRTYD_MAXIMUM, 0);
    }
    if (pBuffer && pBuffer->ulUserParm)
    {
        dwave = (DartWaveOut *)pBuffer->ulUserParm;
        dwave->handler(ulStatus, pBuffer, ulFlags);
    }
    return TRUE;
}

/******************************************************************************/
/******************************************************************************/

