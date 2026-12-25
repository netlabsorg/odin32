/*
 * HLINK: hyperlinks in documents (patch 662, OSETUP.DLL of Office 2010 needs the DLL to be loaded)
 *
 * All functions exist with the ordinals of Windows, but do nothing: they return E_NOTIMPL and clear the pointers
 * they should have filled in. Every parameter has 32 bits, the types do not matter here.
 */
#include <os2win.h>
#include <winerror.h>

extern "C" {

HRESULT WINAPI HlinkCreateFromMoniker(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7, PVOID *a8)
{
    if(a8) *a8 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateFromString(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7, PVOID *a8)
{
    if(a8) *a8 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateFromData(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID *a6)
{
    if(a6) *a6 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateBrowseContext(PVOID a1, PVOID a2, PVOID *a3)
{
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkClone(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID *a5)
{
    if(a5) *a5 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkNavigateToStringReference(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7, PVOID a8, PVOID a9)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkOnNavigate(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkNavigate(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkUpdateStackItem(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkOnRenameDocument(PVOID a1, PVOID a2, PVOID a3, PVOID a4)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkResolveMonikerForData(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkResolveStringForData(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI OleSaveToStreamEx(PVOID a1, PVOID a2, PVOID a3)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkParseDisplayName(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID *a5)
{
    if(a5) *a5 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkQueryCreateFromData(PVOID a1)
{
    return (HRESULT)S_FALSE;
}

HRESULT WINAPI HlinkSetSpecialReference(PVOID a1, PVOID a2)
{
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkGetSpecialReference(PVOID a1, PVOID *a2)
{
    if(a2) *a2 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateShortcut(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID *a5, PVOID a6)
{
    if(a5) *a5 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkResolveShortcut(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID *a6)
{
    if(a6) *a6 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkIsShortcut(PVOID a1)
{
    return (HRESULT)S_FALSE;
}

HRESULT WINAPI HlinkResolveShortcutToString(PVOID a1, PVOID *a2, PVOID *a3)
{
    if(a2) *a2 = NULL;
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateShortcutFromString(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID *a6, PVOID a7)
{
    if(a6) *a6 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkGetValueFromParams(PVOID a1, PVOID a2, PVOID *a3)
{
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateShortcutFromMoniker(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID *a6, PVOID a7)
{
    if(a6) *a6 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkResolveShortcutToMoniker(PVOID a1, PVOID *a2, PVOID *a3)
{
    if(a2) *a2 = NULL;
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkTranslateURL(PVOID a1, PVOID a2, PVOID *a3)
{
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkCreateExtensionServices(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7, PVOID *a8)
{
    if(a8) *a8 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI HlinkPreprocessMoniker(PVOID a1, PVOID a2, PVOID *a3)
{
    if(a3) *a3 = NULL;
    return (HRESULT)E_NOTIMPL;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return (HRESULT)S_FALSE;
}

HRESULT WINAPI DllGetClassObject(PVOID a1, PVOID a2, PVOID *a3)
{
    if(a3) *a3 = NULL;
    return (HRESULT)0x80040111L /* CLASS_E_CLASSNOTAVAILABLE */;
}

HRESULT WINAPI DllRegisterServer(void)
{
    return (HRESULT)S_OK;
}

HRESULT WINAPI DllUnregisterServer(void)
{
    return (HRESULT)S_OK;
}

} // extern "C"
