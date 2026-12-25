/*
 * ncrypt - CNG key storage stub (patch 345)
 * Odin32 compatibility DLL: provides the exports that current Windows programs
 * import (LibreOffice libxmlsec-mscng.dll) so that they can be loaded.
 * There is no key storage provider: every call reports NTE_NOT_SUPPORTED,
 * so document signing/encryption with stored keys is not available.
 */
#include <os2win.h>

#define VC_NTE_NOT_SUPPORTED    ((LONG)0x80090029)

extern "C" {

LONG WINAPI NCryptOpenStorageProvider(ULONG_PTR *phProvider, LPCWSTR pszProviderName, DWORD dwFlags)
{
    if(phProvider) *phProvider = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptFreeObject(ULONG_PTR hObject)
{
    return 0;
}

LONG WINAPI NCryptGetProperty(ULONG_PTR hObject, LPCWSTR pszProperty, PBYTE pbOutput,
                              DWORD cbOutput, DWORD *pcbResult, DWORD dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptImportKey(ULONG_PTR hProvider, ULONG_PTR hImportKey, LPCWSTR pszBlobType,
                            LPVOID pParameterList, ULONG_PTR *phKey, PBYTE pbData,
                            DWORD cbData, DWORD dwFlags)
{
    if(phKey) *phKey = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptSignHash(ULONG_PTR hKey, LPVOID pPaddingInfo, PBYTE pbHashValue,
                           DWORD cbHashValue, PBYTE pbSignature, DWORD cbSignature,
                           DWORD *pcbResult, DWORD dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptDecrypt(ULONG_PTR hKey, PBYTE pbInput, DWORD cbInput, LPVOID pPaddingInfo,
                          PBYTE pbOutput, DWORD cbOutput, DWORD *pcbResult, DWORD dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptSecretAgreement(ULONG_PTR hPrivKey, ULONG_PTR hPubKey,
                                  ULONG_PTR *phAgreedSecret, DWORD dwFlags)
{
    if(phAgreedSecret) *phAgreedSecret = 0;
    return VC_NTE_NOT_SUPPORTED;
}

LONG WINAPI NCryptDeriveKey(ULONG_PTR hSharedSecret, LPCWSTR pwszKDF, LPVOID pParameterList,
                            PBYTE pbDerivedKey, DWORD cbDerivedKey, DWORD *pcbResult, ULONG dwFlags)
{
    if(pcbResult) *pcbResult = 0;
    return VC_NTE_NOT_SUPPORTED;
}

} // extern "C"
