/* $Id: avifil32.orc,v 1.1 2000-03-06 23:38:16 bird Exp $ */

#include "winuser.h"
#include "odinrsrc.h"
#include "avires.h"

/* strings and dialog from Wine 3.0 dlls/avifil32/avifil32.rc
 * Copyright 2002 Michael Guennewig, GNU LGPL 2.1 or later, see COPYING.LIB */
LANGUAGE LANG_NEUTRAL, SUBLANG_NEUTRAL


/////////////////////////////////////////////////////////////////////////////
//
// Version (based on NT 4 SP3 avifil32.dll)
//

1 VERSIONINFO
 FILEVERSION ODIN_FILEVERSION
 PRODUCTVERSION ODIN_PRODUCTVERSION
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0xaL
 FILEOS 0x10001L
 FILETYPE 0x1L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904E4"
        BEGIN
            VALUE "Comments", "Odin32 System Dll\0"
            VALUE "CompanyName", "Odin Team\0"
            VALUE "FileDescription", "AVIFIL32 System dll\0"
            VALUE "FileVersion", "4.00\0"
            VALUE "InternalName", "AVIFIL32\0"
            VALUE "LegalCopyright", "LGPL, Wine project\0"
            VALUE "LegalTrademarks", "\0"
            VALUE "OriginalFilename", "AVIFIL32.DLL\0"
            VALUE "ProductName", "Odin32 - AVIFIL32\0"
            VALUE "ProductVersion", "4.00\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
	VALUE "Translation", 0x409, 0x04E4
    END
END

STRINGTABLE DISCARDABLE
BEGIN
    IDS_WAVESTREAMFORMAT  "Waveform: %s"
    IDS_WAVEFILETYPE      "Waveform"
    IDS_ALLMULTIMEDIA     "All multimedia files"
    IDS_ALLFILES          "All files (*.*)"
    IDS_VIDEO             "video"
    IDS_AUDIO             "audio"
    IDS_AVIFILETYPE       "AVI default file handler"
    IDS_UNCOMPRESSED      "uncompressed"
END

IDD_SAVEOPTIONS DIALOG 43, 37, 226, 82
STYLE DS_MODALFRAME | WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU
CAPTION "Compress options"
FONT 8, "MS Shell Dlg"
BEGIN
    LTEXT           "&Choose a stream:",-1,5,5,154,10
    COMBOBOX        IDC_STREAM,5,18,154,61,CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP
    PUSHBUTTON      "&Options...",IDC_OPTIONS,170,17,50,14
    AUTOCHECKBOX    "&Interleave every",IDC_INTERLEAVE,5,42,85,11,WS_TABSTOP
    EDITTEXT        IDC_INTERLEAVEEVERY,91,41,32,12,ES_AUTOHSCROLL
    LTEXT           "frames",-1,129,43,36,9
    LTEXT           "Current format:",-1,5,56,73,9
    LTEXT           "",IDC_FORMATTEXT,80,56,88,26
    DEFPUSHBUTTON   "OK",IDOK,170,42,50,14
    PUSHBUTTON      "Cancel",IDCANCEL,170,61,50,14
END
