#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>   // CoInitializeEx: excluded by WIN32_LEAN_AND_MEAN
#include <wrl.h>
#include <WebView2.h>
#include "platform_backend.hpp"
#include <string>
#include <cstring>
#include <queue>
using Microsoft::WRL::ComPtr;
namespace nexus::platform {
// NZ strings are UTF-8; Win32 and WebView2 expect UTF-16.
static std::wstring widen(const char* s){
 if(!s||!*s) return std::wstring();
 int n=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0); if(n<=1) return std::wstring();
 std::wstring out(static_cast<size_t>(n),L'\0'); MultiByteToWideChar(CP_UTF8,0,s,-1,&out[0],n); out.resize(static_cast<size_t>(n-1)); return out;
}
struct App { int exit_code{0}; bool com_initialized{false}; };
struct Window { HWND hwnd{}; ComPtr<ICoreWebView2Controller> controller; ComPtr<ICoreWebView2> webview; std::queue<std::string> inbox; };
static std::string narrow(const wchar_t* s){
 if(!s||!*s) return std::string();
 int n=WideCharToMultiByte(CP_UTF8,0,s,-1,nullptr,0,nullptr,nullptr); if(n<=1) return std::string();
 std::string out(static_cast<size_t>(n),'\0'); WideCharToMultiByte(CP_UTF8,0,s,-1,&out[0],n,nullptr,nullptr); out.resize(static_cast<size_t>(n-1)); return out;
}
// A blank window says nothing: show why WebView2 did not start.
static void report(HWND h,HRESULT hr){ wchar_t text[160]; wsprintfW(text,L"WebView2 could not start (error 0x%08lX).",static_cast<unsigned long>(hr)); MessageBoxW(h,text,L"NZ",MB_OK|MB_ICONERROR); DestroyWindow(h); }
static LRESULT CALLBACK wndproc(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==WM_SIZE){auto* p=reinterpret_cast<Window*>(GetWindowLongPtrW(h,GWLP_USERDATA));if(p&&p->controller){RECT r{};GetClientRect(h,&r);p->controller->put_Bounds(r);}return 0;}
 if(m==WM_SETFOCUS){auto* p=reinterpret_cast<Window*>(GetWindowLongPtrW(h,GWLP_USERDATA));if(p&&p->controller)p->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);return 0;}
 if(m==WM_DESTROY){auto* p=reinterpret_cast<Window*>(GetWindowLongPtrW(h,GWLP_USERDATA));if(p)p->hwnd=nullptr;PostQuitMessage(0);return 0;} return DefWindowProcW(h,m,w,l);
}
void* app_create(){ auto* app=new App; HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); app->com_initialized=SUCCEEDED(com); WNDCLASSW wc{}; wc.lpfnWndProc=wndproc; wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=L"NexusNativeWindow"; wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512)); /* IDC_ARROW */ RegisterClassW(&wc); return app; }
int app_run(void*p){ MSG m{}; while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);} return p?static_cast<App*>(p)->exit_code:1; }
void app_quit(void*p,int c){if(p)static_cast<App*>(p)->exit_code=c;PostQuitMessage(c);}
void app_destroy(void*p){auto*a=static_cast<App*>(p);if(a&&a->com_initialized)CoUninitialize();delete a;}
bool available() noexcept{LPWSTR version=nullptr;HRESULT hr=GetAvailableCoreWebView2BrowserVersionString(nullptr,&version);if(version)CoTaskMemFree(version);return SUCCEEDED(hr);}
void* window_create(void* app,const WindowOptions&o,const char*html,const char*url){if(!app)return nullptr;auto*w=new Window;
 w->hwnd=CreateWindowExW(0,L"NexusNativeWindow",widen(o.title.c_str()).c_str(),WS_OVERLAPPEDWINDOW,
 CW_USEDEFAULT,CW_USEDEFAULT,o.width,o.height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); if(!w->hwnd){delete w;return nullptr;} SetWindowLongPtrW(w->hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(w));
 auto* raw=w; CreateCoreWebView2EnvironmentWithOptions(nullptr,nullptr,nullptr,
  Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([raw,htmlS=std::string(html?html:""),urlS=std::string(url?url:"")](HRESULT hr,ICoreWebView2Environment* env)->HRESULT{
   if(FAILED(hr)||!env){report(raw->hwnd,hr);return hr;}
   return env->CreateCoreWebView2Controller(raw->hwnd,Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([raw,htmlS,urlS](HRESULT ch,ICoreWebView2Controller*c)->HRESULT{
    if(FAILED(ch)||!c){report(raw->hwnd,ch);return ch;} raw->controller=c; raw->controller->get_CoreWebView2(&raw->webview);
    RECT r{};GetClientRect(raw->hwnd,&r);raw->controller->put_Bounds(r);
    EventRegistrationToken token{};
    raw->webview->add_WebMessageReceived(Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
     [raw](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT{
      LPWSTR text=nullptr;
      if(SUCCEEDED(args->TryGetWebMessageAsString(&text))&&text){raw->inbox.push(narrow(text));CoTaskMemFree(text);}
      return S_OK;
     }).Get(),&token);
    if(!urlS.empty())raw->webview->Navigate(widen(urlS.c_str()).c_str());
    else {
     std::wstring page=widen(htmlS.c_str());
     // https://nz.assets/ -> assets folder (NEXUS_ASSETS_DIR): images and audio next to html/.
     wchar_t env[MAX_PATH]; wchar_t full[MAX_PATH];
     DWORD n=GetEnvironmentVariableW(L"NEXUS_ASSETS_DIR",env,MAX_PATH);
     ComPtr<ICoreWebView2_3> v3;
     if(n>0&&n<MAX_PATH&&GetFullPathNameW(env,MAX_PATH,full,nullptr)&&SUCCEEDED(raw->webview->QueryInterface(IID_PPV_ARGS(&v3)))){
      v3->SetVirtualHostNameToFolderMapping(L"nz.assets",full,COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
      const size_t head=page.find(L"<head>");
      if(head!=std::wstring::npos)page.insert(head+6,L"<base href=\"https://nz.assets/html/\">");
     }
     raw->webview->NavigateToString(page.c_str());
    }
    ShowWindow(raw->hwnd,SW_SHOW);SetForegroundWindow(raw->hwnd);raw->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);return S_OK;
   }).Get());
  }).Get()); return w;
}
bool window_wait(void*p,std::string& out){auto*w=static_cast<Window*>(p);if(!w)return false;
 MSG m{};
 while(w->inbox.empty()&&w->hwnd){ if(GetMessageW(&m,nullptr,0,0)<=0)break; TranslateMessage(&m);DispatchMessageW(&m); }
 if(!w->hwnd||w->inbox.empty())return false;
 out=w->inbox.front();w->inbox.pop();return true;}
bool window_poll(void*p){auto*w=static_cast<Window*>(p);if(!w)return false;
 MSG m{}; while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);} return w->hwnd!=nullptr;}
bool window_take(void*p,std::string&out){auto*w=static_cast<Window*>(p);if(!w||w->inbox.empty())return false;out=w->inbox.front();w->inbox.pop();return true;}
void window_destroy(void*p){auto*w=static_cast<Window*>(p);if(!w)return;if(w->hwnd)DestroyWindow(w->hwnd);delete w;}
void window_show(void*p){auto*w=static_cast<Window*>(p);if(w&&w->hwnd)ShowWindow(w->hwnd,SW_SHOW);}
void window_hide(void*p){auto*w=static_cast<Window*>(p);if(w&&w->hwnd)ShowWindow(w->hwnd,SW_HIDE);}
void window_set_title(void*p,const char*t){auto*w=static_cast<Window*>(p);if(w&&w->hwnd&&t)SetWindowTextW(w->hwnd,widen(t).c_str());}
void window_set_size(void*p,int x,int y){auto*w=static_cast<Window*>(p);if(w&&w->hwnd)SetWindowPos(w->hwnd,nullptr,0,0,x,y,SWP_NOMOVE|SWP_NOZORDER);}
void window_eval(void*p,const char*js){auto*w=static_cast<Window*>(p);if(w&&w->webview&&js)w->webview->ExecuteScript(widen(js).c_str(),nullptr);}
}
