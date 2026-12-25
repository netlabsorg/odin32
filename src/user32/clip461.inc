/* ODIN 461 - clipboard format registration consistency.
 * Registry records are immutable after publication and owned for the
 * lifetime of USER32. Preserve the existing local Win32 atom namespace. */
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
static CRITICAL_SECTION clip461FormatCS;
static BOOL clip461FormatReady = FALSE;

static void clip461InitializeFormats(void)
{
    if (!clip461FormatReady)
    {
        InitializeCriticalSection(&clip461FormatCS);
        clip461FormatReady = TRUE;
        OdinTraceExt("CLIP461-registry", 1, 0);
    }
}

class Clip461FormatGuard
{
public:
    Clip461FormatGuard() : locked(clip461FormatReady)
    {
        if (locked)
        {
            DWORD saved = GetLastError();
            EnterCriticalSection(&clip461FormatCS);
            SetLastError(saved);
        }
    }
    ~Clip461FormatGuard()
    {
        if (locked)
        {
            DWORD saved = GetLastError();
            LeaveCriticalSection(&clip461FormatCS);
            SetLastError(saved);
        }
    }
private:
    BOOL locked;
    Clip461FormatGuard(const Clip461FormatGuard &);
    Clip461FormatGuard &operator=(const Clip461FormatGuard &);
};

/* The snapshot is safe to traverse after releasing the lock because the
 * published list nodes are never edited or removed. */
static PCLIPDYNFORMMAP clip461FormatHead(void)
{
    Clip461FormatGuard guard;
    return gpDynFormats;
}

static ULONG clip461FindMapping(UINT format)
{
    for (PCLIPDYNFORMMAP p = clip461FormatHead(); p; p = p->pNext)
        if (p->uOdin == format)
            return p->ulPM;
    return 0;
}

static ULONG clip461AddMapping(UINT uFormat, const char *pszFormatName)
{
    Clip461FormatGuard guard;
    ULONG existing = clip461FindMapping(uFormat);
    if (existing)
        return existing;

    char szFormat[64];
    BOOL ownName = pszFormatName != NULL;
    if (!pszFormatName)
    {
        if (uFormat >= CF_PRIVATEFIRST && uFormat <= CF_PRIVATELAST)
            sprintf(szFormat, SZFMT_PRIVATE_PREFIX "%u", uFormat);
        else if (uFormat >= CF_GDIOBJFIRST && uFormat <= CF_GDIOBJLAST)
            sprintf(szFormat, SZFMT_GDIOBJ_PREFIX "%u", uFormat);
        else
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        pszFormatName = szFormat;
    }

    /* Allocate the entire record before registering the PM atom. */
    PCLIPDYNFORMMAP p = (PCLIPDYNFORMMAP)malloc(sizeof(*p));
    if (!p)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    char *ownedName = ownName ? strdup(pszFormatName) : NULL;
    if (ownName && !ownedName)
    {
        free(p);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }

    ULONG ulPMFormat = OSLibWinAddAtom(OSLibWinQuerySystemAtomTable(),
                                      pszFormatName);
    if (!ulPMFormat)
    {
        free(ownedName);
        free(p);
        SetLastError(ERROR_GEN_FAILURE);
        return 0;
    }

    p->pszName = ownedName;
    p->ulPM = ulPMFormat;
    p->uOdin = uFormat;
    p->pNext = gpDynFormats;
    gpDynFormats = p;
    return ulPMFormat;
}

/* Use the canonical spelling already held in the local atom table.
 * Keep the established ODIN PM name prefix and maximum suffix length. */
static UINT clip461FinishRegistration(ATOM atom)
{
    if (atom < MAXINTATOM)
    {
        if (atom)
            SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    char canonical[256];
    char pmName[256];
    canonical[0] = 0;
    UINT n = GetAtomNameA(atom, canonical, sizeof(canonical));
    if (!n || n >= sizeof(canonical))
    {
        DWORD err = GetLastError();
        DeleteAtom(atom);
        SetLastError(err ? err : ERROR_INVALID_PARAMETER);
        return 0;
    }
    canonical[n] = 0;
    strcpy(pmName, "odin32 dyn: ");
    strncat(pmName, canonical, 242);
    if (!clip461AddMapping((UINT)atom, pmName))
    {
        DWORD err = GetLastError();
        DeleteAtom(atom);
        SetLastError(err ? err : ERROR_GEN_FAILURE);
        return 0;
    }
    SetLastError(ERROR_SUCCESS);
    return (UINT)atom;
}

static UINT clip461RegisterA(LPCSTR name)
{
    if (!name || !HIWORD(name) || !*name)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    Clip461FormatGuard guard;
    ATOM atom = FindAtomA(name);
    if (atom >= MAXINTATOM && clip461FindMapping(atom))
    {
        SetLastError(ERROR_SUCCESS);
        return (UINT)atom;
    }
    return clip461FinishRegistration(AddAtomA(name));
}

static UINT clip461RegisterW(LPCWSTR name)
{
    if (!name || !HIWORD(name) || !*name)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    Clip461FormatGuard guard;
    ATOM atom = FindAtomW(name);
    if (atom >= MAXINTATOM && clip461FindMapping(atom))
    {
        SetLastError(ERROR_SUCCESS);
        return (UINT)atom;
    }
    return clip461FinishRegistration(AddAtomW(name));
}
