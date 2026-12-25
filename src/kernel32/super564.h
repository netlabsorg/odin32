/* Patch 564: aligned anonymous reservations that Chromium does not reject.
 *
 * PartitionAlloc wants its blocks on a 2 MiB boundary and refuses some 2 MiB
 * areas for good (its block list for the BackupRefPtr pool). It then frees the
 * block and tries again: 10 times, then once for every 2 MiB of the address
 * space. OS/2 is first fit and gives the same area every time, so all these
 * (about 2050) rounds of 6 calls each failed and the program ended with
 * "out of memory" although more than 1 GB was free.
 *
 * - An aligned block that a thread releases with its very next call was
 *   refused: its areas are remembered (OdinBan564Mark).
 * - Only a thread that has just been refused avoids the remembered areas;
 *   other pools of the program may still use them.
 * - The first request without an address is already aligned, which saves the
 *   trial, the larger reservation and the two releases.
 * ODIN_SUPERALIGN=0 switches it off. */
#define SUPER564 0x200000UL
#ifndef QSV_MAXHPRMEM
#define QSV_MAXHPRMEM 27     /* largest free block of high private memory */
#endif
static volatile ULONG ban564[64];       /* one bit per 2 MiB */
static volatile ULONG stat564[8];       /* requests, avoiding, done, held, none, refused, failed, max held */
extern "C" void OdinSuper564Stats(ULONG *out) { for(int i=0;i<8;i++) out[i]=stat564[i]; }
/* 568: a refused block of several areas only tells that at least one of them is bad:
 * remember it as a window, and avoid blocks that contain the whole window */
#define WIN568 256
static volatile ULONG win568[WIN568];   /* first area << 16 | last area */
static volatile ULONG winN568=0;
extern "C" BOOL OdinBan564Hit(ULONG base, ULONG size)
{
    ULONG a=base>>21, e=(base+size-1)>>21, i, n;
    for(i=a;i<=e && i<2048;i++) if(ban564[i>>5]&(1UL<<(i&31))) return TRUE;
    n=winN568<WIN568 ? winN568 : WIN568;
    if(e>a) for(i=0;i<n;i++) {
        ULONG w=win568[i];
        if(w && (w>>16)>=a && (w&0xffff)<=e) return TRUE;
    }
    return FALSE;
}
extern "C" void OdinBan564Mark(ULONG base, ULONG size)
{
    ULONG a=base>>21, e=(base+size-1)>>21;
    __sync_fetch_and_add(&stat564[5],1);
    if(e>=2048) return;
    if(a==e) __sync_fetch_and_or(&ban564[a>>5],1UL<<(a&31));
    else if(!OdinBan564Hit(base,size))
        win568[__sync_fetch_and_add(&winN568,1)%WIN568]=(a<<16)|e;
}
/* 571: 0 = nothing known against this block, else the address from which to look on.
 * strict: also stay away from parts of refused blocks of several areas */
static ULONG next571(ULONG base, ULONG size, BOOL strict)
{
    ULONG a=base>>21, e=(base+size-1)>>21, i, n, skip=0;
    for(i=a;i<=e && i<2048;i++) if(ban564[i>>5]&(1UL<<(i&31))) skip=i+1;
    n=winN568<WIN568 ? winN568 : WIN568;
    if(e>a || strict) for(i=0;i<n;i++) {
        ULONG w=win568[i], wa=w>>16, we=w&0xffff;
        if(!w) continue;
        if(strict) { if(wa<=e && we>=a && we+1>skip) skip=we+1; }
        else if(wa>=a && we<=e && wa+1>skip) skip=wa+1;
    }
    return skip>=2048 ? 0xffe00000UL : skip<<21;
}
#ifndef SUPER564_BANONLY
#define HOLD564 200
/* 0 = done, 1 = not possible, nothing held, 2 = a free failed */
static int reserve568(LPVOID *out, ULONG size, ULONG flags, BOOL avoid, BOOL again)
{
    /* 594: DosAllocMem returns high memory on 4 KB boundaries, not always on 64 KB ones. One
     * 64 KB unit less was not enough then: the end of the block lay behind the object, a commit
     * there failed (ERROR_CROSSES_OBJECT_BOUNDARY) and Chromium stopped as "out of memory". */
    const ULONG mask=SUPER564-1, wide=size+SUPER564;
    PVOID hold[HOLD564], raw=NULL;
    ULONG n=0, base=0, extent=wide, limit=0, held=0, next=0;
    int result=1;
    __sync_fetch_and_add(&stat564[0],1);
    if(poolTake566(&base,&raw,&extent,size,avoid)) {
        if(addAllocRec380(base,size,flags,(ULONG)raw,extent)) {
            *out=(LPVOID)base;
            audit345Alloc(0,*out,size,flags,FALSE);
            RasAddObject(rthVirtual,base,NULL,size);
            __sync_fetch_and_add(&stat564[2],1);
            return 0;
        }
        if(trackedDosFreeMem401(raw,6)) return 2;
        raw=NULL;
    }
    base=0; extent=wide;
    if(avoid) {
        /* hold at most half of the free high memory, 512 MB at most */
        ULONG room=0;
        __sync_fetch_and_add(&stat564[1],1);
        if(!DosQuerySysInfo(QSV_MAXHPRMEM,QSV_MAXHPRMEM,&room,sizeof(room))) {
            room/=2;
            if(room>0x20000000UL) room=0x20000000UL;
            limit=again ? 0xffffffffUL : room;      /* bytes; 568: last try, take what there is */
        }
    }
    for(;;) {
        raw=NULL;
        if(DosAllocMem(&raw,wide,flags|OBJ_ANY)) { raw=NULL; break; }
        base=((ULONG)raw+mask)&~mask;
        if((ULONG)raw<0x20000000UL || base<(ULONG)raw || base>0xffffffffUL-size) {
            if(trackedDosFreeMem401(raw,3)) result=2;
            raw=NULL; break;
        }
        if(!avoid || !(next=next571(base,size,!again))) break;
        if(n>=HOLD564 || held+wide>limit) {
            __sync_fetch_and_add(&stat564[4],1);
            if(trackedDosFreeMem401(raw,3)) result=2;
            raw=NULL; break;
        }
        /* 571: block only the part up to the end of the bad area, so that the next try
         * starts right behind it. Whole blocks were held before; for 13 MB blocks that
         * jumped over good places (1000 rounds, 3 s, in the log). */
        ULONG part=next-(ULONG)raw;
        if(part<wide) {
            if(trackedDosFreeMem401(raw,3)) { raw=NULL; result=2; break; }
            raw=NULL;
            if(DosAllocMem(&raw,part,flags|OBJ_ANY)) { raw=NULL; break; }
            if((ULONG)raw<0x20000000UL) {       /* never hold memory below 512 MB */
                if(trackedDosFreeMem401(raw,3)) result=2;
                raw=NULL; break;
            }
        }
        else part=wide;
        hold[n++]=raw;
        held+=part;
    }
    if(raw) {
        /* keep only what is needed; the held blocks stay in place meanwhile */
        ULONG tight=size+(base-(ULONG)raw);
        if(tight<wide) {
            if(trackedDosFreeMem401(raw,3)) { raw=NULL; result=2; }
            else {
                raw=NULL;
                extent=tight;
                int tr=trim414Trial(&raw,size,extent,wide,flags|OBJ_ANY,SUPER564,base,0);
                if(tr==2) { raw=NULL; result=2; }
                else if(tr) {
                    /* somebody else was faster: take the wide block as it comes */
                    raw=NULL; extent=wide;
                    if(DosAllocMem(&raw,wide,flags|OBJ_ANY)) raw=NULL;
                    else {
                        base=((ULONG)raw+mask)&~mask;
                        if((ULONG)raw<0x20000000UL || base<(ULONG)raw || base>0xffffffffUL-size) {
                            if(trackedDosFreeMem401(raw,3)) result=2;
                            raw=NULL;
                        }
                    }
                }
            }
        }
    }
    __sync_fetch_and_add(&stat564[3],n);
    if(n>stat564[7]) stat564[7]=n;
    while(n>0) if(trackedDosFreeMem401(hold[--n],3) && result==1) result=2;
    if(raw && (base<(ULONG)raw || base-(ULONG)raw>extent || extent-(base-(ULONG)raw)<size)) {
        if(trackedDosFreeMem401(raw,3)) result=2;       /* 594: never a block that is too short */
        raw=NULL;
    }
    if(raw) {
        if(addAllocRec380(base,size,flags,(ULONG)raw,extent)) {
            *out=(LPVOID)base;
            audit345Alloc(0,*out,size,flags,FALSE);
            RasAddObject(rthVirtual,base,NULL,size);
            __sync_fetch_and_add(&stat564[2],1);
            return 0;
        }
        if(trackedDosFreeMem401(raw,3)) result=2;
    }
    __sync_fetch_and_add(&stat564[6],1);
    return result;
}
static VMutex superMutex568;
extern "C" int OdinSuper564Reserve(LPVOID *out, ULONG size, ULONG flags, BOOL avoid)
{
    /* 568: one searching thread at a time, or together they hold all free memory */
    if(avoid) superMutex568.enter();
    int rc=reserve568(out,size,flags,avoid,FALSE);
    if(rc==1 && avoid) {
        OdinPool566Purge(TRUE);         /* blocks that are only being kept (566) */
        rc=reserve568(out,size,flags,avoid,TRUE);
    }
    if(avoid) superMutex568.leave();
    return rc;
}
#endif
