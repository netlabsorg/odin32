/* TLTEST: interfaces that only a type library describes, between two programs */
#define COBJMACROS
#include <initguid.h>

#include <windows.h>
#include <ole2.h>
#include <oleauto.h>
#include <stdio.h>
#include "tl.h"
#undef IID_NULL
static const IID IID_NULL;
#include "../orpc.h"
static const char *who; static int fails, alive, made, gone;
static void P(const char *f,...){char b[600];va_list a;DWORD n;va_start(a,f);vsprintf(b,f,a);va_end(a);printf("%s %s\n",who,b);fflush(stdout);}
#define T(x) do{ if(!(x)){fails++;P("FEHLER Zeile %d: %s",__LINE__,#x);} }while(0)
#define OK(x) do{ HRESULT h_=(x); if(FAILED(h_)){fails++;P("FEHLER Zeile %d: %s = %08lx",__LINE__,#x,h_);} }while(0)
static const CLSID cls={0x12345679,1,2,{1,2,3,4,5,6,7,8}};
typedef struct { ISecond ISecond_iface; LONG refs; BSTR name; } SEC;
static ITypeInfo *tiSec;
static HRESULT WINAPI s_QI(ISecond*i,REFIID r,void**p){ if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IDispatch)||IsEqualIID(r,&IID_ISecond)){*p=i;ISecond_AddRef(i);return S_OK;}*p=0;return E_NOINTERFACE;}
static ULONG WINAPI s_AR(ISecond*i){return InterlockedIncrement(&((SEC*)i)->refs);}
static ULONG WINAPI s_R(ISecond*i){ULONG n=InterlockedDecrement(&((SEC*)i)->refs); if(!n){ gone++; P("Zweites Objekt zerstoert"); SysFreeString(((SEC*)i)->name); free(i);} return n;}
static HRESULT WINAPI s_TC(ISecond*i,UINT*n){*n=1;return S_OK;}
static HRESULT WINAPI s_TI(ISecond*i,UINT n,LCID l,ITypeInfo**t){*t=0;return E_NOTIMPL;}
static HRESULT WINAPI s_ID(ISecond*i,REFIID r,LPOLESTR*n,UINT c,LCID l,DISPID*d){return DispGetIDsOfNames(tiSec,n,c,d);}
static HRESULT WINAPI s_IV(ISecond*i,DISPID d,REFIID r,LCID l,WORD f,DISPPARAMS*p,VARIANT*v,EXCEPINFO*e,UINT*a){
  if(d==3){ if(p->cArgs!=1||V_VT(p->rgvarg)!=(VT_I4|VT_BYREF)) return DISP_E_TYPEMISMATCH; *V_I4REF(p->rgvarg)+=5; return S_OK; }
  if(d==9){ e->wCode=77; e->bstrDescription=SysAllocString(L"kaputt"); return DISP_E_EXCEPTION; }
  if(d==2){ V_VT(v)=VT_I4; V_I4(v)=2*V_I4(p->rgvarg); return S_OK; }
  if(d==1){ V_VT(v)=VT_BSTR; V_BSTR(v)=SysAllocString(((SEC*)i)->name); return S_OK; }
  return DISP_E_MEMBERNOTFOUND; }
static HRESULT WINAPI s_NM(ISecond*i,BSTR*n){*n=SysAllocString(((SEC*)i)->name);return S_OK;}
static HRESULT WINAPI s_TW(ISecond*i,LONG x,LONG*y){*y=2*x;return S_OK;}
static HRESULT WINAPI s_RF(ISecond*i,LONG*x){*x+=1;return S_OK;}
static ISecondVtbl sv={s_QI,s_AR,s_R,s_TC,s_TI,s_ID,s_IV,s_NM,s_TW,s_RF};
static LONG refs=0;
static HRESULT WINAPI f_QI(IFirst*i,REFIID r,void**p){ if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IFirst)){*p=i;IFirst_AddRef(i);return S_OK;}*p=0;return E_NOINTERFACE;}
static ULONG WINAPI f_AR(IFirst*i){return InterlockedIncrement(&refs);}
static ULONG WINAPI f_R(IFirst*i){ULONG n=InterlockedDecrement(&refs); if(!n) P("Erstes Objekt zerstoert"); return n;}
static HRESULT WINAPI f_Add(IFirst*i,LONG a,SHORT b,LONG*s){*s=a+b;return S_OK;}
static HRESULT WINAPI f_Tx(IFirst*i,BSTR in,BSTR*o){WCHAR b[2000]; if(!in){*o=0;return S_FALSE;} lstrcpyW(b,in);lstrcatW(b,L"!");*o=SysAllocString(b);return S_OK;}
static HRESULT WINAPI f_Va(IFirst*i,VARIANT v,VARIANT*io){ T(V_VT(&v)==VT_BSTR&&!lstrcmpW(V_BSTR(&v),L"ein")); T(V_VT(io)==VT_I4&&V_I4(io)==3); V_VT(io)=VT_BSTR;V_BSTR(io)=SysAllocString(L"aus");return S_OK;}
static HRESULT WINAPI f_Mk(IFirst*i,BSTR n,ISecond**p){SEC*s=calloc(1,sizeof*s);s->ISecond_iface.lpVtbl=&sv;s->refs=1;s->name=SysAllocString(n);*p=&s->ISecond_iface;made++;return S_OK;}
static HRESULT WINAPI f_Un(IFirst*i,IUnknown*u,IUnknown**b){ ULONG n; if(!u){*b=0;return S_OK;} IUnknown_AddRef(u); *b=u; return S_OK;}
static HRESULT WINAPI f_Mi(IFirst*i,COLOR c,double d,VARIANT_BOOL f,COLOR*co,double*dd,REC*r){ T(c==blue); T(f==VARIANT_TRUE); *co=red;*dd=d*2; T(r->a==1&&r->b==2&&r->c==3.5); r->a=11;r->b=12;r->c=13.5;return S_OK;}
static HRESULT WINAPI f_Fa(IFirst*i,LONG c){return c;}
static HRESULT WINAPI f_Wn(IFirst*i,LONG*h){*h=0x1234;return S_OK;}
static IFirstVtbl fv={f_QI,f_AR,f_R,f_Add,f_Tx,f_Va,f_Mk,f_Un,f_Mi,f_Fa,f_Wn}; static IFirst first={&fv};
static HRESULT WINAPI c_QI(IClassFactory*i,REFIID r,void**p){ if(IsEqualIID(r,&IID_IUnknown)||IsEqualIID(r,&IID_IClassFactory)){*p=i;return S_OK;}*p=0;return E_NOINTERFACE;}
static ULONG WINAPI c_AR(IClassFactory*i){return 2;} static ULONG WINAPI c_R(IClassFactory*i){return 1;}
static HRESULT WINAPI c_CI(IClassFactory*i,IUnknown*o,REFIID r,void**p){ HRESULT h; refs++; h=IFirst_QueryInterface(&first,r,p); IFirst_Release(&first); return h; }
static HRESULT WINAPI c_L(IClassFactory*i,BOOL b){ if(!b) PostQuitMessage(0); return S_OK;}
static IClassFactoryVtbl cv={c_QI,c_AR,c_R,c_CI,c_L}; static IClassFactory fac={&cv};
static LONG mineRefs=1; static HRESULT WINAPI m_QI(IUnknown*i,REFIID r,void**p){ if(IsEqualIID(r,&IID_IUnknown)){*p=i;IUnknown_AddRef(i);return S_OK;}*p=0;return E_NOINTERFACE;}
static ULONG WINAPI m_AR(IUnknown*i){return InterlockedIncrement(&mineRefs);} static ULONG WINAPI m_R(IUnknown*i){return InterlockedDecrement(&mineRefs);} static IUnknownVtbl mv={m_QI,m_AR,m_R}; static IUnknown mine={&mv};
static void pump(DWORD ms){DWORD t=GetTickCount();MSG m;while(GetTickCount()-t<ms){while(PeekMessageA(&m,0,0,0,PM_REMOVE))DispatchMessageA(&m);Sleep(10);}}
int main(int argc,char**argv)
{
  char me[260],cmd[400]; WCHAR path[260]; ITypeLib*tl; IClassFactory*cf; IFirst*f,*f2; ISecond*s; IDispatch*d; HRESULT hr; DWORD ck; MSG m; LONG n; BSTR b,o; VARIANT v,io; IUnknown*u,*u2; COLOR co; double dd; REC r={1,2,3.5}; int i; DWORD t0;
  who=argc>1?"[Server]":"[Client]"; OleInitialize(0); GetModuleFileNameA(0,me,260); GetModuleFileNameW(0,path,260); lstrcpyW(wcsrchr(path,'\\')+1,L"tl.tlb");
  OK(hr=LoadTypeLib(path,&tl)); if(FAILED(hr)) return 9; OK(ITypeLib_GetTypeInfoOfGuid(tl,&IID_ISecond,&tiSec)); 
  if(argc>1){ OK(OrpcRegisterClass(&cls,(IUnknown*)&fac,REGCLS_MULTIPLEUSE,&ck)); while(GetMessageA(&m,0,0,0)>0)DispatchMessageA(&m); OrpcRevokeClass(ck); T(refs==0); T(made==gone); P("Ende, Fehler: %d (Objekte %d/%d)",fails,made,gone); ExitProcess(fails); }
  OK(RegisterTypeLib(tl,path,0));
  sprintf(cmd,"\"%s\"",me); RegSetValueA(HKEY_CLASSES_ROOT,"CLSID\\{12345679-0001-0002-0102-030405060708}\\LocalServer32",REG_SZ,cmd,strlen(cmd));
  OK(hr=OrpcGetServer(&cls,&IID_IClassFactory,(void**)&cf)); if(FAILED(hr)) return 8;
  OK(hr=IClassFactory_CreateInstance(cf,0,&IID_IFirst,(void**)&f)); if(FAILED(hr)) return 7;
  pump(200);                                            /* Mauros Fall: hier war das Objekt schon weg */
  OK(IFirst_Add(f,40,2,&n)); T(n==42);
  OK(IFirst_QueryInterface(f,&IID_IFirst,(void**)&f2)); T(f2==f); IFirst_Release(f2);
  b=SysAllocString(L"Gr\x00fc\x00df\x0065 \x20ac"); OK(IFirst_Text(f,b,&o)); T(o&&!lstrcmpW(o,L"Gr\x00fc\x00df\x0065 \x20ac!")); SysFreeString(o); T(IFirst_Text(f,0,&o)==S_FALSE); T(!o);
  V_VT(&v)=VT_BSTR;V_BSTR(&v)=SysAllocString(L"ein");V_VT(&io)=VT_I4;V_I4(&io)=3; OK(IFirst_Var(f,v,&io)); T(V_VT(&io)==VT_BSTR&&!lstrcmpW(V_BSTR(&io),L"aus")); VariantClear(&io);VariantClear(&v);
  OK(IFirst_Mix(f,blue,1.25,VARIANT_TRUE,&co,&dd,&r)); T(co==red&&dd==2.5&&r.a==11&&r.b==12&&r.c==13.5);
  T(IFirst_Fail(f,0x80040155)==0x80040155); T(IFirst_Fail(f,1)==1); OK(IFirst_Wnd(f,&n)); T(n==0x1234);
  OK(IFirst_Unk(f,&mine,&u)); T(u==&mine); if(u) IUnknown_Release(u); OK(IFirst_Unk(f,0,&u)); T(!u); pump(200); T(mineRefs==1);
  OK(hr=IFirst_Make(f,b,&s)); if(SUCCEEDED(hr)&&s){
    pump(100); OK(ISecond_get_Name(s,&o)); T(o&&!lstrcmpW(o,b)); SysFreeString(o); OK(ISecond_Twice(s,21,&n)); T(n==42); n=5; OK(ISecond_Ref(s,&n)); T(n==6);
    { UINT c=0; OK(ISecond_GetTypeInfoCount(s,&c)); T(c==1); }
    OK(hr=ISecond_QueryInterface(s,&IID_IDispatch,(void**)&d)); if(SUCCEEDED(hr)){
      LPOLESTR nm=L"Twice"; DISPID id=0; DISPPARAMS dp={0}; VARIANT a[1],res; EXCEPINFO e; UINT ae;
      OK(IDispatch_GetIDsOfNames(d,&IID_NULL,&nm,1,0,&id)); T(id==2);
      V_VT(a)=VT_I4;V_I4(a)=50;dp.rgvarg=a;dp.cArgs=1;VariantInit(&res); OK(IDispatch_Invoke(d,2,&IID_NULL,0,DISPATCH_METHOD,&dp,&res,&e,&ae)); T(V_VT(&res)==VT_I4&&V_I4(&res)==100);
      n=7;V_VT(a)=VT_I4|VT_BYREF;V_I4REF(a)=&n; OK(IDispatch_Invoke(d,3,&IID_NULL,0,DISPATCH_METHOD,&dp,0,0,0)); T(n==12); T(V_VT(a)==(VT_I4|VT_BYREF)&&V_I4REF(a)==&n);
      dp.cArgs=0; memset(&e,0,sizeof e); T(IDispatch_Invoke(d,9,&IID_NULL,0,DISPATCH_METHOD,&dp,&res,&e,&ae)==DISP_E_EXCEPTION); T(e.wCode==77&&e.bstrDescription&&!lstrcmpW(e.bstrDescription,L"kaputt"));
      VariantInit(&res); OK(IDispatch_Invoke(d,1,&IID_NULL,0,DISPATCH_PROPERTYGET,&dp,&res,&e,&ae)); T(V_VT(&res)==VT_BSTR&&!lstrcmpW(V_BSTR(&res),b)); VariantClear(&res);
      IDispatch_Release(d); }
    OK(ISecond_QueryInterface(s,&IID_IUnknown,(void**)&u)); OK(IFirst_Unk(f,u,&u2)); T(u==u2); IUnknown_Release(u); if(u2)IUnknown_Release(u2);
    T(ISecond_Release(s)==0); }
  t0=GetTickCount(); for(i=0;i<1000;i++) IFirst_Add(f,i,1,&n); P("1000 Aufrufe: %ld ms",GetTickCount()-t0); T(n==1000);
  T(IFirst_Release(f)==0); pump(200); IClassFactory_LockServer(cf,FALSE); IClassFactory_Release(cf); pump(500);
  UnRegisterTypeLib(&LIBID_TlTest,1,0,0,SYS_WIN32); RegDeleteKeyA(HKEY_CLASSES_ROOT,"CLSID\\{12345679-0001-0002-0102-030405060708}\\LocalServer32");RegDeleteKeyA(HKEY_CLASSES_ROOT,"CLSID\\{12345679-0001-0002-0102-030405060708}");
  P("Ende, Fehler: %d",fails); return fails;
}
