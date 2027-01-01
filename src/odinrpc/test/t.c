/* t.exe        = client, starts "t.exe s" as the server */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <stdio.h>
#include "../orpc.h"
/* the versions in ODINRPC.DLL, not those of ole32 */
#define X(ret,name,args) typedef ret (WINAPI *t_##name) args; static t_##name x##name;
X(HRESULT,OleCreate,(REFCLSID,REFIID,DWORD,FORMATETC*,IOleClientSite*,IStorage*,void**))
X(HRESULT,OleLoad,(IStorage*,REFIID,IOleClientSite*,void**))
X(BOOL,OleIsRunning,(IOleObject*))
X(HRESULT,CreateOleAdviseHolder,(IOleAdviseHolder**))
X(HRESULT,CreateDataAdviseHolder,(IDataAdviseHolder**))
static const CLSID cls = {0x12345678,1,2,{1,2,3,4,5,6,7,8}};
static int fails; static HANDLE con; static const char *who;
static volatile int line; static char res[300];
static void P(const char *f, ...) { char b[600]; va_list a; DWORD n; int l=wsprintfA(b,"%s ",who); va_start(a,f); l+=vsnprintf(b+l,500,f,a); va_end(a); b[l++]='\n'; WriteFile(con,b,l,&n,0); if(res[0]){HANDLE h=CreateFileA(res,GENERIC_WRITE,3,0,OPEN_ALWAYS,0,0); if(h!=INVALID_HANDLE_VALUE){SetFilePointer(h,0,0,FILE_END); WriteFile(h,b,l,&n,0); CloseHandle(h);}} }
#define T(x) do { line=__LINE__; if(!(x)) { fails++; P("FEHLER Zeile %d: %s", __LINE__, #x); } } while(0)
#define OK(x) do { HRESULT hr_; line=__LINE__; hr_=(x); if(FAILED(hr_)) { fails++; P("FEHLER Zeile %d: %s = %08lx", __LINE__, #x, hr_); } } while(0)
static DWORD mainTid;
/* ---------------- server object ---------------- */
typedef struct { IOleObjectVtbl *v; IDataObjectVtbl *d; IPersistStorageVtbl *p; LONG refs; IOleClientSite *site; IAdviseSink *sink; WCHAR host[64]; IOleAdviseHolder *oh; IDataAdviseHolder *dh; int loaded; } SO;
static int live; static int width=12700;
#define S0(i) ((SO*)(i))
#define S1(i) ((SO*)((char*)(i)-4))
#define S2(i) ((SO*)((char*)(i)-8))
static HRESULT qi(SO *s, REFIID r, void **pp) { *pp=0; if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IOleObject)) *pp=&s->v; else if(IsEqualIID(r,&IID_IDataObject)) *pp=&s->d; else if(IsEqualIID(r,&IID_IPersistStorage)||IsEqualIID(r,&IID_IPersist)) *pp=&s->p; else if(IsEqualIID(r,&IID_IOleInPlaceObject)) *pp=&s->v; if(!*pp) return E_NOINTERFACE; s->refs++; return S_OK; }
static ULONG rel(SO *s) { if(--s->refs) return s->refs; if(s->site) IOleClientSite_Release(s->site); if(s->sink) IAdviseSink_Release(s->sink); if(s->oh) IOleAdviseHolder_Release(s->oh); if(s->dh) IDataAdviseHolder_Release(s->dh); live--; P("Objekt zerstoert"); HeapFree(GetProcessHeap(),0,s); if(!live) PostQuitMessage(0); return 0; }
static HRESULT WINAPI oQI(IOleObject*i,REFIID r,void**p){return qi(S0(i),r,p);} static ULONG WINAPI oA(IOleObject*i){return ++S0(i)->refs;} static ULONG WINAPI oR(IOleObject*i){return rel(S0(i));}
static HRESULT WINAPI oSetSite(IOleObject*i,IOleClientSite*c){SO*s=S0(i); T(GetCurrentThreadId()==mainTid); if(s->site)IOleClientSite_Release(s->site); s->site=c; if(c) IOleClientSite_AddRef(c); return S_OK;}
static HRESULT WINAPI oGetSite(IOleObject*i,IOleClientSite**c){*c=S0(i)->site; if(*c) IOleClientSite_AddRef(*c); return S_OK;}
static HRESULT WINAPI oHost(IOleObject*i,LPCOLESTR a,LPCOLESTR b){T(!lstrcmpW(a,L"Word \x00e4\x20ac")); T(b==NULL); lstrcpyW(S0(i)->host,a); return S_OK;}
static HRESULT WINAPI oClose(IOleObject*i,DWORD o){SO*s=S0(i); if(s->site){OK(IOleClientSite_SaveObject(s->site)); if(s->oh){IOleAdviseHolder_SendOnSave(s->oh);IOleAdviseHolder_SendOnClose(s->oh);} OK(IOleClientSite_OnShowWindow(s->site,FALSE));} return S_OK;}
static HRESULT WINAPI oSetMk(IOleObject*i,DWORD w,IMoniker*m){return S_OK;} static HRESULT WINAPI oGetMk(IOleObject*i,DWORD a,DWORD w,IMoniker**m){*m=0;return E_FAIL;}
static HRESULT WINAPI oInit(IOleObject*i,IDataObject*d,BOOL c,DWORD r){return S_FALSE;} static HRESULT WINAPI oClip(IOleObject*i,DWORD r,IDataObject**d){return OLE_E_NOCONNECTION;}
static HRESULT WINAPI oVerb(IOleObject*i,LONG v,LPMSG m,IOleClientSite*c,LONG x,HWND h,LPCRECT r){
  if(v==-5){ SO*q=S0(i); width+=1000; if(q->dh) OK(IDataAdviseHolder_SendOnDataChange(q->dh,(IDataObject*)&q->d,0,0)); return S_OK; }
  if(v==-6) return S0(i)->loaded; 
  SO*s=S0(i); FORMATETC f={CF_TEXT,0,DVASPECT_CONTENT,-1,TYMED_HGLOBAL}; STGMEDIUM g; IOleInPlaceSite *ip=(void*)1;
  T(v==-1); T(r&&r->right==300); T(h==0);
  OK(IOleClientSite_ShowObject(c));
  T(IOleClientSite_QueryInterface(c,&IID_IOleInPlaceSite,(void**)&ip)==E_NOINTERFACE && !ip);
  if(s->sink){ char*q; g.tymed=TYMED_HGLOBAL; g.pUnkForRelease=0; g.hGlobal=GlobalAlloc(GMEM_MOVEABLE,20); q=GlobalLock(g.hGlobal); lstrcpyA(q,"geaendert"); GlobalUnlock(g.hGlobal); IAdviseSink_OnDataChange(s->sink,&f,&g); GlobalFree(g.hGlobal); }
  return S_OK;}
static HRESULT WINAPI oEnumV(IOleObject*i,IEnumOLEVERB**e){*e=0;return OLE_S_USEREG;} static HRESULT WINAPI oUpd(IOleObject*i){return S_OK;} static HRESULT WINAPI oUp(IOleObject*i){return S_FALSE;}
static HRESULT WINAPI oCls(IOleObject*i,CLSID*c){*c=cls;return S_OK;}
static HRESULT WINAPI oType(IOleObject*i,DWORD f,LPOLESTR*p){*p=CoTaskMemAlloc(60);lstrcpyW(*p,L"Diagramm \x00fc");return S_OK;}
static HRESULT WINAPI oSetE(IOleObject*i,DWORD a,SIZEL*s){return S_OK;} static HRESULT WINAPI oGetE(IOleObject*i,DWORD a,SIZEL*s){s->cx=12700;s->cy=7600;return a==DVASPECT_ICON?DV_E_DVASPECT:S_OK;}
static HRESULT WINAPI oAdv(IOleObject*i,IAdviseSink*s,DWORD*c){SO*o=S0(i); if(!o->oh) OK(xCreateOleAdviseHolder(&o->oh)); return IOleAdviseHolder_Advise(o->oh,s,c);} static HRESULT WINAPI oUna(IOleObject*i,DWORD c){SO*o=S0(i); return o->oh?IOleAdviseHolder_Unadvise(o->oh,c):E_FAIL;} static HRESULT WINAPI oEA(IOleObject*i,IEnumSTATDATA**e){*e=0;return E_NOTIMPL;}
static HRESULT WINAPI oMisc(IOleObject*i,DWORD a,DWORD*s){*s=0x11;return S_OK;} static HRESULT WINAPI oCol(IOleObject*i,LOGPALETTE*p){return E_NOTIMPL;}
static IOleObjectVtbl ov={oQI,oA,oR,oSetSite,oGetSite,oHost,oClose,oSetMk,oGetMk,oInit,oClip,oVerb,oEnumV,oUpd,oUp,oCls,oType,oSetE,oGetE,oAdv,oUna,oEA,oMisc,oCol};
static HRESULT WINAPI dQI(IDataObject*i,REFIID r,void**p){return qi(S1(i),r,p);} static ULONG WINAPI dA(IDataObject*i){return ++S1(i)->refs;} static ULONG WINAPI dR(IDataObject*i){return rel(S1(i));}
static HRESULT WINAPI dGet(IDataObject*i,FORMATETC*f,STGMEDIUM*m){ m->pUnkForRelease=0;
  if(f->cfFormat==CF_METAFILEPICT){HDC h=CreateMetaFileA(0); METAFILEPICT*p; SetMapMode(h,MM_ANISOTROPIC); SetWindowOrgEx(h,0,0,0); SetWindowExtEx(h,100,50,0); SelectObject(h,GetStockObject(BLACK_BRUSH)); Rectangle(h,10,10,90,40); m->tymed=TYMED_MFPICT; m->hMetaFilePict=GlobalAlloc(GMEM_MOVEABLE,sizeof(*p)); p=GlobalLock(m->hMetaFilePict); p->mm=MM_ANISOTROPIC;p->xExt=width;p->yExt=7600;p->hMF=CloseMetaFile(h); GlobalUnlock(m->hMetaFilePict); return S_OK;}
  if(f->cfFormat==RegisterClipboardFormatA("Odin Test")){ char*q; int k; m->tymed=TYMED_HGLOBAL; m->hGlobal=GlobalAlloc(GMEM_MOVEABLE,300000); q=GlobalLock(m->hGlobal); for(k=0;k<300000;k++)q[k]=(char)(k*7); GlobalUnlock(m->hGlobal); return S_OK;}
  return DV_E_FORMATETC;}
static HRESULT WINAPI dGetH(IDataObject*i,FORMATETC*f,STGMEDIUM*m){return E_NOTIMPL;} static HRESULT WINAPI dQ(IDataObject*i,FORMATETC*f){return f->cfFormat==CF_METAFILEPICT?S_OK:DV_E_FORMATETC;}
static HRESULT WINAPI dC(IDataObject*i,FORMATETC*a,FORMATETC*b){return E_NOTIMPL;} static HRESULT WINAPI dSet(IDataObject*i,FORMATETC*f,STGMEDIUM*m,BOOL r){return E_NOTIMPL;}
static HRESULT WINAPI dEnum(IDataObject*i,DWORD d,IEnumFORMATETC**e){*e=0;return OLE_S_USEREG;}
static HRESULT WINAPI dAdv(IDataObject*i,FORMATETC*f,DWORD a,IAdviseSink*s,DWORD*c){SO*o=S1(i); if(f->cfFormat!=CF_BITMAP){ if(!o->dh) OK(xCreateDataAdviseHolder(&o->dh)); return IDataAdviseHolder_Advise(o->dh,i,f,a,s,c); } o->sink=s;IAdviseSink_AddRef(s);*c=9;return S_OK;} static HRESULT WINAPI dUn(IDataObject*i,DWORD c){SO*o=S1(i); if(c!=9&&o->dh) return IDataAdviseHolder_Unadvise(o->dh,c); if(o->sink)IAdviseSink_Release(o->sink);o->sink=0;return S_OK;} static HRESULT WINAPI dE(IDataObject*i,IEnumSTATDATA**e){*e=0;return OLE_E_ADVISENOTSUPPORTED;}
static IDataObjectVtbl dv={dQI,dA,dR,dGet,dGetH,dQ,dC,dSet,dEnum,dAdv,dUn,dE};
static HRESULT WINAPI pQI(IPersistStorage*i,REFIID r,void**p){return qi(S2(i),r,p);} static ULONG WINAPI pA(IPersistStorage*i){return ++S2(i)->refs;} static ULONG WINAPI pR(IPersistStorage*i){return rel(S2(i));}
static HRESULT WINAPI pCls(IPersistStorage*i,CLSID*c){*c=cls;return S_OK;} static HRESULT WINAPI pDirty(IPersistStorage*i){return S_FALSE;}
static HRESULT WINAPI pInit(IPersistStorage*i,IStorage*s){return s?S_OK:E_POINTER;} static HRESULT WINAPI pLoad(IPersistStorage*i,IStorage*s){IStream*t; HRESULT hr; OK(hr=IStorage_OpenStream(s,L"Workbook",0,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&t)); if(SUCCEEDED(hr)){S2(i)->loaded=77; IStream_Release(t);} return hr;}
static HRESULT WINAPI pSave(IPersistStorage*i,IStorage*g,BOOL same){IStream*t; ULONG n; char b[9000]; int k; HRESULT hr; for(k=0;k<9000;k++)b[k]=k; OK(hr=IStorage_CreateStream(g,L"Workbook",STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,0,0,&t)); if(FAILED(hr))return hr; OK(IStream_Write(t,b,9000,&n)); T(n==9000); IStream_Release(t); return S_OK;}
static HRESULT WINAPI pDone(IPersistStorage*i,IStorage*s){return S_OK;} static HRESULT WINAPI pHands(IPersistStorage*i){return S_OK;}
static IPersistStorageVtbl pv={pQI,pA,pR,pCls,pDirty,pInit,pLoad,pSave,pDone,pHands};
static HRESULT WINAPI fQI(IClassFactory*i,REFIID r,void**p){if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IClassFactory)){*p=i;return S_OK;}*p=0;return E_NOINTERFACE;} static ULONG WINAPI fA(IClassFactory*i){return 2;} static ULONG WINAPI fR(IClassFactory*i){return 1;}
static HRESULT WINAPI fNew(IClassFactory*i,IUnknown*o,REFIID r,void**p){SO*s=HeapAlloc(GetProcessHeap(),8,sizeof(*s));HRESULT h; T(GetCurrentThreadId()==mainTid); s->v=&ov;s->d=&dv;s->p=&pv;s->refs=1;live++; h=qi(s,r,p); rel(s); return h;} static HRESULT WINAPI fL(IClassFactory*i,BOOL l){return S_OK;}
static IClassFactoryVtbl fv={fQI,fA,fR,fNew,fL}; static IClassFactory fac={&fv};
/* ---------------- client side objects ---------------- */
static int nShow,nSave,nWin,nChg,siteRefs=1,sinkRefs=1;
static IPersistStorage *cps; static IStorage *cstg;
static HRESULT WINAPI cQI(IOleClientSite*i,REFIID r,void**p){if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IOleClientSite)||IsEqualIID(r,&IID_IOleInPlaceSite)){*p=i;siteRefs++;return S_OK;}*p=0;return E_NOINTERFACE;} static ULONG WINAPI cA(IOleClientSite*i){return ++siteRefs;} static ULONG WINAPI cR(IOleClientSite*i){return --siteRefs;}
static HRESULT WINAPI cSave(IOleClientSite*i){nSave++; T(GetCurrentThreadId()==mainTid); if(!cps) return S_OK; OK(IPersistStorage_Save(cps,cstg,TRUE)); return S_OK;} static HRESULT WINAPI cMk(IOleClientSite*i,DWORD a,DWORD b,IMoniker**m){*m=0;return E_FAIL;} static HRESULT WINAPI cCont(IOleClientSite*i,IOleContainer**c){*c=0;return E_NOINTERFACE;}
static HRESULT WINAPI cShow(IOleClientSite*i){nShow++;return S_OK;} static HRESULT WINAPI cWin(IOleClientSite*i,BOOL s){nWin++;return S_OK;} static HRESULT WINAPI cReq(IOleClientSite*i){return E_NOTIMPL;}
static IOleClientSiteVtbl cv={cQI,cA,cR,cSave,cMk,cCont,cShow,cWin,cReq}; static IOleClientSite site={&cv};
static HRESULT WINAPI aQI(IAdviseSink*i,REFIID r,void**p){if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IAdviseSink)){*p=i;sinkRefs++;return S_OK;}*p=0;return E_NOINTERFACE;} static ULONG WINAPI aA(IAdviseSink*i){return ++sinkRefs;} static ULONG WINAPI aR(IAdviseSink*i){return --sinkRefs;}
static void WINAPI aD(IAdviseSink*i,FORMATETC*f,STGMEDIUM*m){nChg++; T(f->cfFormat==CF_TEXT&&m->tymed==TYMED_HGLOBAL&&!lstrcmpA(GlobalLock(m->hGlobal),"geaendert"));} static void WINAPI aV(IAdviseSink*i,DWORD a,LONG l){} static void WINAPI aM(IAdviseSink*i,IMoniker*m){} static void WINAPI aS(IAdviseSink*i){} static void WINAPI aC(IAdviseSink*i){}
static IAdviseSinkVtbl av={aQI,aA,aR,aD,aV,aM,aS,aC}; static IAdviseSink sink={&av};

static HANDLE srv;
static void pump(DWORD ms){MSG m; DWORD t0=GetTickCount(); do { while(PeekMessageA(&m,0,0,0,PM_REMOVE)) DispatchMessageA(&m); Sleep(10);} while(GetTickCount()-t0<ms);}
/* like Word: an embedded object in a document, with its picture kept in the file */
static int cached(IUnknown*o,int*w){ IDataObject*d; FORMATETC f={CF_METAFILEPICT,0,DVASPECT_CONTENT,-1,TYMED_MFPICT}; STGMEDIUM g; HRESULT hr; METAFILEPICT*p; memset(&g,0,sizeof(g)); *w=0; if(FAILED(IUnknown_QueryInterface(o,&IID_IDataObject,(void**)&d))) return -1; hr=IDataObject_GetData(d,&f,&g); if(SUCCEEDED(hr)){p=GlobalLock(g.hMetaFilePict); if(p){*w=p->xExt; if(!p->hMF||GetMetaFileBitsEx(p->hMF,0,0)<=18) hr=E_FAIL;} GlobalUnlock(g.hMetaFilePict); ReleaseStgMedium(&g);} IDataObject_Release(d); return hr; }
static void doc(void)
{
  ILockBytes*lb; IStorage*top,*sub; IOleObject*o=0; IViewObject2*v; HRESULT hr; SIZEL sz; HDC dc; HBITMAP bm; RECT r={0,0,200,100}; RECTL rl={0,0,200,100}; int w; IOleCache*c; IEnumOLEVERB*ev; OLEVERB vb; ULONG n; LPOLESTR s; DWORD st;
  nSave=nWin=nShow=0;
  CreateILockBytesOnHGlobal(0,TRUE,&lb); OK(StgCreateDocfileOnILockBytes(lb,STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,&top)); OK(IStorage_CreateStorage(top,L"Objekt",STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,0,&sub));
  OK(hr=xOleCreate(&cls,&IID_IOleObject,OLERENDER_DRAW,0,&site,sub,(void**)&o)); if(FAILED(hr)||!o) return;
  P("Objekt im Dokument"); pump(300);
  OK(cached((IUnknown*)o,&w)); T(w==12700);
  OK(IOleObject_QueryInterface(o,&IID_IViewObject2,(void**)&v)); OK(IViewObject2_GetExtent(v,DVASPECT_CONTENT,-1,0,&sz)); T(sz.cx==12700&&sz.cy==7600);
  dc=CreateCompatibleDC(0); bm=CreateBitmap(200,100,1,1,0); SelectObject(dc,bm); PatBlt(dc,0,0,200,100,WHITENESS); OK(IViewObject2_Draw(v,DVASPECT_CONTENT,-1,0,0,0,dc,&rl,0,0,0)); { int x,y,k=0; for(y=0;y<100;y++)for(x=0;x<200;x++)k+=GetPixel(dc,x,y)==0; T(k>50); P("Bild gezeichnet, %d Punkte",k); } IViewObject2_Release(v);
  OK(IOleObject_GetUserType(o,USERCLASSTYPE_FULL,&s)); CoTaskMemFree(s); OK(IOleObject_GetMiscStatus(o,DVASPECT_CONTENT,&st)); T(st==17);
  OK(IOleObject_EnumVerbs(o,&ev)); T(IEnumOLEVERB_Next(ev,1,&vb,&n)==S_OK && !lstrcmpW(vb.lpszVerbName,L"&Bearbeiten")); IEnumOLEVERB_Release(ev);
  OK(IOleObject_SetHostNames(o,L"Word \x00e4\x20ac",0)); OK(IOleObject_DoVerb(o,-5,0,&site,0,0,&r)); pump(300); OK(cached((IUnknown*)o,&w)); T(w==13700); P("Aenderung angekommen: %d",w);
  OK(IOleObject_QueryInterface(o,&IID_IPersistStorage,(void**)&cps)); cstg=sub; OK(IOleObject_Close(o,OLECLOSE_SAVEIFDIRTY)); pump(300); T(nSave==1);
  OK(OleSave(cps,sub,TRUE)); OK(IPersistStorage_SaveCompleted(cps,0)); IPersistStorage_Release(cps); cps=0; OK(IOleObject_SetClientSite(o,0)); n=IOleObject_Release(o); T(n==0); IStorage_Release(sub); pump(800);
  P("Gespeichert und geschlossen");
  OK(IStorage_OpenStorage(top,L"Objekt",0,STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,0,&sub)); OK(hr=xOleLoad(sub,&IID_IOleObject,&site,(void**)&o)); if(FAILED(hr)||!o) return;
  T(!xOleIsRunning(o)); OK(cached((IUnknown*)o,&w)); T(w==13700); P("Bild aus der Datei: %d",w);
  OK(IOleObject_SetHostNames(o,L"Word \x00e4\x20ac",0)); T(IOleObject_DoVerb(o,-6,0,&site,0,0,&r)==77); T(xOleIsRunning(o)); P("Objekt wieder geoeffnet");
  OK(IOleObject_Close(o,OLECLOSE_NOSAVE)); pump(300); OK(IOleObject_SetClientSite(o,0)); n=IOleObject_Release(o); T(n==0); IStorage_Release(sub); IStorage_Release(top); T(siteRefs==1);
}
static DWORD WINAPI dog(void *p) { int i; for(i=0;i<60;i++) Sleep(1000); P("HAENGT nach Zeile %d",line); if(srv) TerminateProcess(srv,77); ExitProcess(77); return 0; }
int WINAPI WinMain(HINSTANCE h,HINSTANCE q,LPSTR cmd,int show)
{
  MSG m; DWORD ck,t0,n; IClassFactory*cf=0; IOleObject*o=0; IDataObject*d=0; IUnknown*u=0,*u2=0; SIZEL sz; LPOLESTR s; HRESULT hr; FORMATETC f={CF_METAFILEPICT,0,DVASPECT_CONTENT,-1,TYMED_MFPICT}; STGMEDIUM g; RECT r={0,0,300,200};
  ILockBytes*lb; IStream*st; int i; char big[9000]; IOleInPlaceObject*ip; CLSID c;
  STARTUPINFOA si={sizeof(si)}; PROCESS_INFORMATION pi; char me[300];
  con=GetStdHandle(STD_OUTPUT_HANDLE); mainTid=GetCurrentThreadId(); OleInitialize(0);
  { HMODULE hm=GetModuleHandleA("ODINRPC.DLL"); 
#define Y(n) x##n=(t_##n)GetProcAddress(hm,#n);
  Y(OleCreate) Y(OleLoad) Y(OleIsRunning) Y(CreateOleAdviseHolder) Y(CreateDataAdviseHolder) }
  if(GetEnvironmentVariableA("ODIN_TRACE",res,280)) lstrcatA(res,".txt");
  CreateThread(0,0,dog,0,0,&n);
  if(strstr(cmd,"-Embedding")){ who="[Server]"; OK(OrpcRegisterClass(&cls,(IUnknown*)&fac,REGCLS_MULTIPLEUSE,&ck)); while(GetMessageA(&m,0,0,0)>0)DispatchMessageA(&m); OK(OrpcRevokeClass(ck)); P("Ende, Fehler: %d",fails); ExitProcess(fails); }
  who="[Client]"; GetModuleFileNameA(0,me,260);
  { static const char *k[]={"CLSID\\{12345678-0001-0002-0102-030405060708}","CLSID\\{12345678-0001-0002-0102-030405060708}\\LocalServer32","CLSID\\{12345678-0001-0002-0102-030405060708}\\AuxUserType\\2","CLSID\\{12345678-0001-0002-0102-030405060708}\\MiscStatus","CLSID\\{12345678-0001-0002-0102-030405060708}\\Verb\\0"}; const char *v[]={"Odin COM-Test",me,"Test","17","&Bearbeiten,0,2"}; for(i=0;i<5;i++) T(RegSetValueA(HKEY_CLASSES_ROOT,k[i],REG_SZ,v[i],lstrlenA(v[i]))==0); }
  OK(hr=OrpcGetServer(&cls,&IID_IClassFactory,(void**)&cf)); if(FAILED(hr)) ExitProcess(99);
  OK(hr=IClassFactory_CreateInstance(cf,0,&IID_IOleObject,(void**)&o)); if(FAILED(hr)) ExitProcess(98);
  P("Objekt da");
  OK(IOleObject_SetClientSite(o,&site)); OK(IOleObject_SetHostNames(o,L"Word \x00e4\x20ac",0));
  OK(IOleObject_GetExtent(o,DVASPECT_CONTENT,&sz)); T(sz.cx==12700&&sz.cy==7600); T(IOleObject_GetExtent(o,DVASPECT_ICON,&sz)==DV_E_DVASPECT);
  OK(IOleObject_GetUserType(o,1,&s)); T(!lstrcmpW(s,L"Diagramm \x00fc")); CoTaskMemFree(s); OK(IOleObject_GetUserClassID(o,&c)); T(IsEqualCLSID(&c,&cls));
  OK(IOleObject_QueryInterface(o,&IID_IDataObject,(void**)&d)); OK(IOleObject_QueryInterface(o,&IID_IUnknown,(void**)&u)); OK(IDataObject_QueryInterface(d,&IID_IUnknown,(void**)&u2)); T(u==u2);
  T(IOleObject_QueryInterface(o,&IID_IOleInPlaceObject,(void**)&ip)==E_NOINTERFACE); T(IOleObject_QueryInterface(o,&IID_IViewObject,(void**)&ip)==E_NOINTERFACE);
  memset(&g,0,sizeof(g)); OK(hr=IDataObject_GetData(d,&f,&g)); if(SUCCEEDED(hr)){METAFILEPICT*p=GlobalLock(g.hMetaFilePict); T(g.tymed==TYMED_MFPICT&&p&&p->xExt==12700&&p->hMF); if(p) T(GetMetaFileBitsEx(p->hMF,0,0)>18); GlobalUnlock(g.hMetaFilePict); ReleaseStgMedium(&g);}
  f.cfFormat=RegisterClipboardFormatA("Odin Test"); f.tymed=TYMED_HGLOBAL; memset(&g,0,sizeof(g)); OK(hr=IDataObject_GetData(d,&f,&g)); if(SUCCEEDED(hr)){char*p=GlobalLock(g.hGlobal); T(GlobalSize(g.hGlobal)>=300000); for(i=0;i<300000;i++) if(p[i]!=(char)(i*7)) break; T(i==300000); ReleaseStgMedium(&g);}
  f.cfFormat=CF_BITMAP; T(IDataObject_GetData(d,&f,&g)==DV_E_FORMATETC);
  OK(IDataObject_DAdvise(d,&f,0,&sink,&ck)); T(ck==9);
  OK(IOleObject_DoVerb(o,-1,0,&site,0,(HWND)0x1234,&r)); T(nShow==1);
  OK(IOleObject_QueryInterface(o,&IID_IPersistStorage,(void**)&cps)); CreateILockBytesOnHGlobal(0,TRUE,&lb); OK(StgCreateDocfileOnILockBytes(lb,STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,&cstg));
  OK(IPersistStorage_InitNew(cps,cstg)); OK(IOleObject_Close(o,0)); T(nSave==1); T(nWin==1);      /* drei Ebenen ineinander */
  OK(hr=IStorage_OpenStream(cstg,L"Workbook",0,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&st)); if(SUCCEEDED(hr)){OK(IStream_Read(st,big,9000,&n)); T(n==9000&&big[8999]==(char)8999); IStream_Release(st);}
  t0=GetTickCount(); for(i=0;i<1000;i++) IOleObject_GetExtent(o,1,&sz); P("1000 Aufrufe: %ld ms",GetTickCount()-t0);
  OK(IDataObject_DUnadvise(d,9)); T(nChg==1);
  for(t0=GetTickCount(); GetTickCount()-t0<300 && sinkRefs!=1;) { while(PeekMessageA(&m,0,0,0,PM_REMOVE)) DispatchMessageA(&m); Sleep(10);} T(sinkRefs==1);
  IPersistStorage_Release(cps); IUnknown_Release(u); IUnknown_Release(u2); IDataObject_Release(d); n=IOleObject_Release(o); T(n==0); IClassFactory_Release(cf);
  for(t0=GetTickCount(); GetTickCount()-t0<500;) { while(PeekMessageA(&m,0,0,0,PM_REMOVE)) DispatchMessageA(&m); Sleep(10); }
  T(siteRefs==1);
  P("Teil 1 fertig, Fehler: %d",fails); doc(); { static const char *k[]={"\\Verb\\0","\\Verb","\\AuxUserType\\2","\\AuxUserType","\\MiscStatus","\\LocalServer32",""}; for(i=0;i<7;i++){ lstrcpyA(big,"CLSID\\{12345678-0001-0002-0102-030405060708}"); lstrcatA(big,k[i]); RegDeleteKeyA(HKEY_CLASSES_ROOT,big);} }
  P("Ende, Fehler: %d",fails); if(cmd[0]!='q'){ wsprintfA(me,"Fehler: %d",fails); MessageBoxA(0,me,"COM-Test",0); } ExitProcess(fails);
}
