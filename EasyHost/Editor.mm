// The plugin owns every tab and control. Clearwave supplies only transport,
// window management and the state handoff for a separate offline render.
#import <AppKit/AppKit.h>
#include <clap/ext/gui.h>
#define EASYHOST_NO_MAIN
#include "main.mm"
#include "Transport.h"
#include <unistd.h>

namespace {
std::atomic<bool> needsRestart{}, needsFlush{};
std::atomic<uint64_t> resizeRequest{};
const clap_host_gui_t guiCallbacks{
    [](const clap_host_t*) {},
    [](const clap_host_t*,uint32_t w,uint32_t h) {
        if(w<320 || h<160 || w>8192 || h>8192) return false;
        resizeRequest=(uint64_t(w)<<32)|h;
        return true;
    },
    [](const clap_host_t*) {return false;}, [](const clap_host_t*) {return false;},
    [](const clap_host_t*,bool) {}
};
const clap_host_params_t paramCallbacks{
    [](const clap_host_t*,clap_param_rescan_flags){},
    [](const clap_host_t*,clap_id,clap_param_clear_flags){},
    [](const clap_host_t*){needsFlush=true;}
};
NSString* timestamp(double seconds) {
    int t=int(seconds);
    return [NSString stringWithFormat:@"%d:%02d",t/60,t%60];
}
constexpr int bar=52;
}

@interface EasyWindow : NSObject<NSWindowDelegate> {
    Session* session;
    std::unique_ptr<Transport> transport;
    const clap_plugin_gui_t* gui;
    NSWindow* window;
    NSView* canvas;
    NSButton* play;
    NSSlider* scrub;
    NSTextField* clockText;
    NSTimer* timer;
    NSString* destination;
    bool created, finished, accepted;
    pid_t parent;
}
-(void)start:(Session*)s count:(int)argc args:(char**)argv;
-(int)finish;
@end

@implementation EasyWindow
-(void)fitWidth:(uint32_t)w height:(uint32_t)h {
    NSRect screen=(window.screen ?: NSScreen.mainScreen).visibleFrame;
    double factor=std::min({1.0,(screen.size.width-20)/w,(screen.size.height-104)/h});
    if (factor<1 && gui->can_resize(session->plugin)) {
        uint32_t x=uint32_t(w*factor),y=uint32_t(h*factor);
        if (gui->adjust_size(session->plugin,&x,&y) && x>0 && y>0 && gui->set_size(session->plugin,x,y)) {
            w=x;h=y;
        }
    }
    const CGFloat width=std::min<double>(w,screen.size.width-18);
    const CGFloat height=std::min<double>(h,screen.size.height-96);
    [window setContentSize:NSMakeSize(width,height+bar)];
    NSScrollView* scroll=canvas.enclosingScrollView;
    scroll.frame=NSMakeRect(0,bar,width,height);
    scroll.hasHorizontalScroller=w>width;
    scroll.hasVerticalScroller=h>height;
    [canvas setFrameSize:NSMakeSize(w,h)];
    [canvas scrollPoint:NSMakePoint(0,h-height)];
    [window center];
}
-(void)start:(Session*)s count:(int)argc args:(char**)argv {
    parent=getppid();session=s;
    destination=[NSString stringWithUTF8String:argv[3]];
    session->host.get_extension=[](const clap_host_t*,const char* id)->const void* {
        if(!strcmp(id,CLAP_EXT_GUI))return &guiCallbacks;
        if(!strcmp(id,CLAP_EXT_PARAMS))return &paramCallbacks;
        return nullptr;
    };
    session->host.request_restart=[](const clap_host_t*) {needsRestart=true;};
    session->open(argv[1]);
    if(argc==7 && !strcmp(argv[5],"--state"))session->loadState(argv[6]);
    else session->configure(false,argc,argv); // quick parameters start at index 6
    auto p=session->plugin;
    if(strcmp(argv[2],"-")) {
        transport=std::make_unique<Transport>(*session,argv[2]);
        transport->seek(std::max(0.,std::atof(argv[4])));
    }
    gui=static_cast<const clap_plugin_gui_t*>(p->get_extension(p,CLAP_EXT_GUI));
    if(!gui || !gui->is_api_supported(p,CLAP_WINDOW_API_COCOA,false) || !gui->create(p,CLAP_WINDOW_API_COCOA,false))
        throw Error("Не удалось открыть редактор EasyAudio.");
    created=true;
    uint32_t w=0,h=0;
    if(!gui->get_size(p,&w,&h)||!w||!h) throw Error("EasyAudio передал неверный размер окна редактора.");
    window=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,w,h+bar)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable
        backing:NSBackingStoreBuffered defer:NO];
    window.delegate=self;
    window.releasedWhenClosed=NO;
    window.title=@"Clearwave  ·  EasyAudio";
    window.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    window.backgroundColor=[NSColor colorWithRed:0.065 green:0.08 blue:0.12 alpha:1];
    NSScrollView* scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,bar,w,h)];
    scroll.scrollerStyle=NSScrollerStyleOverlay;
    canvas=[[NSView alloc] initWithFrame:NSMakeRect(0,0,w,h)];
    scroll.documentView=canvas;
    [window.contentView addSubview:scroll];
    clap_window_t embed{};embed.api=CLAP_WINDOW_API_COCOA;embed.cocoa=(__bridge void*)canvas;
    if(!gui->set_parent(p,&embed)) throw Error("Не удалось встроить редактор EasyAudio в окно Clearwave.");
    [self fitWidth:w height:h];
    NSStackView* panel=[[NSStackView alloc] initWithFrame:NSMakeRect(16,6,window.contentView.bounds.size.width-32,40)];
    panel.autoresizingMask=NSViewWidthSizable;
    panel.orientation=NSUserInterfaceLayoutOrientationHorizontal;
    panel.spacing=14;
    if(transport) {
        play=[NSButton buttonWithTitle:@"Слушать" target:self action:@selector(toggle:)];
        play.toolTip=@"Нажмите пробел, чтобы начать или приостановить прослушивание с текущими настройками.";
        [play.widthAnchor constraintEqualToConstant:94].active=YES;
        play.keyEquivalent=@" ";
        [panel addArrangedSubview:play];
        clockText=[NSTextField labelWithString:@""];
        clockText.font=[NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightRegular];
        [clockText.widthAnchor constraintEqualToConstant:123].active=YES;
        [panel addArrangedSubview:clockText];
        scrub=[NSSlider sliderWithValue:transport->time() minValue:0 maxValue:transport->duration() target:self action:@selector(jump:)];
        [scrub setAccessibilityLabel:@"Позиция в треке"];
        scrub.toolTip=@"Переместите ползунок, чтобы перейти к нужному месту в треке.";
        [scrub setContentHuggingPriority:100 forOrientation:NSLayoutConstraintOrientationHorizontal];
        scrub.continuous=NO;
        [panel addArrangedSubview:scrub];
    } else {
        NSTextField* prompt=[NSTextField labelWithString:@"Настройки применятся при загрузке трека"];
        [prompt setContentHuggingPriority:100 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [panel addArrangedSubview:prompt];
    }
    NSButton* cancel=[NSButton buttonWithTitle:@"Отмена" target:self action:@selector(closeEditor:)];
    cancel.toolTip=@"Закрыть редактор без применения изменений.";
    NSButton* save=[NSButton buttonWithTitle:@"Применить в Clearwave" target:self action:@selector(apply:)];
    save.toolTip=@"Передать настройки EasyAudio в Clearwave и закрыть редактор (⌘↩).";
    save.keyEquivalent=@"\r";save.keyEquivalentModifierMask=NSEventModifierFlagCommand;
    save.bezelColor=[NSColor systemTealColor];
    [panel addArrangedSubview:cancel];[panel addArrangedSubview:save];
    [window.contentView addSubview:panel];
    if(!gui->show(p))throw Error("Не удалось показать окно EasyAudio.");
    timer=[NSTimer timerWithTimeInterval:0.012 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
-(void)problem:(const char*)message {
    if(transport)transport->pause();
    NSAlert* alert=[[NSAlert alloc]init];
    alert.messageText=@"Ошибка EasyAudio";
    alert.informativeText=[NSString stringWithUTF8String:message];
    [alert addButtonWithTitle:@"Закрыть"];
    [alert beginSheetModalForWindow:window completionHandler:nil];
}
-(void)toggle:(id)sender {
    try {if(transport->playing())transport->pause();else transport->play();}
    catch(const std::exception& e){[self problem:e.what()];}
}
-(void)jump:(id)sender {
    try {transport->seek(scrub.doubleValue);}
    catch(const std::exception& e){[self problem:e.what()];}
}
-(void)tick:(id)sender {
    if(finished)return;
    if(getppid()!=parent){[self closeEditor:nil];return;}
    auto p=session->plugin;
    if(session->pending.exchange(false))p->on_main_thread(p);
    auto request=resizeRequest.exchange(0);
    if(request){uint32_t w=request>>32,h=uint32_t(request);[self fitWidth:w height:h];}
    try {
        if(needsFlush.exchange(false))session->params->flush(p,&session->inputs,&session->outputs);
        if(!transport)return;
        if(needsRestart.exchange(false))transport->restart();
        transport->pump();
        if(!scrub.cell.isHighlighted)scrub.doubleValue=transport->time();
        NSString* title=transport->playing()?@"Пауза":@"Слушать";
        if(![play.title isEqual:title])play.title=title;
        NSString* time=[NSString stringWithFormat:@"%@ / %@",timestamp(transport->time()),timestamp(transport->duration())];
        if(![clockText.stringValue isEqual:time])clockText.stringValue=time;
    } catch(const std::exception& e){[self problem:e.what()];}
}
-(void)apply:(id)sender {
    try {
        if(transport)transport->pause();
        // Audition switches must not turn the exported track into a delta or solo.
        char* args[9]={};args[6]=(char*)"Delta=0";args[7]=(char*)"Bypass=0";args[8]=(char*)"Bass Audition=0";
        session->configure(false,9,args);
        session->saveState(destination.fileSystemRepresentation);
        accepted=true;
        [self closeEditor:nil];
    } catch(const std::exception& e){[self problem:e.what()];}
}
-(void)closeEditor:(id)sender {[window close];}
-(void)windowWillClose:(NSNotification*)notification {
    finished=true;
    [timer invalidate];timer=nil;
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
       modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}
-(int)finish {
    [timer invalidate];timer=nil;
    transport.reset();
    if(created){gui->hide(session->plugin);gui->destroy(session->plugin);created=false;}
    return accepted ? 0:2;
}
@end

int main(int argc,char** argv) {
    @autoreleasepool {
        if(argc<6)return 1;
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        Session session;
        EasyWindow* editor=[EasyWindow new];
        try {
            [editor start:&session count:argc args:argv];
            [NSApp run];
            return [editor finish];
        } catch(const std::exception& e) {
            std::fprintf(stderr,"%s\n",e.what());[editor finish];return 1;
        }
    }
}
