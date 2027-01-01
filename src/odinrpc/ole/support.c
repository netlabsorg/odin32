/* helpers for the object handler; STORAGE_CreateOleStream is from Wine 3.0 storage32.c, LGPL 2.1 */
#include "wine/debug.h"
#include "compobj_private.h"
HRESULT COM_OpenKeyForCLSID(REFCLSID clsid, LPCWSTR keyname, REGSAM access, HKEY *subkey)
{
    WCHAR p[200];
    LONG r;
    lstrcpyW(p, L"CLSID\\");
    StringFromGUID2(clsid, p + 6, CHARS_IN_GUID);
    if(keyname) { lstrcatW(p, L"\\"); lstrcatW(p, keyname); }
    r = RegOpenKeyExW(HKEY_CLASSES_ROOT, p, 0, access, subkey);
    if(r == ERROR_SUCCESS) return S_OK;
    return r == ERROR_FILE_NOT_FOUND ? (keyname ? REGDB_E_KEYMISSING : REGDB_E_CLASSNOTREG) : REGDB_E_READREGDB;
}
HRESULT STORAGE_CreateOleStream(IStorage *storage, DWORD flags)
{
    static const WCHAR stream_1oleW[] = {1,'O','l','e',0};
    static const DWORD version_magic = 0x02000001;
    IStream *stream;
    HRESULT hr;

    hr = IStorage_CreateStream(storage, stream_1oleW, STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
    if (hr == S_OK)
    {
        struct empty_1ole_stream {
            DWORD version_magic;
            DWORD flags;
            DWORD update_options;
            DWORD reserved;
            DWORD mon_stream_size;
        };
        struct empty_1ole_stream stream_data;

        stream_data.version_magic = version_magic;
        stream_data.flags = flags;
        stream_data.update_options = 0;
        stream_data.reserved = 0;
        stream_data.mon_stream_size = 0;

        hr = IStream_Write(stream, &stream_data, sizeof(stream_data), NULL);
        IStream_Release(stream);
    }

    return hr;
}


int atolW(const WCHAR *s) { int n = 0, g = 1; if(*s == '-') { g = -1; s++; } while(*s >= '0' && *s <= '9') n = n * 10 + *s++ - '0'; return n * g; }
int strncmpW(const WCHAR *a, const WCHAR *b, int n) { for(; n > 0; n--, a++, b++) if(*a != *b || !*a) return *a - *b; return 0; }
WCHAR *strchrW(const WCHAR *s, WCHAR c) { for(; ; s++) { if(*s == c) return (WCHAR *)s; if(!*s) return NULL; } }
LONG open_classes_key(HKEY k, const WCHAR *name, REGSAM a, HKEY *out) { return RegOpenKeyExW(k, name, 0, a, out); }
BOOL actctx_get_miscstatus(const CLSID *c, DWORD aspect, DWORD *st) { return FALSE; }
/* the value is a string, sometimes a number */
LONG OLEUTL_ReadRegistryDWORDValue(HKEY key, DWORD *out)
{
    WCHAR b[32];
    DWORD t, n = sizeof(b) - sizeof(WCHAR);
    LONG  r;
    memset(b, 0, sizeof(b));
    r = RegQueryValueExW(key, NULL, NULL, &t, (BYTE *)b, &n);
    if(r == ERROR_SUCCESS) *out = t == REG_DWORD ? *(DWORD *)b : (DWORD)atolW(b);
    return r;
}
HRESULT copy_formatetc(FORMATETC *dst, const FORMATETC *src)
{
    *dst = *src;
    if(src->ptd) {
        dst->ptd = CoTaskMemAlloc(src->ptd->tdSize);
        if(!dst->ptd) return E_OUTOFMEMORY;
        memcpy(dst->ptd, src->ptd, src->ptd->tdSize);
    }
    return S_OK;
}
const char *wine_dbgstr_rect(const RECT *r) { return "(rect)"; }
