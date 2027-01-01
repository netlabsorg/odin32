# builds ODINRPC.DLL: sh build.sh   (needs i686-w64-mingw32-gcc; gen.sh makes the *_p.c files)
mkdir -p obj
bash all.sh ndr/*.c gen/*_p.c gen/dlldata.c gen/usrmarshal.c except.c orpc.c tlbps.c guids.c ole/*.c
i686-w64-mingw32-gcc -m32 -shared -s -o ODINRPC.DLL obj/*.o odinrpc.def -static-libgcc -lole32 -loleaut32 -luuid -lgdi32 -luser32 -ladvapi32 -Wl,--enable-stdcall-fixup
