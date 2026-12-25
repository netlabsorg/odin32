/*
 * Odin: resources of MSI.DLL (from Wine 1.0 msi.rc: version, English and
 * German message strings, feature tree bitmaps; the msiserver typelib is
 * left out because the OLE automation object is not built on Odin)
 */
#include "winuser.h"
#include "odinrsrc.h"

LANGUAGE LANG_NEUTRAL, SUBLANG_NEUTRAL

1 VERSIONINFO
 FILEVERSION 3,1,4000,2435
 PRODUCTVERSION 3,1,4000,2435
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0x0L
 FILEOS 0x40004L
 FILETYPE 0x2L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904E4"
        BEGIN
            VALUE "Comments", "Odin32 System Dll, port of Wine 1.0 msi\0"
            VALUE "CompanyName", "Odin Team\0"
            VALUE "FileDescription", "Windows Installer\0"
            VALUE "FileVersion", "3.1.4000.2435\0"
            VALUE "InternalName", "MSI\0"
            VALUE "LegalCopyright", "LGPL, Wine project\0"
            VALUE "OriginalFilename", "MSI.DLL\0"
            VALUE "ProductName", "Odin32 - MSI\0"
            VALUE "ProductVersion", "3.1.4000.2435\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 0x04E4
    END
END

0x1001 BITMAP instadvert.bmp
0x1002 BITMAP instabsent.bmp
0x1003 BITMAP instlocal.bmp


LANGUAGE LANG_ENGLISH, SUBLANG_DEFAULT

STRINGTABLE DISCARDABLE
{
	4 "The specified installation package could not be opened.  Please check the file path and try again."
	5 "path %s not found"
	9 "insert disk %s"
	10 "bad parameters"
	11 "enter which folder contains %s"
	12 "install source for feature missing"
	13 "network drive for feature missing"
	14 "feature from:"
	15 "choose which folder contains %s"
}


LANGUAGE LANG_GERMAN, SUBLANG_NEUTRAL

STRINGTABLE DISCARDABLE
{
	4 "The specified installation package could not be opened.  Please check the file path and try again."
	5 "Der Pfad %s wurde nicht gefunden."
	9 "Bitte Disk %s einlegen."
	10 "schlechte Parameter"
	11 "Geben Sie das Verzeichnis ein, das %s enthält."
	12 "Die Installationsquelle für das Feature fehlt."
	13 "Das Netzwerklaufwerk für das Feature fehlt."
	14 "Feature von:"
	15 "Wählen Sie das Verzeichnis aus, das %s enthält."
}
