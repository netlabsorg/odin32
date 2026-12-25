/* Patch 587: a file that is enlarged by CreateFileMapping has to read as zeros in its new part.
 * Windows guarantees that. DosSetFileSize does not: the new part may hold what was on the disk
 * before. Chromium takes its new 4 MB metrics file for an existing one then and works with the
 * wrong data ("corrupt=1" in stderr, crashes in chrome.dll at start).
 * Read the new part back and write zeros where there is something else. MMGROW587 in
 * ODINEND.LOG: old size, new size, number of 64 KB blocks that were not zero
 * (0xFFFFFFFF: could not be read). Moves the file pointer. */
#define GROW587_CHUNK 0x10000UL
#define GROW587_MAX   0x4000000UL       /* 64 MB; larger ones are left alone */
static void OdinGrow587(HANDLE hFile, ULONG from, ULONG to)
{
    static volatile LONG events = 0;
    ULONG pos = from, bad = 0;
    if(to <= from || to - from > GROW587_MAX) return;
    char *buf = (char *)malloc(GROW587_CHUNK);
    if(!buf) return;
    while(pos < to) {
        ULONG n = to - pos, got = 0, put = 0, i;
        if(n > GROW587_CHUNK) n = GROW587_CHUNK;
        if(SetFilePointer(hFile, pos, NULL, FILE_BEGIN) != pos ||
           !ReadFile(hFile, buf, n, &got, NULL) || got != n) { bad = 0xFFFFFFFF; break; }
        for(i = 0; i < n && !buf[i]; i++) ;
        if(i < n) {
            bad++;
            memset(buf, 0, n);
            if(SetFilePointer(hFile, pos, NULL, FILE_BEGIN) != pos ||
               !WriteFile(hFile, buf, n, &put, NULL) || put != n) { bad = 0xFFFFFFFE; break; }
        }
        pos += n;
    }
    free(buf);
    if(bad || events < 8)
        if(InterlockedIncrement((LPLONG)&events) <= 40) OdinEvent348("MMGROW587", from, to, bad);
}
