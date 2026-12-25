/*
 * Patch 363: path functions of api-ms-win-core-path-l1-1-0 (PathCch*, PathAlloc*,
 * PathIsUNCEx). On Windows 8+ they live in kernelbase; Odin maps the API set
 * to KERNEL32. LibreOffice's python311.dll imports them (PathCchFindExtension
 * was reported missing).
 *
 * Own implementation after the Microsoft documentation.
 *
 * Project Odin Software License can be found in LICENSE.TXT
 */

#include <odin.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"

#define P363_MAX_CCH            0x8000
#define P363_ALLOW_LONG_PATHS   0x01
#define P363_S_OK               ((LONG)0)
#define P363_S_FALSE            ((LONG)1)
#define P363_E_INVALIDARG       ((LONG)0x80070057)
#define P363_E_OUTOFMEMORY      ((LONG)0x8007000E)
#define P363_E_INSUFFICIENT     ((LONG)0x8007007A)  /* HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) */
#define P363_E_RANGE            ((LONG)0x800700CE)  /* HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE) */

static const WCHAR p363empty[1] = { 0 };

static DWORD p363len(const WCHAR *s)
{
    DWORD n = 0;
    while(s[n]) n++;
    return n;
}

static int p363alpha(WCHAR c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int p363drive(const WCHAR *p)
{
    return p363alpha(p[0]) && p[1] == ':';
}

static int p363prefix(const WCHAR *p)          /* \\?\ */
{
    return p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\';
}

static int p363prefixunc(const WCHAR *p)       /* \\?\UNC\ */
{
    return p363prefix(p) && (p[4] == 'U' || p[4] == 'u') && (p[5] == 'N' || p[5] == 'n') &&
           (p[6] == 'C' || p[6] == 'c') && p[7] == '\\';
}

/* length of the root of p, a backslash that follows the root included;
   -1 when the path has no root */
static int p363root(const WCHAR *p)
{
    int i;
    if(p363prefixunc(p)) {
        i = 8;
        while(p[i] && p[i] != '\\') i++;            /* server */
        if(p[i] == '\\') {
            i++;
            while(p[i] && p[i] != '\\') i++;        /* share */
        }
        if(p[i] == '\\') i++;
        return i;
    }
    if(p363prefix(p)) {
        if(p363drive(p + 4))
            return p[6] == '\\' ? 7 : 6;
        i = 4;                                      /* volume GUID or other */
        while(p[i] && p[i] != '\\') i++;
        if(p[i] == '\\') i++;
        return i;
    }
    if(p[0] == '\\' && p[1] == '\\') {
        i = 2;
        while(p[i] && p[i] != '\\') i++;            /* server */
        if(p[i] == '\\') {
            i++;
            while(p[i] && p[i] != '\\') i++;        /* share */
        }
        if(p[i] == '\\') i++;
        return i;
    }
    if(p[0] == '\\')
        return 1;
    if(p363drive(p))
        return p[2] == '\\' ? 3 : 2;
    return -1;
}

static LONG p363copyout(WCHAR *out, DWORD size, const WCHAR *src)
{
    DWORD n = p363len(src);
    if(n + 1 > size) {
        if(size) out[0] = 0;
        return P363_E_INSUFFICIENT;
    }
    memcpy(out, src, (n + 1) * sizeof(WCHAR));
    return P363_S_OK;
}

/* canonicalize in into a new LocalAlloc'ed string */
static LONG p363canon(const WCHAR *in, ULONG flags, WCHAR **res)
{
    DWORD n, o = 0, i;
    int r;
    WCHAR *out;

    *res = NULL;
    n = p363len(in);
    if(n >= P363_MAX_CCH)
        return P363_E_INVALIDARG;
    out = (WCHAR *)LocalAlloc(LMEM_FIXED, (n + 2) * sizeof(WCHAR));
    if(!out)
        return P363_E_OUTOFMEMORY;

    r = p363root(in);
    if(r > 0) {
        memcpy(out, in, r * sizeof(WCHAR));
        o = (DWORD)r;
    }
    i = r > 0 ? (DWORD)r : 0;
    {
        DWORD base = i;
        while(i < n) {
            DWORD st = i, e = i, seg;
            while(e < n && in[e] != '\\') e++;
            seg = e - st;
            if(seg == 1 && in[st] == '.') {
                /* "." is dropped */
            } else if(seg == 2 && in[st] == '.' && in[st + 1] == '.') {
                /* ".." removes the previous segment, never the root */
                while(o > base && out[o - 1] != '\\') o--;
                if(o > base && out[o - 1] == '\\') o--;
            } else if(seg > 0) {
                if(o > base && out[o - 1] != '\\')
                    out[o++] = '\\';
                memcpy(out + o, in + st, seg * sizeof(WCHAR));
                o += seg;
            }
            i = (e < n) ? e + 1 : e;
        }
        /* a trailing backslash of the input is kept */
        if(n > base && in[n - 1] == '\\' && o > base && out[o - 1] != '\\')
            out[o++] = '\\';
    }
    out[o] = 0;

    if(o == 0) {
        out[0] = '\\';
        out[1] = 0;
        o = 1;
    }
    if(o >= MAX_PATH && !(flags & P363_ALLOW_LONG_PATHS) && !p363prefix(out)) {
        LocalFree(out);
        return P363_E_RANGE;
    }
    *res = out;
    return P363_S_OK;
}

/* join p1 and p2 into a new LocalAlloc'ed string (not yet canonicalized) */
static LONG p363join(const WCHAR *p1, const WCHAR *p2, WCHAR **res)
{
    DWORD n1, n2;
    WCHAR *out;

    *res = NULL;
    if(!p1 && !p2)
        return P363_E_INVALIDARG;
    if(!p1) p1 = p363empty;
    if(!p2) p2 = p363empty;
    n1 = p363len(p1);
    n2 = p363len(p2);
    out = (WCHAR *)LocalAlloc(LMEM_FIXED, (n1 + n2 + 4) * sizeof(WCHAR));
    if(!out)
        return P363_E_OUTOFMEMORY;

    if(p2[0] == '\\' && p2[1] != '\\') {
        /* rooted relative to the current drive: keep the drive of p1 */
        int r1 = p363root(p1);
        DWORD keep = 0;
        if(r1 > 0 && !(p1[0] == '\\' && p1[1] != '\\')) {
            keep = (DWORD)r1;
            if(p1[keep - 1] == '\\') keep--;
        }
        memcpy(out, p1, keep * sizeof(WCHAR));
        memcpy(out + keep, p2, (n2 + 1) * sizeof(WCHAR));
    } else if(p363root(p2) > 0) {
        memcpy(out, p2, (n2 + 1) * sizeof(WCHAR));    /* p2 is absolute */
    } else if(n1 == 0) {
        memcpy(out, p2, (n2 + 1) * sizeof(WCHAR));
    } else {
        memcpy(out, p1, n1 * sizeof(WCHAR));
        if(n2 && p1[n1 - 1] != '\\')
            out[n1++] = '\\';
        memcpy(out + n1, p2, (n2 + 1) * sizeof(WCHAR));
    }
    *res = out;
    return P363_S_OK;
}

LONG WIN32API PathAllocCanonicalize(const WCHAR *in, ULONG flags, WCHAR **out)
{
    if(!out) return P363_E_INVALIDARG;
    *out = NULL;
    if(!in) return P363_E_INVALIDARG;
    return p363canon(in, flags, out);
}

LONG WIN32API PathAllocCombine(const WCHAR *p1, const WCHAR *p2, ULONG flags, WCHAR **out)
{
    WCHAR *j;
    LONG hr;
    if(!out) return P363_E_INVALIDARG;
    *out = NULL;
    hr = p363join(p1, p2, &j);
    if(hr != P363_S_OK) return hr;
    hr = p363canon(j, flags, out);
    LocalFree(j);
    return hr;
}

LONG WIN32API PathCchCanonicalizeEx(WCHAR *out, DWORD size, const WCHAR *in, ULONG flags)
{
    WCHAR *b;
    LONG hr;
    if(!out || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    out[0] = 0;
    hr = PathAllocCanonicalize(in, flags, &b);
    if(hr != P363_S_OK) return hr;
    hr = p363copyout(out, size, b);
    LocalFree(b);
    return hr;
}

LONG WIN32API PathCchCanonicalize(WCHAR *out, DWORD size, const WCHAR *in)
{
    if(size > MAX_PATH) size = MAX_PATH;
    return PathCchCanonicalizeEx(out, size, in, 0);
}

LONG WIN32API PathCchCombineEx(WCHAR *out, DWORD size, const WCHAR *p1, const WCHAR *p2, ULONG flags)
{
    WCHAR *b;
    LONG hr;
    if(!out || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    hr = PathAllocCombine(p1, p2, flags, &b);
    if(hr != P363_S_OK) {
        out[0] = 0;
        return hr;
    }
    hr = p363copyout(out, size, b);
    LocalFree(b);
    return hr;
}

LONG WIN32API PathCchCombine(WCHAR *out, DWORD size, const WCHAR *p1, const WCHAR *p2)
{
    return PathCchCombineEx(out, size, p1, p2, 0);
}

LONG WIN32API PathCchAppendEx(WCHAR *path, DWORD size, const WCHAR *more, ULONG flags)
{
    WCHAR *b;
    LONG hr;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    if(more && more[0] == '\\' && more[1] != '\\')
        more++;                                     /* "\x" is appended as "x" */
    hr = PathAllocCombine(path, more, flags, &b);
    if(hr != P363_S_OK) return hr;
    hr = p363copyout(path, size, b);
    LocalFree(b);
    return hr;
}

LONG WIN32API PathCchAppend(WCHAR *path, DWORD size, const WCHAR *more)
{
    return PathCchAppendEx(path, size, more, 0);
}

LONG WIN32API PathCchAddBackslashEx(WCHAR *path, DWORD size, WCHAR **end, DWORD *remaining)
{
    DWORD n;
    if(end) *end = NULL;
    if(remaining) *remaining = 0;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    n = p363len(path);
    if(n >= size) return P363_E_INVALIDARG;
    if(n == 0 || path[n - 1] == '\\') {
        if(end) *end = path + n;
        if(remaining) *remaining = size - n;
        return P363_S_FALSE;
    }
    if(n + 2 > size) {
        if(end) *end = path + size;
        return P363_E_INSUFFICIENT;
    }
    path[n++] = '\\';
    path[n] = 0;
    if(end) *end = path + n;
    if(remaining) *remaining = size - n;
    return P363_S_OK;
}

LONG WIN32API PathCchAddBackslash(WCHAR *path, DWORD size)
{
    return PathCchAddBackslashEx(path, size, NULL, NULL);
}

LONG WIN32API PathCchRemoveBackslashEx(WCHAR *path, DWORD size, WCHAR **end, DWORD *remaining)
{
    DWORD n;
    int r;
    if(end) *end = NULL;
    if(remaining) *remaining = 0;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    n = p363len(path);
    if(n >= size) return P363_E_INVALIDARG;
    if(n > 0 && path[n - 1] == '\\') {
        r = p363root(path);
        if(!(r > 0 && (DWORD)r == n)) {             /* "C:\" or "\" keep their backslash */
            path[--n] = 0;
            if(end) *end = path + n;
            if(remaining) *remaining = size - n;
            return P363_S_OK;
        }
        if(end) *end = path + n - 1;
        if(remaining) *remaining = size - n + 1;
        return P363_S_FALSE;
    }
    if(end) *end = path + n;
    if(remaining) *remaining = size - n;
    return P363_S_FALSE;
}

LONG WIN32API PathCchRemoveBackslash(WCHAR *path, DWORD size)
{
    return PathCchRemoveBackslashEx(path, size, NULL, NULL);
}

LONG WIN32API PathCchFindExtension(const WCHAR *path, DWORD size, const WCHAR **ext)
{
    const WCHAR *last = NULL;
    DWORD i;
    if(!ext) return P363_E_INVALIDARG;
    *ext = NULL;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    for(i = 0; i < size && path[i]; i++) {
        if(path[i] == '\\' || path[i] == ' ') last = NULL;
        else if(path[i] == '.') last = path + i;
    }
    if(i >= size) return P363_E_INVALIDARG;         /* not terminated within size */
    *ext = last ? last : path + i;
    return P363_S_OK;
}

static int p363validext(const WCHAR *ext)
{
    const WCHAR *p = ext;
    if(*p == '.') p++;
    for(; *p; p++)
        if(*p == '.' || *p == ' ' || *p == '\\') return 0;
    return 1;
}

LONG WIN32API PathCchAddExtension(WCHAR *path, DWORD size, const WCHAR *ext)
{
    const WCHAR *cur;
    DWORD n, el;
    int dot;
    LONG hr;
    if(!path || !ext || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    if(!p363validext(ext)) return P363_E_INVALIDARG;
    hr = PathCchFindExtension(path, size, &cur);
    if(hr != P363_S_OK) return hr;
    if(*cur) return P363_S_FALSE;                   /* has an extension already */
    dot = ext[0] == '.';
    el = p363len(ext);
    if(el == 0 || (dot && el == 1)) return P363_S_OK;
    n = p363len(path);
    if(n + (dot ? 0 : 1) + el + 1 > size) return P363_E_INSUFFICIENT;
    if(!dot) path[n++] = '.';
    memcpy(path + n, ext, (el + 1) * sizeof(WCHAR));
    return P363_S_OK;
}

LONG WIN32API PathCchRemoveExtension(WCHAR *path, DWORD size)
{
    const WCHAR *cur;
    LONG hr;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    hr = PathCchFindExtension(path, size, &cur);
    if(hr != P363_S_OK) return hr;
    if(*cur) {
        *(WCHAR *)cur = 0;
        return P363_S_OK;
    }
    return P363_S_FALSE;
}

LONG WIN32API PathCchRenameExtension(WCHAR *path, DWORD size, const WCHAR *ext)
{
    LONG hr;
    if(!path || !ext || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    if(!p363validext(ext)) return P363_E_INVALIDARG;
    hr = PathCchRemoveExtension(path, size);
    if(hr != P363_S_OK && hr != P363_S_FALSE) return hr;
    hr = PathCchAddExtension(path, size, ext);
    return hr == P363_S_FALSE ? P363_S_OK : hr;
}

LONG WIN32API PathCchSkipRoot(const WCHAR *path, const WCHAR **rootend)
{
    int r;
    if(!rootend) return P363_E_INVALIDARG;
    *rootend = NULL;
    if(!path || !path[0]) return P363_E_INVALIDARG;
    r = p363root(path);
    if(r <= 0) return P363_E_INVALIDARG;
    *rootend = path + r;
    return P363_S_OK;
}

BOOL WIN32API PathCchIsRoot(const WCHAR *path)
{
    int r;
    DWORD n;
    if(!path || !path[0]) return FALSE;
    n = p363len(path);
    r = p363root(path);
    if(r <= 0 || (DWORD)r != n) return FALSE;
    if(p363drive(path) && n == 2) return FALSE;     /* "C:" is not a root */
    /* "\\server\share\" ends with a backslash after the share: not a root */
    if(n > 2 && path[n - 1] == '\\' && path[0] == '\\' && path[1] == '\\') {
        const WCHAR *p = path + (p363prefixunc(path) ? 8 : (p363prefix(path) ? 4 : 2));
        if(!p363prefix(path) || p363prefixunc(path)) {
            while(*p && *p != '\\') p++;
            if(*p == '\\' && p != path + n - 1) return FALSE;
        }
    }
    return TRUE;
}

LONG WIN32API PathCchRemoveFileSpec(WCHAR *path, DWORD size)
{
    WCHAR *start, *p, *last = NULL;
    int r;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    r = p363root(path);
    start = path + (r > 0 ? r : 0);
    for(p = start; *p; p++)
        if(*p == '\\') last = p;
    if(last) {
        *last = 0;
        return P363_S_OK;
    }
    if(*start) {
        *start = 0;
        return P363_S_OK;
    }
    return P363_S_FALSE;
}

LONG WIN32API PathCchStripToRoot(WCHAR *path, DWORD size)
{
    int r;
    DWORD n;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    r = p363root(path);
    if(r <= 0) return P363_E_INVALIDARG;
    n = p363len(path);
    /* "\\server\share\x" -> "\\server\share" */
    if(path[0] == '\\' && path[1] == '\\' && (!p363prefix(path) || p363prefixunc(path)) &&
       path[r - 1] == '\\')
        r--;
    if((DWORD)r >= n) return P363_S_FALSE;
    path[r] = 0;
    return P363_S_OK;
}

LONG WIN32API PathCchStripPrefix(WCHAR *path, DWORD size)
{
    DWORD n;
    if(!path || size == 0 || size > P363_MAX_CCH) return P363_E_INVALIDARG;
    n = p363len(path);
    if(p363prefixunc(path)) {
        /* \\?\UNC\server -> \\server */
        memmove(path + 2, path + 8, (n - 8 + 1) * sizeof(WCHAR));
        return P363_S_OK;
    }
    if(p363prefix(path) && p363drive(path + 4)) {
        memmove(path, path + 4, (n - 4 + 1) * sizeof(WCHAR));
        return P363_S_OK;
    }
    return P363_S_FALSE;
}

BOOL WIN32API PathIsUNCEx(const WCHAR *path, const WCHAR **server)
{
    if(server) *server = NULL;
    if(!path) return FALSE;
    if(p363prefixunc(path)) {
        if(server) *server = path + 8;
        return TRUE;
    }
    if(path[0] == '\\' && path[1] == '\\' && path[2] != '?') {
        if(server) *server = path + 2;
        return TRUE;
    }
    return FALSE;
}
