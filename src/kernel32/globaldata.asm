;; @file
; Global DLL data for KERNEL32.DLL.
;
; Note: sizes of data variables must be kept in sync with their C declarations!
;

.386
                NAME    globaldata

SHARED_DGROUP   GROUP _GLOBALDATA

_GLOBALDATA     SEGMENT DWORD PUBLIC USE32 'DATA'

;
; heapshared.cpp:
;

                PUBLIC _sharedHeap
                PUBLIC _pSharedMem
                PUBLIC _pageBitmap
                PUBLIC _refCount

PAGE_SIZE               = 4096
MAX_HEAPSIZE            = (8*1024*1024)
MAX_HEAPPAGES		= (MAX_HEAPSIZE/PAGE_SIZE)

; extern Heap_t  sharedHeap; // = 0
_sharedHeap     DD 0
; extern PVOID   pSharedMem; // = NULL
_pSharedMem     DD 0
; extern BYTE    pageBitmap[MAX_HEAPPAGES]; // = {0}
_pageBitmap     DB MAX_HEAPPAGES DUP (0)
; extern ULONG   refCount; // = 0;
_refCount       DD 0

;
; mmap.h/mmap.cpp:
;
                PUBLIC _globalmapcritsect
                PUBLIC __ZN11Win32MemMap7memmapsE

; extern CRITICAL_SECTION_OS2 globalmapcritsect; // = {0}
_globalmapcritsect          DD 6 DUP (0)
; /*static*/ Win32MemMap *Win32MemMap::memmaps; // = NULL
__ZN11Win32MemMap7memmapsE  DD 0

;
; patch 533 (kobjects.cpp): handles handed to a child process
; 64 entries of 10 DWORDs: pid, handle, size, protect, name[24 bytes]
;
                PUBLIC _OdinXbox533
                PUBLIC _OdinXboxNext533
_OdinXbox533                DD 640 DUP (0)
_OdinXboxNext533            DD 0

;
; patch 538 (kobjects.cpp), entries of 10 DWORDs: pid, handle, size, protect, name[24]
; OdinDir538:  1024 entries, every section handle of every process
; OdinMail538:  512 entries, handles given to a running process, not fetched yet
;
                PUBLIC _OdinDir538
                PUBLIC _OdinMail538
                PUBLIC _OdinXval538
_OdinDir538                 DD 10240 DUP (0)
_OdinMail538                DD 5120 DUP (0)
_OdinXval538                DD 0

;
; patch 539 (kobjects.cpp): files given to a running process, 64 entries of
; 72 DWORDs: pid, handle, access, share, flags, position low/high, 0, path[256]
;
                PUBLIC _OdinFile539
_OdinFile539                DD 4608 DUP (0)

;
; patch 650 (progcfg636.cpp): running programs for ODINCFG.EXE, 64 entries of
; 66 DWORDs: pid, path[260]
;
                PUBLIC _OdinRun650
_OdinRun650                 DD 4224 DUP (0)

_GLOBALDATA     ENDS

                END

