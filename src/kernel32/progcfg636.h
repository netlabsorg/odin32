/* Patch 636: parsing of ODINCFG.INI and of the command line of pe.exe. Plain C without any OS calls, so it
 * can be tried out anywhere. */
#ifndef PROGCFG636_H
#define PROGCFG636_H

static int low636(int c)  { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int blank636(int c) { return c == ' ' || c == '\t' || c == '\r'; }

/* "D:\Office\Soffice.EXE" -> "soffice": file name without path and extension, lower case */
static void baseName636(const char *path, int len, char *out, int max)
{
    int i, s = 0, e = len, n = 0;
    for(i = 0; i < len; i++) if(path[i] == '\\' || path[i] == '/' || path[i] == ':') s = i + 1;
    for(i = len - 1; i > s; i--) if(path[i] == '.') { e = i; break; }
    for(i = s; i < e && n < max - 1; i++) out[n++] = (char)low636((unsigned char)path[i]);
    out[n] = 0;
}

/* Command line as in the PIB: "<os2 exe>\0<arguments>\0". For pe.exe/pec.exe the program is the first
 * argument (after /OPT:[...]), same rules as in peldr\pe.c. Other OS/2 programs are the program. */
static void programName636(const char *cmd, char *out, int max)
{
    const char *p, *s;
    char  self[16];
    int   n = 0, q;

    out[0] = 0;
    if(!cmd) return;
    while(cmd[n]) n++;
    baseName636(cmd, n, self, sizeof(self));
    if(!((self[0] == 'p' && self[1] == 'e') && (!self[2] || (self[2] == 'c' && !self[3])))) {
        baseName636(cmd, n, out, max);
        return;
    }
    p = cmd + n + 1;
    while(*p == ' ') p++;
    if(p[0] == '/' && p[1] == 'O' && p[2] == 'P' && p[3] == 'T' && p[4] == ':' && p[5] == '[') {
        while(*p && *p != ']') p++;
        if(*p) p++;
        while(*p == ' ') p++;
    }
    q = (*p == '"');
    if(q) p++;
    for(s = p; *p && *p != (q ? '"' : ' '); p++) ;
    baseName636(s, (int)(p - s), out, max);
}

typedef void (*SETTING636)(void *user, const char *name, int nameLen, const char *value, int valueLen);

/* Calls the function for every setting ODIN_xxx=value of section [section] ("*" = all programs). */
static void readSection636(const char *txt, int len, const char *section, SETTING636 fn, void *user)
{
    int i = 0, in = 0;
    while(i < len) {
        int s = i, e, k;
        while(i < len && txt[i] != '\n') i++;
        e = i++;
        while(s < e && blank636(txt[s])) s++;
        while(e > s && blank636(txt[e - 1])) e--;
        if(s == e || txt[s] == ';' || txt[s] == '#') continue;
        if(txt[s] == '[') {
            for(k = 0, s++; s < e && txt[s] != ']' && section[k] &&
                            low636((unsigned char)txt[s]) == low636((unsigned char)section[k]); s++) k++;
            in = (!section[k] && s < e && txt[s] == ']');
            continue;
        }
        if(!in || e - s < 6 || txt[s] != 'O' || txt[s+1] != 'D' || txt[s+2] != 'I' || txt[s+3] != 'N' ||
           txt[s+4] != '_') continue;
        for(k = s; k < e && txt[k] != '='; k++) ;
        if(k == e) continue;
        {   int ne = k, vs = k + 1;
            while(ne > s && blank636(txt[ne - 1])) ne--;
            while(vs < e && blank636(txt[vs])) vs++;
            if(vs < e) fn(user, txt + s, ne - s, txt + vs, e - vs);
        }
    }
}
#endif
