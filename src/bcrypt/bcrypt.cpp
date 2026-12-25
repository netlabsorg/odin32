/*
 * bcrypt - CNG (Cryptography API: Next Generation) stub
 * Odin32 compatibility DLL: provides the exports that current Windows programs
 * import so that they can be loaded; see the individual functions for what is
 * implemented and what merely reports "not supported".
 */
#include <os2win.h>

#define VC_STATUS_NOT_SUPPORTED     ((LONG)0xC00000BB)

/* No cryptographic provider is available: every call reports
   STATUS_NOT_SUPPORTED and callers (e.g. file hashing in editors) show an error. */
extern "C" {

LONG WINAPI BCryptOpenAlgorithmProvider(LPVOID *phAlgorithm, LPCWSTR pszAlgId,
                                        LPCWSTR pszImplementation, ULONG dwFlags)
{
    if(phAlgorithm) *phAlgorithm = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptCloseAlgorithmProvider(LPVOID hAlgorithm, ULONG dwFlags)
{
    return 0;
}

LONG WINAPI BCryptGetProperty(LPVOID hObject, LPCWSTR pszProperty, PUCHAR pbOutput,
                              ULONG cbOutput, ULONG *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptCreateHash(LPVOID hAlgorithm, LPVOID *phHash, PUCHAR pbHashObject,
                             ULONG cbHashObject, PUCHAR pbSecret, ULONG cbSecret, ULONG dwFlags)
{
    if(phHash) *phHash = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptHashData(LPVOID hHash, PUCHAR pbInput, ULONG cbInput, ULONG dwFlags)
{
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptFinishHash(LPVOID hHash, PUCHAR pbOutput, ULONG cbOutput, ULONG dwFlags)
{
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptDestroyHash(LPVOID hHash)
{
    return 0;
}

/* Patch 345: further CNG entry points imported by LibreOffice libxmlsec-mscng.dll.
   No provider exists, so all of them report STATUS_NOT_SUPPORTED, except
   BCryptGenRandom (patch 356, see below). */

/* Patch 356: BCryptGenRandom.  libxml2 (LibreOffice) calls it with hAlgorithm=NULL and
   BCRYPT_USE_SYSTEM_PREFERRED_RNG at start-up and calls abort() when it fails
   (proven by soff20.log: "libxml2: BCryptGenRandom failed", ExitProcess(3)).
   Odin has no cryptographic random source.  The bytes come from a generator that is
   seeded once per process from clock, performance counter, process/thread id and
   addresses.  This is NOT cryptographically strong; it is enough for the hash seeds
   libxml2 asks for.  ODIN_BCRYPTRNG=0 restores the old STATUS_NOT_SUPPORTED answer. */
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

#define VC_STATUS_INVALID_HANDLE    ((LONG)0xC0000008)
#define VC_STATUS_INVALID_PARAMETER ((LONG)0xC000000D)
#define VC_BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x00000002

static unsigned long long rngState = 0;
static LONG rngSeeded = 0;
static LONG rngCalls = 0;

static unsigned long long rngMix(unsigned long long z)
{
    z += 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static unsigned long long rngEntropy()
{
    LARGE_INTEGER qpc;
    FILETIME ft;
    unsigned long long e;
    int local = 0;

    qpc.LowPart = 0; qpc.HighPart = 0;
    QueryPerformanceCounter(&qpc);
    ft.dwLowDateTime = 0; ft.dwHighDateTime = 0;
    GetSystemTimeAsFileTime(&ft);

    e  = ((unsigned long long)qpc.HighPart << 32) | qpc.LowPart;
    e ^= ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    e ^= (unsigned long long)GetTickCount() << 17;
    e ^= (unsigned long long)GetCurrentProcessId() << 40;
    e ^= (unsigned long long)GetCurrentThreadId() << 24;
    e ^= (unsigned long long)(ULONG)&local << 7;
    return e;
}

LONG WINAPI BCryptGenRandom(LPVOID hAlgorithm, PUCHAR pbBuffer, ULONG cbBuffer, ULONG dwFlags)
{
    char env[8];
    ULONG i;
    unsigned long long v = 0;

    env[0] = 0;
    if(GetEnvironmentVariableA("ODIN_BCRYPTRNG", env, sizeof(env)) && env[0] == '0')
        return VC_STATUS_NOT_SUPPORTED;                  /* old behaviour of patch 345 */

    if(hAlgorithm) return VC_STATUS_INVALID_HANDLE;      /* no algorithm handles exist */
    if(!(dwFlags & VC_BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return VC_STATUS_INVALID_PARAMETER;
    if(cbBuffer == 0) return 0;
    if(!pbBuffer) return VC_STATUS_INVALID_PARAMETER;

    if(InterlockedExchange(&rngSeeded, 1) == 0) {
        rngState = rngMix(rngEntropy());
        OdinTraceExt("BCR356-seed", (DWORD)rngState, cbBuffer);
    }

    for(i = 0; i < cbBuffer; i++) {
        if((i & 7) == 0) {
            rngState += rngEntropy() ^ ((unsigned long long)InterlockedIncrement(&rngCalls) << 3);
            v = rngMix(rngState);
            rngState = v;
        }
        pbBuffer[i] = (UCHAR)(v & 0xFF);
        v >>= 8;
    }
    return 0;
}

LONG WINAPI BCryptSetProperty(LPVOID hObject, LPCWSTR pszProperty, PUCHAR pbInput,
                              ULONG cbInput, ULONG dwFlags)
{
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptGenerateSymmetricKey(LPVOID hAlgorithm, LPVOID *phKey, PUCHAR pbKeyObject,
                                       ULONG cbKeyObject, PUCHAR pbSecret, ULONG cbSecret,
                                       ULONG dwFlags)
{
    if(phKey) *phKey = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptGenerateKeyPair(LPVOID hAlgorithm, LPVOID *phKey, ULONG dwLength, ULONG dwFlags)
{
    if(phKey) *phKey = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptFinalizeKeyPair(LPVOID hKey, ULONG dwFlags)
{
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptImportKey(LPVOID hAlgorithm, LPVOID hImportKey, LPCWSTR pszBlobType,
                            LPVOID *phKey, PUCHAR pbKeyObject, ULONG cbKeyObject,
                            PUCHAR pbInput, ULONG cbInput, ULONG dwFlags)
{
    if(phKey) *phKey = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptImportKeyPair(LPVOID hAlgorithm, LPVOID hImportKey, LPCWSTR pszBlobType,
                                LPVOID *phKey, PUCHAR pbInput, ULONG cbInput, ULONG dwFlags)
{
    if(phKey) *phKey = NULL;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptExportKey(LPVOID hKey, LPVOID hExportKey, LPCWSTR pszBlobType,
                            PUCHAR pbOutput, ULONG cbOutput, ULONG *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptDestroyKey(LPVOID hKey)
{
    return 0;
}

LONG WINAPI BCryptEncrypt(LPVOID hKey, PUCHAR pbInput, ULONG cbInput, LPVOID pPaddingInfo,
                          PUCHAR pbIV, ULONG cbIV, PUCHAR pbOutput, ULONG cbOutput,
                          ULONG *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptDecrypt(LPVOID hKey, PUCHAR pbInput, ULONG cbInput, LPVOID pPaddingInfo,
                          PUCHAR pbIV, ULONG cbIV, PUCHAR pbOutput, ULONG cbOutput,
                          ULONG *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptVerifySignature(LPVOID hKey, LPVOID pPaddingInfo, PUCHAR pbHash, ULONG cbHash,
                                  PUCHAR pbSignature, ULONG cbSignature, ULONG dwFlags)
{
    return VC_STATUS_NOT_SUPPORTED;
}

LONG WINAPI BCryptKeyDerivation(LPVOID hKey, LPVOID pParameterList, PUCHAR pbDerivedKey,
                                ULONG cbDerivedKey, ULONG *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_STATUS_NOT_SUPPORTED;
}

} // extern "C"
