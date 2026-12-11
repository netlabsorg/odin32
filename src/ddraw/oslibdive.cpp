/*
 * DIVE blit presentation for DirectDraw (OS/2 side)
 *
 * See oslibdive.h. All PM and DIVE calls of the DIVE blit mode live here,
 * so this file uses only OS/2 headers (no Win32 headers).
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#define  INCL_WIN
#define  INCL_GPI
#define  INCL_DOSPROFILE
#define  INCL_DOSSEMAPHORES
#define  INCL_DOSPROCESS
#define  INCL_DOSERRORS
#include <os2wrap.h>    //Odin32 OS/2 api wrappers
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "win32type.h"
#include <winconst.h>
#include <winuser32.h>
#include <misc.h>

#include "divewrap.h"
#ifndef mmioFOURCC
#define mmioFOURCC( ch0, ch1, ch2, ch3 )                         \
                  ( (DWORD)(BYTE)(ch0) | ( (DWORD)(BYTE)(ch1) << 8 ) |    \
                  ( (DWORD)(BYTE)(ch2) << 16 ) | ( (DWORD)(BYTE)(ch3) << 24 ) )
#endif
#include <fourcc.h>

#include "oslibdive.h"

#define MAX_IMAGES      4     // image buffers kept (flip chains alternate pointers)
#define MAX_VISRECTS    128   // visible region rectangles passed to DIVE

typedef struct
{
    PBYTE   pBits;
    ULONG   width, height, pitch;
    FOURCC  fcc;
    ULONG   ulBufNum;
    ULONG   ulLastUse;
} DIVEIMAGE;

typedef struct
{
    HDIVE         hDive;
    BOOL          fSwapRB;
    FOURCC        fccScreen;     // colour format of the real screen
    ULONG         ulScreenDepth;
    ULONG         ulPresents;    // for logging the first presents only
    ULONG         ulSetups;      // number of DiveSetupBlitter calls

    DIVEIMAGE     img[MAX_IMAGES];
    ULONG         ulUseCounter;

    // blitter setup that is currently active
    BOOL          fSetup;
    SETUP_BLITTER sb;
    ULONG         ulImageSetup;              // image buffer the setup was made for
    RECTL         rclSetup[MAX_VISRECTS];

    // source palette (8 bpp) as last given to DIVE
    BOOL          fPalValid;
    ULONG         aPal[256];

    // statistics (DDRAW_LOG, every 5 seconds)
    unsigned long long ullStatStart;
    ULONG         stCalls, stForced, stThrottled, stBlits, stSetups;
    unsigned long long ullUsBlit, ullUsTotal, ullUsMaxBlit;

    // present thread (DiveBlitThread=1): the game thread only prepares the
    // blitter and marks the image buffer, DiveBlitImage runs on this thread
    BOOL          fAsync;
    HEV           hevPresent;
    HMTX          hmtxDive;          // image buffers and blitter setup
    TID           tidPresent;
    volatile ULONG ulPendingBuf;     // image buffer to show, 0 = nothing new
    volatile BOOL fQuit;
    unsigned long long ullLastThreadBlit;

    // present throttling
    ULONG         ulIntervalMs;
    ULONG         ulTmrFreq;
    unsigned long long ullLastPresent;
} DIVEPRESENTCTX;

//******************************************************************************
//******************************************************************************
int OSLibDDLogOn()
{
    static int on = -1;
    if(on < 0)
    {
        const char *name = getenv("DDRAW_LOG");
        on = (name && *name) ? 1 : 0;
    }
    return on;
}
void OSLibDDLog(const char *fmt, ...)
{
    const char *name = getenv("DDRAW_LOG");
    FILE *f;
    va_list va;

    if(name == NULL || *name == 0)
        return;
    f = fopen(name, "a");
    if(f == NULL)
        return;
    va_start(va, fmt);
    vfprintf(f, fmt, va);
    va_end(va);
    fputc('\n', f);
    fclose(f);
}
#define FCCSTR(f)  (char)(f), (char)((f)>>8), (char)((f)>>16), (char)((f)>>24)
//******************************************************************************
//******************************************************************************
static unsigned long long QueryMs(DIVEPRESENTCTX *ctx)
{
    QWORD qw;

    if(ctx->ulTmrFreq == 0 || DosTmrQueryTime(&qw) != NO_ERROR)
        return 0;
    unsigned long long t = ((unsigned long long)qw.ulHi << 32) | qw.ulLo;
    return (t * 1000ULL) / ctx->ulTmrFreq;
}
static unsigned long long QueryUs(DIVEPRESENTCTX *ctx)
{
    QWORD qw;

    if(ctx->ulTmrFreq == 0 || DosTmrQueryTime(&qw) != NO_ERROR)
        return 0;
    unsigned long long t = ((unsigned long long)qw.ulHi << 32) | qw.ulLo;
    return (t * 1000000ULL) / ctx->ulTmrFreq;
}
static void StatLog(DIVEPRESENTCTX *ctx, unsigned long long usNow)
{
    if(ctx->ullStatStart == 0) { ctx->ullStatStart = usNow; return; }
    if(usNow - ctx->ullStatStart < 5000000ULL) return;
    unsigned long long span = usNow - ctx->ullStatStart;
    OSLibDDLog("DiveBlit stats %lu ms: %lu calls (%lu forced, %lu throttled), %lu blits = %lu/s, "
               "blit avg %lu us max %lu us, present avg %lu us, setups %lu, game time in present %lu%%",
               (ULONG)(span / 1000), ctx->stCalls, ctx->stForced, ctx->stThrottled, ctx->stBlits,
               (ULONG)(ctx->stBlits * 1000000ULL / span),
               ctx->stBlits ? (ULONG)(ctx->ullUsBlit / ctx->stBlits) : 0, (ULONG)ctx->ullUsMaxBlit,
               ctx->stBlits ? (ULONG)(ctx->ullUsTotal / ctx->stBlits) : 0, ctx->stSetups,
               (ULONG)(ctx->ullUsTotal * 100ULL / span));
    ctx->ullStatStart = usNow;
    ctx->stCalls = ctx->stForced = ctx->stThrottled = ctx->stBlits = ctx->stSetups = 0;
    ctx->ullUsBlit = ctx->ullUsTotal = ctx->ullUsMaxBlit = 0;
}
//******************************************************************************
//******************************************************************************
static FOURCC FourCCForBpp(DIVEPRESENTCTX *ctx, ULONG bpp)
{
    FOURCC fcc = 0;

    switch(bpp)
    {
        case 8:  return FOURCC_LUT8;
        case 16: return FOURCC_R565;
        case 24:
        case 32:
            // The pixel layout DirectDraw gives the game (R=0x00FF0000) is the
            // layout Odin always wrote straight into the video memory, i.e. the
            // layout of the screen. So with the same depth as the desktop we
            // take the screen's own FOURCC: DIVE then needs no conversion.
            // (Taking RGB4 on a BGR4 desktop crashed in the first present.)
            if(bpp == ctx->ulScreenDepth &&
               (ctx->fccScreen == FOURCC_RGB4 || ctx->fccScreen == FOURCC_BGR4 ||
                ctx->fccScreen == FOURCC_RGB3 || ctx->fccScreen == FOURCC_BGR3))
                fcc = ctx->fccScreen;
            else
                fcc = (bpp == 32) ? FOURCC_BGR4 : FOURCC_BGR3;

            // DiveBlitSwapRB=1: the other one of the pair
            if(ctx->fSwapRB)
            {
                if(fcc == FOURCC_RGB4)      fcc = FOURCC_BGR4;
                else if(fcc == FOURCC_BGR4) fcc = FOURCC_RGB4;
                else if(fcc == FOURCC_RGB3) fcc = FOURCC_BGR3;
                else if(fcc == FOURCC_BGR3) fcc = FOURCC_RGB3;
            }
            return fcc;
    }
    return 0;
}
//******************************************************************************
static void DiveLock(DIVEPRESENTCTX *ctx)
{
    if(ctx->fAsync) DosRequestMutexSem(ctx->hmtxDive, SEM_INDEFINITE_WAIT);
}
static void DiveUnlock(DIVEPRESENTCTX *ctx)
{
    if(ctx->fAsync) DosReleaseMutexSem(ctx->hmtxDive);
}
// The window is gone, hidden or moving: the present thread must not blit
// with the old setup any more (it painted over the desktop after AoE ended)
static void DropSetup(DIVEPRESENTCTX *ctx)
{
    DiveLock(ctx);
    ctx->ulPendingBuf = 0;
    ctx->fSetup       = FALSE;
    DiveUnlock(ctx);
}
// Present thread: only DIVE and Dos calls here (no C runtime, no Win32)
static void APIENTRY PresentThread(ULONG arg)
{
    DIVEPRESENTCTX *ctx = (DIVEPRESENTCTX *)arg;
    ULONG cPosts;

    ULONG ulWait = 250;

    while(!ctx->fQuit)
    {
        DosWaitEventSem(ctx->hevPresent, ulWait);
        DosResetEventSem(ctx->hevPresent, &cPosts);
        ulWait = 250;
        if(ctx->fQuit) break;
        if(ctx->ulPendingBuf == 0) continue;

        // at most one blit per interval: the game may mark many per frame.
        // No DosSleep here: it rounds up to the 32 ms system tick (30 fps).
        // The game posts again with every change, so just wait for the next
        // post; the short timeout only matters when the game stopped drawing.
        if(ctx->ulIntervalMs)
        {
            unsigned long long now = QueryUs(ctx) / 1000;
            if(now && ctx->ullLastThreadBlit && now - ctx->ullLastThreadBlit < ctx->ulIntervalMs)
            {
                ulWait = ctx->ulIntervalMs - (ULONG)(now - ctx->ullLastThreadBlit);
                continue;
            }
        }
        ULONG buf = __sync_lock_test_and_set(&ctx->ulPendingBuf, 0);
        if(buf == 0) continue;

        DosRequestMutexSem(ctx->hmtxDive, SEM_INDEFINITE_WAIT);
        if(ctx->fSetup && ctx->ulImageSetup == buf)
        {
            unsigned long long t0 = QueryUs(ctx);
            DiveBlitImage(ctx->hDive, buf, DIVE_BUFFER_SCREEN);
            unsigned long long t1 = QueryUs(ctx);
            ctx->stBlits++;
            ctx->ullUsBlit += t1 - t0;
            if(t1 - t0 > ctx->ullUsMaxBlit) ctx->ullUsMaxBlit = t1 - t0;
            ctx->ullLastThreadBlit = t0 / 1000;   // frame rate counted from blit start
        }
        DosReleaseMutexSem(ctx->hmtxDive);
    }
}
//******************************************************************************
void OSLibDivePresentSetAsync(void *pctx, int fOn)
{
    DIVEPRESENTCTX *ctx = (DIVEPRESENTCTX *)pctx;
    if(ctx == NULL || ctx->fAsync || !fOn)
        return;
    if(DosCreateEventSem(NULL, &ctx->hevPresent, 0, FALSE) != NO_ERROR)
        return;
    if(DosCreateMutexSem(NULL, &ctx->hmtxDive, 0, FALSE) != NO_ERROR)
    {
        DosCloseEventSem(ctx->hevPresent);
        return;
    }
    ctx->fQuit = FALSE;
    ctx->fAsync = TRUE;
    if(DosCreateThread(&ctx->tidPresent, (PFNTHREAD)PresentThread, (ULONG)ctx,
                       CREATE_READY | STACK_COMMITTED, 65536) != NO_ERROR)
    {
        ctx->fAsync = FALSE;
        DosCloseMutexSem(ctx->hmtxDive);
        DosCloseEventSem(ctx->hevPresent);
        OSLibDDLog("DiveBlit: present thread could not be started");
        return;
    }
    OSLibDDLog("DiveBlit: present thread %d started", ctx->tidPresent);
}
//******************************************************************************
//******************************************************************************
void *OSLibDivePresentCreate(unsigned long intervalMs, int fSwapRB,
                             unsigned long screenFourCC, unsigned long screenDepth)
{
    DIVEPRESENTCTX *ctx;
    ULONG rc;

    ctx = (DIVEPRESENTCTX *)malloc(sizeof(DIVEPRESENTCTX));
    if(ctx == NULL)
        return NULL;
    memset(ctx, 0, sizeof(DIVEPRESENTCTX));

    // Our own instance: the blitter setup belongs to us alone.
    // No frame buffer pointer is requested, we never touch video memory.
    OSLibDDLog("DiveBlit: screen %c%c%c%c %d bit, interval %d ms, swapRB %d",
               FCCSTR(screenFourCC), screenDepth, intervalMs, fSwapRB);
    rc = DiveOpen(&ctx->hDive, FALSE, NULL);
    OSLibDDLog("DiveBlit: DiveOpen rc=%x hDive=%x", rc, ctx->hDive);
    if(rc != DIVE_SUCCESS)
    {
        dprintf(("DDRAW: DivePresent: DiveOpen failed rc=%x", rc));
        free(ctx);
        return NULL;
    }
    ctx->fSwapRB      = fSwapRB;
    ctx->fccScreen    = screenFourCC;
    ctx->ulScreenDepth= (screenDepth == 15) ? 16 : screenDepth;
    ctx->ulIntervalMs = intervalMs;
    if(DosTmrQueryFreq(&ctx->ulTmrFreq) != NO_ERROR)
        ctx->ulTmrFreq = 0;

    dprintf(("DDRAW: DivePresent: created, interval %d ms, swapRB %d", intervalMs, fSwapRB));
    return ctx;
}
//******************************************************************************
//******************************************************************************
void OSLibDivePresentReset(void *pctx)
{
    DIVEPRESENTCTX *ctx = (DIVEPRESENTCTX *)pctx;

    if(ctx == NULL)
        return;

    DiveLock(ctx);
    ctx->ulPendingBuf = 0;
    for(int i = 0; i < MAX_IMAGES; i++)
    {
        if(ctx->img[i].ulBufNum)
            DiveFreeImageBuffer(ctx->hDive, ctx->img[i].ulBufNum);
    }
    memset(ctx->img, 0, sizeof(ctx->img));
    ctx->fSetup    = FALSE;
    ctx->fPalValid = FALSE;
    DiveUnlock(ctx);
}
//******************************************************************************
//******************************************************************************
void OSLibDivePresentDestroy(void *pctx)
{
    DIVEPRESENTCTX *ctx = (DIVEPRESENTCTX *)pctx;

    if(ctx == NULL)
        return;

    OSLibDDLog("DiveBlit: end, %d presents, %d blitter setups", ctx->ulPresents, ctx->ulSetups);
    if(ctx->fAsync)
    {
        TID tid = ctx->tidPresent;
        ctx->fQuit = TRUE;
        DosPostEventSem(ctx->hevPresent);
        DosWaitThread(&tid, DCWW_WAIT);
    }
    OSLibDivePresentReset(ctx);
    if(ctx->fAsync)
    {
        ctx->fAsync = FALSE;
        DosCloseMutexSem(ctx->hmtxDive);
        DosCloseEventSem(ctx->hevPresent);
    }
    // DIVE painted straight onto the screen: let PM redraw everything
    if(ctx->ulPresents)
        WinInvalidateRect(HWND_DESKTOP, NULL, TRUE);
    DiveClose(ctx->hDive);
    free(ctx);
}
//******************************************************************************
// Find or create a DIVE image buffer that wraps the given memory
// (no copy: DIVE reads the application's memory directly).
//******************************************************************************
static ULONG GetImageBuffer(DIVEPRESENTCTX *ctx, PBYTE pBits, ULONG width,
                            ULONG height, ULONG pitch, FOURCC fcc)
{
    int   i, victim = 0;
    ULONG ulBuf = 0, rc;

    ctx->ulUseCounter++;

    for(i = 0; i < MAX_IMAGES; i++)
    {
        DIVEIMAGE *p = &ctx->img[i];
        if(p->ulBufNum && p->pBits == pBits && p->width == width &&
           p->height == height && p->pitch == pitch && p->fcc == fcc)
        {
            p->ulLastUse = ctx->ulUseCounter;
            return p->ulBufNum;
        }
        if(p->ulBufNum == 0 || p->ulLastUse < ctx->img[victim].ulLastUse)
            victim = i;
        if(p->ulBufNum == 0)
            break;
    }

    if(ctx->img[victim].ulBufNum)
    {
        if(ctx->ulImageSetup == ctx->img[victim].ulBufNum)
        {
            // the blitter still refers to this buffer: switch it off first,
            // DIVE hands out the same buffer number again (AoE2 mode switch)
            DiveSetupBlitter(ctx->hDive, NULL);
            ctx->fSetup = FALSE;
            ctx->ulImageSetup = 0;
        }
        DiveFreeImageBuffer(ctx->hDive, ctx->img[victim].ulBufNum);
        ctx->img[victim].ulBufNum = 0;
    }

    OSLibDDLog("DiveBlit: DiveAllocImageBuffer %c%c%c%c %dx%d pitch %d mem %x ...",
               FCCSTR(fcc), width, height, pitch, pBits);
    rc = DiveAllocImageBuffer(ctx->hDive, &ulBuf, fcc, width, height, pitch, pBits);
    OSLibDDLog("DiveBlit:   rc=%x buffer %d", rc, ulBuf);
    if(rc != DIVE_SUCCESS)
    {
        dprintf(("DDRAW: DivePresent: DiveAllocImageBuffer %dx%d pitch %d failed rc=%x",
                 width, height, pitch, rc));
        return 0;
    }
    ctx->img[victim].pBits     = pBits;
    ctx->img[victim].width     = width;
    ctx->img[victim].height    = height;
    ctx->img[victim].pitch     = pitch;
    ctx->img[victim].fcc       = fcc;
    ctx->img[victim].ulBufNum  = ulBuf;
    ctx->img[victim].ulLastUse = ctx->ulUseCounter;
    dprintf(("DDRAW: DivePresent: image buffer %d for %x (%dx%d, pitch %d)",
             ulBuf, pBits, width, height, pitch));
    return ulBuf;
}
//******************************************************************************
//******************************************************************************
static void SetSourcePalette(DIVEPRESENTCTX *ctx, const unsigned char *pPalEntries)
{
    ULONG aPal[256];
    int   i;

    for(i = 0; i < 256; i++)
    {
        const unsigned char *pe = pPalEntries + i * 4;   // R, G, B, flags
        // DIVE wants RGB2: blue, green, red, options
        aPal[i] = (ULONG)pe[2] | ((ULONG)pe[1] << 8) | ((ULONG)pe[0] << 16);
    }
    if(ctx->fPalValid && memcmp(aPal, ctx->aPal, sizeof(aPal)) == 0)
        return;

    memcpy(ctx->aPal, aPal, sizeof(aPal));
    ctx->fPalValid = TRUE;
    ULONG rc = DiveSetSourcePalette(ctx->hDive, 0, 256, (PBYTE)ctx->aPal);
    if(rc) OSLibDDLog("DiveBlit: DiveSetSourcePalette rc=%x", rc);
}
//******************************************************************************
//******************************************************************************
int OSLibDivePresent(void *pctx, unsigned long hwndWin32, int fFullscreen,
                     char *pBits, unsigned long pitch,
                     unsigned long width, unsigned long height,
                     unsigned long bpp,
                     const unsigned char *pPalEntries, int fForce)
{
    DIVEPRESENTCTX *ctx = (DIVEPRESENTCTX *)pctx;
    HWND    hwnd;
    RECTL   rclWin;
    POINTL  ptl;
    LONG    srcX, srcY, srcW, srcH, winW, winH;
    ULONG   ulBuf, rc, bytesPP;
    FOURCC  fcc;
    HPS     hps;
    HRGN    hrgn;
    RGNRECT rgnCtl;
    RECTL   rcl[MAX_VISRECTS];
    SETUP_BLITTER sb;

    if(ctx == NULL || pBits == NULL || hwndWin32 == 0)
        return 0;

    // throttle: games that blit many small pieces straight to the primary
    // surface would otherwise cause one full DIVE blit per piece
    unsigned long long usStart = QueryUs(ctx);
    unsigned long long now = usStart / 1000;
    ctx->stCalls++;
    if(fForce) ctx->stForced++;
    StatLog(ctx, usStart);
    if(!fForce && ctx->ulIntervalMs && now &&
       now - ctx->ullLastPresent < ctx->ulIntervalMs)
    {
        ctx->stThrottled++;
        if(ctx->fAsync && ctx->fSetup && ctx->ulImageSetup)
        {
            // the thread shows the newest pixels anyway: just mark it
            ctx->ulPendingBuf = ctx->ulImageSetup;
            DosPostEventSem(ctx->hevPresent);
        }
        return 0;
    }

    fcc = FourCCForBpp(ctx, bpp);
    if(fcc == 0)
        return 0;
    bytesPP = bpp / 8;

    hwnd = Win32ToOS2Handle((HWND)hwndWin32);
    if(hwnd == 0 || !WinIsWindowVisible(hwnd))
    {
        DropSetup(ctx);
        return 0;
    }

    WinQueryWindowRect(hwnd, &rclWin);
    winW = rclWin.xRight - rclWin.xLeft;
    winH = rclWin.yTop   - rclWin.yBottom;
    if(winW <= 0 || winH <= 0)
    {
        DropSetup(ctx);
        return 0;
    }

    ptl.x = 0;
    ptl.y = 0;
    WinMapWindowPoints(hwnd, HWND_DESKTOP, &ptl, 1);   // lower left corner on screen

    if(fFullscreen)
    {
        // the whole surface, scaled to the client area
        srcX = 0;
        srcY = 0;
        srcW = width;
        srcH = height;
    }
    else
    {
        // desktop-sized virtual screen: take the part under the window
        LONG cyScreen = WinQuerySysValue(HWND_DESKTOP, SV_CYSCREEN);

        srcX = ptl.x;
        srcY = cyScreen - (ptl.y + winH);              // Win32: top-down
        srcW = winW;
        srcH = winH;
        if(srcX < 0) { srcW += srcX; srcX = 0; }
        if(srcY < 0) { srcH += srcY; srcY = 0; }
        if(srcX + srcW > (LONG)width)  srcW = width  - srcX;
        if(srcY + srcH > (LONG)height) srcH = height - srcY;
        if(srcW <= 0 || srcH <= 0)
            return 0;
        winW = srcW;            // 1:1, no scaling in windowed mode
        winH = srcH;
    }

    // The image buffer starts at the top left pixel of the source rectangle,
    // so the blitter always reads from (0,0): no source offsets whose
    // orientation (top-down or bottom-up) could be misread by DIVE.
    DiveLock(ctx);
    ulBuf = GetImageBuffer(ctx, (PBYTE)pBits + srcY * pitch + srcX * bytesPP,
                           srcW, srcH, pitch, fcc);
    if(ulBuf == 0)
    {
        DiveUnlock(ctx);
        return 0;
    }

    if(bpp == 8 && pPalEntries)
        SetSourcePalette(ctx, pPalEntries);
    DiveUnlock(ctx);

    // visible region of the window, in window coordinates
    hps = WinGetPS(hwnd);
    if(hps == NULLHANDLE)
        return 0;
    hrgn = GpiCreateRegion(hps, 0, NULL);
    rgnCtl.ircStart     = 1;
    rgnCtl.crc          = MAX_VISRECTS;
    rgnCtl.crcReturned  = 0;
    rgnCtl.ulDirection  = RECTDIR_LFRT_BOTTOP;
    if(hrgn)
    {
        WinQueryVisibleRegion(hwnd, hrgn);
        GpiQueryRegionRects(hps, hrgn, NULL, &rgnCtl, rcl);
        GpiDestroyRegion(hps, hrgn);
    }
    WinReleasePS(hps);

    if(ctx->ulPresents < 3)
        OSLibDDLog("DiveBlit: present #%d hwnd %x (os2 %x) %s win %dx%d at %d,%d src %d,%d %dx%d of %dx%d bpp %d, %d vis rects",
                   ctx->ulPresents, hwndWin32, hwnd, fFullscreen ? "fullscreen" : "window",
                   winW, winH, ptl.x, ptl.y, srcX, srcY, srcW, srcH, width, height, bpp,
                   rgnCtl.crcReturned);
    ctx->ulPresents++;

    if(rgnCtl.crcReturned == 0)
    {
        DropSetup(ctx);
        return 0;
    }       // window hidden, minimized or being moved

    DiveLock(ctx);
    memset(&sb, 0, sizeof(sb));
    sb.ulStructLen       = sizeof(SETUP_BLITTER);
    sb.fInvert           = 0;
    sb.fccSrcColorFormat = fcc;
    sb.ulSrcWidth        = srcW;
    sb.ulSrcHeight       = srcH;
    sb.ulSrcPosX         = 0;
    sb.ulSrcPosY         = 0;
    sb.ulDitherType      = 0;
    sb.fccDstColorFormat = FOURCC_SCRN;
    sb.ulDstWidth        = winW;
    sb.ulDstHeight       = winH;
    sb.lDstPosX          = 0;
    sb.lDstPosY          = 0;
    sb.lScreenPosX       = ptl.x;
    sb.lScreenPosY       = ptl.y;
    sb.ulNumDstRects     = rgnCtl.crcReturned;
    sb.pVisDstRects      = ctx->rclSetup;

    // DiveSetupBlitter is expensive, only call it when something changed
    if(!ctx->fSetup || ctx->ulImageSetup != ulBuf ||
       memcmp(&sb, &ctx->sb, sizeof(sb)) != 0 ||
       memcmp(rcl, ctx->rclSetup, rgnCtl.crcReturned * sizeof(RECTL)) != 0)
    {
        SETUP_BLITTER sbCall;

        memcpy(ctx->rclSetup, rcl, rgnCtl.crcReturned * sizeof(RECTL));
        ctx->ulSetups++;
        ctx->stSetups++;
        if(ctx->ulSetups <= 12)
        {
            ULONG i;
            OSLibDDLog("DiveBlit: DiveSetupBlitter #%d %c%c%c%c %dx%d -> SCRN %dx%d at %d,%d, %d rects ...",
                       ctx->ulSetups, FCCSTR(fcc), srcW, srcH, winW, winH, ptl.x, ptl.y, rgnCtl.crcReturned);
            // diagnostics: which parts of the window are visible, and which
            // child windows cover the rest (AoE2 control panel)
            for(i = 0; i < rgnCtl.crcReturned && i < 8; i++)
                OSLibDDLog("DiveBlit:   vis rect %d: %d,%d - %d,%d (PM, origin bottom left)", i,
                           rcl[i].xLeft, rcl[i].yBottom, rcl[i].xRight, rcl[i].yTop);
            {
                HENUM henum = WinBeginEnumWindows(hwnd);
                HWND  hwndChild;
                int   n = 0;
                while((hwndChild = WinGetNextWindow(henum)) != NULLHANDLE && n < 16)
                {
                    SWP swp;
                    char cls[32] = "";
                    WinQueryWindowPos(hwndChild, &swp);
                    WinQueryClassName(hwndChild, sizeof(cls), cls);
                    OSLibDDLog("DiveBlit:   child %x class %s at %d,%d size %dx%d %s",
                               hwndChild, cls, swp.x, swp.y, swp.cx, swp.cy,
                               WinIsWindowVisible(hwndChild) ? "VISIBLE" : "hidden");
                    n++;
                }
                WinEndEnumWindows(henum);
            }
        }
        // DIVE may write into the structure it gets: hand it a copy and
        // remember our own values, otherwise the comparison above never
        // matches and the expensive setup runs for every frame.
        memcpy(&sbCall, &sb, sizeof(sb));
        // After a mode switch (new source size, format or image buffer) DIVE
        // keeps parts of its old blit plan when the visible rectangles stay
        // the same: AoE2 at 800x600 -> 1024x768 showed only the old 600
        // rows until a child window changed the visible region. Reset the
        // blitter first in that case so DIVE builds a fresh plan.
        if(ctx->sb.ulSrcWidth && (ctx->ulImageSetup != ulBuf ||
           ctx->sb.ulSrcWidth != sb.ulSrcWidth || ctx->sb.ulSrcHeight != sb.ulSrcHeight ||
           ctx->sb.fccSrcColorFormat != sb.fccSrcColorFormat))
        {
            DiveSetupBlitter(ctx->hDive, NULL);
            OSLibDDLog("DiveBlit:   source changed (%dx%d -> %dx%d): blitter reset",
                       ctx->sb.ulSrcWidth, ctx->sb.ulSrcHeight, sb.ulSrcWidth, sb.ulSrcHeight);
        }
        rc = DiveSetupBlitter(ctx->hDive, &sbCall);
        if(ctx->ulSetups <= 5 || rc)
            OSLibDDLog("DiveBlit:   rc=%x", rc);
        if(rc != DIVE_SUCCESS)
        {
            dprintf(("DDRAW: DivePresent: DiveSetupBlitter failed rc=%x (fcc %c%c%c%c %dx%d -> %dx%d)",
                     rc, (char)fcc, (char)(fcc>>8), (char)(fcc>>16), (char)(fcc>>24),
                     srcW, srcH, winW, winH));
            ctx->fSetup = FALSE;
            DiveUnlock(ctx);
            return 0;
        }
        memcpy(&ctx->sb, &sb, sizeof(sb));
        ctx->ulImageSetup = ulBuf;
        ctx->fSetup       = TRUE;
    }

    if(ctx->ulPresents <= 3)
        OSLibDDLog("DiveBlit: DiveBlitImage buffer %d ...", ulBuf);
    if(ctx->fAsync)
    {
        // the present thread blits (and counts the blit)
        ctx->ulPendingBuf = ulBuf;
        DiveUnlock(ctx);
        DosPostEventSem(ctx->hevPresent);
        ctx->ullUsTotal    += QueryUs(ctx) - usStart;
        ctx->ullLastPresent = now;
        return 1;
    }
    DiveUnlock(ctx);
    unsigned long long usBlit = QueryUs(ctx);
    rc = DiveBlitImage(ctx->hDive, ulBuf, DIVE_BUFFER_SCREEN);
    {
        unsigned long long usEnd = QueryUs(ctx);
        ctx->stBlits++;
        ctx->ullUsBlit  += usEnd - usBlit;
        ctx->ullUsTotal += usEnd - usStart;
        if(usEnd - usBlit > ctx->ullUsMaxBlit) ctx->ullUsMaxBlit = usEnd - usBlit;
    }
    if(ctx->ulPresents <= 3 || rc)
        OSLibDDLog("DiveBlit:   rc=%x", rc);
    if(rc != DIVE_SUCCESS)
    {
        dprintf(("DDRAW: DivePresent: DiveBlitImage failed rc=%x", rc));
        return 0;
    }
    ctx->ullLastPresent = now;
    return 1;
}
