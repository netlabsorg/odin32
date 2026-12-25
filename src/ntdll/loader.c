/*
 * Copyright 2002 Dmitry Timoshkov for Codeweavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "winbase.h"
#include "ntdef.h"
#include "winnt.h"

NTSTATUS WINAPI LdrDisableThreadCalloutsForDll(HANDLE hModule)
{
    if (DisableThreadLibraryCalls(hModule))
	return STATUS_SUCCESS;
    else
	return STATUS_DLL_NOT_FOUND;
}

/*
 * Loader and memory functions newer programs call directly (Supermium's
 * Windows XP compatibility layer: PWRP_K32.DLL, P_*.DLL). Implemented on top
 * of the Win32 functions of KERNEL32.
 */
#define LDR_DLL_NOT_FOUND   0xC0000135
#define LDR_PROC_NOT_FOUND  0xC000007A

NTSTATUS WINAPI LdrLoadDll(LPCWSTR path, PULONG flags, PUNICODE_STRING name,
                           HMODULE *phModule)
{
    WCHAR   buf[MAX_PATH];
    HMODULE hMod;
    int     n;

    if (!name || !name->Buffer || !phModule) return STATUS_INVALID_PARAMETER;
    n = name->Length / sizeof(WCHAR);
    if (n >= MAX_PATH) return STATUS_INVALID_PARAMETER;
    memcpy(buf, name->Buffer, n * sizeof(WCHAR));
    buf[n] = 0;
    hMod = LoadLibraryW(buf);
    *phModule = hMod;
    return hMod ? STATUS_SUCCESS : LDR_DLL_NOT_FOUND;
}

NTSTATUS WINAPI LdrGetProcedureAddress(HMODULE hModule, PANSI_STRING name,
                                       ULONG ordinal, PVOID *address)
{
    char  buf[256];
    FARPROC proc;

    if (!address) return STATUS_INVALID_PARAMETER;
    if (name && name->Buffer) {
        int n = name->Length;
        if (n >= (int)sizeof(buf)) return STATUS_INVALID_PARAMETER;
        memcpy(buf, name->Buffer, n);
        buf[n] = 0;
        proc = GetProcAddress(hModule, buf);
    }
    else proc = GetProcAddress(hModule, (LPCSTR)ordinal);
    *address = (PVOID)proc;
    return proc ? STATUS_SUCCESS : LDR_PROC_NOT_FOUND;
}

/* only for the own process (NtCurrentProcess() == -1) */
NTSTATUS WINAPI NtAllocateVirtualMemory(HANDLE hProcess, PVOID *base, ULONG zerobits,
                                        PULONG size, ULONG type, ULONG protect)
{
    PVOID p;
    if (!base || !size) return STATUS_INVALID_PARAMETER;
    if (hProcess != (HANDLE)-1 && hProcess != GetCurrentProcess())
        return STATUS_INVALID_PARAMETER;          /* other processes: not supported */
    p = VirtualAlloc(*base, *size, type, protect);
    if (!p) return STATUS_NO_MEMORY;
    if (!*base) *base = p;
    return STATUS_SUCCESS;
}

/* base address of the module that contains pc, or NULL: search the
 * pages below pc for an MZ/PE header whose image covers pc */
PVOID WINAPI RtlPcToFileHeader(PVOID pc, PVOID *base)
{
    ULONG page = (ULONG)pc & ~0xFFFUL;
    PVOID mod  = NULL;
    int   i;

    for (i = 0; i < 0x8000 && page >= 0x10000; i++, page -= 0x1000) {
        BYTE *p = (BYTE *)page;
        LONG  off;
        if (IsBadReadPtr(p, 0x40)) break;
        if (p[0] != 'M' || p[1] != 'Z') continue;
        off = *(LONG *)(p + 0x3C);
        if (off <= 0 || off > 0x1000 - 0x58 || IsBadReadPtr(p + off, 0x58)) continue;
        if (*(DWORD *)(p + off) != 0x00004550 /* PE\0\0 */) continue;
        /* OptionalHeader.SizeOfImage at PE+0x18+0x38 */
        if ((ULONG)pc < page + *(DWORD *)(p + off + 0x18 + 0x38)) mod = p;
        break;
    }
    if (base) *base = mod;
    return mod;
}

/* callers of the calling function (frame pointer chain; 0 if unknown) */
VOID WINAPI RtlGetCallersAddress(PVOID *caller, PVOID *callerscaller)
{
    PVOID *fp = (PVOID *)__builtin_frame_address(0);
    PVOID a = 0, b = 0;
    if (fp && !IsBadReadPtr(fp, 8)) {
        PVOID *fp1 = (PVOID *)fp[0];                    /* frame of our caller */
        if (fp1 && !IsBadReadPtr(fp1, 8)) {
            a = fp1[1];                                 /* where our caller returns to */
            if (fp1[0] && !IsBadReadPtr(fp1[0], 8))
                b = ((PVOID *)fp1[0])[1];
        }
    }
    if (caller) *caller = a;
    if (callerscaller) *callerscaller = b;
}
