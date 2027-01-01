# creates the proxy/stub code from the Wine 1.4 interface files (needs widl from mingw-w64-tools)
WID="i686-w64-mingw32-widl --win32 -Oif -I idl"
for f in unknwn objidl oleidl oaidl ndr_types; do
  $WID -p -o gen/${f}_p.c idl/$f.idl 2>/dev/null
  sed -i -e 's/__params\.riid\(Result\)\? = riid\(Result\)\?;/*(const void **)\&__params.riid\1 = riid\2;/' \
         -e 's/ULONG_PTR hdcTargetDev/HDC hdcTargetDev/; s/ULONG_PTR hdcDraw/HDC hdcDraw/' gen/${f}_p.c
done
$WID --dlldata-only -o gen/dlldata.c unknwn objidl oleidl oaidl
$WID -h -o inc/ndr_types.h idl/ndr_types.idl
python3 fixgen.py gen/*_p.c
