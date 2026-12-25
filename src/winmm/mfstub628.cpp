/*
 * Patch 628: Media Foundation, as far as LibreOffice 26 imports it.
 *
 * Since 26.2 LibreOffice plays sounds and films with Media Foundation (avmedia/source/win) instead
 * of DirectShow; mergedlo.dll imports MFPLAT, MFREADWRITE and MFPLAY and does not start without
 * them. The real DLLs of Windows need a dozen more system DLLs. OS/2 has nothing to put behind it,
 * so everything answers "not implemented": LibreOffice starts and only cannot play media.
 *
 * kernel32/windllbase.cpp (mapApiSet) leads static imports of the three DLLs and of PROPSYS here.
 */
#include <os2win.h>
#include <string.h>

#define MF628_S_OK       ((LONG)0)
#define MF628_E_NOTIMPL  ((LONG)0x80004001)
#define MF628_E_POINTER  ((LONG)0x80004003)
#define MF628_E_TYPE     ((LONG)0x80020005)      /* DISP_E_TYPEMISMATCH */

extern "C" {

static LONG none628(LPVOID *pp)
{
    if(!pp) return MF628_E_POINTER;
    *pp = NULL;
    return MF628_E_NOTIMPL;
}

LONG WIN32API MFStartup(ULONG version, DWORD flags)              { return MF628_E_NOTIMPL; }
LONG WIN32API MFShutdown(void)                                   { return MF628_S_OK; }
LONG WIN32API MFCreateAttributes(LPVOID *attr, UINT size)        { return none628(attr); }
LONG WIN32API MFCreateMediaType(LPVOID *type)                    { return none628(type); }
LONG WIN32API MFCreateSourceReaderFromURL(LPCWSTR url, LPVOID attr, LPVOID *reader)
{ return none628(reader); }
LONG WIN32API MFPCreateMediaPlayer(LPCWSTR url, BOOL start, DWORD options, LPVOID callback, HWND hwnd, LPVOID *player)
{ return none628(player); }

/* PROPSYS; a PROPVARIANT: type in the first word, value from byte 8 on */
LONG WIN32API PropVariantToDouble(const void *var, double *value)
{
    if(!var || !value) return MF628_E_POINTER;
    const char *v = (const char *)var + 8;
    long long          i8;
    unsigned long long u8;
    float              r4;
    switch(*(const unsigned short *)var) {
    case 2:  *value = *(const short *)v;          return MF628_S_OK;     /* VT_I2 */
    case 3:                                                              /* VT_I4 */
    case 22: *value = *(const int *)v;            return MF628_S_OK;     /* VT_INT */
    case 19:                                                             /* VT_UI4 */
    case 23: *value = *(const unsigned int *)v;   return MF628_S_OK;     /* VT_UINT */
    case 4:  memcpy(&r4, v, 4); *value = r4;      return MF628_S_OK;     /* VT_R4 */
    case 5:  memcpy(value, v, 8);                 return MF628_S_OK;     /* VT_R8 */
    case 20: memcpy(&i8, v, 8); *value = (double)i8; return MF628_S_OK;  /* VT_I8 */
    case 21: memcpy(&u8, v, 8); *value = (double)u8; return MF628_S_OK;  /* VT_UI8 */
    }
    *value = 0;
    return MF628_E_TYPE;
}

} // extern "C"
