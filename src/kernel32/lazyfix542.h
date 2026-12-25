/*
 * Patch 542: apply base relocations to a piece of an image in a buffer.
 * buf holds the file contents of [rva, rva+len).  Relocated dwords that stick
 * out of the piece on either side are left alone, so the caller reads a few
 * bytes more than it needs on both sides.
 */
static void lazyFix542(unsigned char *buf, ULONG rva, ULONG len, ULONG delta,
                       PIMAGE_BASE_RELOCATION prel, ULONG relEnd)
{
    /* prel: a block at or before the page in front of rva */
    while((ULONG)prel < relEnd && prel->VirtualAddress && prel->SizeOfBlock &&
          prel->VirtualAddress < rva + len)
    {
        if(prel->VirtualAddress + 0x1000 > rva) {
            ULONG count = (prel->SizeOfBlock - 8) / 2;
            for(ULONG i = 0; i < count; i++) {
                ULONG t = prel->TypeOffset[i], at = prel->VirtualAddress + (t & 0xFFF);
                if((t >> 12) == IMAGE_REL_BASED_HIGHLOW && at >= rva && at + 4 <= rva + len)
                    *(ULONG *)(buf + (at - rva)) += delta;
            }
        }
        prel = (PIMAGE_BASE_RELOCATION)((char *)prel + prel->SizeOfBlock);
    }
}
