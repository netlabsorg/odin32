/*
 * DIVE blit presentation for DirectDraw (OS/2 side)
 *
 * In DIVE blit mode (ODIN.INI [DirectDraw] DiveBlit=1) DirectDraw never
 * writes into the video memory. The primary surface lives in system memory
 * (the "virtual screen") and is shown in the application window with
 * DiveBlitImage, which also converts the colour format, scales and clips
 * against the visible region of the window.
 *
 * This header only uses plain types so that it can be included from the
 * Win32 side (ddraw2d.cpp, surface.cpp) and the OS/2 side (oslibdive.cpp).
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#ifndef __OSLIBDIVE_H__
#define __OSLIBDIVE_H__

#ifdef __cplusplus
extern "C" {
#endif

/* Create a presentation context with its own DIVE instance, so the
 * blitter setup used for presenting never disturbs other DIVE users.
 * intervalMs: minimum time between two presents (0 = present every call).
 * fSwapRB:    use BGR3/BGR4 instead of RGB3/RGB4 for 24/32 bpp.
 * Returns NULL if DIVE could not be opened. */
void *OSLibDivePresentCreate(unsigned long intervalMs, int fSwapRB,
                             unsigned long screenFourCC, unsigned long screenDepth);
void  OSLibDivePresentDestroy(void *ctx);

/* DiveBlitThread=1: DiveBlitImage runs on an own thread, the caller of
 * OSLibDivePresent only prepares the blitter and marks the image. */
void  OSLibDivePresentSetAsync(void *ctx, int fOn);

/* Forget all DIVE image buffers (call when the virtual screen memory
 * is about to be freed or reallocated). */
void  OSLibDivePresentReset(void *ctx);

/* Show an image in a window.
 *  hwndWin32   Win32 window handle of the target window
 *  fFullscreen TRUE:  the whole image is scaled into the client area
 *              FALSE: the image is a desktop-sized screen; the part under
 *                     the window's client area is shown 1:1
 *  pBits       top-down image, pitch bytes per line, width x height, bpp
 *  pPalEntries 256 Win32 PALETTEENTRY (R,G,B,flags) for 8 bpp, else NULL
 *  fForce      present now even if the interval has not yet elapsed
 * Returns nonzero if the image was blitted. */
int   OSLibDivePresent(void *ctx, unsigned long hwndWin32, int fFullscreen,
                       char *pBits, unsigned long pitch,
                       unsigned long width, unsigned long height,
                       unsigned long bpp,
                       const unsigned char *pPalEntries, int fForce);

/* Diagnostic log for release builds: SET DDRAW_LOG=<file> before pe.exe.
 * Each line is appended and the file closed again, so the last line
 * survives a crash. */
void  OSLibDDLog(const char *fmt, ...);
int   OSLibDDLogOn(void);   /* DDRAW_LOG set? (diagnostics only then) */

#ifdef __cplusplus
}
#endif

#endif
