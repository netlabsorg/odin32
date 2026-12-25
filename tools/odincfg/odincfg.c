/*
 * ODINCFG.EXE - Einstellungen für Odin, für alle und für einzelne Programme (Patch 636)
 *
 * Schreibt ODINCFG.INI; gelesen wird sie von kernel32 (progcfg636.cpp) beim Start jedes Programms.
 * Win32-Programm ohne C-Laufzeit. Übersetzen: build.sh. Anzeige in Unicode (Texte in texts.h, UTF-8),
 * Dateinamen und ODINCFG.INI in der Zeichentabelle des Systems.
 */
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include "resource.h"
#include "texts.h"

#define NOPT      7
#define MAXSEC    64
#define MAXVAL    260
#define MAXOTHER  2048

#define T(id, ...) T_##id,
enum { TEXTS T_COUNT };
#undef T
#define NLANG 9
#define T(id, de, en, fr, it, es, pl, ru, nl, pt) { de, en, fr, it, es, pl, ru, nl, pt },
static const WCHAR *const text[T_COUNT][NLANG] = { TEXTS };
#undef T
static const struct { BYTE id; const WCHAR *name; } lang[NLANG] = {
    { LANG_GERMAN, L"Deutsch" }, { LANG_ENGLISH, L"English" }, { LANG_FRENCH, L"Français" }, { LANG_ITALIAN, L"Italiano" },
    { LANG_SPANISH, L"Español" }, { LANG_POLISH, L"Polski" }, { LANG_RUSSIAN, L"Русский (Russian)" },
    { LANG_DUTCH, L"Nederlands" }, { LANG_PORTUGUESE, L"Português" } };
/* Größe dieses Programms: die Skalierung aus ODINCFG.INI wie bei jedem anderen auch, damit wachsen auch Menü und
 * Meldungsfenster mit. "" = wie alle Programme */
#define NSIZE 8
static const char *const ownScale[NSIZE] = { "", "100", "125", "150", "175", "200", "250", "300" };
static int curLang = 1, points = 8;     /* points: Schrift der Dialoge, kleiner nur, wenn das Fenster sonst nicht passt */
#define TX(id) (text[T_##id][curLang])
#define RESTART 77                  /* EndDialog: Fenster mit neuer Sprache oder kleinerer Schrift neu aufbauen */
#define WM_FIT  (WM_APP + 1)

/* text = NULL: der Text ist textId, sonst fest (Zahlen, Namen) */
typedef struct { const WCHAR *text; BYTE textId; const char *value; } ITEM;
typedef struct { BYTE label; const char *name; ITEM item[10]; } OPTION;
typedef struct { char name[64], path[MAX_PATH], val[NOPT][MAXVAL], other[MAXOTHER]; } SECTION;

#define OPT_TRACE 6
static const OPTION opt[NOPT] = {
    { T_O_SCALE, "ODIN_SCALE",
      { {L"100 %",0,"100"}, {L"125 %",0,"125"}, {L"150 %",0,"150"}, {L"175 %",0,"175"}, {L"200 %",0,"200"}, {L"250 %",0,"250"}, {L"300 %",0,"300"} } },
    { T_O_ICONS, "ODIN_SCALEICONS", { {0,T_OFF,"0"}, {0,T_ON,"1"} } },
    { T_O_SMOOTH, "ODIN_AATEXT", { {0,T_OFF,"0"}, {0,T_ON,"1"} } },
    { T_O_WINVER, "ODIN_WINVERSION",
      { {L"Windows 98",0,"Win98"}, {L"Windows ME",0,"WinME"}, {L"Windows NT 4",0,"NT40"}, {L"Windows 2000",0,"Win2000"},
        {L"Windows XP",0,"WinXP"}, {L"Windows XP SP3",0,"WinXPSP3"}, {L"Windows 7",0,"Win7"} } },
    { T_O_WHEEL, "ODIN_WHEELLINES", { {L"1",0,"1"}, {L"3",0,"3"}, {L"5",0,"5"}, {L"8",0,"8"}, {L"12",0,"12"}, {L"20",0,"20"} } },
    { T_O_ACCEL, "ODIN_WHEELACCEL", { {0,T_OFF,"1"}, {0,T_LIGHT,"3"}, {0,T_MEDIUM,"6"}, {0,T_STRONG,"12"} } },
    { T_O_LOG, "ODIN_TRACE", { {0,0,0} } },
};

typedef DWORD (WINAPI *INFOFN)(DWORD, char *, DWORD);
static INFOFN    info;              /* OdinConfigInfo636 aus kernel32, NULL = zu alt */
static HINSTANCE hInst;
static HWND      hMain, hPage[4];
static SECTION  *sec;               /* sec[0] = alle Programme */
static int       nSec, cur = 0;
static BOOL      dirty, filling, fromKernel;
static char      cfgPath[MAX_PATH], dllDir[MAX_PATH], regPath[MAX_PATH], winDir[MAX_PATH], tempDir[MAX_PATH];

/* ---- kleine Helfer ---- */
void *memset(void *d, int c, size_t n) { volatile char *p = d; while(n--) *p++ = (char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { volatile char *p = d; const char *q = s; while(n--) *p++ = *q++; return d; }

static void add(char *d, int max, const char *s) { int n = lstrlenA(d); while(*s && n < max - 1) d[n++] = *s++; d[n] = 0; }
static void set(char *d, int max, const char *s) { d[0] = 0; add(d, max, s); }
static BOOL isDir(const char *p)  { DWORD a = GetFileAttributesA(p); return a != 0xFFFFFFFF && (a & FILE_ATTRIBUTE_DIRECTORY); }
static const char *fileOf(const char *p) { const char *r = p; for(; *p; p++) if(*p == '\\' || *p == '/' || *p == ':') r = p + 1; return r; }
static void dirOf(const char *p, char *d) { set(d, MAX_PATH, p); { int n = (int)(fileOf(d) - d); d[n > 1 && d[n-2] != ':' ? n - 1 : n] = 0; } }
static int  msg(UINT f, const WCHAR *t) { return MessageBoxW(hMain, t, TX(TITLE), f); }

/* für die Anzeige; vier Puffer reihum, damit mehrere in einem Aufruf stehen können */
static const WCHAR *wide(const char *s)
{
    static WCHAR buf[4][MAXVAL + 4];
    static int   n = 0;
    WCHAR *b = buf[n = (n + 1) & 3];
    b[0] = 0;
    MultiByteToWideChar(CP_ACP, 0, s, -1, b, MAXVAL + 3);
    b[MAXVAL + 3] = 0;
    return b;
}
static void addW(WCHAR *d, int max, const WCHAR *s) { int n = lstrlenW(d); while(*s && n < max - 1) d[n++] = *s++; d[n] = 0; }

/* 123456789 Byte -> "117,7 MB" */
static void sizeText(ULONGLONG b, WCHAR *out)
{
    DWORD kb = (DWORD)(b >> 10);
    if(kb < 1024) wsprintfW(out, L"%u KB", kb);
    else          wsprintfW(out, curLang == 1 ? L"%u.%u MB" : L"%u,%u MB", kb >> 10, ((kb & 1023) * 10) >> 10);
}
static BOOL fileInfo(const char *p, WIN32_FIND_DATAA *fd)
{
    HANDLE h = FindFirstFileA(p, fd);
    if(h == INVALID_HANDLE_VALUE) return FALSE;
    FindClose(h);
    return TRUE;
}

/* soffice.bin -> soffice.exe: läuft ein Programm, das nicht .exe heißt, und liegt daneben eine .exe gleichen Namens, dann
 * ist die das Startprogramm. soffice.bin direkt gestartet öffnet ein Konsolenfenster (PEC) dazu. */
static void preferExe(char *path)
{
    char t[MAX_PATH];
    int  i, first = (int)(fileOf(path) - path);
    DWORD a;

    for(i = lstrlenA(path) - 1; i > first && path[i] != '.'; i--) ;
    if(i <= first || !lstrcmpiA(path + i, ".exe") || i > MAX_PATH - 5) return;
    set(t, sizeof(t), path);
    lstrcpyA(t + i, ".exe");
    a = GetFileAttributesA(t);
    if(a != 0xFFFFFFFF && !(a & FILE_ATTRIBUTE_DIRECTORY)) set(path, MAX_PATH, t);
}

/* ---- ODINCFG.INI ---- */
static int findSec(const char *name)
{
    int i;
    for(i = 0; i < nSec; i++) if(!lstrcmpiA(sec[i].name, name)) return i;
    return -1;
}
static int newSec(const char *name)
{
    int i = findSec(name);
    if(i >= 0) return i;
    if(nSec >= MAXSEC) return -1;
    memset(&sec[nSec], 0, sizeof(SECTION));
    set(sec[nSec].name, 64, name);
    return nSec++;
}
static void trim(char **s, char *e)
{
    while(e > *s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    *e = 0;
    while(**s == ' ' || **s == '\t') (*s)++;
}
static BOOL loadCfg(void)
{
    HANDLE h;
    DWORD  n, got = 0;
    char  *txt, *p;
    int    s = -1, i;

    nSec = 0;
    newSec("*");
    h = CreateFileA(cfgPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if(h == INVALID_HANDLE_VALUE) return GetFileAttributesA(cfgPath) == 0xFFFFFFFF;     /* noch keine da: in Ordnung */
    n = GetFileSize(h, NULL);
    if(n > 256 * 1024) { CloseHandle(h); return FALSE; }
    txt = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n + 2);
    if(!txt || (n && (!ReadFile(h, txt, n, &got, NULL) || got != n))) { CloseHandle(h); return FALSE; }
    CloseHandle(h);
    for(p = txt; *p; ) {
        char *l = p, *e, *v;
        while(*p && *p != '\n') p++;
        e = p;
        if(*p) p++;
        trim(&l, e);
        if(!*l || *l == ';' || *l == '#') continue;
        if(*l == '[') {
            for(v = ++l; *v && *v != ']'; v++) ;
            *v = 0;
            s = newSec(l);
            continue;
        }
        if(s < 0) continue;
        for(v = l; *v && *v != '='; v++) ;
        if(!*v) continue;
        e = v++;
        trim(&l, e);
        trim(&v, v + lstrlenA(v));
        if(!lstrcmpiA(l, "Path")) { set(sec[s].path, MAX_PATH, v); preferExe(sec[s].path); continue; }
        for(i = 0; i < NOPT; i++) if(!lstrcmpA(l, opt[i].name)) break;
        if(i < NOPT) set(sec[s].val[i], MAXVAL, v);
        else {
            add(sec[s].other, MAXOTHER, l); add(sec[s].other, MAXOTHER, "=");
            add(sec[s].other, MAXOTHER, v); add(sec[s].other, MAXOTHER, "\r\n");
        }
    }
    HeapFree(GetProcessHeap(), 0, txt);
    return TRUE;
}
static BOOL put(HANDLE h, const char *s) { DWORD w, n = lstrlenA(s); return !n || (WriteFile(h, s, n, &w, NULL) && w == n); }

/* erst vollständig in eine neue Datei, dann austauschen: eine volle Platte kostet keine Einstellungen */
static BOOL saveCfg(void)
{
    char   tmp[MAX_PATH + 8], bak[MAX_PATH + 8];
    HANDLE h;
    int    s, i;
    BOOL   ok;

    set(tmp, sizeof(tmp), cfgPath); add(tmp, sizeof(tmp), ".new");
    set(bak, sizeof(bak), cfgPath); add(bak, sizeof(bak), ".bak");
    h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok = h != INVALID_HANDLE_VALUE;
    if(ok) {
        ok = put(h, "; Odin-Einstellungen, geschrieben von ODINCFG.EXE\r\n"
                    "; [*] = alle Programme, sonst Name des Programms ohne Pfad und .exe\r\n");
        for(s = 0; ok && s < nSec; s++) {
            ok = put(h, "\r\n[") && put(h, sec[s].name) && put(h, "]\r\n");
            if(ok && sec[s].path[0]) ok = put(h, "Path=") && put(h, sec[s].path) && put(h, "\r\n");
            for(i = 0; ok && i < NOPT; i++)
                if(sec[s].val[i][0]) ok = put(h, opt[i].name) && put(h, "=") && put(h, sec[s].val[i]) && put(h, "\r\n");
            ok = ok && put(h, sec[s].other);
        }
        CloseHandle(h);
    }
    if(ok) {
        BOOL had = GetFileAttributesA(cfgPath) != 0xFFFFFFFF;
        if(had) { DeleteFileA(bak); ok = MoveFileA(cfgPath, bak); }
        if(ok && !MoveFileA(tmp, cfgPath)) { ok = FALSE; if(had) MoveFileA(bak, cfgPath); }
    }
    if(!ok) {
        WCHAR t[MAX_PATH + 120];
        wsprintfW(t, TX(SAVEFAIL), wide(cfgPath));
        msg(MB_ICONERROR, t);
    }
    return ok;
}

/* ---- Seite "Programme" ---- */
static void setDirty(BOOL d) { dirty = d; EnableWindow(GetDlgItem(hMain, IDC_APPLY), d); }

static void tracePath(int s, char *out)
{
    wsprintfA(out, "%s\\odin-%s.log", tempDir, sec[s].name);
}
static void fillCombo(int s, int i)
{
    HWND c = GetDlgItem(hPage[0], IDC_OPT0 + i);
    int  k, sel = 0;
    const char *v = sec[s].val[i];

    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)(s ? TX(ASALL) : i == OPT_TRACE ? TX(PERPROG) : TX(DEFAULT)));
    if(i == OPT_TRACE) {
        if(s) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)TX(ON));
        if(*v) { char t[MAXVAL]; if(s) tracePath(s, t); else t[0] = 0; if(!lstrcmpiA(v, t)) sel = 1; }
    }
    else for(k = 0; k < 10 && opt[i].item[k].value; k++) {
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)(opt[i].item[k].text ? opt[i].item[k].text : text[opt[i].item[k].textId][curLang]));
        if(!lstrcmpiA(v, opt[i].item[k].value)) sel = k + 1;
    }
    if(*v && !sel) sel = (int)SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)wide(v));      /* von Hand eingetragener Wert */
    SendMessageW(c, CB_SETCURSEL, sel, 0);
    EnableWindow(c, s || i != OPT_TRACE || *v);
}
static void showSec(int s)
{
    WCHAR t[MAX_PATH + 64];
    int   i;

    filling = TRUE;
    cur = s;
    if(s) wsprintfW(t, TX(SETFOR), wide(sec[s].name));
    SetDlgItemTextW(hPage[0], IDC_TITLE, s ? t : TX(SETALL));
    for(i = 0; i < NOPT; i++) fillCombo(s, i);
    SetDlgItemTextA(hPage[0], IDC_OTHER, sec[s].other);
    SetDlgItemTextW(hPage[0], IDC_PATH, s ? wide(sec[s].path) : TX(HINT));
    EnableWindow(GetDlgItem(hPage[0], IDC_DEL), s != 0);
    EnableWindow(GetDlgItem(hPage[0], IDC_START), s && sec[s].path[0]);
    filling = FALSE;
}
static void fillList(int s)
{
    HWND l = GetDlgItem(hPage[0], IDC_LIST);
    int  i;
    SendMessageW(l, LB_RESETCONTENT, 0, 0);
    for(i = 0; i < nSec; i++) SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)(i ? wide(sec[i].name) : TX(ALLPROGS)));
    SendMessageW(l, LB_SETCURSEL, s, 0);
    showSec(s);
}
static void comboChanged(int i)
{
    HWND c = GetDlgItem(hPage[0], IDC_OPT0 + i);
    int  k = (int)SendMessageW(c, CB_GETCURSEL, 0, 0);
    char *v = sec[cur].val[i];

    if(k < 0) return;
    if(k == 0) v[0] = 0;
    else if(i == OPT_TRACE && cur && k == 1) tracePath(cur, v);
    else if(i != OPT_TRACE && k <= 10 && opt[i].item[k-1].value) set(v, MAXVAL, opt[i].item[k-1].value);
    /* sonst der von Hand eingetragene Wert: steht schon in v oder wurde eben durch eine andere Wahl ersetzt */
    else {
        WCHAR w[MAXVAL + 4];
        if(SendMessageW(c, CB_GETLBTEXTLEN, k, 0) < MAXVAL) {
            SendMessageW(c, CB_GETLBTEXT, k, (LPARAM)w);
            WideCharToMultiByte(CP_ACP, 0, w, -1, v, MAXVAL, NULL, NULL);
        }
    }
    setDirty(TRUE);
}

/* Prüft das Feld "Weitere Schalter" und übernimmt es. FALSE = bleiben, eine Zeile ist falsch */
static BOOL takeOther(void)
{
    char  buf[MAXOTHER], out[MAXOTHER], *p;
    int   i;

    GetDlgItemTextA(hPage[0], IDC_OTHER, buf, sizeof(buf));
    if(!lstrcmpA(buf, sec[cur].other)) return TRUE;
    out[0] = 0;
    for(p = buf; *p; ) {
        char *l = p, *e, *q;
        while(*p && *p != '\n') p++;
        e = p;
        if(*p) p++;
        trim(&l, e);
        if(!*l) continue;
        for(q = l; (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_'; q++) ;
        if(l[0] != 'O' || l[1] != 'D' || l[2] != 'I' || l[3] != 'N' || l[4] != '_' || q == l + 5 || *q != '=' || !q[1]) {
            WCHAR bad[MAXVAL + 200];
            if(lstrlenA(l) > 80) l[80] = 0;
            wsprintfW(bad, TX(BADLINE), wide(l));
            msg(MB_ICONWARNING, bad);
            SetFocus(GetDlgItem(hPage[0], IDC_OTHER));
            return FALSE;
        }
        for(i = 0; i < NOPT; i++) {     /* gehört in eines der Felder darüber */
            int n = lstrlenA(opt[i].name);
            if(q - l == n) { *q = 0; if(!lstrcmpA(l, opt[i].name)) { set(sec[cur].val[i], MAXVAL, q + 1); *q = '='; break; } *q = '='; }
        }
        if(i == NOPT) { add(out, sizeof(out), l); add(out, sizeof(out), "\r\n"); }
    }
    set(sec[cur].other, MAXOTHER, out);
    return TRUE;
}
static BOOL apply(void)
{
    if(!takeOther()) return FALSE;
    if(dirty) {
        if(!saveCfg()) return FALSE;
        setDirty(FALSE);
    }
    showSec(cur);
    return TRUE;
}
/* "D:\Office\Soffice.EXE" -> "soffice", so heißt der Abschnitt in ODINCFG.INI */
static void secName(const char *path, char *name)
{
    int i;
    set(name, 64, fileOf(path));
    for(i = lstrlenA(name) - 1; i > 0; i--) if(name[i] == '.') { name[i] = 0; break; }
    CharLowerA(name);
}
static void addPath(const char *path)
{
    char name[64];
    int  s;
    secName(path, name);
    s = newSec(name);
    if(s < 0) { msg(MB_ICONWARNING, TX(LISTFULL)); return; }
    set(sec[s].path, MAX_PATH, path);
    setDirty(TRUE);
    fillList(s);
}

/* Laufende Programme, die noch nicht in der Liste stehen (kernel32 ab Patch 650, ältere melden keine) */
#define MAXRUN 24
static int openPrograms(char (*path)[MAX_PATH])
{
    char a[64], b[64];
    int  i, k, n = 0;
    for(i = 0; info && i < 64 && n < MAXRUN; i++) {
        if(!info(0x100 + i, path[n], MAX_PATH)) continue;
        preferExe(path[n]);
        secName(path[n], a);
        if(findSec(a) >= 0) continue;
        for(k = 0; k < n; k++) { secName(path[k], b); if(!lstrcmpiA(a, b)) break; }     /* zweimal offen */
        if(k == n) n++;
    }
    return n;
}
static void addByFile(void);

/* Ist etwas offen, das noch fehlt, dann zuerst die Auswahl, sonst gleich der Dateidialog */
static void addProgram(void)
{
    static char path[MAXRUN][MAX_PATH];
    WCHAR t[MAX_PATH + 80];
    HMENU m;
    RECT  r;
    int   i, n, c;

    if(!takeOther()) return;
    n = openPrograms(path);
    if(!n || !(m = CreatePopupMenu())) { addByFile(); return; }
    AppendMenuW(m, MF_STRING, 1, TX(P_FILE));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, TX(P_RUN));
    for(i = 0; i < n; i++) {
        char  name[64];
        WCHAR *p;
        const char *q = path[i];
        secName(q, name);
        lstrcpyW(t, wide(name));
        addW(t, MAX_PATH + 80, L"   (");
        if(lstrlenA(q) > 60) { addW(t, MAX_PATH + 80, L"..."); q += lstrlenA(q) - 57; }
        addW(t, MAX_PATH + 80, wide(q));
        addW(t, MAX_PATH + 80, L")");
        for(p = t; *p; p++) if(*p == '&') *p = '+';       /* & wäre ein Unterstrich */
        AppendMenuW(m, MF_STRING, 10 + i, t);
    }
    GetWindowRect(GetDlgItem(hPage[0], IDC_ADD), &r);
    c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, r.left, r.bottom, 0, hMain, NULL);
    DestroyMenu(m);
    if(c == 1) addByFile();
    if(c >= 10 && c < 10 + n) addPath(path[c - 10]);
}
static void addByFile(void)
{
    OPENFILENAMEW o;
    WCHAR wpath[MAX_PATH], filter[160];
    char  path[MAX_PATH] = "";
    int   i;

    memset(filter, 0, sizeof(filter));  /* Name\0Muster\0Name\0Muster\0\0 */
    lstrcpyW(filter, TX(F_PROGS));
    i = lstrlenW(filter) + 1; lstrcpyW(filter + i, L"*.exe");
    i += 6;                   lstrcpyW(filter + i, TX(F_ALL));
    i += lstrlenW(TX(F_ALL)) + 1; lstrcpyW(filter + i, L"*.*");
    wpath[0] = 0;
    memset(&o, 0, sizeof(o));
    o.lStructSize = 76;                 /* OPENFILENAME von Windows 95/NT 4 */
    if(sizeof(void *) > 4) o.lStructSize = sizeof(o);
    o.hwndOwner   = hMain;
    o.lpstrFilter = filter;
    o.lpstrFile   = wpath;
    o.nMaxFile    = MAX_PATH;
    o.lpstrTitle  = TX(PICK);
    o.Flags       = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&o)) return;
    if(!WideCharToMultiByte(CP_ACP, 0, wpath, -1, path, sizeof(path), NULL, NULL)) return;
    addPath(path);
}
static void delProgram(void)
{
    WCHAR t[MAXVAL + 200];
    int   i;
    if(!cur) return;
    wsprintfW(t, TX(DELQ), wide(sec[cur].name));
    if(msg(MB_YESNO | MB_ICONQUESTION, t) != IDYES) return;
    for(i = cur; i < nSec - 1; i++) sec[i] = sec[i + 1];
    nSec--;
    setDirty(TRUE);
    fillList(cur < nSec ? cur : nSec - 1);
}
static void startProgram(void)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 4], dir[MAX_PATH];

    if(!cur || !sec[cur].path[0] || !apply()) return;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    wsprintfA(cmd, "\"%s\"", sec[cur].path);
    dirOf(sec[cur].path, dir);
    if(CreateProcessA(sec[cur].path, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    else msg(MB_ICONERROR, TX(STARTFAIL));
}
static INT_PTR CALLBACK progProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if(m == WM_INITDIALOG) {
        int i;
        for(i = 0; i < NOPT; i++) SetDlgItemTextW(h, IDC_LAB0 + i, text[opt[i].label][curLang]);
        SetDlgItemTextW(h, IDC_LABPROG, TX(PROGRAMS));
        SetDlgItemTextW(h, IDC_ADD, TX(ADD));
        SetDlgItemTextW(h, IDC_DEL, TX(DEL));
        SetDlgItemTextW(h, IDC_START, TX(START));
        SetDlgItemTextW(h, IDC_LABMORE, TX(MORE));
        SendDlgItemMessageW(h, IDC_OTHER, EM_LIMITTEXT, MAXOTHER - 2, 0);
        return FALSE;
    }
    if(m == WM_COMMAND) {
        int id = LOWORD(w), n = HIWORD(w);
        if(filling) return FALSE;
        if(id == IDC_LIST && n == LBN_SELCHANGE) {
            int s = (int)SendDlgItemMessageW(h, IDC_LIST, LB_GETCURSEL, 0, 0);
            if(s < 0 || s == cur) return TRUE;
            if(takeOther()) showSec(s);
            else SendDlgItemMessageW(h, IDC_LIST, LB_SETCURSEL, cur, 0);
        }
        else if(id == IDC_LIST && n == LBN_DBLCLK) startProgram();
        else if(id >= IDC_OPT0 && id < IDC_OPT0 + NOPT && n == CBN_SELCHANGE) comboChanged(id - IDC_OPT0);
        else if(id == IDC_OTHER && n == EN_CHANGE) setDirty(TRUE);
        else if(id == IDC_ADD)   addProgram();
        else if(id == IDC_DEL)   delProgram();
        else if(id == IDC_START) startProgram();
        return TRUE;
    }
    return FALSE;
}

/* ---- Seite "Wartung" ---- */
/* Nur diese Ordner gehören zum Cache. Lesezeichen, Kennwörter, Cookies und Sitzungen liegen woanders. */
static const char *const profileCache[] = { "Cache", "Code Cache", "GPUCache", "DawnCache", "DawnGraphiteCache",
                                            "DawnWebGPUCache", "Media Cache", 0 };
static const char *const commonCache[]  = { "ShaderCache", "GrShaderCache", "GraphiteDawnCache", 0 };

/* zählt (del = FALSE) oder löscht den Inhalt von dir */
static void walk(const char *dir, BOOL del, ULONGLONG *bytes, DWORD *files, DWORD *failed, int depth)
{
    WIN32_FIND_DATAA fd;
    char   p[MAX_PATH * 2];
    HANDLE h;

    if(depth > 12 || lstrlenA(dir) > MAX_PATH - 8) return;
    wsprintfA(p, "%s\\*", dir);
    h = FindFirstFileA(p, &fd);
    if(h == INVALID_HANDLE_VALUE) return;
    do {
        if(!lstrcmpA(fd.cFileName, ".") || !lstrcmpA(fd.cFileName, "..")) continue;
        if(lstrlenA(dir) + lstrlenA(fd.cFileName) > MAX_PATH - 2) { (*failed)++; continue; }
        wsprintfA(p, "%s\\%s", dir, fd.cFileName);
        if(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            walk(p, del, bytes, files, failed, depth + 1);
            if(del) RemoveDirectoryA(p);
        }
        else if(del && !DeleteFileA(p)) (*failed)++;
        else { *bytes += ((ULONGLONG)fd.nFileSizeHigh << 32) + fd.nFileSizeLow; (*files)++; }
    } while(FindNextFileA(h, &fd));
    FindClose(h);
}
static BOOL supermiumDir(char *out)
{
    static const char *const base[] = { "Application Data", "Local Settings\\Application Data", 0 };
    int i;
    for(i = 0; base[i]; i++) {
        wsprintfA(out, "%s\\%s\\Supermium\\User Data", winDir, base[i]);
        if(isDir(out)) return TRUE;
    }
    return FALSE;
}
static void cacheWalk(BOOL del, ULONGLONG *bytes, DWORD *files, DWORD *failed)
{
    char root[MAX_PATH], p[MAX_PATH * 2];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int i;

    if(!supermiumDir(root)) return;
    for(i = 0; commonCache[i]; i++) { wsprintfA(p, "%s\\%s", root, commonCache[i]); walk(p, del, bytes, files, failed, 0); }
    wsprintfA(p, "%s\\*", root);
    h = FindFirstFileA(p, &fd);
    if(h == INVALID_HANDLE_VALUE) return;
    do {
        char n[9];
        if(!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        lstrcpynA(n, fd.cFileName, 9);                          /* "Default", "Profile 1", ... */
        if(lstrcmpiA(fd.cFileName, "Default") && lstrcmpiA(n, "Profile ")) continue;
        for(i = 0; profileCache[i]; i++) {
            if(lstrlenA(root) + lstrlenA(fd.cFileName) > MAX_PATH - 40) continue;
            wsprintfA(p, "%s\\%s\\%s", root, fd.cFileName, profileCache[i]);
            walk(p, del, bytes, files, failed, 0);
        }
    } while(FindNextFileA(h, &fd));
    FindClose(h);
}
/* Läuft der Browser? Fenster suchen und prüfen, ob die Cache-Dateien von jemandem offen gehalten werden */
static BOOL supermiumRuns(void)
{
    static const char *const f[] = { "index", "data_0", "data_1", 0 };
    char root[MAX_PATH], p[MAX_PATH * 2];
    int  i;
    if(FindWindowA("Chrome_WidgetWin_1", NULL)) return TRUE;
    if(!supermiumDir(root)) return FALSE;
    for(i = 0; f[i]; i++) {
        HANDLE h;
        wsprintfA(p, "%s\\Default\\Cache\\Cache_Data\\%s", root, f[i]);
        h = CreateFileA(p, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if(h != INVALID_HANDLE_VALUE) CloseHandle(h);
        else { DWORD e = GetLastError(); if(e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return TRUE; }
    }
    return FALSE;
}
static void logWalk(BOOL del, ULONGLONG *bytes, DWORD *files, DWORD *failed)
{
    char p[MAX_PATH * 2];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    wsprintfA(p, "%s\\ODIN*.LOG", tempDir);
    h = FindFirstFileA(p, &fd);
    if(h == INVALID_HANDLE_VALUE) return;
    do {
        if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        wsprintfA(p, "%s\\%s", tempDir, fd.cFileName);
        if(del && !DeleteFileA(p)) (*failed)++;
        else { *bytes += ((ULONGLONG)fd.nFileSizeHigh << 32) + fd.nFileSizeLow; (*files)++; }
    } while(FindNextFileA(h, &fd));
    FindClose(h);
}
static void showMaint(void)
{
    WCHAR t[1024], s[32];
    char  root[MAX_PATH];
    ULONGLONG b = 0;
    DWORD n = 0, f = 0;
    WIN32_FIND_DATAA fd;
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));

    if(supermiumDir(root)) {
        cacheWalk(FALSE, &b, &n, &f);
        sizeText(b, s);
        wsprintfW(t, TX(USED), s, n);
        addW(t, 1024, L"\n");
        addW(t, 1024, TX(CACHEKEEP));
        SetDlgItemTextW(hPage[1], IDC_CACHETXT, t);
    }
    else SetDlgItemTextW(hPage[1], IDC_CACHETXT, TX(NOSUP));
    EnableWindow(GetDlgItem(hPage[1], IDC_CACHEDEL), n != 0);

    b = 0; n = 0;
    logWalk(FALSE, &b, &n, &f);
    sizeText(b, s);
    wsprintfW(t, TX(USED), s, n);
    wsprintfW(t + lstrlenW(t), L"\n%s\\ODIN*.LOG", wide(tempDir));
    SetDlgItemTextW(hPage[1], IDC_LOGTXT, t);
    EnableWindow(GetDlgItem(hPage[1], IDC_LOGDEL), n != 0);

    if(fileInfo(regPath, &fd)) sizeText(((ULONGLONG)fd.nFileSizeHigh << 32) + fd.nFileSizeLow, s);
    else lstrcpyW(s, TX(NOTFOUND));
    wsprintfW(t, TX(BAKTEXT), s);
    SetDlgItemTextW(hPage[1], IDC_BAKTXT, t);
    SetCursor(old);
}
static void doDelete(BOOL cache)
{
    ULONGLONG b = 0;
    DWORD n = 0, f = 0;
    WCHAR s[32], t[300];
    HCURSOR old;

    if(cache && supermiumRuns()) { msg(MB_ICONWARNING, TX(RUNNING)); return; }
    if(msg(MB_YESNO | MB_ICONQUESTION, cache ? TX(CACHEQ) : TX(LOGQ)) != IDYES) return;
    old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    if(cache) cacheWalk(TRUE, &b, &n, &f); else logWalk(TRUE, &b, &n, &f);
    SetCursor(old);
    showMaint();
    sizeText(b, s);
    wsprintfW(t, TX(DELETED), s, n);
    if(f) wsprintfW(t + lstrlenW(t), TX(INUSE), f);
    msg(MB_ICONINFORMATION, t);
}
/* 0 = kopiert, 1 = gibt es nicht, 2 = Fehler */
static int copyTo(const char *src, const char *dir)
{
    char  d[MAX_PATH * 2], *buf;
    HANDLE a, b;
    DWORD n, w;
    BOOL  ok = TRUE;

    if(GetFileAttributesA(src) == 0xFFFFFFFF) return 1;
    a = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if(a == INVALID_HANDLE_VALUE) return 2;
    wsprintfA(d, "%s\\%s", dir, fileOf(src));
    b = CreateFileA(d, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if(b == INVALID_HANDLE_VALUE) { CloseHandle(a); return 2; }
    buf = HeapAlloc(GetProcessHeap(), 0, 65536);
    for(;;) {
        if(!buf || !ReadFile(a, buf, 65536, &n, NULL)) { ok = FALSE; break; }
        if(!n) break;
        if(!WriteFile(b, buf, n, &w, NULL) || w != n) { ok = FALSE; break; }
    }
    if(buf) HeapFree(GetProcessHeap(), 0, buf);
    CloseHandle(b);
    CloseHandle(a);
    if(!ok) DeleteFileA(d);
    return ok ? 0 : 2;
}
static void doBackup(void)
{
    char dir[MAX_PATH * 2], ini[MAX_PATH];
    WCHAR t[MAX_PATH * 3];
    const char *src[3];
    SYSTEMTIME st;
    int  i, good = 0, bad = 0;

    if(!apply()) return;
    dirOf(cfgPath, ini);
    wsprintfA(dir, "%s\\Backup", ini);
    CreateDirectoryA(dir, NULL);
    GetLocalTime(&st);
    wsprintfA(dir + lstrlenA(dir), "\\%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if(!CreateDirectoryA(dir, NULL)) { msg(MB_ICONERROR, TX(BAKDIR)); return; }
    wsprintfA(ini, "%s\\ODIN.INI", dllDir);
    src[0] = regPath; src[1] = ini; src[2] = cfgPath;
    for(i = 0; i < 3; i++) { int r = copyTo(src[i], dir); if(r == 0) good++; if(r == 2) bad++; }
    wsprintfW(t, TX(BAKOK), good, wide(dir));
    if(bad) wsprintfW(t + lstrlenW(t), TX(BAKBAD), bad);
    msg(bad ? MB_ICONWARNING : MB_ICONINFORMATION, t);
}
static INT_PTR CALLBACK maintProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if(m == WM_INITDIALOG) {
        SetDlgItemTextW(h, IDC_GRPCACHE, TX(CACHE));
        SetDlgItemTextW(h, IDC_CACHEDEL, TX(CACHEBTN));
        SetDlgItemTextW(h, IDC_GRPLOG, TX(LOGS));
        SetDlgItemTextW(h, IDC_LOGDEL, TX(LOGBTN));
        SetDlgItemTextW(h, IDC_GRPBAK, TX(BACKUP));
        SetDlgItemTextW(h, IDC_BAK, TX(BAKBTN));
        return FALSE;
    }
    if(m != WM_COMMAND) return FALSE;
    if(LOWORD(w) == IDC_CACHEDEL) doDelete(TRUE);
    if(LOWORD(w) == IDC_LOGDEL)   doDelete(FALSE);
    if(LOWORD(w) == IDC_BAK)      doBackup();
    return TRUE;
}

/* ---- Seite "Info" ---- */
static void line(WCHAR *t, int max, const WCHAR *label, const char *path)
{
    WIN32_FIND_DATAA fd;
    SYSTEMTIME st;
    FILETIME   ft;
    WCHAR b[96], s[32];

    addW(t, max, L"  "); addW(t, max, label); addW(t, max, wide(path));
    if(isDir(path)) lstrcpyW(b, TX(I_THERE));
    else if(!fileInfo(path, &fd)) lstrcpyW(b, TX(I_MISSING));
    else {
        sizeText(((ULONGLONG)fd.nFileSizeHigh << 32) + fd.nFileSizeLow, s);
        FileTimeToLocalFileTime(&fd.ftLastWriteTime, &ft);
        FileTimeToSystemTime(&ft, &st);
        wsprintfW(b, L"%04u-%02u-%02u %02u:%02u, %s", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, s);
    }
    addW(t, max, L"  ("); addW(t, max, b); addW(t, max, L")\r\n");
}
static void showInfo(void)
{
    static const char *const dll[] = { "KERNEL32.DLL", "NTDLL.DLL", "USER32.DLL", "GDI32.DLL", "COMCTL32.DLL", "COMDLG32.DLL",
                                       "SHELL32.DLL", "OLE32.DLL", "UXTHEME.DLL", "WINMM.DLL", "WSOCK32.DLL", "ODIN.INI", 0 };
    static WCHAR t[8192];
    WCHAR b[MAX_PATH], s[32];
    char  p[MAX_PATH * 2], root[4];
    OSVERSIONINFOA v;
    DWORD spc, bps, fr, tot;
    int   i, max = 8192;

    t[0] = 0;
    addW(t, max, fromKernel ? TX(I_ACTIVE) : TX(I_OLD));
    addW(t, max, L"\r\n");
    memset(&v, 0, sizeof(v));
    v.dwOSVersionInfoSize = sizeof(v);
    GetVersionExA(&v);
    addW(t, max, TX(I_WINVER));
    wsprintfW(b, L"%u.%u.%u %s\r\n\r\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber & 0xFFFF, wide(v.szCSDVersion));
    addW(t, max, b);
    addW(t, max, TX(I_FOLDERS)); addW(t, max, L"\r\n");
    line(t, max, L"Odin: ", dllDir);
    line(t, max, TX(I_WINDIR), winDir);
    line(t, max, TX(I_TEMP), tempDir);
    line(t, max, TX(I_REG), regPath);
    line(t, max, TX(I_CFG), cfgPath);
    root[0] = winDir[0]; root[1] = ':'; root[2] = '\\'; root[3] = 0;
    if(GetDiskFreeSpaceA(root, &spc, &bps, &fr, &tot)) {
        sizeText((ULONGLONG)spc * bps * fr, s);
        wsprintfW(b, TX(I_FREE), root[0], s);
        addW(t, max, L"  "); addW(t, max, b); addW(t, max, L"\r\n");
    }
    addW(t, max, L"\r\n"); addW(t, max, TX(I_FILES)); addW(t, max, L"\r\n");
    for(i = 0; dll[i]; i++) { wsprintfA(p, "%s\\%s", dllDir, dll[i]); line(t, max, L"", p); }
    SetDlgItemTextW(hPage[2], IDC_INFO, t);
}
static INT_PTR CALLBACK infoProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if(m == WM_INITDIALOG) { SetDlgItemTextW(h, IDC_COPY, TX(COPY)); return FALSE; }
    if(m == WM_COMMAND && LOWORD(w) == IDC_COPY) {
        SendDlgItemMessageW(h, IDC_INFO, EM_SETSEL, 0, -1);
        SendDlgItemMessageW(h, IDC_INFO, WM_COPY, 0, 0);
        SendDlgItemMessageW(h, IDC_INFO, EM_SETSEL, 0, 0);
        return TRUE;
    }
    return FALSE;
}

/* ---- Seite "Prozesse" ---- */
#define MAXTASK 128
#define PG_TASKS 3                  /* Nummer der Seite; ihre Karteikarte ist die zweite, siehe tabPage */
static DWORD taskPid[MAXTASK];
static int   nTask;

static int readTasks(DWORD *pid, char (*path)[MAX_PATH])
{
    char b[MAX_PATH + 16];
    int  n;
    for(n = 0; n < MAXTASK && info && info(0x200 + n, b, sizeof(b)) >= 9; n++) {
        int i;
        for(pid[n] = 0, i = 0; i < 8; i++) pid[n] = pid[n] * 16 + (b[i] <= '9' ? b[i] - '0' : b[i] - 'A' + 10);
        if(path) set(path[n], MAX_PATH, b + 9);
    }
    return n;
}
/* force = FALSE: nur wenn sich etwas geändert hat, sonst flackert die Liste und die Auswahl springt */
static void showTasks(BOOL force)
{
    static char path[MAXTASK][MAX_PATH];
    DWORD pid[MAXTASK], keep[MAXTASK];
    HWND  l = GetDlgItem(hPage[PG_TASKS], IDC_TASKS);
    BOOL  can = info && info(0x1F0, NULL, 0) == 1;
    int   i, k, n = can ? readTasks(pid, path) : 0, nKeep = 0;

    for(i = 0; i < n && i < nTask && pid[i] == taskPid[i]; i++) ;
    if(!force && n == nTask && i == n) return;
    for(i = 0; i < nTask; i++) if(SendMessageW(l, LB_GETSEL, i, 0) > 0) keep[nKeep++] = taskPid[i];
    SendMessageW(l, WM_SETREDRAW, FALSE, 0);
    SendMessageW(l, LB_RESETCONTENT, 0, 0);
    for(i = 0; i < n; i++) {
        WCHAR t[MAX_PATH + 120];
        char  name[64];
        const char *q = path[i];
        taskPid[i] = pid[i];
        if(*q) { secName(q, name); lstrcpyW(t, wide(name)); } else lstrcpyW(t, L"pe");
        wsprintfW(t + lstrlenW(t), L"\tPID %X\t", pid[i]);
        if(lstrlenA(q) > 58) { addW(t, MAX_PATH + 120, L"..."); q += lstrlenA(q) - 55; }
        addW(t, MAX_PATH + 120, *q ? wide(q) : TX(TASKUNK));
        SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)t);
        for(k = 0; k < nKeep; k++) if(keep[k] == pid[i]) SendMessageW(l, LB_SETSEL, TRUE, i);
    }
    nTask = n;
    SendMessageW(l, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(l, NULL, TRUE);
    SetDlgItemTextW(hPage[PG_TASKS], IDC_TASKTXT, !can ? TX(TASKOLD) : n ? TX(TASKHINT) : TX(TASKNONE));
    EnableWindow(GetDlgItem(hPage[PG_TASKS], IDC_KILL), SendMessageW(l, LB_GETSELCOUNT, 0, 0) > 0);
    EnableWindow(GetDlgItem(hPage[PG_TASKS], IDC_KILLALL), n > 0);
}
static void killTasks(BOOL all)
{
    DWORD pid[MAXTASK], now[MAXTASK];
    WCHAR t[300];
    HCURSOR old;
    int   i, k, n = 0, m, left = 0, tries;

    for(i = 0; i < nTask; i++)
        if(all || SendDlgItemMessageW(hPage[PG_TASKS], IDC_TASKS, LB_GETSEL, i, 0) > 0) pid[n++] = taskPid[i];
    if(!n) return;
    wsprintfW(t, TX(KILLQ), n);
    if(msg(MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2, t) != IDYES) return;
    old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    for(i = 0; i < n; i++) info(0x300, NULL, pid[i]);
    for(tries = 0; tries < 12; tries++) {           /* ein Programm braucht etwas Zeit zum Aufräumen: bis zu 3 s */
        Sleep(250);
        m = readTasks(now, NULL);
        for(left = 0, i = 0; i < n; i++) for(k = 0; k < m; k++) if(now[k] == pid[i]) left++;
        if(!left) break;
    }
    SetCursor(old);
    showTasks(TRUE);
    if(left) { wsprintfW(t, TX(KILLFAIL), left); msg(MB_ICONWARNING, t); }
}
static INT_PTR CALLBACK taskProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if(m == WM_INITDIALOG) {
        INT tab[2] = { 90, 128 };
        SetDlgItemTextW(h, IDC_LABTASK, TX(TASKS));
        SetDlgItemTextW(h, IDC_KILL, TX(KILL));
        SetDlgItemTextW(h, IDC_KILLALL, TX(KILLALL));
        SendDlgItemMessageW(h, IDC_TASKS, LB_SETTABSTOPS, 2, (LPARAM)tab);
        nTask = 0;
        return FALSE;
    }
    if(m == WM_TIMER) { showTasks(FALSE); return TRUE; }
    if(m == WM_COMMAND) {
        int id = LOWORD(w);
        if(id == IDC_TASKS && HIWORD(w) == LBN_SELCHANGE)
            EnableWindow(GetDlgItem(h, IDC_KILL), SendDlgItemMessageW(h, IDC_TASKS, LB_GETSELCOUNT, 0, 0) > 0);
        if(id == IDC_KILL)    killTasks(FALSE);
        if(id == IDC_KILLALL) killTasks(TRUE);
        return TRUE;
    }
    return FALSE;
}

/* ---- Hauptfenster ---- */
static const char regKey[] = "Software\\Odin\\odincfg";

/* Die Sprache dieses Programms steht in der Registry, nicht in ODINCFG.INI. Englisch, bis eine gewählt wurde */
static void loadUi(void)
{
    HKEY  k;
    DWORD v, cb, type;
    int   i;

    if(RegOpenKeyExA(HKEY_CURRENT_USER, regKey, 0, KEY_READ, &k)) return;
    cb = sizeof(v);
    if(!RegQueryValueExA(k, "Language", NULL, &type, (BYTE *)&v, &cb) && type == REG_DWORD)
        for(i = 0; i < NLANG; i++) if(lang[i].id == v) curLang = i;
    RegCloseKey(k);
}
static void saveUi(void)
{
    HKEY  k;
    DWORD v, disp;
    if(RegCreateKeyExA(HKEY_CURRENT_USER, regKey, 0, NULL, 0, KEY_WRITE, NULL, &k, &disp)) return;
    v = lang[curLang].id; RegSetValueExA(k, "Language", 0, REG_DWORD, (BYTE *)&v, sizeof(v));
    RegCloseKey(k);
}

/* Eigener Eintrag in ODINCFG.INI, wie bei jedem Programm der Dateiname ohne .exe; -1 = keiner */
static int ownSec(BOOL create)
{
    char path[MAX_PATH], name[64];
    int  i;

    if(!GetModuleFileNameA(NULL, path, sizeof(path))) return -1;
    set(name, sizeof(name), fileOf(path));
    for(i = lstrlenA(name) - 1; i > 0; i--) if(name[i] == '.') { name[i] = 0; break; }
    CharLowerA(name);
    i = create ? newSec(name) : findSec(name);
    if(create && i >= 0) set(sec[i].path, MAX_PATH, path);
    return i;
}
/* Die Skalierung liest Odin nur beim Start eines Programms: speichern und neu starten. TRUE = dieses hier beenden */
static BOOL changeSize(int k)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 4];
    int  i;

    if(!takeOther()) return FALSE;
    if(dirty && msg(MB_OKCANCEL | MB_ICONINFORMATION, TX(RESTARTQ)) != IDOK) return FALSE;
    i = ownSec(TRUE);
    if(i < 0) { msg(MB_ICONWARNING, TX(LISTFULL)); return FALSE; }
    set(sec[i].val[0], MAXVAL, ownScale[k]);
    setDirty(TRUE);
    if(!apply()) return FALSE;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    wsprintfA(cmd, "\"%s\"", sec[i].path);
    if(!CreateProcessA(sec[i].path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        fillList(cur);
        msg(MB_ICONERROR, TX(STARTFAIL));
        return FALSE;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

/* Dialogvorlage mit passender Schrift. Bei 100 % und westeuropäischen Buchstaben bleibt es bei der klassischen
 * MS Sans Serif, sonst wird die TrueType-Schrift des Systems genommen: sie ist frei skalierbar und hat polnische
 * und kyrillische Buchstaben. */
static const WORD *skipName(const WORD *p)
{
    if(*p == 0xFFFF) return p + 2;
    while(*p) p++;
    return p + 1;
}
static DLGTEMPLATE *dialogTemplate(int id)
{
    static WCHAR face[LF_FACESIZE];
    HRSRC r = FindResourceW(hInst, MAKEINTRESOURCEW(id), (LPCWSTR)RT_DIALOG);
    DWORD n = r ? SizeofResource(hInst, r) : 0;
    const BYTE *src = r ? (const BYTE *)LockResource(LoadResource(hInst, r)) : NULL;
    const WORD *p;
    BYTE *dst;
    WORD *q;
    DWORD head, from, to;
    HDC   dc = GetDC(NULL);
    BOOL  big = GetDeviceCaps(dc, LOGPIXELSY) > 96;

    ReleaseDC(NULL, dc);

    if(!src) return NULL;
    lstrcpyW(face, L"MS Sans Serif");
    if(big || lang[curLang].id == LANG_POLISH || lang[curLang].id == LANG_RUSSIAN) {
        NONCLIENTMETRICSW m;
        memset(&m, 0, sizeof(m));
        m.cbSize = 500;                 /* Windows 95 bis XP; ohne iPaddedBorderWidth */
        if(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, m.cbSize, &m, 0) && m.lfMessageFont.lfFaceName[0] &&
           m.lfMessageFont.lfFaceName[0] != '@') lstrcpynW(face, m.lfMessageFont.lfFaceName, LF_FACESIZE);
    }
    p = (const WORD *)(src + 18);       /* style, exstyle, Anzahl, x, y, cx, cy */
    p = skipName(skipName(p));          /* Menü, Klasse */
    while(*p) p++;                      /* Titel */
    p++;
    head = (DWORD)((const BYTE *)p - src);
    p++;                                /* Schriftgröße */
    while(*p) p++;
    p++;
    from = ((DWORD)((const BYTE *)p - src) + 3) & ~3;
    dst = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n + sizeof(face) + 8);
    if(!dst) return NULL;
    memcpy(dst, src, head);
    q = (WORD *)(dst + head);
    *q++ = (WORD)points;
    lstrcpyW((WCHAR *)q, face);
    to = (head + 2 + (lstrlenW(face) + 1) * 2 + 3) & ~3;
    memcpy(dst + to, src + from, n - from);
    return (DLGTEMPLATE *)dst;
}

static HMENU buildMenu(void)
{
    HMENU bar = CreateMenu(), m, sub;
    int   i, own = ownSec(FALSE);
    const char *now = own < 0 ? "" : sec[own].val[0];

    m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_ADD, TX(M_ADD));
    AppendMenuW(m, MF_STRING, IDM_SAVE, TX(M_SAVE));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, TX(M_EXIT));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m, TX(M_FILE));

    m = CreatePopupMenu();
    sub = CreatePopupMenu();
    for(i = 0; i < NSIZE; i++) {
        WCHAR t[16];
        wsprintfW(t, L"%s %%", wide(ownScale[i]));
        AppendMenuW(sub, MF_STRING | (lstrcmpA(now, ownScale[i]) ? 0 : MF_CHECKED) | (fromKernel ? 0 : MF_GRAYED),
                    IDM_SIZE0 + i, i ? t : TX(ASALL));
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, TX(M_SIZE));
    sub = CreatePopupMenu();
    for(i = 0; i < NLANG; i++)
        AppendMenuW(sub, MF_STRING | (i == curLang ? MF_CHECKED : 0), IDM_LANG0 + i, lang[i].name);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, TX(M_LANG));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m, TX(M_VIEW));

    m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_ABOUT, TX(M_ABOUT));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m, TX(M_HELP));
    return bar;
}
static const BYTE tabPage[4] = { 0, PG_TASKS, 1, 2 };      /* Karteikarte -> Seite */
static void showPage(int n)
{
    int i;
    if(n == 1) showMaint();
    if(n == 2) showInfo();
    if(n == PG_TASKS) { showTasks(TRUE); SetTimer(hPage[n], 1, 2000, NULL); }
    else KillTimer(hPage[PG_TASKS], 1);
    for(i = 0; i < 4; i++) ShowWindow(hPage[i], i == n ? SW_SHOW : SW_HIDE);
}
static void workArea(RECT *d)
{
    if(!SystemParametersInfoW(SPI_GETWORKAREA, 0, d, 0) || d->right <= d->left) {
        d->left = d->top = 0; d->right = GetSystemMetrics(SM_CXSCREEN); d->bottom = GetSystemMetrics(SM_CYSCREEN);
    }
}
static void center(HWND h, const RECT *r, const RECT *d)
{
    int cx = r->right - r->left, cy = r->bottom - r->top;
    int x = (d->left + d->right - cx) / 2, y = (d->top + d->bottom - cy) / 2;
    SetWindowPos(h, 0, x < d->left ? d->left : x, y < d->top ? d->top : y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}
static INT_PTR CALLBACK mainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    static BOOL loaded = FALSE;
    static int  page = 0;
    int i;

    switch(m) {
    case WM_INITDIALOG: {
        static const DLGPROC proc[4] = { progProc, maintProc, infoProc, taskProc };
        static const BYTE tabText[4] = { T_TAB_PROG, T_TAB_TASKS, T_TAB_MAINT, T_TAB_INFO };
        HWND  tab = GetDlgItem(h, IDC_TAB);
        HICON ico = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP));
        TCITEMW it;
        RECT  r, d;

        hMain = h;
        SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)ico);
        SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)ico);
        SetWindowTextW(h, TX(TITLE));
        SetDlgItemTextW(h, IDOK, TX(OK));
        SetDlgItemTextW(h, IDCANCEL, TX(CANCEL));
        SetDlgItemTextW(h, IDC_APPLY, TX(APPLY));

        if(!loaded) {
            if(!loadCfg()) { msg(MB_ICONERROR, TX(LOADFAIL)); EndDialog(h, 0); return FALSE; }
            dirty = FALSE;
        }
        /* Die Vorlage hat schon ein Menü, damit das Fenster von Anfang an hoch genug angelegt wird */
        {   HMENU old = GetMenu(h);
            SetMenu(h, buildMenu());
            if(old) DestroyMenu(old);
        }
        workArea(&d);
        GetWindowRect(h, &r);
        if((r.right - r.left > d.right - d.left || r.bottom - r.top > d.bottom - d.top) && points > 5) {
            loaded = TRUE;
            points--;
            EndDialog(h, RESTART);
            return FALSE;
        }
        center(h, &r, &d);

        memset(&it, 0, sizeof(it));
        it.mask = TCIF_TEXT;
        for(i = 0; i < 4; i++) {
            it.pszText = (WCHAR *)text[tabText[i]][curLang];
            SendMessageW(tab, TCM_INSERTITEMW, i, (LPARAM)&it);
        }
        GetClientRect(tab, &r);
        SendMessageW(tab, TCM_ADJUSTRECT, FALSE, (LPARAM)&r);
        MapWindowPoints(tab, h, (POINT *)&r, 2);
        for(i = 0; i < 4; i++) {
            DLGTEMPLATE *t = dialogTemplate(IDD_PROG + i);
            hPage[i] = t ? CreateDialogIndirectParamW(hInst, t, h, proc[i], 0) : NULL;
            if(t) HeapFree(GetProcessHeap(), 0, t);
            if(!hPage[i]) { EndDialog(h, 0); return FALSE; }
            SetWindowPos(hPage[i], HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
        }
        {   BOOL was = dirty;           /* neu aufgebaut: Eingaben bleiben */
            fillList(cur);
            setDirty(was);
        }
        if(!loaded && !fromKernel) msg(MB_ICONWARNING, TX(I_OLD));
        loaded = TRUE;
        SendMessageW(tab, TCM_SETCURSEL, page, 0);
        showPage(tabPage[page]);
        PostMessageW(h, WM_FIT, 0, 0);
        return TRUE; }
    case WM_FIT: {      /* sind die Knöpfe unten ganz zu sehen? Sonst ist die Menüzeile höher als gedacht */
        RECT c, b, t, r, d;
        int  miss;
        GetClientRect(h, &c);
        GetWindowRect(GetDlgItem(h, IDOK), &b);     MapWindowPoints(NULL, h, (POINT *)&b, 2);
        GetWindowRect(GetDlgItem(h, IDC_TAB), &t);  MapWindowPoints(NULL, h, (POINT *)&t, 2);
        miss = b.bottom + t.top - c.bottom;
        if(miss > 1 && miss < 200) {
            GetWindowRect(h, &r);
            r.bottom += miss;
            workArea(&d);
            center(h, &r, &d);
        }
        return TRUE; }
    case WM_NOTIFY:
        if(((NMHDR *)l)->idFrom == IDC_TAB && ((NMHDR *)l)->code == TCN_SELCHANGE) {
            page = (int)SendDlgItemMessageW(h, IDC_TAB, TCM_GETCURSEL, 0, 0);
            if(page < 0 || page > 3) page = 0;
            showPage(tabPage[page]);
        }
        return FALSE;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if(id >= IDM_SIZE0 && id < IDM_SIZE0 + NSIZE) {
            if(changeSize(id - IDM_SIZE0)) EndDialog(h, 0);
            return TRUE;
        }
        if(id >= IDM_LANG0 && id < IDM_LANG0 + NLANG) {
            if(!takeOther()) return TRUE;
            curLang = id - IDM_LANG0;
            saveUi();
            EndDialog(h, RESTART);
            return TRUE;
        }
        switch(id) {
        case IDOK:      if(apply()) EndDialog(h, 1); return TRUE;
        case IDM_SAVE:
        case IDC_APPLY: apply(); return TRUE;
        case IDM_ADD:
            page = 0;
            SendDlgItemMessageW(h, IDC_TAB, TCM_SETCURSEL, 0, 0);
            showPage(0);
            addProgram();
            return TRUE;
        case IDM_ABOUT: msg(MB_ICONINFORMATION, TX(ABOUT)); return TRUE;
        case IDM_EXIT:
        case IDCANCEL:
            if(dirty && msg(MB_YESNO | MB_ICONQUESTION, TX(DISCARD)) != IDYES) return TRUE;
            EndDialog(h, 0);
            return TRUE;
        } }
    }
    return FALSE;
}

void WINAPI Start(void)
{
    INT_PTR rc = 0;

#ifdef TESTRUN
    info = testInfo;                    /* Vorschau ohne Odin */
#else
    info = (INFOFN)(void *)GetProcAddress(GetModuleHandleA("KERNEL32.DLL"), "OdinConfigInfo636");
#endif
    hInst = GetModuleHandleW(NULL);
    InitCommonControls();
    loadUi();
    GetWindowsDirectoryA(winDir, sizeof(winDir));
    fromKernel = info && info(0, cfgPath, sizeof(cfgPath)) && info(1, dllDir, sizeof(dllDir)) && info(2, regPath, sizeof(regPath));
    if(!fromKernel) {
        wsprintfA(cfgPath, "%s\\ODINCFG.INI", winDir);
        GetSystemDirectoryA(dllDir, sizeof(dllDir));
        wsprintfA(regPath, "%c:\\OS2\\SYSTEM\\ODINREG.DAT", winDir[0]);
    }
    wsprintfA(tempDir, "%c:\\VAR\\TEMP", cfgPath[0]);
    sec = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAXSEC * sizeof(SECTION));
    if(sec) do {
        DLGTEMPLATE *t = dialogTemplate(IDD_MAIN);
        rc = t ? DialogBoxIndirectParamW(hInst, t, NULL, mainProc, 0) : 0;
        if(t) HeapFree(GetProcessHeap(), 0, t);
        hMain = NULL;
    } while(rc == RESTART);
    ExitProcess(0);
}
