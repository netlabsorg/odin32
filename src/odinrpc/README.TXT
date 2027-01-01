ODINRPC.DLL - COM between two programs and embedded objects, for Odin

ndr/   proxy/stub engine from Wine 3.0 (dlls/rpcrt4), a few lines changed
ndr/ndr_typelib.c   interfaces described by a type library, from Wine 5.0 (dlls/rpcrt4), changes marked with "Odin"
gen/   proxies for unknwn, objidl, oleidl, made by gen.sh from idl/ (Wine 1.4); usrmarshal.c from Wine 1.4 (dlls/ole32)
ole/   default handler, data cache, advise holders and parts of ole2.c from Wine 3.0 (dlls/ole32); support.c
gen/oaidl_p.c IDispatch only, gen/ndr_types_p.c from idl/ndr_types.idl (Wine 5.0)
tlbps.c   finds the type library, IDispatch::Invoke (new)
orpc.c, except.c   connection, apartments, object table, exceptions (new)
test/t.c           test program COMTEST.EXE; test/tl.c, tl.idl: interfaces from a type library
build.sh builds the DLL with i686-w64-mingw32-gcc. License: LGPL 2.1 or later, see COPYING.LIB.
