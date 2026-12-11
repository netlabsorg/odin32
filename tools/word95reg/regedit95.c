/* REGEDIT / REGEDIT4 importer V23 for Word 95 / Odin32.
 * Invoked as REGEDIT.EXE /s path.reg via Word 95 WinExec.
 * Does not implement deletion or REGEDIT5 Unicode files.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <windows.h>
#include <winreg.h>
#include <odinlx.h>

#define MAXLINE 16384
static int errors=0, keys=0, values=0, skipped=0;
static char reg_path[1024];

static int ci_ncmp(const char *a,const char *b,unsigned n)
{
    unsigned i;
    for(i=0;i<n;++i) {
        int x=tolower((unsigned char)a[i]),y=tolower((unsigned char)b[i]);
        if(x!=y) return x-y;
        if(!a[i]) return 0;
    }
    return 0;
}

static char *trim(char *s)
{
    char *e;
    while (*s==' ' || *s=='\t' || *s=='\r' || *s=='\n') ++s;
    e=s+strlen(s);
    while (e>s && (e[-1]==' ' || e[-1]=='\t' || e[-1]=='\r' || e[-1]=='\n')) --e;
    *e=0;
    return s;
}

static int unescape(const char *in, char *out, unsigned cap, const char **after)
{
    unsigned i=0;
    if (*in!='"') return 0;
    ++in;
    while (*in && *in!='"') {
        char c=*in++;
        if (c=='\\' && *in) {
            char next=*in++;
            if(next=='\\' || next=='"') c=next;
            else { if (i+2>=cap) return 0; out[i++]='\\'; c=next; }
        }
        if (i+1>=cap) return 0;
        out[i++]=c;
    }
    if (*in!='"') return 0;
    out[i]=0;
    if (after) *after=in+1;
    return 1;
}

static HKEY hive_for(const char *name, const char **path)
{
    struct {const char *name; HKEY hive;} h[] = {
      {"HKEY_CLASSES_ROOT",HKEY_CLASSES_ROOT},
      {"HKEY_CURRENT_USER",HKEY_CURRENT_USER},
      {"HKEY_LOCAL_MACHINE",HKEY_LOCAL_MACHINE},
      {"HKEY_USERS",HKEY_USERS},
      {"HKEY_CURRENT_CONFIG",HKEY_CURRENT_CONFIG}
    };
    unsigned i;
    for (i=0;i<sizeof(h)/sizeof(h[0]);++i) {
        unsigned n=strlen(h[i].name);
        if (ci_ncmp(name,h[i].name,n)==0 && (name[n]=='\\' || name[n]==0)) {
            *path=name[n]=='\\' ? name+n+1 : name+n;
            return h[i].hive;
        }
    }
    return NULL;
}

static int hex_digit(int c)
{
    if (c>='0'&&c<='9') return c-'0';
    if (c>='a'&&c<='f') return c-'a'+10;
    if (c>='A'&&c<='F') return c-'A'+10;
    return -1;
}

static int parse_hex(const char *src, BYTE *dest, unsigned cap)
{
    unsigned n=0;
    while (*src) {
        int hi,lo;
        while (*src==' ' || *src=='\t' || *src==',' || *src=='\\') ++src;
        if (!*src) break;
        hi=hex_digit((unsigned char)*src++);
        if (hi<0 || !*src) return -1;
        lo=hex_digit((unsigned char)*src++);
        if (lo<0 || n>=cap) return -1;
        dest[n++]=(BYTE)((hi<<4)|lo);
        while (*src==' ' || *src=='\t') ++src;
        if (*src && *src!=',') return -1;
    }
    return (int)n;
}

static int apply_value(HKEY key, const char *line)
{
    char name[1024], val[MAXLINE];
    const char *p=line;
    DWORD type=REG_SZ, dword=0, length=0;
    BYTE bytes[MAXLINE];
    const BYTE *data;
    LONG rc;
    unsigned long v;
    char *end;
    if (!key) return 0;
    if (*p=='@') {name[0]=0; ++p;}
    else if (*p=='"') {if (!unescape(p,name,sizeof(name),&p)) return -1;}
    else return 0;
    while (*p==' ' || *p=='\t') ++p;
    if (*p!='=') return -1;
    p=trim((char *)(p+1));
    if (*p=='-') {printf("SKIP delete value <%s> (destructive operation)\n",name);++skipped;return 0;}
    if (*p=='"') {
        if (!unescape(p,val,sizeof(val),NULL)) return -1;
        data=(const BYTE *)val;
        length=(DWORD)strlen(val)+1;
    } else if (ci_ncmp(p,"dword:",6)==0) {
        type=REG_DWORD; v=strtoul(p+6,&end,16);
        if (end==p+6 || *trim(end)!=0) return -1;
        dword=(DWORD)v; data=(const BYTE *)&dword; length=sizeof(dword);
    } else if (ci_ncmp(p,"hex:",4)==0 || ci_ncmp(p,"hex(",4)==0) {
        const char *hex;
        int size;
        type=REG_BINARY;
        if (p[3]=='(') {
            const char *endtype=strchr(p+4,')');
            if (!endtype || endtype[1]!=':') return -1;
            type=(DWORD)strtoul(p+4,&end,16);
            if (end!=endtype) return -1;
            hex=endtype+2;
        } else hex=p+4;
        size=parse_hex(hex,bytes,sizeof(bytes));
        if(size<0) return -1;
        data=bytes;length=(DWORD)size;
    } else {printf("SKIP unsupported encoding <%s>\n",name);++skipped;return 0;}
    rc=RegSetValueExA(key,name,0,type,data,length);
    if(rc!=ERROR_SUCCESS) {
        printf("ERROR set value <%s>, rc=%lu\n",name,(unsigned long)rc);++errors;return -1;
    }
    printf("SET %s type=%lu size=%lu\n",name[0]?name:"(Default)",(unsigned long)type,(unsigned long)length);
    ++values;
    return 1;
}

/* Windows 3.x / early Word 95 REGEDIT format: flat default-value records.
 * Preflight the entire file before making any changes; unknown syntax aborts.
 */
/* Classification: 0 ignored heading/comment, 1 default value, 2 key-only.
 * Bare HKEY_... paths are legitimate registry key declarations in REGEDIT
 * exports. Do not invent a default value for them.
 */
static int legacy_line(char *line, char *full, unsigned cap, char *value,
                       unsigned vcap, char *previous, int *kind)
{
    char *eq, *name, *v;
    const char *sub;
    size_t len;
    *kind=0;
    line=trim(line);
    if (!*line || *line=='*' || *line==';' || *line=='#') return 0;
    if (ci_ncmp(line,"REGEDIT",7)==0 && line[7]==0) return 0;
    /* Word 95's old-style export contains non-REGEDIT prose headings
     * between the entries, including OEM German letters. A heading never
     * starts with a hive name or a relative backslash. We ignore only
     * non-key, non-assignment prose; actual unknown key syntax stays fatal.
     */
    eq=strchr(line,'=');
    if (!eq) {
        if (hive_for(line,&sub) && *sub) {
            if(strlen(line)+1>=cap) return -1;
            strcpy(full,line);
            strcpy(previous,line);
            *kind=2;
            return 0;
        }
        if(*line=='\\' || ci_ncmp(line,"HKEY_",5)==0) return -1;
        /* A prose heading must have no backslash, bracket or equals sign.
         * Refuse malformed registry-like strings rather than ignoring them.
         */
        if(strchr(line,'\\') || strchr(line,'[') || strchr(line,']')) return -1;
        return 0;
    }
    *eq=0;
    name=trim(line);
    v=trim(eq+1);
    if (!*name) return -1;
    if (*name=='\\') {
        if (!previous[0]) return -1;
        if(strlen(previous)+strlen(name)+1>=cap) return -1;
        strcpy(full,previous);strcat(full,name);
    } else {
        if (!hive_for(name,&sub) || !*sub) return -1;
        if(strlen(name)+1>=cap) return -1;
        strcpy(full,name);
        strcpy(previous,name);
    }
    len=strlen(v);
    if (len>=vcap) return -1;
    strcpy(value,v);
    *kind=1;
    return 0;
}

static int import_legacy(const char *path)
{
    FILE *f;
    char raw[MAXLINE], full[MAXLINE], val[MAXLINE], previous[MAXLINE];
    const char *sub;
    HKEY root,key;
    LONG rc;
    int pass, entries=0, barekeys=0;
    unsigned lineno;
    for(pass=0;pass<2;pass++) {
        f=fopen(path,"rb");
        if(!f) {printf("ERROR cannot open %s\n",path);return 2;}
        previous[0]=0;lineno=0;
        while(fgets(raw,sizeof(raw),f)) {
            int kind=0;
            ++lineno;
            if(!strchr(raw,'\n') && !feof(f)) {
                printf("ERROR legacy line too long %u\n",lineno);
                fclose(f);return 2;
            }
            {
                char original[MAXLINE];
                strcpy(original,raw); /* legacy_line splits at '=' */
                if(legacy_line(raw,full,sizeof(full),val,sizeof(val),previous,&kind)) {
                    unsigned i,shown=0;
                    printf("REGEDIT95 V23: unsupported legacy syntax at line %u\n",lineno);
                    printf("REGFILE_LINE_TEXT: ");
                    for(i=0;original[i] && i<512;i++) {
                        unsigned char ch=(unsigned char)original[i];
                        if(ch=='\r') printf("<CR>");
                        else if(ch=='\n') printf("<LF>");
                        else if(ch=='\t') printf("<TAB>");
                        else if(ch>=32 && ch<127) putchar(ch);
                        else printf("<%02X>",(unsigned)ch);
                        ++shown;
                    }
                    printf("\nREGFILE_LINE_HEX:");
                    for(i=0;original[i] && i<192;i++)
                        printf(" %02X",(unsigned)(unsigned char)original[i]);
                    printf("\n");
                    for(i=0;i<3 && fgets(raw,sizeof(raw),f);i++) {
                        unsigned j;
                        printf("REGFILE_NEXT_LINE_%u: ",lineno+i+1);
                        for(j=0;raw[j] && j<280;j++) {
                            unsigned char ch=(unsigned char)raw[j];
                            if(ch=='\r') printf("<CR>");
                            else if(ch=='\n') printf("<LF>");
                            else if(ch>=32 && ch<127) putchar(ch);
                            else printf("<%02X>",(unsigned)ch);
                        }
                        printf("\n");
                    }
                    printf("REGEDIT95 V23: diagnostic preflight failed; no registry writes\n");
                    fclose(f);return 2;
                }
            }
            if(!kind) continue;
            root=hive_for(full,&sub);
            if(!root || !*sub) {
                printf("ERROR invalid legacy key at line %u\n",lineno);
                fclose(f);return 2;
            }
            if(pass==0) {
                ++entries;
                if(kind==2) ++barekeys;
            } else {
                key=NULL;
                rc=RegCreateKeyExA(root,sub,0,NULL,REG_OPTION_NON_VOLATILE,
                                   KEY_READ|KEY_WRITE,NULL,&key,NULL);
                if(rc!=ERROR_SUCCESS) {
                    printf("ERROR create legacy key line %u rc=%lu\n",lineno,(unsigned long)rc);
                    ++errors;fclose(f);return 2;
                }
                if(kind==1) {
                    rc=RegSetValueExA(key,"",0,REG_SZ,(const BYTE*)val,(DWORD)strlen(val)+1);
                    RegCloseKey(key);
                    if(rc!=ERROR_SUCCESS) {
                        printf("ERROR set legacy key line %u rc=%lu\n",lineno,(unsigned long)rc);
                        ++errors;fclose(f);return 2;
                    }
                    ++values;
                    printf("LEGACY SET %s (size=%lu)\n",full,(unsigned long)strlen(val));
                } else {
                    RegCloseKey(key);
                    printf("LEGACY KEY %s (no default value)\n",full);
                }
                ++keys;
            }
        }
        fclose(f);
        if(pass==0) {
            printf("REGEDIT95 V23 PREFLIGHT entries=%d bare_keys=%d\n",entries,barekeys);
            if(entries==0) {printf("ERROR no legacy entries found\n");return 2;}
        }
    }
    printf("REGEDIT95 RESULT keys=%d values=%d skipped=%d errors=%d\n",keys,values,skipped,errors);
    return errors?2:0;
}

static int import_file(const char *path)
{
    FILE *f;
    char raw[MAXLINE], merged[MAXLINE], *line;
    HKEY key=NULL, root;
    const char *sub;
    LONG rc;
    unsigned lineno=0;
    f=fopen(path,"rb");
    if(!f) {printf("ERROR cannot open REG file %s\n",path);return 2;}
    /* Guard against accidentally parsing our own executable or any other input. */
    {
        size_t len=strlen(path);
        char magic[64];
        if(len<4 || ci_ncmp(path+len-4,".reg",4)!=0) {
            printf("ERROR: expected a .REG file, refusing <%s>\n",path);
            fclose(f);return 2;
        }
        /* V20: also recognize legacy REGEDIT (Windows 3.x flat syntax). */
        if(!fgets(magic,sizeof(magic),f)) {
            printf("ERROR empty registry file\n");
            fclose(f);return 2;
        }
        if(strcmp(trim(magic),"REGEDIT")==0) {
            fclose(f);
            printf("REGEDIT95 V20: classic REGEDIT format detected\n");
            return import_legacy(path);
        }
        if(ci_ncmp(magic,"REGEDIT4",8)!=0 &&
           ci_ncmp(magic,"Windows Registry Editor",23)!=0) {
            unsigned char peek[128];
            size_t nr,j;
            long size;
            fseek(f,0,SEEK_END);
            size=ftell(f);
            rewind(f);
            nr=fread(peek,1,sizeof(peek),f);
            printf("ERROR: unrecognized registry file header in <%s>\n",path);
            printf("REGFILE_FORMAT_DIAG_V19 size=%ld first_bytes=%lu\n",size,(unsigned long)nr);
            printf("REGFILE_HEX:");
            for(j=0;j<nr;j++) printf(" %02X",(unsigned)peek[j]);
            printf("\nREGFILE_ASCII:");
            for(j=0;j<nr;j++) {
                unsigned char ch=peek[j];
                putchar((ch>=32 && ch<=126)?ch:'.');
            }
            printf("\n");
            if(nr>=2 && peek[0]==0xFF && peek[1]==0xFE)
                printf("REGFILE_FORMAT: UTF-16LE BOM; importer only supports REGEDIT4 ANSI.\n");
            else if(nr>=2 && peek[0]==0xFE && peek[1]==0xFF)
                printf("REGFILE_FORMAT: UTF-16BE BOM; importer only supports REGEDIT4 ANSI.\n");
            else if(nr>=3 && peek[0]==0xEF && peek[1]==0xBB && peek[2]==0xBF)
                printf("REGFILE_FORMAT: UTF-8 BOM detected.\n");
            else
                printf("REGFILE_FORMAT: unknown header; import refused.\n");
            fclose(f);return 2;
        }
        rewind(f);
    }
    printf("REGEDIT95: importing %s\n",path);
    while (fgets(raw,sizeof(raw),f)) {
        unsigned n;
        ++lineno;
        strcpy(merged,raw);
        /* REGEDIT4 can wrap long hex strings with a backslash. */
        while ((n=(unsigned)strlen(merged))>0) {
            char *q=merged+n;
            while(q>merged && (q[-1]=='\r'||q[-1]=='\n'||q[-1]==' '||q[-1]=='\t')) --q;
            if(q<=merged || q[-1]!='\\') break;
            q[-1]=0;
            n=(unsigned)strlen(merged);
            if(n+1024>=sizeof(merged) || !fgets(merged+n,sizeof(merged)-n,f)) break;
            ++lineno;
        }
        line=trim(merged);
        if(!*line || *line==';' || *line=='#' || ci_ncmp(line,"REGEDIT4",8)==0) continue;
        if (ci_ncmp(line,"Windows Registry Editor",23)==0) {
            printf("ERROR REGEDIT5 Unicode format not supported\n");++errors;break;
        }
        if(*line=='[') {
            char *e=strrchr(line,']');
            if(key) {RegFlushKey(key);RegCloseKey(key);key=NULL;}
            if(!e || line[1]=='-') {printf("SKIP key deletion or malformed key, line %u\n",lineno);++skipped;continue;}
            *e=0;
            root=hive_for(line+1,&sub);
            if(!root) {printf("SKIP unknown hive on line %u\n",lineno);++skipped;continue;}
            rc=RegCreateKeyExA(root,sub,0,NULL,REG_OPTION_NON_VOLATILE,KEY_READ|KEY_WRITE,NULL,&key,NULL);
            if(rc!=ERROR_SUCCESS) {printf("ERROR creating key %s rc=%lu\n",sub,(unsigned long)rc);++errors;key=NULL;}
            else {printf("KEY %s\n",sub);++keys;}
        } else if (key) {
            if(apply_value(key,line)<0) {printf("ERROR syntax line %u\n",lineno);++errors;}
        } else ++skipped;
    }
    if(key) {RegFlushKey(key);RegCloseKey(key);}
    fclose(f);
    printf("REGEDIT95 RESULT keys=%d values=%d skipped=%d errors=%d\n",keys,values,skipped,errors);
    return errors?2:0;
}

/* Odin RegisterLxExe callback receives a command line whose first token may
 * be the EXE itself. Capture the OS/2 CRT argv[] in main instead.
 * No registry writes are performed if argv contains no explicit .REG file.
 */
static int WIN32API regedit_main(HINSTANCE instance,HINSTANCE prev,LPSTR args,int show)
{
    (void)instance;(void)prev;(void)args;(void)show;
    if (!reg_path[0]) {
        printf("ERROR missing .REG argument\n");
        return 2;
    }
    return import_file(reg_path);
}

int main(int argc,char **argv)
{
    int i;
    const char *p=NULL;
    reg_path[0]=0;
    for (i=1;i<argc;++i) {
        if ((strcmp(argv[i],"/s")==0 || strcmp(argv[i],"/S")==0 ||
             strcmp(argv[i],"-s")==0 || strcmp(argv[i],"-S")==0)) continue;
        if (p!=NULL) {printf("ERROR multiple file arguments\n");return 2;}
        p=argv[i];
    }
    if (!p || strlen(p)>=sizeof(reg_path)) {
        printf("ERROR: usage REGEDIT.EXE /s filename.reg\n");
        return 2;
    }
    strcpy(reg_path,p);
#ifdef ODIN_FORCE_WIN32_TIB
    ForceWin32TIB();
#endif
    RegisterLxExe(regedit_main,NULL);
    return 0;
}
