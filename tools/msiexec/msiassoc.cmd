/* REXX: associate *.MSI (and *.MSP) with Odin's PE.EXE, so that a double click
 * on a .msi file starts the Windows Installer (PE.EXE hands it to MSIEXEC.EXE).
 *
 * Usage:   msiassoc            (PE.EXE is searched in PATH)
 *          msiassoc <path to PE.EXE>
 *          msiassoc remove     (delete the program objects again)
 */
call RxFuncAdd 'SysLoadFuncs', 'RexxUtil', 'SysLoadFuncs'
call SysLoadFuncs

parse arg arg1
if translate(strip(arg1)) = 'REMOVE' then do
    call SysDestroyObject '<ODIN_MSI_INSTALL>'
    call SysDestroyObject '<ODIN_MSP_PATCH>'
    say 'Removed.'
    exit 0
end

pe = strip(arg1)
if pe = '' then pe = SysSearchPath('PATH', 'PE.EXE')
if pe = '' then do
    say 'PE.EXE not found. Run: msiassoc <full path of PE.EXE>'
    exit 1
end

/* not on the desktop: the objects only exist to carry the association */
loc = '<WP_NOWHERE>'
dir = filespec('drive', pe) || filespec('path', pe)

s1 = 'OBJECTID=<ODIN_MSI_INSTALL>;EXENAME='pe';PARAMETERS=%*;STARTUPDIR='dir';PROGTYPE=PM;ASSOCFILTER=*.MSI;'
s2 = 'OBJECTID=<ODIN_MSP_PATCH>;EXENAME='pe';PARAMETERS=%*;STARTUPDIR='dir';PROGTYPE=PM;ASSOCFILTER=*.MSP;'

if SysCreateObject('WPProgram', 'Odin Windows Installer', loc, s1, 'REPLACE') then
    say '*.MSI is now associated with' pe
else
    say 'Could not create the program object for *.MSI'
if SysCreateObject('WPProgram', 'Odin Windows Installer Patch', loc, s2, 'REPLACE') then
    say '*.MSP is now associated with' pe
else
    say 'Could not create the program object for *.MSP'
exit 0
