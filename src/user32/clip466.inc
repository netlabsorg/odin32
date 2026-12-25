/* ODIN 466 - register guard for the Win32 clipboard exports.
 *
 * Each export below is entered through a small assembler thunk. The thunk
 * saves the caller's callee-saved registers (ebx, esi, edi, ebp) and a canary,
 * calls the C implementation, compares the registers and the canary after the
 * call, logs any difference as CLIP466-*, and returns to the caller with the
 * registers it saved on entry. Win32 code may rely on these registers being
 * unchanged across an API call.
 *
 * user32.def / user32dbg.def point the exports at the _clip466_* symbols. */

#define CLIP466_CANARY 0x466C1A55UL

static const char * const clip466Tags[] = {
    "CLIP466-open", "CLIP466-close", "CLIP466-data", "CLIP466-empty",
    "CLIP466-set", "CLIP466-avail", "CLIP466-enum"
};

/* ODIN 467 - dump the Win32 code around the CloseClipboard return address once,
 * and resolve the targets of direct and indirect calls found there. */
extern "C" VOID WIN32API OdinTraceStrExt(const char *tag, const char *str, DWORD a, DWORD b);
extern "C" BOOL WIN32API IsBadReadPtr(const void *lp, UINT cb);
extern "C" ULONG OSLibClip467Mod(ULONG addr, char *name, ULONG cb, ULONG *pobj, ULONG *poff);
static volatile LONG gfClip467Done = 0;
static void clip467Target(const char *tag, DWORD at, DWORD target)
{
    char name[64];
    ULONG obj = 0, off = 0;
    if (OSLibClip467Mod(target, name, sizeof(name), &obj, &off) != 0)
        name[0] = 0;
    OdinTraceStrExt(tag, name, at, target);
    OdinTraceExt("CLIP467-objoff", obj, off);
}
/* ODIN 468 - find the PE image that contains addr (64K-aligned MZ/PE scan). */
static DWORD clip468ImageBase(DWORD addr)
{
    for (DWORD b = addr & 0xFFFF0000UL, n = 0; b && n < 0x1000; b -= 0x10000, n++)
    {
        if (IsBadReadPtr((void *)b, 0x40)) continue;
        if (*(WORD *)b != 0x5A4D) continue;
        DWORD pe = b + *(DWORD *)(b + 0x3C);
        if (IsBadReadPtr((void *)pe, 0x100) || *(DWORD *)pe != 0x4550) continue;
        DWORD size = *(DWORD *)(pe + 0x50);
        if (addr < b + size) return b;
        return 0;
    }
    return 0;
}

/* ODIN 468 - if v is a delay-load descriptor of the image, log DLL and, for the
 * given IAT slot, the imported function name. */
static void clip468Descr(DWORD v, DWORD slot)
{
    DWORD base = clip468ImageBase(v);
    if (!base || IsBadReadPtr((void *)v, 32)) return;
    DWORD *d = (DWORD *)v;   /* grAttrs, rvaDLLName, rvaHmod, rvaIAT, rvaINT */
    if (d[0] != 1) return;
    char *dll = (char *)(base + d[1]);
    if (IsBadReadPtr(dll, 1)) return;
    OdinTraceStrExt("CLIP468-delaydll", dll, v, base);
    if (slot && slot >= base + d[3] && slot < base + d[3] + 0x4000)
    {
        DWORD idx = (slot - (base + d[3])) / 4;
        DWORD *ent = (DWORD *)(base + d[4] + idx * 4);
        if (!IsBadReadPtr(ent, 4) && !(*ent & 0x80000000UL))
        {
            char *fn = (char *)(base + *ent + 2);
            if (!IsBadReadPtr(fn, 1)) OdinTraceStrExt("CLIP468-delayfn", fn, slot, idx);
        }
        else if (!IsBadReadPtr(ent, 4))
            OdinTraceExt("CLIP468-delayord", slot, *ent);
    }
}

static int gClip468Regions = 0;
static void clip467Region(const char *tag, DWORD lo, DWORD hi, int depth, DWORD slot);

static void clip467Scan(DWORD lo, DWORD hi, int depth, DWORD slot)
{
    for (DWORD a = lo; a + 6 <= hi; a++)
    {
        const unsigned char *c = (const unsigned char *)a;
        if (c[0] == 0xE8 || c[0] == 0xE9)
        {
            DWORD t = a + 5 + *(DWORD *)(c + 1);
            clip467Target(c[0] == 0xE8 ? "CLIP467-call" : "CLIP467-jmp", a, t);
            if (depth > 0 && !IsBadReadPtr((void *)t, 0x100))
                clip467Region("CLIP468-code", t, t + 0x100, depth - 1, slot);
        }
        else if (c[0] == 0xFF && (c[1] == 0x15 || c[1] == 0x25))
        {
            DWORD sl = *(DWORD *)(c + 2);
            if (!IsBadReadPtr((void *)sl, 4))
            {
                DWORD t = *(DWORD *)sl;
                OdinTraceExt("CLIP467-slot", a, sl);
                clip467Target("CLIP467-icall", a, t);
                if (depth > 0 && !IsBadReadPtr((void *)t, 0x100))
                    clip467Region("CLIP468-code", t, t + 0x100, depth - 1, sl);
            }
        }
        else if (c[0] == 0x68 || c[0] == 0xB8)   /* push imm32 / mov eax,imm32 */
        {
            DWORD v = *(DWORD *)(c + 1);
            if (c[0] == 0xB8 && !IsBadReadPtr((void *)v, 4)) slot = v;
            clip468Descr(v, slot);
        }
    }
}

static void clip467Region(const char *tag, DWORD lo, DWORD hi, int depth, DWORD slot)
{
    if (gClip468Regions >= 24) return;
    gClip468Regions++;
    OdinTraceExt("CLIP468-region", lo, hi);
    for (DWORD a = lo; a < hi; a += 4)
        OdinTraceExt(tag, a, *(DWORD *)a);
    clip467Scan(lo, hi, depth, slot);
}

static void clip467Dump(DWORD ret, DWORD fp)
{
    if (InterlockedExchange((LONG *)&gfClip467Done, 1))
        return;
    DWORD lo = ret - 0x60, hi = ret + 0x140;
    if (IsBadReadPtr((void *)lo, hi - lo))
    {
        OdinTraceExt("CLIP467-unreadable", lo, hi);
        return;
    }
    OdinTraceExt("CLIP468-imagebase", ret, clip468ImageBase(ret));
    /* ODIN 469: first follow the tail jump right after the return address
     * (Chromium: AnonymousImpersonator -> RevertToSelf), depth 3. */
    for (DWORD a = ret; a + 6 <= ret + 0x20; a++)
    {
        const unsigned char *c = (const unsigned char *)a;
        if (c[0] == 0xFF && c[1] == 0x25)
        {
            DWORD sl = *(DWORD *)(c + 2);
            if (IsBadReadPtr((void *)sl, 4)) break;
            DWORD t = *(DWORD *)sl;
            OdinTraceExt("CLIP469-tailjmp", sl, t);
            clip467Target("CLIP469-target", a, t);
            if (!IsBadReadPtr((void *)t, 0x100))
                clip467Region("CLIP469-code", t, t + 0x100, 3, sl);
            break;
        }
    }
    /* ODIN 470: what Odin hands out for ADVAPI32!RevertToSelf */
    gClip468Regions = 0;
    {
        HMODULE hAdv = GetModuleHandleA("ADVAPI32.dll");
        FARPROC pRev = hAdv ? GetProcAddress(hAdv, "RevertToSelf") : NULL;
        OdinTraceExt("CLIP470-advapi32", (DWORD)hAdv, (DWORD)pRev);
        if (pRev)
        {
            clip467Target("CLIP470-revert", (DWORD)hAdv, (DWORD)pRev);
            if (!IsBadReadPtr((void *)pRev, 0x80))
                clip467Region("CLIP470-code", (DWORD)pRev, (DWORD)pRev + 0x80, 1, 0);
        }
    }
    /* ODIN 470: the delay-load helper body (call target of the tailMerge) */
    {
        DWORD h = 0x255E3C99;  /* fallback; found from the thunk below if possible */
        for (DWORD a = ret; a + 6 <= ret + 0x20; a++)
        {
            const unsigned char *c = (const unsigned char *)a;
            if (c[0] == 0xFF && c[1] == 0x25)
            {
                DWORD t = **(DWORD **)(c + 2);           /* thunk: mov eax,slot; jmp tm */
                const unsigned char *k = (const unsigned char *)t;
                if (!IsBadReadPtr(k, 16) && k[0] == 0xB8 && k[5] == 0xE9)
                {
                    DWORD tm = t + 10 + *(DWORD *)(k + 6);
                    const unsigned char *m = (const unsigned char *)tm;
                    if (!IsBadReadPtr(m, 16) && m[8] == 0xE8)
                        h = tm + 13 + *(DWORD *)(m + 9);
                }
                break;
            }
        }
        if (!IsBadReadPtr((void *)h, 0x2A0))
            clip467Region("CLIP470-helper", h, h + 0x2A0, 0, 0);
        /* ODIN 471: delay-load notify hook (__pfnDliNotifyHook2) used by the helper */
        if (!IsBadReadPtr((void *)h, 0x140))
        {
            for (DWORD a = h; a < h + 0x140; a++)
            {
                const unsigned char *c = (const unsigned char *)a;
                if (c[0] == 0xA1 && c[5] == 0x89 && c[6] == 0x45 && c[7] == 0xFC)
                {
                    DWORD hv = *(DWORD *)(c + 1);
                    DWORD hook = IsBadReadPtr((void *)hv, 4) ? 0 : *(DWORD *)hv;
                    OdinTraceExt("CLIP471-dlihook", hv, hook);
                    if (hook)
                    {
                        clip467Target("CLIP471-hook", hv, hook);
                        if (!IsBadReadPtr((void *)hook, 0x100))
                            clip467Region("CLIP471-code", hook, hook + 0x100, 1, 0);
                    }
                    break;
                }
            }
        }
    }
    /* ODIN 471: Supermium's advapi32 polyfill */
    {
        static const char * const names[] = { "ImpersonateAnonymousToken", "RevertToSelf" };
        HMODULE hP = GetModuleHandleA("P_ADVP32.DLL");
        OdinTraceExt("CLIP471-p_advp32", (DWORD)hP, 0);
        for (int i = 0; hP && i < 2; i++)
        {
            FARPROC f = GetProcAddress(hP, names[i]);
            OdinTraceStrExt("CLIP471-pfn", names[i], (DWORD)hP, (DWORD)f);
            if (f && !IsBadReadPtr((void *)f, 0x100))
                clip467Region("CLIP471-code", (DWORD)f, (DWORD)f + 0x100, 1, 0);
        }
    }
    /* ODIN 470: the caller of the function that called CloseClipboard
     * (runs right after RevertToSelf returns) and its stack */
    if (!IsBadReadPtr((void *)fp, 0x100))
    {
        DWORD r2 = ((DWORD *)fp)[1];
        OdinTraceExt("CLIP470-frame", fp, r2);
        for (int i = 0; i < 32; i++)
            OdinTraceExt("CLIP470-stk", fp + i * 4, ((DWORD *)fp)[i]);
        if (!IsBadReadPtr((void *)(r2 - 0x80), 0x180))
            clip467Region("CLIP470-caller", r2 - 0x80, r2 + 0x100, 0, 0);
    }
    /* then the caller itself, without following calls */
    clip467Region("CLIP467-code", lo, hi, 0, 0);
}

extern "C" void clip466Check(DWORD id, DWORD *p, DWORD ebx, DWORD esi, DWORD edi, DWORD ebp) __asm__("_clip466_check");
extern "C" void clip466Check(DWORD id, DWORD *p, DWORD ebx, DWORD esi, DWORD edi, DWORD ebp)
{
    /* p[0]=canary p[1]=edi p[2]=esi p[3]=ebx p[4]=caller ebp p[5]=return address.
     * The thunk's own frame pointer is &p[4]; ebp must point there after the call. */
    DWORD d = 0;
    if (p[0] != CLIP466_CANARY) d |= 1;
    if (p[3] != ebx) d |= 2;
    if (p[2] != esi) d |= 4;
    if (p[1] != edi) d |= 8;
    if ((DWORD)&p[4] != ebp) d |= 16;
    if (id == 1)
        clip467Dump(p[5], p[4]);
    if (!d && id != 1)
        return;
    DWORD saved = GetLastError();
    const char *tag = id < sizeof(clip466Tags) / sizeof(clip466Tags[0]) ? clip466Tags[id] : "CLIP466-?";
    OdinTraceExt(tag, d, p[5]);
    if (d)
    {
        OdinTraceExt("CLIP466-ebx-was-now", p[3], ebx);
        OdinTraceExt("CLIP466-esi-was-now", p[2], esi);
        OdinTraceExt("CLIP466-edi-was-now", p[1], edi);
        OdinTraceExt("CLIP466-ebp-want-now", (DWORD)&p[4], ebp);
        OdinTraceExt("CLIP466-canary", p[0], (DWORD)p);
    }
    SetLastError(saved);
}

/* cdecl shims called by the thunks */
extern "C" DWORD clip466Open(HWND h)           __asm__("_clip466_i_open");
extern "C" DWORD clip466Close(void)            __asm__("_clip466_i_close");
extern "C" DWORD clip466Data(UINT f)           __asm__("_clip466_i_data");
extern "C" DWORD clip466Empty(void)            __asm__("_clip466_i_empty");
extern "C" DWORD clip466Set(UINT f, HANDLE h)  __asm__("_clip466_i_set");
extern "C" DWORD clip466Avail(UINT f)          __asm__("_clip466_i_avail");
extern "C" DWORD clip466Enum(UINT f)           __asm__("_clip466_i_enum");
extern "C" DWORD clip466Open(HWND h)          { return (DWORD)OpenClipboard(h); }
extern "C" DWORD clip466Close(void)           { return (DWORD)CloseClipboard(); }
extern "C" DWORD clip466Data(UINT f)          { return (DWORD)GetClipboardData(f); }
extern "C" DWORD clip466Empty(void)           { return (DWORD)EmptyClipboard(); }
extern "C" DWORD clip466Set(UINT f, HANDLE h) { return (DWORD)SetClipboardData(f, h); }
extern "C" DWORD clip466Avail(UINT f)         { return (DWORD)IsClipboardFormatAvailable(f); }
extern "C" DWORD clip466Enum(UINT f)          { return (DWORD)EnumClipboardFormats(f); }

#define CLIP466_ARGS0 ""
#define CLIP466_ARGS1 "pushl 8(%ebp)\n\t"
#define CLIP466_ARGS2 "pushl 12(%ebp)\n\tpushl 8(%ebp)\n\t"

#define CLIP466_THUNK(name, inner, id, args, nbytes) \
__asm__(".text\n\t" \
        ".globl _clip466_" #name "\n" \
        "_clip466_" #name ":\n\t" \
        "pushl %ebp\n\t" \
        "movl %esp,%ebp\n\t" \
        "pushl %ebx\n\t" \
        "pushl %esi\n\t" \
        "pushl %edi\n\t" \
        "pushl $0x466C1A55\n\t" \
        args \
        "call _clip466_i_" #inner "\n\t" \
        "addl $" #nbytes ",%esp\n\t" \
        "movl %esp,%ecx\n\t" \
        "pushl %eax\n\t" \
        "pushl %ebp\n\t" \
        "pushl %edi\n\t" \
        "pushl %esi\n\t" \
        "pushl %ebx\n\t" \
        "pushl %ecx\n\t" \
        "pushl $" #id "\n\t" \
        "call _clip466_check\n\t" \
        "addl $24,%esp\n\t" \
        "popl %eax\n\t" \
        "addl $4,%esp\n\t" \
        "popl %edi\n\t" \
        "popl %esi\n\t" \
        "popl %ebx\n\t" \
        "popl %ebp\n\t" \
        "ret $" #nbytes "\n");

CLIP466_THUNK(OpenClipboard,              open,  0, CLIP466_ARGS1, 4)
CLIP466_THUNK(CloseClipboard,             close, 1, CLIP466_ARGS0, 0)
CLIP466_THUNK(GetClipboardData,           data,  2, CLIP466_ARGS1, 4)
CLIP466_THUNK(EmptyClipboard,             empty, 3, CLIP466_ARGS0, 0)
CLIP466_THUNK(SetClipboardData,           set,   4, CLIP466_ARGS2, 8)
CLIP466_THUNK(IsClipboardFormatAvailable, avail, 5, CLIP466_ARGS1, 4)
CLIP466_THUNK(EnumClipboardFormats,       enum,  6, CLIP466_ARGS1, 4)
