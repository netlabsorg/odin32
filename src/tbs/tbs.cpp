/*
 * tbs - TPM Base Services for Odin32. There is no TPM: every call reports
 * TBS_E_TPM_NOT_FOUND. Supermium/Chromium delay-loads TBS.DLL (Tbsi_GetDeviceInfo)
 * and ends the process when the DLL is missing.
 */
#include <os2win.h>

#define TBS_E_BAD_PARAMETER     ((LONG)0x80284002L)
#define TBS_E_TPM_NOT_FOUND     ((LONG)0x8028400FL)

extern "C" {

LONG WINAPI Tbsi_GetDeviceInfo(UINT32 size, PVOID info)
{
    if(!info) return TBS_E_BAD_PARAMETER;
    return TBS_E_TPM_NOT_FOUND;
}
LONG WINAPI Tbsi_Context_Create(PVOID params, PVOID *phContext)
{
    if(phContext) *phContext = NULL;
    return TBS_E_TPM_NOT_FOUND;
}
LONG WINAPI Tbsip_Context_Close(PVOID hContext)                         { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsip_Submit_Command(PVOID h, UINT32 loc, UINT32 prio, const BYTE *cmd, UINT32 cmdLen,
                                 BYTE *res, UINT32 *resLen)              { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsip_Cancel_Commands(PVOID hContext)                       { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsi_Get_TCG_Log(PVOID h, BYTE *out, UINT32 *outLen)        { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsi_Get_TCG_Log_Ex(UINT32 type, BYTE *out, UINT32 *outLen) { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsi_Physical_Presence_Command(PVOID h, const BYTE *in, UINT32 inLen,
                                           BYTE *out, UINT32 *outLen)    { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsi_Revoke_Attestation(void)                               { return TBS_E_TPM_NOT_FOUND; }
LONG WINAPI Tbsi_Get_OwnerAuth(PVOID h, UINT32 type, BYTE *out, UINT32 *outLen) { return TBS_E_TPM_NOT_FOUND; }
BOOL WINAPI Tbsi_Is_Tpm_Present(void)                                   { return FALSE; }

} // extern "C"
