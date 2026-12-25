/* Patch 741: paint log for one kind of question: which calls draw into a window, with which
   clip area? ODIN_PAINTLOG=1 (with ODIN_TRACE) switches it on, code in gdi32.cpp. */
#ifndef PAINT741_H
#define PAINT741_H
extern int fPaint741;          /* -1 = not asked yet, 0 = off, 1 = on */
extern "C" void Paint741(const char *tag, unsigned long hdc, int x, int y, int w, int h, unsigned long extra);
#define PAINT741(tag, hdc, x, y, w, h, extra) \
    if(fPaint741) Paint741(tag, (unsigned long)(hdc), (int)(x), (int)(y), (int)(w), (int)(h), (unsigned long)(extra))
#endif
