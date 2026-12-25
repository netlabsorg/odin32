/*
 * Odin32 eigene Registry ("regstore"): Journal-Datei, keine feste Groesse.
 *
 * Ersetzt bei ODIN_REGSTORE=1 die Open32-Registry (REGISTRY.DLL, SYSTEM.DAT),
 * deren Schluesselknoten-Tabelle eine feste Groesse hat (ca. 9200 Knoten)
 * und bei voller Tabelle keine neuen Schluessel mehr anlegen kann (Fehler 14).
 *
 * Der Kern ist plattformunabhaengig (nur C-Teilmenge, die auch C++ ist) und
 * wird ueber eine kleine E/A-Tabelle (rs_io) an die Datei und die Sperren
 * angebunden. So laesst er sich unter Linux testen.
 *
 * Dateiformat: 16 Byte Kopf "ODREG001", Version, 0; danach Eintraege
 *   u32 len | u8 op | u8 root | u16 pathlen | path | Nutzdaten | u32 len
 * op 1 CREATE  : u16 clslen, cls
 * op 2 SETVAL  : u16 namelen, name, u32 type, u32 datalen, data
 * op 3 DELVAL  : u16 namelen, name
 * op 4 DELKEY  : (nur Pfad), loescht den ganzen Teilbaum
 * Alle Zahlen little endian. Ein unvollstaendiger Eintrag am Dateiende
 * (Absturz) wird ignoriert und vor dem naechsten Schreiben abgeschnitten.
 */
#ifndef ODIN_REGSTORE_H
#define ODIN_REGSTORE_H

#include <stdlib.h>
#include <string.h>

/* 487: the store's memory comes through these hooks (default: the C runtime). regstore_os2.cpp
 * can define them first to take the memory from high memory (ODIN_REGHIGH=1). */
#ifndef RS_MALLOC
#define RS_MALLOC  malloc
#define RS_CALLOC  calloc
#define RS_REALLOC realloc
#define RS_FREE    free
#endif

typedef unsigned int  rs_u32;
typedef unsigned char rs_u8;
typedef int rs_check_u32_size[(sizeof(rs_u32) == 4) ? 1 : -1];

#define RS_OK            0
#define RS_E_ACCESS      5
#define RS_E_HANDLE      6
#define RS_E_NOMEM       14
#define RS_E_NOTFOUND    2
#define RS_E_INVALID     87
#define RS_E_MOREDATA    234
#define RS_E_NOMORE      259
#define RS_E_IO          1016
#define RS_E_KEYDELETED  1018

#define RS_CREATED_NEW   1
#define RS_OPENED_EXIST  2

#define RS_HANDLE_BASE   0x5E000000u
#define RS_HANDLE_MASK   0xFF000000u
#define RS_ROOT_HKCR     0x5E000001u
#define RS_ROOT_HKCU     0x5E000002u
#define RS_ROOT_HKLM     0x5E000003u
#define RS_ROOT_HKU      0x5E000004u
#define RS_NROOTS        4
#define RS_FIRST_DYN     16u

#define RS_OP_CREATE 1
#define RS_OP_SETVAL 2
#define RS_OP_DELVAL 3
#define RS_OP_DELKEY 4

typedef struct rs_io {
  void *ctx;
  void (*mutex_enter)(void *ctx);                       /* rekursiv, pro Prozess */
  void (*mutex_leave)(void *ctx);
  int  (*file_lock)(void *ctx);                         /* prozessuebergreifend  */
  void (*file_unlock)(void *ctx);
  int  (*fsize)(void *ctx, rs_u32 *size);
  int  (*fread)(void *ctx, rs_u32 off, void *buf, rs_u32 len);
  int  (*fwrite)(void *ctx, rs_u32 off, const void *buf, rs_u32 len);
  int  (*ftrunc)(void *ctx, rs_u32 size);
} rs_io;

typedef struct rs_val {
  char *name;
  rs_u32 type;
  rs_u32 len;
  rs_u8 *data;
} rs_val;

typedef struct rs_key {
  char *name;
  char *cls;
  struct rs_key *parent;
  struct rs_key **kids;
  rs_u32 nkids, capkids;
  struct rs_key **tab;                 /* Hash ueber kids, nur bei vielen */
  rs_u32 tabsz;
  rs_val *vals;
  rs_u32 nvals, capvals;
  int dead;
  int root;                            /* 0..3 oder -1 */
} rs_key;

typedef struct rs_state {
  const rs_io *io;
  rs_key *roots[RS_NROOTS];
  rs_key **htab;                       /* Handle-Tabelle */
  rs_u32 hcap;
  rs_u32 pos;                          /* bis hierher ist das Journal gelesen */
  int depth;
  int fresh;                           /* Journal war neu angelegt          */
} rs_state;

static rs_state rs_g;

/* ------------------------------------------------------------------ */
/* Hilfsfunktionen                                                     */
/* ------------------------------------------------------------------ */

static int rs_lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static rs_u32 rs_hash(const char *s, rs_u32 n)
{
  rs_u32 h = 2166136261u, i;
  for (i = 0; i < n; i++) { h ^= (rs_u8)rs_lc((rs_u8)s[i]); h *= 16777619u; }
  return h;
}

static int rs_eqn(const char *a, const char *b, rs_u32 n)   /* a[0..n) == b (NUL-term) */
{
  rs_u32 i;
  for (i = 0; i < n; i++)
    if (b[i] == 0 || rs_lc((rs_u8)a[i]) != rs_lc((rs_u8)b[i])) return 0;
  return b[n] == 0;
}

static char *rs_dupn(const char *s, rs_u32 n)
{
  char *p = (char *)RS_MALLOC(n + 1);
  if (p) { memcpy(p, s, n); p[n] = 0; }
  return p;
}

static void rs_put32(rs_u8 *p, rs_u32 v)
{ p[0] = (rs_u8)v; p[1] = (rs_u8)(v >> 8); p[2] = (rs_u8)(v >> 16); p[3] = (rs_u8)(v >> 24); }
static rs_u32 rs_get32(const rs_u8 *p)
{ return (rs_u32)p[0] | ((rs_u32)p[1] << 8) | ((rs_u32)p[2] << 16) | ((rs_u32)p[3] << 24); }
static void rs_put16(rs_u8 *p, rs_u32 v) { p[0] = (rs_u8)v; p[1] = (rs_u8)(v >> 8); }
static rs_u32 rs_get16(const rs_u8 *p) { return (rs_u32)p[0] | ((rs_u32)p[1] << 8); }

/* ------------------------------------------------------------------ */
/* Schluesselbaum                                                      */
/* ------------------------------------------------------------------ */

static rs_key *rs_newkey(const char *name, rs_u32 n, rs_key *parent)
{
  rs_key *k = (rs_key *)RS_CALLOC(1, sizeof(rs_key));
  if (!k) return 0;
  k->name = rs_dupn(name, n);
  if (!k->name) { RS_FREE(k); return 0; }
  k->parent = parent;
  k->root = -1;
  return k;
}

static void rs_tab_insert(rs_key *p, rs_key *k)
{
  rs_u32 h = rs_hash(k->name, (rs_u32)strlen(k->name)) & (p->tabsz - 1);
  while (p->tab[h]) h = (h + 1) & (p->tabsz - 1);
  p->tab[h] = k;
}

static void rs_tab_rebuild(rs_key *p)
{
  rs_u32 i, sz = 16;
  RS_FREE(p->tab); p->tab = 0; p->tabsz = 0;
  if (p->nkids < 8) return;
  while (sz < p->nkids * 2 + 2) sz <<= 1;
  p->tab = (rs_key **)RS_CALLOC(sz, sizeof(rs_key *));
  if (!p->tab) return;                       /* ohne Hash: linear weiter */
  p->tabsz = sz;
  for (i = 0; i < p->nkids; i++) rs_tab_insert(p, p->kids[i]);
}

static rs_key *rs_find_kid(rs_key *p, const char *s, rs_u32 n)
{
  rs_u32 i;
  if (p->tab) {
    rs_u32 h = rs_hash(s, n) & (p->tabsz - 1);
    while (p->tab[h]) {
      if (rs_eqn(s, p->tab[h]->name, n)) return p->tab[h];
      h = (h + 1) & (p->tabsz - 1);
    }
    return 0;
  }
  for (i = 0; i < p->nkids; i++)
    if (rs_eqn(s, p->kids[i]->name, n)) return p->kids[i];
  return 0;
}

static rs_key *rs_add_kid(rs_key *p, const char *s, rs_u32 n)
{
  rs_key *k;
  if (p->nkids == p->capkids) {
    rs_u32 nc = p->capkids ? p->capkids * 2 : 4;
    rs_key **nk = (rs_key **)RS_REALLOC(p->kids, nc * sizeof(rs_key *));
    if (!nk) return 0;
    p->kids = nk; p->capkids = nc;
  }
  k = rs_newkey(s, n, p);
  if (!k) return 0;
  k->root = p->root;
  p->kids[p->nkids++] = k;
  if (p->tab && p->nkids * 2 + 2 <= p->tabsz) rs_tab_insert(p, k);
  else rs_tab_rebuild(p);
  return k;
}

static void rs_mark_dead(rs_key *k)
{
  rs_u32 i;
  k->dead = 1;
  for (i = 0; i < k->nkids; i++) rs_mark_dead(k->kids[i]);
}

static void rs_remove_kid(rs_key *p, rs_key *k)
{
  rs_u32 i;
  for (i = 0; i < p->nkids; i++)
    if (p->kids[i] == k) {
      memmove(&p->kids[i], &p->kids[i + 1], (p->nkids - i - 1) * sizeof(rs_key *));
      p->nkids--;
      break;
    }
  rs_tab_rebuild(p);
  rs_mark_dead(k);           /* Speicher bleibt: offene Handles zeigen noch darauf */
}

/* Pfad ab Wurzel; Bestandteile getrennt durch '\'; leere werden uebergangen. */
static rs_key *rs_walk(rs_key *start, const char *path, int create, int *created, int *err)
{
  rs_key *k = start;
  const char *p = path ? path : "";
  if (created) *created = 0;
  if (err) *err = RS_OK;
  while (*p) {
    const char *q;
    rs_u32 n;
    rs_key *c;
    while (*p == '\\') p++;
    if (!*p) break;
    q = p;
    while (*q && *q != '\\') q++;
    n = (rs_u32)(q - p);
    c = rs_find_kid(k, p, n);
    if (!c) {
      if (!create) { if (err) *err = RS_E_NOTFOUND; return 0; }
      c = rs_add_kid(k, p, n);
      if (!c) { if (err) *err = RS_E_NOMEM; return 0; }
      if (created) *created = 1;
    }
    k = c;
    p = q;
  }
  return k;
}

static rs_u32 rs_pathlen(const rs_key *k)
{
  rs_u32 n = 0;
  while (k && k->parent) { n += (rs_u32)strlen(k->name) + 1; k = k->parent; }
  return n ? n - 1 : 0;
}

static void rs_fillpath(const rs_key *k, char *out, rs_u32 len)  /* out hat len+1 */
{
  out[len] = 0;
  while (k && k->parent) {
    rs_u32 n = (rs_u32)strlen(k->name);
    len -= n;
    memcpy(out + len, k->name, n);
    if (len) out[--len] = '\\';
    k = k->parent;
  }
}

/* ------------------------------------------------------------------ */
/* Werte                                                               */
/* ------------------------------------------------------------------ */

static rs_val *rs_find_val(rs_key *k, const char *name)
{
  rs_u32 i;
  if (!name) name = "";
  for (i = 0; i < k->nvals; i++) {
    const char *a = k->vals[i].name, *b = name;
    while (*a && *b && rs_lc((rs_u8)*a) == rs_lc((rs_u8)*b)) { a++; b++; }
    if (!*a && !*b) return &k->vals[i];
  }
  return 0;
}

static int rs_set_val(rs_key *k, const char *name, rs_u32 type, const rs_u8 *data, rs_u32 len)
{
  rs_val *v = rs_find_val(k, name);
  rs_u8 *nd;
  if (!name) name = "";
  nd = (rs_u8 *)RS_MALLOC(len ? len : 1);
  if (!nd) return RS_E_NOMEM;
  if (len) memcpy(nd, data, len);
  if (v) {
    RS_FREE(v->data);
  } else {
    if (k->nvals == k->capvals) {
      rs_u32 nc = k->capvals ? k->capvals * 2 : 4;
      rs_val *nv = (rs_val *)RS_REALLOC(k->vals, nc * sizeof(rs_val));
      if (!nv) { RS_FREE(nd); return RS_E_NOMEM; }
      k->vals = nv; k->capvals = nc;
    }
    v = &k->vals[k->nvals];
    v->name = rs_dupn(name, (rs_u32)strlen(name));
    if (!v->name) { RS_FREE(nd); return RS_E_NOMEM; }
    k->nvals++;
  }
  v->type = type; v->len = len; v->data = nd;
  return RS_OK;
}

static int rs_del_val(rs_key *k, const char *name)
{
  rs_val *v = rs_find_val(k, name);
  rs_u32 i;
  if (!v) return RS_E_NOTFOUND;
  i = (rs_u32)(v - k->vals);
  RS_FREE(v->name); RS_FREE(v->data);
  memmove(&k->vals[i], &k->vals[i + 1], (k->nvals - i - 1) * sizeof(rs_val));
  k->nvals--;
  return RS_OK;
}

/* ------------------------------------------------------------------ */
/* Journal                                                             */
/* ------------------------------------------------------------------ */

static int rs_apply(rs_u32 op, rs_u32 root, const char *path, const char *name,
                    rs_u32 type, const rs_u8 *data, rs_u32 dlen, const char *cls)
{
  rs_key *k;
  int created = 0, err = 0;
  if (root >= RS_NROOTS) return RS_E_INVALID;
  switch (op) {
  case RS_OP_CREATE:
    k = rs_walk(rs_g.roots[root], path, 1, &created, &err);
    if (!k) return err;
    if (created && cls && *cls && !k->cls) k->cls = rs_dupn(cls, (rs_u32)strlen(cls));
    return RS_OK;
  case RS_OP_SETVAL:
    k = rs_walk(rs_g.roots[root], path, 1, 0, &err);
    if (!k) return err;
    return rs_set_val(k, name, type, data, dlen);
  case RS_OP_DELVAL:
    k = rs_walk(rs_g.roots[root], path, 0, 0, &err);
    if (!k) return RS_OK;
    rs_del_val(k, name);
    return RS_OK;
  case RS_OP_DELKEY:
    k = rs_walk(rs_g.roots[root], path, 0, 0, &err);
    if (!k || !k->parent) return RS_OK;
    rs_remove_kid(k->parent, k);
    return RS_OK;
  }
  return RS_E_INVALID;
}

/* 548: schneller Weg fuer den Start. Aufeinanderfolgende Eintraege betreffen meist
 * denselben Schluessel oder Nachbarn; der Weg dorthin wird gemerkt, statt fuer
 * jeden Eintrag wieder bei der Wurzel zu beginnen, und nichts wird umkopiert. */
#define RS_CDEPTH 32
typedef struct rs_cur {
  const char *path;                    /* letzter Pfad (zeigt in den Lesepuffer) */
  rs_u32 len, root, n;                 /* n gemerkte Ebenen                     */
  rs_u32 end[RS_CDEPTH];               /* Ende des Bestandteils im Pfad         */
  rs_key *key[RS_CDEPTH];
} rs_cur;

static rs_key *rs_goto(rs_cur *c, rs_u32 root, const char *path, rs_u32 len, int create, int *created)
{
  rs_key *k = rs_g.roots[root];
  rs_u32 i = 0, p = 0, same = 0;
  *created = 0;
  if (c->root == root && c->n) {
    rs_u32 m = len < c->len ? len : c->len;
    while (same < m && path[same] == c->path[same]) same++;
    /* Ebene i gilt weiter, wenn ihr Name ganz im gemeinsamen Teil liegt */
    while (i < c->n && c->end[i] <= same && (c->end[i] == len || path[c->end[i]] == '\\')) i++;
    if (i) { k = c->key[i - 1]; p = c->end[i - 1]; }
  }
  c->path = path; c->len = len; c->root = root; c->n = i;
  for (;;) {
    rs_u32 q;
    rs_key *t;
    while (p < len && path[p] == '\\') p++;
    if (p >= len) break;
    q = p;
    while (q < len && path[q] != '\\') q++;
    t = rs_find_kid(k, path + p, q - p);
    if (!t) {
      if (!create) return 0;
      t = rs_add_kid(k, path + p, q - p);
      if (!t) return 0;
      *created = 1;
    }
    k = t;
    if (c->n < RS_CDEPTH && c->n == i) { c->end[i] = q; c->key[i] = k; c->n = ++i; }
    p = q;
  }
  return k;
}

static rs_u32 rs_cut(const rs_u8 *s, rs_u32 n)      /* wie strlen, hoechstens n */
{
  const void *z = memchr(s, 0, n);
  return z ? (rs_u32)((const rs_u8 *)z - s) : n;
}

static int rs_set_valn(rs_key *k, const char *name, rs_u32 nl, rs_u32 type, const rs_u8 *data, rs_u32 len)
{
  rs_u32 i;
  rs_u8 *nd;
  rs_val *v = 0;
  for (i = 0; i < k->nvals; i++)
    if (rs_eqn(name, k->vals[i].name, nl)) { v = &k->vals[i]; break; }
  if (v && v->len == len) {                          /* gleich lang: Platz weiter nutzen */
    if (len) memcpy(v->data, data, len);
    v->type = type;
    return RS_OK;
  }
  nd = (rs_u8 *)RS_MALLOC(len ? len : 1);
  if (!nd) return RS_E_NOMEM;
  if (len) memcpy(nd, data, len);
  if (v) RS_FREE(v->data);
  else {
    if (k->nvals == k->capvals) {
      rs_u32 nc = k->capvals ? k->capvals * 2 : 1;
      rs_val *nv = (rs_val *)RS_REALLOC(k->vals, nc * sizeof(rs_val));
      if (!nv) { RS_FREE(nd); return RS_E_NOMEM; }
      k->vals = nv; k->capvals = nc;
    }
    v = &k->vals[k->nvals];
    v->name = rs_dupn(name, nl);
    if (!v->name) { RS_FREE(nd); return RS_E_NOMEM; }
    k->nvals++;
  }
  v->type = type; v->len = len; v->data = nd;
  return RS_OK;
}

/* Liest neue Eintraege hinter rs_g.pos und wendet sie an. Unter Sperre. */
static int rs_sync(void)
{
  rs_cur cur;
  rs_u32 size, off, got;
  rs_u8 *buf;
  if (rs_g.io->fsize(rs_g.io->ctx, &size)) return RS_E_IO;
  if (size <= rs_g.pos) return RS_OK;
  got = size - rs_g.pos;
  buf = (rs_u8 *)RS_MALLOC(got);
  if (!buf) return RS_E_NOMEM;
  if (rs_g.io->fread(rs_g.io->ctx, rs_g.pos, buf, got)) { RS_FREE(buf); return RS_E_IO; }
  memset(&cur, 0, sizeof(cur));
  off = 0;
  while (off + 12 <= got) {
    rs_u32 len = rs_get32(buf + off);
    const rs_u8 *r;
    rs_u32 op, root, pl, q;
    const char *path;
    rs_key *k;
    int created;
    if (len < 12 || off + len > got) break;                 /* unvollstaendig */
    r = buf + off;
    if (rs_get32(r + len - 4) != len) break;                 /* beschaedigt   */
    op = r[4]; root = r[5]; pl = rs_get16(r + 6);
    q = 8;
    if (q + pl + 4 > len) break;
    path = (const char *)r + q; q += pl;
    pl = rs_cut((const rs_u8 *)path, pl);
    if (op == RS_OP_CREATE) {
      rs_u32 cl;
      if (q + 2 + 4 > len) break;
      cl = rs_get16(r + q); q += 2;
      if (q + cl + 4 > len) break;
      if (root < RS_NROOTS) {
        k = rs_goto(&cur, root, path, pl, 1, &created);
        cl = rs_cut(r + q, cl);
        if (k && created && cl && !k->cls) k->cls = rs_dupn((const char *)r + q, cl);
      }
    } else if (op == RS_OP_SETVAL || op == RS_OP_DELVAL) {
      rs_u32 nl, type = 0, dl = 0;
      const char *name;
      if (q + 2 + 4 > len) break;
      nl = rs_get16(r + q); q += 2;
      if (q + nl + 4 > len) break;
      name = (const char *)r + q; q += nl;
      nl = rs_cut((const rs_u8 *)name, nl);
      if (op == RS_OP_SETVAL) {
        if (q + 8 + 4 > len) break;
        type = rs_get32(r + q); dl = rs_get32(r + q + 4); q += 8;
        if (dl > len || q + dl + 4 > len) break;
        if (root < RS_NROOTS && (k = rs_goto(&cur, root, path, pl, 1, &created)) != 0)
          rs_set_valn(k, name, nl, type, r + q, dl);
      } else if (root < RS_NROOTS && (k = rs_goto(&cur, root, path, pl, 0, &created)) != 0) {
        char *z = rs_dupn(name, nl);
        if (z) { rs_del_val(k, z); RS_FREE(z); }
      }
    } else if (op == RS_OP_DELKEY) {
      if (root < RS_NROOTS && (k = rs_goto(&cur, root, path, pl, 0, &created)) != 0 && k->parent)
        rs_remove_kid(k->parent, k);
      cur.n = 0;                                             /* Gemerktes kann geloescht sein */
    }
    off += len;
  }
  rs_g.pos += off;
  RS_FREE(buf);
  return RS_OK;
}

/* 0 = Sperre gehalten (Aufrufer ruft rs_leave). Fehler = nichts gehalten.
 * Ein Lesefehler im Journal wird bewusst ignoriert: es wird mit dem
 * bisherigen Stand weitergearbeitet. */
static int rs_enter(void)
{
  rs_g.io->mutex_enter(rs_g.io->ctx);
  if (rs_g.depth++ == 0) {
    if (rs_g.io->file_lock(rs_g.io->ctx)) { rs_g.depth--; rs_g.io->mutex_leave(rs_g.io->ctx); return RS_E_IO; }
    rs_sync();
  }
  return RS_OK;
}

static void rs_leave(void)
{
  if (--rs_g.depth == 0) rs_g.io->file_unlock(rs_g.io->ctx);
  rs_g.io->mutex_leave(rs_g.io->ctx);
}

/* haengt einen Eintrag an die Datei an (Sperre gehalten, Journal aktuell) */
static int rs_log(rs_u32 op, rs_u32 root, const char *path, const char *name,
                  rs_u32 type, const rs_u8 *data, rs_u32 dlen, const char *cls)
{
  rs_u32 pl = (rs_u32)strlen(path), nl = name ? (rs_u32)strlen(name) : 0;
  rs_u32 cl = cls ? (rs_u32)strlen(cls) : 0, total, q;
  rs_u8 *b;
  int rc;
  if (pl > 65535 || nl > 65535 || cl > 65535) return RS_E_INVALID;
  total = 8 + pl + 4;
  if (op == RS_OP_CREATE) total += 2 + cl;
  else if (op == RS_OP_SETVAL) total += 2 + nl + 8 + dlen;
  else if (op == RS_OP_DELVAL) total += 2 + nl;
  b = (rs_u8 *)RS_MALLOC(total);
  if (!b) return RS_E_NOMEM;
  rs_put32(b, total); b[4] = (rs_u8)op; b[5] = (rs_u8)root; rs_put16(b + 6, pl);
  memcpy(b + 8, path, pl); q = 8 + pl;
  if (op == RS_OP_CREATE) { rs_put16(b + q, cl); q += 2; memcpy(b + q, cls ? cls : "", cl); q += cl; }
  else if (op == RS_OP_SETVAL || op == RS_OP_DELVAL) {
    rs_put16(b + q, nl); q += 2; memcpy(b + q, name ? name : "", nl); q += nl;
    if (op == RS_OP_SETVAL) {
      rs_put32(b + q, type); rs_put32(b + q + 4, dlen); q += 8;
      if (dlen) memcpy(b + q, data, dlen);
      q += dlen;
    }
  }
  rs_put32(b + q, total);
  /* beschaedigten Rest hinter pos abschneiden, dann anhaengen */
  {
    rs_u32 size;
    if (rs_g.io->fsize(rs_g.io->ctx, &size)) { RS_FREE(b); return RS_E_IO; }
    if (size > rs_g.pos && rs_g.io->ftrunc(rs_g.io->ctx, rs_g.pos)) { RS_FREE(b); return RS_E_IO; }
  }
  rc = rs_g.io->fwrite(rs_g.io->ctx, rs_g.pos, b, total) ? RS_E_IO : RS_OK;
  if (rc == RS_OK) rs_g.pos += total;
  RS_FREE(b);
  return rc;
}

/* ------------------------------------------------------------------ */
/* Handles                                                             */
/* ------------------------------------------------------------------ */

static int rs_is_handle(rs_u32 h) { return (h & RS_HANDLE_MASK) == RS_HANDLE_BASE; }

static rs_key *rs_h2k(rs_u32 h)
{
  rs_u32 i;
  if (!rs_is_handle(h)) return 0;
  i = h & 0xFFFFFF;
  if (i >= 1 && i <= RS_NROOTS) return rs_g.roots[i - 1];
  if (i < RS_FIRST_DYN || i >= rs_g.hcap) return 0;
  return rs_g.htab[i];                    /* kann 0 sein (geschlossen) */
}

static rs_u32 rs_newhandle(rs_key *k)
{
  rs_u32 i;
  for (i = RS_FIRST_DYN; i < rs_g.hcap; i++)
    if (!rs_g.htab[i]) break;
  if (i >= rs_g.hcap) {
    rs_u32 nc = rs_g.hcap ? rs_g.hcap * 2 : 256;
    rs_key **nt = (rs_key **)RS_REALLOC(rs_g.htab, nc * sizeof(rs_key *));
    if (!nt) return 0;
    memset(nt + rs_g.hcap, 0, (nc - rs_g.hcap) * sizeof(rs_key *));
    rs_g.htab = nt;
    i = rs_g.hcap ? rs_g.hcap : RS_FIRST_DYN;
    rs_g.hcap = nc;
  }
  rs_g.htab[i] = k;
  return RS_HANDLE_BASE | i;
}

/* ------------------------------------------------------------------ */
/* Start                                                               */
/* ------------------------------------------------------------------ */

/* 0 = ok. Bei rs_g.fresh = 1 (Journal neu oder Import nicht fertig) bleibt die
 * Sperre gehalten: der Aufrufer importiert die alte Registry und ruft danach
 * rs_import_done(). Andere Prozesse warten solange in rs_init an der Sperre.
 * Kopf: "ODREG001", u32 Version, u32 Flag (0 = Import laeuft, 1 = fertig). */
static int rs_init(const rs_io *io)
{
  rs_u32 size, r;
  rs_u8 hdr[16];
  memset(&rs_g, 0, sizeof(rs_g));
  rs_g.io = io;
  for (r = 0; r < RS_NROOTS; r++) {
    rs_g.roots[r] = rs_newkey("", 0, 0);
    if (!rs_g.roots[r]) return RS_E_NOMEM;
    rs_g.roots[r]->root = (int)r;
  }
  io->mutex_enter(io->ctx);
  if (io->file_lock(io->ctx)) { io->mutex_leave(io->ctx); return RS_E_IO; }
  if (io->fsize(io->ctx, &size)) { io->file_unlock(io->ctx); io->mutex_leave(io->ctx); return RS_E_IO; }
  if (size >= 16) {
    if (io->fread(io->ctx, 0, hdr, 16) || memcmp(hdr, "ODREG001", 8) != 0) {
      io->file_unlock(io->ctx); io->mutex_leave(io->ctx); return RS_E_IO;
    }
    if (rs_get32(hdr + 12) == 0) size = 0;            /* Import war abgebrochen */
  }
  if (size < 16) {
    memcpy(hdr, "ODREG001", 8); rs_put32(hdr + 8, 1); rs_put32(hdr + 12, 0);
    if (io->ftrunc(io->ctx, 0) || io->fwrite(io->ctx, 0, hdr, 16)) {
      io->file_unlock(io->ctx); io->mutex_leave(io->ctx); return RS_E_IO;
    }
    rs_g.fresh = 1;
    rs_g.pos = 16;
    rs_g.depth = 1;                                   /* Sperre bleibt gehalten */
    return RS_OK;
  }
  rs_g.pos = 16;
  r = (rs_u32)rs_sync();
  io->file_unlock(io->ctx);
  io->mutex_leave(io->ctx);
  return (int)r;
}

/* Import fertig: Flag setzen, Sperre freigeben */
static int rs_import_done(void)
{
  rs_u8 f[4];
  int rc;
  rs_put32(f, 1);
  rc = rs_g.io->fwrite(rs_g.io->ctx, 12, f, 4) ? RS_E_IO : RS_OK;
  rs_g.fresh = 0;
  rs_leave();
  return rc;
}

/* Fuer den Import: nach dem Vollimport nicht mehr "fresh" */
static int rs_is_fresh(void) { return rs_g.fresh; }

/* 552: das ganze Journal neu, nur mit dem heutigen Stand. buf = 0: nur Laenge
 * bestimmen. path: Puffer mit 65536 Bytes. Reihenfolge der Schluessel und Werte
 * bleibt. Liefert 0, wenn ein Pfad zu lang ist. */
static int rs_snapkey(rs_key *k, rs_u32 root, char *path, rs_u32 pl, rs_u8 *buf, rs_u32 *off)
{
  rs_u32 i, cl = k->cls ? (rs_u32)strlen(k->cls) : 0, l;
  if (cl > 65535) return 0;
  if (pl && (cl || !k->nvals)) {
    l = 8 + pl + 2 + cl + 4;
    if (buf) {
      rs_u8 *b = buf + *off;
      rs_put32(b, l); b[4] = RS_OP_CREATE; b[5] = (rs_u8)root; rs_put16(b + 6, pl);
      memcpy(b + 8, path, pl); rs_put16(b + 8 + pl, cl);
      if (cl) memcpy(b + 10 + pl, k->cls, cl);
      rs_put32(b + l - 4, l);
    }
    *off += l;
  }
  for (i = 0; i < k->nvals; i++) {
    rs_val *v = &k->vals[i];
    rs_u32 nl = (rs_u32)strlen(v->name);
    if (nl > 65535) return 0;
    l = 8 + pl + 2 + nl + 8 + v->len + 4;
    if (buf) {
      rs_u8 *b = buf + *off;
      rs_put32(b, l); b[4] = RS_OP_SETVAL; b[5] = (rs_u8)root; rs_put16(b + 6, pl);
      b += 8; memcpy(b, path, pl); b += pl;
      rs_put16(b, nl); b += 2; memcpy(b, v->name, nl); b += nl;
      rs_put32(b, v->type); rs_put32(b + 4, v->len); b += 8;
      if (v->len) memcpy(b, v->data, v->len);
      rs_put32(b + v->len, l);
    }
    *off += l;
  }
  for (i = 0; i < k->nkids; i++) {
    rs_key *c = k->kids[i];
    rs_u32 n = (rs_u32)strlen(c->name), p = pl;
    if (pl + 1 + n > 65535) return 0;
    if (p) path[p++] = '\\';
    memcpy(path + p, c->name, n);
    if (!rs_snapkey(c, root, path, p + n, buf, off)) return 0;
  }
  return 1;
}

static rs_u32 rs_snapshot(rs_u8 *buf)
{
  rs_u32 off = 16, r;
  char *path = (char *)RS_MALLOC(65536);
  if (!path) return 0;
  if (buf) { memcpy(buf, "ODREG001", 8); rs_put32(buf + 8, 1); rs_put32(buf + 12, 1); }
  for (r = 0; r < RS_NROOTS; r++)
    if (!rs_snapkey(rs_g.roots[r], r, path, 0, buf, &off)) { off = 0; break; }
  RS_FREE(path);
  return off;
}

/* ------------------------------------------------------------------ */
/* Oeffentliche Operationen (Handles als rs_u32)                       */
/* ------------------------------------------------------------------ */

static int rs_chk(rs_u32 h, rs_key **out)
{
  rs_key *k = rs_h2k(h);
  if (!k) return RS_E_HANDLE;
  if (k->dead) return RS_E_KEYDELETED;
  *out = k;
  return RS_OK;
}

static int rs_open(rs_u32 h, const char *sub, rs_u32 *out)
{
  rs_key *k, *c; int rc, err;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    c = rs_walk(k, sub, 0, 0, &err);
    if (!c) rc = err;
    else if (!c->parent) *out = RS_HANDLE_BASE | (rs_u32)(c->root + 1);
    else { rs_u32 nh = rs_newhandle(c); if (!nh) rc = RS_E_NOMEM; else *out = nh; }
  }
  rs_leave();
  return rc;
}

static int rs_create(rs_u32 h, const char *sub, const char *cls, rs_u32 *out, rs_u32 *disp)
{
  rs_key *k, *c; int rc, err, created = 0;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    c = rs_walk(k, sub, 1, &created, &err);
    if (!c) rc = err;
    else {
      if (created) {
        rs_u32 plen = rs_pathlen(c);
        char *pth = (char *)RS_MALLOC(plen + 1);
        if (!pth) rc = RS_E_NOMEM;
        else {
          rs_fillpath(c, pth, plen);
          if (cls && *cls && !c->cls) c->cls = rs_dupn(cls, (rs_u32)strlen(cls));
          rc = rs_log(RS_OP_CREATE, (rs_u32)c->root, pth, 0, 0, 0, 0, (cls && *cls) ? cls : 0);
          RS_FREE(pth);
        }
      }
      if (!rc) {
        if (!c->parent) *out = RS_HANDLE_BASE | (rs_u32)(c->root + 1);
        else { rs_u32 nh = rs_newhandle(c); if (!nh) rc = RS_E_NOMEM; else *out = nh; }
        if (!rc && disp) *disp = created ? RS_CREATED_NEW : RS_OPENED_EXIST;
      }
    }
  }
  rs_leave();
  return rc;
}

static int rs_close(rs_u32 h)
{
  rs_u32 i;
  if (!rs_is_handle(h)) return RS_E_HANDLE;
  i = h & 0xFFFFFF;
  if (i >= 1 && i <= RS_NROOTS) return RS_OK;
  rs_g.io->mutex_enter(rs_g.io->ctx);
  if (i < RS_FIRST_DYN || i >= rs_g.hcap || !rs_g.htab[i]) {
    rs_g.io->mutex_leave(rs_g.io->ctx);
    return RS_E_HANDLE;
  }
  rs_g.htab[i] = 0;
  rs_g.io->mutex_leave(rs_g.io->ctx);
  return RS_OK;
}

static int rs_keypath(rs_key *k, char **out)
{
  rs_u32 plen = rs_pathlen(k);
  char *pth = (char *)RS_MALLOC(plen + 1);
  if (!pth) return RS_E_NOMEM;
  rs_fillpath(k, pth, plen);
  *out = pth;
  return RS_OK;
}

static int rs_setvalue(rs_u32 h, const char *name, rs_u32 type, const rs_u8 *data, rs_u32 len)
{
  rs_key *k; int rc; char *pth = 0;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc && !data && len) rc = RS_E_INVALID;
  if (!rc) {
    /* 552: derselbe Wert steht schon da - nichts anhaengen. Jeder Programmstart schreibt
     * Zeitzone, Prozessor usw. neu, Office zaehlt endlos: 45 von 72 MB waren solche Eintraege. */
    rs_val *v = rs_find_val(k, name);
    if (v && v->type == type && v->len == len && (!len || memcmp(v->data, data, len) == 0)) {
      rs_leave();
      return RS_OK;
    }
  }
  if (!rc) rc = rs_set_val(k, name, type, data, len);
  if (!rc) rc = rs_keypath(k, &pth);
  if (!rc) { rc = rs_log(RS_OP_SETVAL, (rs_u32)k->root, pth, name ? name : "", type, data, len, 0); RS_FREE(pth); }
  rs_leave();
  return rc;
}

static int rs_deletevalue(rs_u32 h, const char *name)
{
  rs_key *k; int rc; char *pth = 0;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) rc = rs_del_val(k, name);
  if (!rc) rc = rs_keypath(k, &pth);
  if (!rc) { rc = rs_log(RS_OP_DELVAL, (rs_u32)k->root, pth, name ? name : "", 0, 0, 0, 0); RS_FREE(pth); }
  rs_leave();
  return rc;
}

static int rs_deletekey(rs_u32 h, const char *sub)
{
  rs_key *k, *c; int rc, err; char *pth = 0;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    c = rs_walk(k, sub, 0, 0, &err);
    if (!c) rc = err;
    else if (!c->parent) rc = RS_E_ACCESS;
    else {
      rc = rs_keypath(c, &pth);
      if (!rc) {
        rc = rs_log(RS_OP_DELKEY, (rs_u32)c->root, pth, 0, 0, 0, 0, 0);
        if (!rc) rs_remove_kid(c->parent, c);
        RS_FREE(pth);
      }
    }
  }
  rs_leave();
  return rc;
}

/* name: Puffer mit bufsize Bytes (inkl. NUL); *outlen = Laenge ohne NUL */
static int rs_enumkey(rs_u32 h, rs_u32 idx, char *name, rs_u32 bufsize, rs_u32 *outlen,
                      char *cls, rs_u32 clssize, rs_u32 *clslen)
{
  rs_key *k; int rc;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    if (idx >= k->nkids) rc = RS_E_NOMORE;
    else {
      rs_key *c = k->kids[idx];
      rs_u32 n = (rs_u32)strlen(c->name);
      if (outlen) *outlen = n;
      if (name) {
        if (n + 1 > bufsize) rc = RS_E_MOREDATA;
        else memcpy(name, c->name, n + 1);
      }
      if (!rc && cls && clssize) {
        rs_u32 cn = c->cls ? (rs_u32)strlen(c->cls) : 0;
        if (cn + 1 > clssize) cn = clssize - 1;
        if (cn) memcpy(cls, c->cls, cn);
        cls[cn] = 0;
        if (clslen) *clslen = cn;
      } else if (!rc && clslen) *clslen = c->cls ? (rs_u32)strlen(c->cls) : 0;
    }
  }
  rs_leave();
  return rc;
}

static int rs_enumvalue(rs_u32 h, rs_u32 idx, char *name, rs_u32 namesize, rs_u32 *namelen,
                        rs_u32 *type, rs_u8 *data, rs_u32 *datalen)
{
  rs_key *k; int rc;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    if (idx >= k->nvals) rc = RS_E_NOMORE;
    else {
      rs_val *v = &k->vals[idx];
      rs_u32 n = (rs_u32)strlen(v->name);
      if (type) *type = v->type;
      if (namelen) *namelen = n;
      if (n + 1 > namesize) rc = RS_E_MOREDATA;
      else if (name) memcpy(name, v->name, n + 1);
      if (!rc && datalen) {
        if (data && *datalen < v->len) rc = RS_E_MOREDATA;
        else if (data && v->len) memcpy(data, v->data, v->len);
        *datalen = v->len;
      }
    }
  }
  rs_leave();
  return rc;
}

/* Win32-Semantik: data==NULL -> nur Groesse; zu klein -> MOREDATA + Groesse */
static int rs_queryvalue(rs_u32 h, const char *name, rs_u32 *type, rs_u8 *data, rs_u32 *len)
{
  rs_key *k; int rc; rs_val *v;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    v = rs_find_val(k, name);
    if (!v) rc = RS_E_NOTFOUND;
    else if (data && !len) rc = RS_E_INVALID;
    else {
      if (type) *type = v->type;
      if (len) {
        if (data && *len < v->len) rc = RS_E_MOREDATA;
        else if (data && v->len) memcpy(data, v->data, v->len);
        *len = v->len;
      }
    }
  }
  rs_leave();
  return rc;
}

static int rs_queryinfo(rs_u32 h, rs_u32 *nsub, rs_u32 *maxsub, rs_u32 *maxcls,
                        rs_u32 *nval, rs_u32 *maxvname, rs_u32 *maxvdata)
{
  rs_key *k; int rc; rs_u32 i, a = 0, b = 0, c = 0, d = 0;
  if ((rc = rs_enter())) return rc;
  rc = rs_chk(h, &k);
  if (!rc) {
    for (i = 0; i < k->nkids; i++) {
      rs_u32 n = (rs_u32)strlen(k->kids[i]->name);
      rs_u32 cn = k->kids[i]->cls ? (rs_u32)strlen(k->kids[i]->cls) : 0;
      if (n > a) a = n;
      if (cn > b) b = cn;
    }
    for (i = 0; i < k->nvals; i++) {
      rs_u32 n = (rs_u32)strlen(k->vals[i].name);
      if (n > c) c = n;
      if (k->vals[i].len > d) d = k->vals[i].len;
    }
    if (nsub) *nsub = k->nkids;
    if (maxsub) *maxsub = a;
    if (maxcls) *maxcls = b;
    if (nval) *nval = k->nvals;
    if (maxvname) *maxvname = c;
    if (maxvdata) *maxvdata = d;
  }
  rs_leave();
  return rc;
}

#endif /* ODIN_REGSTORE_H */
