/* $Id: winproc.cpp,v 1.9 2004-05-11 09:08:20 sandervl Exp $ */
/*
 * Window procedure callbacks
 *
 * Copyright 1999 Sander van Leeuwen (OS/2 Port)
 *
 * Based on Wine Windows code (windows\winproc.c) 991114
 *
 *
 * Copyright 1995 Martin von Loewis
 * Copyright 1996 Alexandre Julliard
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

#include <os2win.h>
#include <string.h>
#include "callwrap.h"
#include <win/winproc.h>
#include <win/debugtools.h>
#include <heapcode.h>
#include "win32wbase.h"

#define DBG_LOCALLOG	DBG_winproc
#include "dbglocal.h"

/* WORD95 V65: bracket selected window-procedure callbacks.
 * Log the call BEFORE entering Office code and its actual return afterward.
 * Only MSO95 teardown messages are bypassed for this experiment. */
#include <stdio.h>

/* Word 95 test logs: only in WINWORD.EXE (other programs, e.g. MFC games with a
   ToolbarWindow32, wrote WORD95_TEST.LOG and paid a class name lookup per message) */
static int w95IsWord(void)
{
    static int v = -1;
    if(v < 0) {
        char p[260];
        const char *n;
        v = 0;
        if(GetModuleFileNameA(NULL, p, sizeof(p))) {
            n = strrchr(p, '\\');
            if(!n) n = strrchr(p, '/');
            v = lstrcmpiA(n ? n + 1 : p, "WINWORD.EXE") == 0 &&
                GetModuleHandleA("MSO95.DLL") != 0; /* 324: Word 95 only, not Word 2000 */
        }
    }
    return v;
}
static FILE *w95open(const char *name)
{
    return w95IsWord() ? fopen(name, "a") : NULL;
}
static int w95_v65_interesting(UINT msg)
{
    return msg == WM_NCCREATE || msg == WM_CREATE || msg == WM_COMMAND || msg == WM_CLOSE ||
           msg == WM_DESTROY || msg == WM_NCDESTROY || msg == WM_INITDIALOG ||
           msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_CONTEXTMENU ||
           msg == WM_NOTIFY || msg == WM_INITMENUPOPUP || msg == WM_SYSCOMMAND ||
           msg == WM_SIZE || msg == WM_STYLECHANGING || msg == WM_STYLECHANGED;
}
/* V65: do not log thousands of WS_VISIBLE-only changes.  Preserve
 * the exact old/new styles when WS_MAXIMIZE changes. */
static int w95_v65_style_transition(UINT msg, LPARAM lp)
{
    const STYLESTRUCT *ss;
    if (msg != WM_STYLECHANGING && msg != WM_STYLECHANGED) return 1;
    if (!lp) return 0;
    ss = (const STYLESTRUCT *)lp;
    return ((ss->styleOld ^ ss->styleNew) & WS_MAXIMIZE) != 0;
}
static int w95_v65_watched(HWND hwnd)
{
    char klass[100];
    if (!IsWindow(hwnd)) return 0;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    return !lstrcmpiA(klass, "OpusApp") ||
           !lstrcmpiA(klass, "ToolbarWindow32") ||
           !strncmp(klass, "bosa_sdm_", 9);
}
static void w95_v65_msg(const char *phase, const char *api, WNDPROC func,
                       HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                       LRESULT result, int winvalid, int kind)
{
    FILE *f;
    if (!w95IsWord()) return;
    if (!w95_v65_interesting(msg) || !w95_v65_style_transition(msg, lp) || !w95_v65_watched(hwnd)) return;
    f=w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f=w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    fprintf(f,"V66 %s %s proc=%08lX hwnd=%08lX msg=%04X wp=%08lX lp=%08lX result=%08lX win=%d kind=%d\n",
            phase, api, (unsigned long)func, (unsigned long)hwnd,
            (unsigned)msg, (unsigned long)wp, (unsigned long)lp,
            (unsigned long)result, winvalid, kind);
    if ((msg == WM_STYLECHANGING || msg == WM_STYLECHANGED) && lp) {
        const STYLESTRUCT *ss = (const STYLESTRUCT *)lp;
        fprintf(f, "V66 STYLE MAX TRANSITION hwnd=%08lX old=%08lX new=%08lX changed=%08lX\n",
                (unsigned long)hwnd, (unsigned long)ss->styleOld,
                (unsigned long)ss->styleNew,
                (unsigned long)(ss->styleOld ^ ss->styleNew));
    }
    fclose(f);
}


/* V65: Record the office command route, including windows whose class is not
 * ToolbarWindow32. Only Word and actionable messages, capped to avoid log flood. */
static void w95_v65_action(const char *phase, WNDPROC proc, HWND hwnd,
                           UINT msg, WPARAM wp, LPARAM lp)
{
    static unsigned long total = 0;
    char exe[260], klass[100];
    const char *name;
    HMODULE office;
    unsigned long base, callback;
    FILE *f;
    int isOffice;
    if (total >= 2500 || !w95IsWord()) return;
    if (msg != WM_COMMAND && msg != WM_CONTEXTMENU && msg != WM_RBUTTONDOWN &&
        msg != WM_RBUTTONUP && msg != WM_NOTIFY && msg != WM_INITMENUPOPUP &&
        msg != WM_DESTROY && msg != WM_NCDESTROY && msg != WM_SYSCOMMAND)
        return;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return;
    name = strrchr(exe, '\\');
    if (!name) name = strrchr(exe, '/');
    if (lstrcmpiA(name ? name + 1 : exe, "WINWORD.EXE")) return;
    office = GetModuleHandleA("MSO95.DLL");
    base = (unsigned long)office;
    callback = (unsigned long)proc;
    isOffice = office && callback >= base && callback < base + 0x200000UL;
    if (!IsWindow(hwnd)) return;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    /* Record all Office callbacks; on other windows focus on user actions. */
    if (!isOffice && msg != WM_CONTEXTMENU && msg != WM_RBUTTONUP &&
        msg != WM_COMMAND && msg != WM_INITMENUPOPUP &&
        !(msg == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_RESTORE)) return;
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    ++total;
    fprintf(f, "V66 ACTION %s #%lu proc=%08lX mso=%d offset=%08lX hwnd=%08lX class=%s msg=%04X wp=%08lX lp=%08lX\n",
            phase,total,callback,isOffice,isOffice ? callback-base : 0UL,
            (unsigned long)hwnd,klass,(unsigned)msg,(unsigned long)wp,(unsigned long)lp);
    fclose(f);
}

/* V65: focused toolbar route, without changing callback semantics.
 * Capture the exact last ENTER if Office fails before a matching LEAVE.
 * No pointer dereferencing of Office-owned structures. */
static void w95_v65_toolbar_trace(const char *phase, const char *api,
                                   WNDPROC proc, HWND hwnd, UINT msg,
                                   WPARAM wp, LPARAM lp, LRESULT ret)
{
    static unsigned long seq = 0;
    static int active = -1;
    char exe[260], klass[128];
    const char *name;
    unsigned long ptr, base;
    HMODULE mso;
    FILE *f;
    int toolbar, action, office, officeDialog;
    if (active == -1) {
        active = 0;
        if (GetModuleFileNameA(NULL, exe, sizeof(exe))) {
            name = strrchr(exe, '\\');
            if (!name) name = strrchr(exe, '/');
            if (!lstrcmpiA(name ? name + 1 : exe, "WINWORD.EXE") &&
                GetModuleHandleA("MSO95.DLL")) active = 1; /* 324 */
        }
    }
    if (active != 1 || seq >= 12000) return;
    if (!IsWindow(hwnd)) {
        /* On teardown, the handle may become invalid on LEAVE. */
        if (msg != WM_DESTROY && msg != WM_NCDESTROY) return;
        klass[0] = 0;
    } else {
        klass[0] = 0;
        GetClassNameA(hwnd, klass, sizeof(klass));
    }
    toolbar = !strncmp(klass, "T3", 2) || !strncmp(klass, "Mso", 3) ||
              !strncmp(klass, "mso", 3) || !strncmp(klass, "Tbd", 3);
    officeDialog = !strncmp(klass, "bosa_sdm_", 9) ||
                   !strncmp(klass, "sa_sdm_", 7) ||
                   !strncmp(klass, "_sdm_", 5);
    mso = GetModuleHandleA("MSO95.DLL");
    base = (unsigned long)mso;
    ptr = (unsigned long)proc;
    office = mso && ptr >= base && ptr < base + 0x200000UL;
    action = msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ||
             msg == WM_CONTEXTMENU || msg == WM_COMMAND || msg == WM_NOTIFY ||
             msg == WM_INITMENU || msg == WM_INITMENUPOPUP ||
             msg == WM_ENTERMENULOOP || msg == WM_EXITMENULOOP ||
             msg == WM_DESTROY || msg == WM_NCDESTROY ||
             msg == WM_CREATE || msg == WM_NCCREATE ||
             msg == WM_CLOSE || msg == WM_ACTIVATE ||
             msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
             msg == WM_ENABLE || msg == WM_DRAWITEM || msg == WM_MEASUREITEM ||
             msg == WM_INITDIALOG || msg == WM_SHOWWINDOW ||
             msg == WM_WINDOWPOSCHANGING || msg == WM_WINDOWPOSCHANGED;
    /* V65: trace every callback on the Office setup dialog, not just
     * menu-related messages. Bounded by the sequence cap above. */
    if (officeDialog) action = 1;
    /* V65: Office's customization dialog creates its own editing controls.
     * Trace callbacks in these controls, including non-menu messages,
     * to find the last unrecovered callback before the process terminates. */
    {
        HWND parent = GetParent(hwnd);
        char parentClass[128];
        int childOfOffice = 0;
        parentClass[0] = 0;
        if (parent && IsWindow(parent)) {
            GetClassNameA(parent, parentClass, sizeof(parentClass));
            childOfOffice = !strncmp(parentClass, "bosa_sdm_", 9) ||
                            !strncmp(parentClass, "_sdm_", 5);
        }
        if (childOfOffice && (!lstrcmpiA(klass, "OpusFedt") ||
                              !lstrcmpiA(klass, "SCROLLBAR"))) {
            action = 1;
            officeDialog = 1; /* include every message for this child */
        }
    }
    if (!action || !(toolbar || office || officeDialog ||
                     !lstrcmpiA(klass,"OpusApp"))) return;
    /* Keep geometry noise off the main/toolbar window: only Office dialog setup. */
    if ((msg == WM_WINDOWPOSCHANGING || msg == WM_WINDOWPOSCHANGED ||
         msg == WM_SHOWWINDOW) && !officeDialog) return;
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    ++seq;
    fprintf(f, "V66 TOOL %s-%s #%lu class=%s hwnd=%08lX proc=%08lX mso=%d off=%08lX msg=%04X wp=%08lX lp=%08lX ret=%08lX\n",
            phase,api,seq,klass,(unsigned long)hwnd,ptr,office,
            office ? ptr-base : 0UL,(unsigned)msg,
            (unsigned long)wp,(unsigned long)lp,(unsigned long)ret);
    fclose(f);
}

/* V69: Diagnose der ersten Buchstabentasten vor/nach Numpad-Eingabe.
   Keine Tastenumsetzung, maximal 100 Ereignisse im Word-Prozess. */
static void w95_v69_keytrace(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static unsigned count = 0;
    char exe[260], klass[80];
    const char *n;
    FILE *f;
    if (count >= 160 || (msg != WM_KEYDOWN && msg != WM_CHAR &&
        msg != WM_SYSKEYDOWN && msg != WM_SETFOCUS && msg != WM_KILLFOCUS)) return;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return;
    n = strrchr(exe, '\\');
    if (!n) n = strrchr(exe, '/');
    if (lstrcmpiA(n ? n+1 : exe, "WINWORD.EXE")) return;
    if (!IsWindow(hwnd)) return;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    if (strncmp(klass,"Opus",4) && lstrcmpiA(klass,"OpusApp") &&
        strncmp(klass,"_sdm_",5)) return;
    f=w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f=w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    ++count;
    fprintf(f,"V70 KEY #%u hwnd=%08lX class=%s msg=%04X wp=%08lX lp=%08lX focus=%08lX active=%08lX numlock=%d\n",
        count, (unsigned long)hwnd, klass, (unsigned)msg,
        (unsigned long)wp, (unsigned long)lp,
        (unsigned long)GetFocus(), (unsigned long)GetActiveWindow(),
        (int)(GetKeyState(VK_NUMLOCK) & 1));
    fclose(f);
}

/* V65: Read-only tracing of Odin's window-procedure thunk lifecycle.
 * Track allocations/chain manipulation during Word 95 Office dialog setup.
 * Never dereference arbitrary Office callback addresses here. */
static void w95_v65_thunk_trace(const char *event, const void *slot,
                                const void *proc, unsigned long kind,
                                unsigned long owner)
{
    static unsigned long count = 0;
    char exe[260];
    const char *name;
    FILE *f;
    if (count >= 1200) return;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return;
    name = strrchr(exe, '\\');
    if (!name) name = strrchr(exe, '/');
    if (lstrcmpiA(name ? name+1 : exe, "WINWORD.EXE")) return;
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    ++count;
    fprintf(f, "V66 THUNK #%lu %s slot=%08lX proc=%08lX kind=%lu owner=%lu\n",
            count, event, (unsigned long)slot, (unsigned long)proc, kind, owner);
    fclose(f);
}

/* Word 95 V66 diagnostic ONLY: bypass WM_DESTROY and WM_NCDESTROY
 * for MSO95.DLL+0x5211 in WINWORD.EXE. V33 showed that bypassing
 * only WM_DESTROY moves the fault to WM_NCDESTROY. This deliberately
 * skips Office cleanup and must NOT be used as a permanent fix. */
static int w95_v65_skip_destroy(WNDPROC func, UINT msg)
{
    char exe[260];
    const char *name;
    HMODULE mod;
    if (msg != WM_DESTROY && msg != WM_NCDESTROY) return 0;
    mod = GetModuleHandleA("MSO95.DLL");
    if (!mod) return 0;
    if ((unsigned long)func != (unsigned long)mod + 0x5211UL) return 0;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return 0;
    name = strrchr(exe, '\\');
    if (!name) name = strrchr(exe, '/');
    name = name ? name + 1 : exe;
    return lstrcmpiA(name, "WINWORD.EXE") == 0;
}


/* V65: snapshot the Office-specific window storage during create and teardown. Read-only. */
static void w95_v65_state(const char *api, WNDPROC func, HWND hwnd, UINT msg)
{
    HMODULE mod;
    char exe[260];
    const char *name;
    char klass[128];
    int cb, i, limit;
    LONG userdata, style, exstyle;
    FILE *f;
    if (msg != WM_NCCREATE && msg != WM_CREATE &&
        msg != WM_DESTROY && msg != WM_NCDESTROY &&
        msg != WM_RBUTTONUP && msg != WM_CONTEXTMENU && msg != WM_NOTIFY) return;
    mod = GetModuleHandleA("MSO95.DLL");
    if (!mod || (unsigned long)func != (unsigned long)mod + 0x5211UL) return;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return;
    name = strrchr(exe, '\\');
    if (!name) name = strrchr(exe, '/');
    name = name ? name + 1 : exe;
    if (lstrcmpiA(name, "WINWORD.EXE")) return;
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    klass[0] = 0;
    if (!IsWindow(hwnd)) {
        fprintf(f, "V66 %s msg=%04X hwnd=%08lX INVALID\n",api,(unsigned)msg,(unsigned long)hwnd);
        fclose(f);
        return;
    }
    GetClassNameA(hwnd, klass, sizeof(klass));
    cb = (int)GetClassLongA(hwnd, GCL_CBWNDEXTRA);
    userdata = GetWindowLongA(hwnd, GWL_USERDATA);
    style = GetWindowLongA(hwnd, GWL_STYLE);
    exstyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
    fprintf(f, "V66 %s msg=%04X hwnd=%08lX class=%s extra=%d userdata=%08lX style=%08lX exstyle=%08lX\n",
            api,(unsigned)msg,(unsigned long)hwnd,klass,cb,(unsigned long)userdata,
            (unsigned long)style,(unsigned long)exstyle);
    /* Only read allocated window extra bytes, in DWORD slots (max 64). */
    limit = cb;
    if (limit > 64) limit = 64;
    for (i = 0; i + 4 <= limit; i += 4) {
        fprintf(f, "V66 EXTRA offset=%02X val=%08lX\n", i,
                (unsigned long)GetWindowLongA(hwnd, i));
    }
    fclose(f);
}

/* V65: inspect placement independently of WS_MAXIMIZE on the actual WM_SIZE.
 * This catches changes made through the PM backend without ShowWindow API. */
static void w95_v65_placement(HWND hwnd, UINT msg, WPARAM wp, WNDPROC proc)
{
    char klass[80];
    WINDOWPLACEMENT p;
    RECT r;
    FILE *f;
    if (msg != WM_SIZE || !IsWindow(hwnd)) return;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    if (lstrcmpiA(klass, "OpusApp")) return;
    /* Log exactly once for the application's WndProc, not for DefWindowProc. */
    if ((unsigned long)proc == 0x50013018UL) return;
    p.length = sizeof(p);
    if (!GetWindowPlacement(hwnd, &p)) return;
    if (!GetWindowRect(hwnd, &r)) return;
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    fprintf(f, "V66 PLACEMENT hwnd=%08lX sizeType=%lu showCmd=%u flags=%08lX "
               "style=%08lX rect=%ld,%ld,%ld,%ld normal=%ld,%ld,%ld,%ld\n",
            (unsigned long)hwnd, (unsigned long)wp, (unsigned)p.showCmd,
            (unsigned long)p.flags, (unsigned long)GetWindowLongA(hwnd, GWL_STYLE),
            r.left,r.top,r.right,r.bottom, p.rcNormalPosition.left,
            p.rcNormalPosition.top,p.rcNormalPosition.right,p.rcNormalPosition.bottom);
    fclose(f);
}

/* V65: non-invasive check for WM_SIZE/SC_RESTORE, including internal PM transitions. */
static void w95_v65_maxstate(const char *api, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    FILE *f;
    DWORD style;
    char klass[80];
    if (!IsWindow(hwnd)) return;
    style = (DWORD)GetWindowLongA(hwnd, GWL_STYLE);
    if (!(style & WS_CAPTION)) return;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    if (lstrcmpiA(klass, "OpusApp")) return;
    klass[0] = 0;
    GetClassNameA(hwnd, klass, sizeof(klass));
    f = w95open("Z:\\WORD95_TEST.LOG");
    if (!f) f = w95open("C:\\ODIN95\\WORD95_TEST.LOG");
    if (!f) return;
    fprintf(f, "V66 %s hwnd=%08lX class=%s msg=%04X wp=%08lX lp=%08lX style=%08lX maximized=%d\n",
            api, (unsigned long)hwnd, klass, (unsigned)msg, (unsigned long)wp,
            (unsigned long)lp, (unsigned long)style, !!(style & WS_MAXIMIZE));
    fclose(f);
}

DECLARE_DEBUG_CHANNEL(relay)


/* Simple jmp to call 32-bit procedure directly */
#pragma pack(1)
typedef struct
{
    BYTE       jmp;                  /* jmp  proc (relative jump) */
    WNDPROC  proc WINE_PACKED;
} WINPROC_JUMP;
#pragma pack()

typedef struct tagWINDOWPROC
{
    WINPROC_JUMP          jmp;      /* Jump */
    struct tagWINDOWPROC *next;     /* Next window proc */
    UINT                magic;    /* Magic number */
    WINDOWPROCTYPE        type;     /* Function type */
    WINDOWPROCUSER        user;     /* Function user */
} WINDOWPROC;

#define WINPROC_MAGIC  ('W' | ('P' << 8) | ('R' << 16) | ('C' << 24))

#define WINPROC_THUNKPROC(pproc) \
            (WNDPROC)((LONG)(pproc)->jmp.proc + (LONG)(&(pproc)->jmp.proc+1))

/**********************************************************************
 *           WINPROC_GetPtr
 *
 * Return a pointer to the win proc.
 */
static WINDOWPROC *WINPROC_GetPtr( WNDPROC handle )
{
    BYTE *ptr;
    WINDOWPROC *proc;

    ptr = (BYTE *)handle;
    if(ptr == NULL) {
	DebugInt3();
        return NULL;
    }

    /* First check if it is the jmp address */
//    if (*ptr == 0xe9 /* jmp */) ptr -= (int)&((WINDOWPROC *)0)->jmp -
//                                       (int)&((WINDOWPROC *)0)->thunk;

    /* Now we have a pointer to the WINDOWPROC struct */
    if (((WINDOWPROC *)ptr)->magic == WINPROC_MAGIC)
         return (WINDOWPROC *)ptr;

    return NULL;
}


/**********************************************************************
 *           WINPROC_AllocWinProc
 *
 * Allocate a new window procedure.
 */
static WINDOWPROC *WINPROC_AllocWinProc( WNDPROC func, WINDOWPROCTYPE type,
                                         WINDOWPROCUSER user )
{
    WINDOWPROC *proc, *oldproc;

    /* Allocate a window procedure */

    if (!(proc = (WINDOWPROC *)_cmalloc(sizeof(WINDOWPROC) ))) return 0;

    /* Check if the function is already a win proc */

    oldproc = WINPROC_GetPtr( func );
    if (oldproc)
    {
        *proc = *oldproc;
    }
    else
    {
        switch(type)
        {
        case WIN_PROC_32A:
        case WIN_PROC_32W:
            proc->jmp.jmp  = 0xe9;
            /* Fixup relative jump */
            proc->jmp.proc = (WNDPROC)((LONG)func - (LONG)(&proc->jmp.proc+1));
            break;
        default:
            /* Should not happen */
            break;
        }
        proc->magic = WINPROC_MAGIC;
        proc->type  = type;
        proc->user  = user;
    }
    proc->next  = NULL;
    return proc;
}


/**********************************************************************
 *           WINPROC_GetProc
 *
 * Get a window procedure pointer that can be passed to the Windows program.
 */
WNDPROC WINPROC_GetProc( HWINDOWPROC proc, WINDOWPROCTYPE type )
{
 WINDOWPROC *lpProc = (WINDOWPROC *)proc;

    if(!lpProc) {
	DebugInt3();
	return NULL;
    }

    if(type != lpProc->type) {
    	 /* Have to return the jmp address if types don't match */
         return (WNDPROC)&lpProc->jmp;
    }
    else return WINPROC_THUNKPROC(lpProc); //return original window proc address if types match
}


/**********************************************************************
 *           WINPROC_SetProc
 *
 * Set the window procedure for a window or class. There are
 * three tree classes of winproc callbacks:
 *
 * 1) class  -> wp                      -       not subclassed
 *    class  -> wp -> wp -> wp -> wp    -       SetClassLong()
 *             /           /
 * 2) window -'           /             -       not subclassed
 *    window -> wp -> wp '              -       SetWindowLong()
 *
 * 3) timer  -> wp                      -       SetTimer()
 *
 * Initially, winproc of the window points to the current winproc
 * thunk of its class. Subclassing prepends a new thunk to the
 * window winproc chain at the head of the list. Thus, window thunk
 * list includes class thunks and the latter are preserved when the
 * window is destroyed.
 *
 */
BOOL WINPROC_SetProc( HWINDOWPROC *pFirst, WNDPROC func,
                      WINDOWPROCTYPE type, WINDOWPROCUSER user )
{
    BOOL bRecycle = FALSE;
    WINDOWPROC *proc, **ppPrev;

    w95_v65_thunk_trace("SET_ENTER", pFirst, func, (unsigned long)type, (unsigned long)user);
    if(func == NULL) {
        w95_v65_thunk_trace("SET_NULL", pFirst, 0, (unsigned long)type, (unsigned long)user);
        *(WINDOWPROC **)pFirst = 0;
        return TRUE;
    }

    /* V65: record the chain head before any mutation.  No behavior change. */
    w95_v65_thunk_trace("SET_HEAD", pFirst,
                        pFirst ? *(WINDOWPROC **)pFirst : 0,
                        (unsigned long)type, (unsigned long)user);

    /* Check if function is already in the list */

    ppPrev = (WINDOWPROC **)pFirst;
    proc = WINPROC_GetPtr( func );
    while (*ppPrev)
    {
        if (proc)
        {
            if (*ppPrev == proc)
            {
                if ((*ppPrev)->user != user)
                {
                    /* terminal thunk is being restored */

                    w95_v65_thunk_trace("RESTORE_TERMINAL", pFirst, *ppPrev,
                                        (unsigned long)type, (unsigned long)user);
                    WINPROC_FreeProc( *pFirst, (*ppPrev)->user );
                    *(WINDOWPROC **)pFirst = *ppPrev;
                    w95_v65_thunk_trace("RESTORE_DONE", pFirst, *ppPrev,
                                        (unsigned long)type, (unsigned long)user);
                    return TRUE;
                }
                bRecycle = TRUE;
                break;
            }
        }
        else
        {
            if (((*ppPrev)->type == type) &&
                (func == WINPROC_THUNKPROC(*ppPrev)))
            {
                bRecycle = TRUE;
                break;
            }
        }

        /* WPF_CLASS thunk terminates window thunk list */
        if ((*ppPrev)->user != user) break;
        ppPrev = &(*ppPrev)->next;
    }

    if (bRecycle)
    {
        w95_v65_thunk_trace("RECYCLE", pFirst, *ppPrev,
                            (unsigned long)type, (unsigned long)user);
        /* Extract this thunk from the list */
        proc = *ppPrev;
        *ppPrev = proc->next;
    }
    else  /* Allocate a new one */
    {
        if (proc)  /* Was already a win proc */
        {
            type = proc->type;
            func = WINPROC_THUNKPROC(proc);
        }
        proc = WINPROC_AllocWinProc( func, type, user );
        w95_v65_thunk_trace(proc ? "ALLOC_OK" : "ALLOC_FAILED", pFirst,
                            proc, (unsigned long)type, (unsigned long)user);
        if (!proc) return FALSE;
    }

    /* Add the win proc at the head of the list */

    proc->next  = *(WINDOWPROC **)pFirst;
    *(WINDOWPROC **)pFirst = proc;
    w95_v65_thunk_trace("SET_DONE", pFirst, proc, (unsigned long)type, (unsigned long)user);
    return TRUE;
}


/**********************************************************************
 *           WINPROC_FreeProc
 *
 * Free a list of win procs.
 */
void WINPROC_FreeProc( HWINDOWPROC proc, WINDOWPROCUSER user )
{
    w95_v65_thunk_trace("FREE_ENTER", 0, proc, 0, (unsigned long)user);
    while (proc)
    {
        WINDOWPROC *next = ((WINDOWPROC *)proc)->next;
        if (((WINDOWPROC *)proc)->user != user) {
            w95_v65_thunk_trace("FREE_OWNER_STOP", 0, proc,
                                (unsigned long)((WINDOWPROC *)proc)->user,
                                (unsigned long)user);
            break;
        }
        w95_v65_thunk_trace("FREE_ITEM", 0, proc, 0, (unsigned long)user);
        free( proc );
        proc = next;
    }
}


/**********************************************************************
 *           WINPROC_GetProcType
 *
 * Return the window procedure type.
 */
WINDOWPROCTYPE WINPROC_GetProcType( HWINDOWPROC proc )
{
    if (!proc ||
        (((WINDOWPROC *)proc)->magic != WINPROC_MAGIC))
        return WIN_PROC_INVALID;
    return ((WINDOWPROC *)proc)->type;
}

/**********************************************************************
 *           CallWindowProc32A    (USER32.18)
 *
 * The CallWindowProc() function invokes the windows procedure _func_,
 * with _hwnd_ as the target window, the message specified by _msg_, and
 * the message parameters _wParam_ and _lParam_.
 *
 * Some kinds of argument conversion may be done, I'm not sure what.
 *
 * CallWindowProc() may be used for windows subclassing. Use
 * SetWindowLong() to set a new windows procedure for windows of the
 * subclass, and handle subclassed messages in the new windows
 * procedure. The new windows procedure may then use CallWindowProc()
 * with _func_ set to the parent class's windows procedure to dispatch
 * the message to the superclass.
 *
 * RETURNS
 *
 *    The return value is message dependent.
 *
 * CONFORMANCE
 *
 *   ECMA-234, Win32
 */
LRESULT WINAPI CallWindowProcA(
    WNDPROC func, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
    WINDOWPROC *proc;
    LRESULT result;
    int kind;
    int winvalid;
    /* Only call IsWindow for selected messages to avoid extra work elsewhere. */
    winvalid = w95_v65_interesting(msg) ? IsWindow(hwnd) : -1;
    w95_v65_msg("ENTER", "A", func, hwnd, msg, wParam, lParam,
                0, winvalid, -1);
    w95_v65_action("ENTER-A", func, hwnd, msg, wParam, lParam);
    w95_v69_keytrace(hwnd, msg, wParam, lParam);
    w95_v65_toolbar_trace("ENTER", "A", func, hwnd, msg, wParam, lParam, 0);
    w95_v65_state("ENTER-A", func, hwnd, msg);
    w95_v65_placement(hwnd, msg, wParam, func);
    if (msg == WM_SIZE || msg == WM_SYSCOMMAND || ((msg == WM_STYLECHANGING || msg == WM_STYLECHANGED) && w95_v65_style_transition(msg, lParam)))
        w95_v65_maxstate("A", hwnd, msg, wParam, lParam);
    if (w95_v65_skip_destroy(func, msg)) {
        w95_v65_toolbar_trace("SKIP", "A", func, hwnd, msg, wParam, lParam, 0);
        w95_v65_msg("SKIP-MSO95-TEARDOWN", "A", func, hwnd, msg,
                    wParam, lParam, 0, winvalid, -1);
        return 0;
    }
    proc = WINPROC_GetPtr(func);
    kind = proc ? (int)proc->type : -1;
    if(proc) {
        dprintf2(("CallWindowProcA %x %x %x %x %x -> proc %x, type %d, org func %x", func, hwnd, msg, wParam, lParam, proc, proc->type, WINPROC_THUNKPROC(proc)));
    }
    else dprintf2(("CallWindowProcA %x %x %x %x %x (unknown proc)", func, hwnd, msg, wParam, lParam));
    if(!IsWindow(hwnd)) {
        dprintf2(("CallWindowProcA, window %x not found", hwnd));
    }
    if(!proc) result = WrapCallback4(func, hwnd, msg, wParam, lParam);
    else switch(proc->type) {
    case WIN_PROC_32A:
        result = WrapCallback4(func, hwnd, msg, wParam, lParam);
        break;
    case WIN_PROC_32W:
        result = WINPROC_CallProc32ATo32W(func, hwnd, msg, wParam, lParam);
        break;
    default:
        WARN_(relay)("Invalid proc %p\n", proc);
        result = 0;
        break;
    }
    w95_v65_state("LEAVE-A", func, hwnd, msg);
    w95_v65_action("LEAVE-A", func, hwnd, msg, wParam, lParam);
    w95_v65_toolbar_trace("LEAVE", "A", func, hwnd, msg, wParam, lParam, result);
    w95_v65_msg("LEAVE", "A", func, hwnd, msg, wParam, lParam,
                result, w95_v65_interesting(msg) ? IsWindow(hwnd) : -1, kind);
    return result;
}

/**********************************************************************
 *           CallWindowProc32W    (USER32.19)
 */
LRESULT WINAPI CallWindowProcW( WNDPROC func, HWND hwnd, UINT msg,
                                WPARAM wParam, LPARAM lParam )
{
    WINDOWPROC *proc;
    LRESULT result;
    int kind;
    int winvalid;
    winvalid = w95_v65_interesting(msg) ? IsWindow(hwnd) : -1;
    w95_v65_msg("ENTER", "W", func, hwnd, msg, wParam, lParam,
                0, winvalid, -1);
    w95_v65_action("ENTER-W", func, hwnd, msg, wParam, lParam);
    w95_v69_keytrace(hwnd, msg, wParam, lParam);
    w95_v65_toolbar_trace("ENTER", "W", func, hwnd, msg, wParam, lParam, 0);
    w95_v65_state("ENTER-W", func, hwnd, msg);
    if (msg == WM_SIZE || msg == WM_SYSCOMMAND || ((msg == WM_STYLECHANGING || msg == WM_STYLECHANGED) && w95_v65_style_transition(msg, lParam)))
        w95_v65_maxstate("W", hwnd, msg, wParam, lParam);
    proc = WINPROC_GetPtr(func);
    kind = proc ? (int)proc->type : -1;
    if(proc) {
        dprintf2(("CallWindowProcW %x %x %x %x %x -> proc %x, type %d, org func %x", func, hwnd, msg, wParam, lParam, proc, proc->type, WINPROC_THUNKPROC(proc)));
    }
    else dprintf2(("CallWindowProcW %x %x %x %x %x (unknown proc)", func, hwnd, msg, wParam, lParam));
    if(!IsWindow(hwnd)) {
        dprintf2(("CallWindowProcW, window %x not found", hwnd));
    }
    if(!proc) result = WrapCallback4(func, hwnd, msg, wParam, lParam);
    else switch(proc->type) {
    case WIN_PROC_32A:
        result = WINPROC_CallProc32WTo32A(func, hwnd, msg, wParam, lParam);
        break;
    case WIN_PROC_32W:
        result = WrapCallback4(func, hwnd, msg, wParam, lParam);
        break;
    default:
        WARN_(relay)("Invalid proc %p\n", proc);
        result = 0;
        break;
    }
    w95_v65_toolbar_trace("LEAVE", "W", func, hwnd, msg, wParam, lParam, result);
    w95_v65_msg("LEAVE", "W", func, hwnd, msg, wParam, lParam,
                result, w95_v65_interesting(msg) ? IsWindow(hwnd) : -1, kind);
    return result;
}
