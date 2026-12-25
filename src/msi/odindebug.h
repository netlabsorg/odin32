/*
 * Odin: debug macros for the Wine 1.0 msi port.
 * msi is compiled with __WINE__ undefined (plain COM vtable names), and
 * Odin's wine/debug.h only provides the Wine debug channel interface when
 * __WINE__ is defined. TRACE/FIXME/ERR come from Odin's debugtools.h
 * (WriteLog in debug builds, nothing in release builds).
 */
#ifndef __ODIN_MSI_DEBUG_H
#define __ODIN_MSI_DEBUG_H

#define WINE_DEFAULT_DEBUG_CHANNEL(ch)
#define WINE_DECLARE_DEBUG_CHANNEL(ch)
#define debugstr_w(s)   ((s) ? "(wstr)" : "(null)")
#define debugstr_a(s)   ((s) ? (const char *)(s) : "(null)")

/* Odin trace (ODIN_TRACE=<file>): tag, string (non ASCII chars as '#'), two values */
void msi_odin_trace(const char *tag, const unsigned short *str, unsigned long a, unsigned long b);

#endif
