/* RC459: capture only for an instruction pointer within the current stack. */
if (ctx->ctx_RegEip >= lo && ctx->ctx_RegEip < hi && !(sp & 3) && sp <= hi-4) {
    ULONG tid459=tib->tib_ptib2->tib2_ultid;
    n=0;
    for(q="RC459 pid tid ms thread ";*q;) buf[n++]=*q++;
    crashHex(buf,&n,pib->pib_ulpid);
    crashHex(buf,&n,tid459);
    crashHex(buf,&n,ms);
    if(tid459<THRN_MAX && g_thrName[tid459][0]) {
        for(ULONG k=0;k<THRN_LEN && g_thrName[tid459][k] && n<300;k++)
            buf[n++]=g_thrName[tid459][k];
    } else buf[n++]='?';
    buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
    ULONG cb459=4, fl459=0;
    if(!DosQueryMem((PVOID)sp,&cb459,&fl459) && cb459>=4 &&
       (fl459&(PAG_READ|PAG_COMMIT|PAG_GUARD))==(PAG_READ|PAG_COMMIT)) {
        ULONG candidate459=*(volatile ULONG *)sp;
        cb459=1; fl459=0;
        if(candidate459>=0x10000UL && candidate459<0xfffff000UL &&
           (candidate459<lo || candidate459>=hi) &&
           !DosQueryMem((PVOID)candidate459,&cb459,&fl459) && cb459 &&
           (fl459&(PAG_READ|PAG_EXECUTE|PAG_COMMIT|PAG_GUARD))==
           (PAG_READ|PAG_EXECUTE|PAG_COMMIT)) {
            hs364Code(candidate459,459);
        }
    }
}
