#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include "platform_backend.hpp"
#include <memory>
#include <queue>
@interface NZBridge : NSObject <WKScriptMessageHandler> {
@public std::queue<std::string> inbox; bool closed;
}
@end
@implementation NZBridge
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m {
 if([m.body isKindOfClass:[NSString class]]) inbox.emplace([(NSString*)m.body UTF8String]);
}
- (void)windowWillClose:(NSNotification*)n { closed=true; }
@end
namespace nexus::platform {
struct App { int exit_code{0}; };
struct Window { NSWindow* window; WKWebView* web; NZBridge* bridge; };
void* app_create(){ @autoreleasepool { [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular]; return new App; } }
int app_run(void*p){ @autoreleasepool { [NSApp run]; return p?static_cast<App*>(p)->exit_code:1; } }
void app_quit(void*p,int c){if(p)static_cast<App*>(p)->exit_code=c;dispatch_async(dispatch_get_main_queue(),^{[NSApp terminate:nil];});}
void app_destroy(void*p){delete static_cast<App*>(p);} bool available() noexcept{return true;}
void* window_create(void*app,const WindowOptions&o,const char*html,const char*url){if(!app)return nullptr;__block Window* out=nullptr;
 void (^create)(void)=^{NSRect r=NSMakeRect(100,100,o.width,o.height);NSWindowStyleMask style=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|(o.resizable?NSWindowStyleMaskResizable:0);
 NSWindow*n=[[NSWindow alloc]initWithContentRect:r styleMask:style backing:NSBackingStoreBuffered defer:NO];n.title=[NSString stringWithUTF8String:o.title.c_str()];NZBridge*b=[NZBridge new];WKWebViewConfiguration*cfg=[WKWebViewConfiguration new];[cfg.userContentController addScriptMessageHandler:b name:@"nz"];
 n.releasedWhenClosed=NO;[[NSNotificationCenter defaultCenter]addObserver:b selector:@selector(windowWillClose:) name:NSWindowWillCloseNotification object:n];
 WKWebView*v=[[WKWebView alloc]initWithFrame:n.contentView.bounds configuration:cfg];v.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;[n.contentView addSubview:v];
 if(url&&*url)[v loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:[NSString stringWithUTF8String:url]]]];else [v loadHTMLString:[NSString stringWithUTF8String:(html?html:"")] baseURL:nil];[n makeKeyAndOrderFront:nil];out=new Window{n,v,b};};
 if([NSThread isMainThread])create();else dispatch_sync(dispatch_get_main_queue(),create);return out;}
bool window_wait(void*p,std::string& out){auto*w=static_cast<Window*>(p);if(!w)return false;
 while(w->bridge->inbox.empty()&&!w->bridge->closed){ @autoreleasepool {
   NSEvent*e=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05] inMode:NSDefaultRunLoopMode dequeue:YES];
   if(e)[NSApp sendEvent:e]; } }
 if(w->bridge->closed)return false;
 out=w->bridge->inbox.front();w->bridge->inbox.pop();return true;}
bool window_poll(void*p){auto*w=static_cast<Window*>(p);if(!w)return false;
 @autoreleasepool { NSEvent*e; while((e=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES]))[NSApp sendEvent:e]; }
 return !w->bridge->closed;}
bool window_take(void*p,std::string&out){auto*w=static_cast<Window*>(p);if(!w||w->bridge->inbox.empty())return false;out=w->bridge->inbox.front();w->bridge->inbox.pop();return true;}
void window_destroy(void*p){auto*w=static_cast<Window*>(p);if(!w)return;dispatch_async(dispatch_get_main_queue(),^{[w->window close];});delete w;}
void window_show(void*p){auto*w=static_cast<Window*>(p);if(w)dispatch_async(dispatch_get_main_queue(),^{[w->window makeKeyAndOrderFront:nil];});}
void window_hide(void*p){auto*w=static_cast<Window*>(p);if(w)dispatch_async(dispatch_get_main_queue(),^{[w->window orderOut:nil];});}
void window_set_title(void*p,const char*t){auto*w=static_cast<Window*>(p);if(w&&t)dispatch_async(dispatch_get_main_queue(),^{w->window.title=[NSString stringWithUTF8String:t];});}
void window_set_size(void*p,int x,int y){auto*w=static_cast<Window*>(p);if(w)dispatch_async(dispatch_get_main_queue(),^{[w->window setContentSize:NSMakeSize(x,y)];});}
void window_eval(void*p,const char*js){auto*w=static_cast<Window*>(p);if(w&&js)dispatch_async(dispatch_get_main_queue(),^{[w->web evaluateJavaScript:[NSString stringWithUTF8String:js] completionHandler:nil];});}
}
