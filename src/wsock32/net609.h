/* Patch 609 (only with ODIN_NETTIME=1): C:\VAR\TEMP\ODINNET.LOG, when is what sent and received?
 * One line per event: start and end (ms since the start of OS/2; VZQ in ODINVIZ.LOG
 * has it together with the clock of ODINNAV.LOG), socket, C connect (address and port),
 * S sent, R received (0 bytes: closed by the other side), X closed, bytes, calls. Transfers in the same
 * direction with less than 100 ms between them are one line. Sizes and times only, no contents. */
struct Net609 { ULONG t0, t1, s, what, bytes, calls, ip, port; };
#define NET609_N 512
#define NET609_S 4096
static Net609 net609Ev[2][NET609_N];
static short  net609Last[NET609_S];             /* entry + 1 of the last event of a socket, 0 = none */
static int    net609N = 0, net609Cur = 0;
static ULONG  net609Flushed = 0;
static volatile LONG net609Lock = 0;
static ULONG net609Ms(void)
{
    ULONG t = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t, sizeof(t));
    return t;
}
static char *net609Num(char *b, ULONG v)
{
    char d[12]; int k = 0;
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while(v);
    while(k) *b++ = d[--k];
    return b;
}
static void net609Write(const Net609 *e, int n)
{
    static char b[NET609_N * 100];
    char *p = b;
    USHORT sel = RestoreOS2FS();
    HFILE hf; ULONG act = 0, at = 0, wr = 0;
    for(int i = 0; i < n; i++, e++) {
        p = net609Num(p, e->t0); *p++ = ' ';
        p = net609Num(p, e->t1); *p++ = ' ';
        p = net609Num(p, e->s);  *p++ = ' ';
        *p++ = (char)e->what; *p++ = ' ';
        if(e->what == 'C') {
            for(int k = 0; k < 4; k++) { p = net609Num(p, (e->ip >> (8 * k)) & 0xFF); *p++ = k < 3 ? '.' : ':'; }
            p = net609Num(p, e->port);
        }
        else { p = net609Num(p, e->bytes); *p++ = ' '; p = net609Num(p, e->calls); }
        *p++ = 13; *p++ = 10;
    }
    if(!DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINNET.LOG", &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
                OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL)) {
        DosSetFilePtr(hf, 0, FILE_END, &at);
        DosWrite(hf, b, p - b, &wr);
        DosClose(hf);
    }
    SetFS(sel);
}
static void net609(ULONG s, int what, ULONG bytes, const unsigned char *addr)
{
    static int on = -1;
    static volatile LONG writing = 0;
    if(on < 0) {
        USHORT sel = RestoreOS2FS();
        const char *v = getenv("ODIN_NETTIME");
        on = v && *v == '1';
        SetFS(sel);
    }
    if(!on) return;
    ULONG now = net609Ms(), i = s & (NET609_S - 1);
    int   full = 0, cur = 0, n = 0;
    while(__sync_lock_test_and_set(&net609Lock, 1)) DosSleep(0);
    Net609 *e = net609Last[i] ? &net609Ev[net609Cur][net609Last[i] - 1] : NULL;
    if(e && e->s == s && e->what == (ULONG)what && bytes && now - e->t1 < 100) {
        e->t1 = now; e->bytes += bytes; e->calls++;
    }
    else if(net609N < NET609_N) {
        e = &net609Ev[net609Cur][net609N++];
        e->t0 = e->t1 = now; e->s = s; e->what = what; e->bytes = bytes; e->calls = 1; e->ip = e->port = 0;
        if(addr) { memcpy(&e->ip, addr + 4, 4); e->port = (addr[2] << 8) | addr[3]; }
        net609Last[i] = (short)net609N;
    }
    if((net609N >= NET609_N - 16 || now - net609Flushed > 5000) && !__sync_lock_test_and_set(&writing, 1)) {
        full = 1; cur = net609Cur; n = net609N;
        net609Cur ^= 1; net609N = 0; net609Flushed = now;
        memset(net609Last, 0, sizeof(net609Last));
    }
    __sync_lock_release(&net609Lock);
    if(full) { net609Write(net609Ev[cur], n); __sync_lock_release(&writing); }
}
