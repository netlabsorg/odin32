X=; case "$*" in *_p.c*|*ndr_typelib.c*) X=-DUSE_STUBLESS_PROXY;; esac
i686-w64-mingw32-gcc -m32 -march=i586 -Os -fno-strict-aliasing -fcommon -Iinc -Iinc/wine -Indr -Iinc/ole -D_OLE32_ -include inc/orpc_pre.h -w -c "$@" $X
