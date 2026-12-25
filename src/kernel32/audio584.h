/* Patch 584: ODIN_AUDIODELAY=<ms> (1..1000): sound that is still on its way behind DART.
 *
 * Chromium shows a video picture when the sound for it is heard. For waveOut it takes the delay from the
 * bytes that Odin has not given back yet (pending_bytes * 1000000 / bytes per second). It does not
 * know what the OS/2 audio driver and VirtualBox still hold: the picture is early, the sound late.
 * The hook adds that time to the computed delay. In PCMWaveOutAudioOutputStream::QueueNextPacket,
 * behind the division (edx:eax = microseconds), two instructions of 5 bytes:
 *      mov [esp],eax / mov ebx,edx
 * Only for the chrome.dll whose bytes match (150.0.7871.289, 32 bit); only in memory. */
extern "C" void OdinAudio584(void)
{
    static const unsigned char sig[33]={0xb8,0x40,0x42,0x0f,0x00,0xf7,0x61,0x20,0x8b,0x79,0x0c,0x6a,0x00,0xff,0x71,0x30,0x52,0x50,
        0xe8,0x53,0x07,0xaa,0xff,0x89,0x04,0x24,0x89,0xd3,0x8b,0x46,0x68,0x89,0x44};
    const ULONG rvaSig=0x40D3E16, rvaHook=0x40D3E2D, rvaBack=0x40D3E32;
    static volatile LONG once=0;
    const char *e=getenv("ODIN_AUDIODELAY");
    ULONG ms=e ? (ULONG)atoi(e) : 0;
    if(!ms || ms>1000 || __sync_lock_test_and_set(&once,1)) return;
    ULONG base=(ULONG)GetModuleHandleA("chrome.dll");
    if(!base || *(USHORT *)base!=0x5A4D) return;
    IMAGE_NT_HEADERS *nt=(IMAGE_NT_HEADERS *)(base+*(ULONG *)(base+0x3C));
    if(nt->OptionalHeader.SizeOfImage!=0xDDD3000 || memcmp((void *)(base+rvaSig),sig,sizeof(sig))) {
        OdinEvent348("AUDIO584-OTHER",base,nt->OptionalHeader.SizeOfImage,ms);
        return;
    }
    DWORD old=0, tmp=0, cb=0x1000, fl=0;
    ULONG page=(base+rvaHook)&~0xFFFUL;
    unsigned char *m=(unsigned char *)VirtualAlloc(NULL,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);
    if(!m) return;
    if(!VirtualProtect((LPVOID)page,0x1000,PAGE_EXECUTE_READWRITE,&old) ||
       OSLibDosQueryMem((LPVOID)page,&cb,&fl) || !(fl&PAG_COMMIT) || !(fl&PAG_WRITE)) {
        OdinEvent348("AUDIO584-PROTECT",page,old,fl);
        VirtualFree(m,0,MEM_RELEASE);
        return;
    }
    /* add eax,us / adc edx,0 / mov [esp],eax / mov ebx,edx / jmp back */
    static const unsigned char code[13]={0x05,0,0,0,0, 0x83,0xd2,0x00, 0x89,0x04,0x24, 0x89,0xd3};
    memcpy(m,code,sizeof(code));
    *(ULONG *)(m+1)=ms*1000;
    jump573((ULONG)m+sizeof(code),base+rvaBack);
    jump573(base+rvaHook,(ULONG)m);
    VirtualProtect((LPVOID)page,0x1000,old,&tmp);
    OdinEvent348("AUDIO584-ON",base,(ULONG)m,ms);
}
