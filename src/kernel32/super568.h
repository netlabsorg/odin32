/* Patch 568: what a thread is doing in Chromium's AllocPagesWithAlignOffset (see super564.h).
 *
 * The program asks for size at a hint, then without an address. If that result is not
 * aligned it frees it, reserves size+2 MiB-64 KiB, frees that too and reserves the aligned part at
 * its fixed address - and repeats the last three steps until the fixed step succeeds.
 * 564 refused that fixed step when it lay in an area known as refused: an endless loop, in
 * which 564 also took each larger reservation for a new request and marked it as refused. */
struct Super564 {
    ULONG base, size;   /* aligned reservation made by the previous call of this thread */
    ULONG refused;      /* the program gave such a block back at once and is trying again */
    ULONG want, mis;    /* last request without an address; its result was not usable */
};
static BOOL over568(const Super564 *s, ULONG addr, ULONG size)
{
    return !addr && s->mis && size==s->want+0x1f0000UL;
}
/* before the call. 0 = normal way, 1 = fail at once, 2 = use OdinSuper564Reserve */
static int before568(Super564 *s, ULONG addr, ULONG size, BOOL reserve)
{
    s->base=0;
    if(!reserve) { s->refused=0; s->mis=0; return 0; }
    if(addr)
        return s->refused && !s->mis && !(addr&0x1fffffUL) && OdinBan564Hit(addr,size) ? 1 : 0;
    return size==0x200000UL || over568(s,addr,size) ? 0 : 2;
}
/* after a call that before568 let through */
static void after568(Super564 *s, ULONG addr, ULONG size, ULONG result)
{
    BOOL aligned=result && !(result&0x1fffffUL);
    if(over568(s,addr,size)) return;
    if(!addr) { s->want=size; s->mis=!aligned; }
    else if(aligned) s->mis=0;
    if(aligned) { s->base=result; s->size=size; }
}
static void release568(Super564 *s, ULONG addr, BOOL whole)
{
    if(whole && s->base && s->base==addr) {
        OdinBan564Mark(s->base,s->size);
        s->refused=1;
    }
    s->base=0;
}
