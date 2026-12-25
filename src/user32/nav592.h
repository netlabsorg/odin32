/* Patch 592 (only with ODIN_VIZSTAT=1): Z:\ODINNAV.LOG, when did the user click or press Enter, when did
 * the title change? Times are QueryPerformanceCounter in ms, the time base of Chromium's netlog.
 * CLICK/ENTER: time, how long the message had been waiting, how long its handling took.
 * TITLE: time, length and checksum (not the text). */
extern "C" void OdinNav592(const char *what, ULONG a, ULONG b);
extern "C" int  OdinNav592On(void);
extern "C" ULONG OdinNav592Ms(void);
