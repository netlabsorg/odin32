/*
 * Odin: replacement for initguid.h in the msi port.
 * Odin's initguid.h defines GUIDs with the C underscore prefix, while the
 * declarations from guiddef.h (__EMX__) use asm names without it. This
 * defines them the way guiddef.h does with INITGUID.
 */
#define INITGUID
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    extern const GUID name asm(#name); \
    const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
