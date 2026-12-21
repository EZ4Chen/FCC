#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>
#include "service.hpp"

// Finder launches a menu-bar app. CLI invocations use the same POSIX
// entry point and never start AppKit, including package checks and CI.
@interface FCCDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic,strong) NSStatusItem *item;
@property(nonatomic) BOOL stopping;
@property(nonatomic) BOOL finished;
@property(nonatomic) int exitCode;
@end

@implementation FCCDelegate
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    BOOL chinese=[NSLocale.preferredLanguages.firstObject hasPrefix:@"zh"];
    self.item=[NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    self.item.button.title=@"FCC";
    NSMenu *menu=[[NSMenu alloc] initWithTitle:@"FactoryCC"];
    [menu addItemWithTitle:[NSString stringWithUTF8String:"FactoryCC " FCC_VERSION]
                    action:nullptr keyEquivalent:@""];
    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *quit=[menu addItemWithTitle:chinese ? @"退出 FactoryCC" : @"Quit FactoryCC"
                                    action:@selector(terminate:) keyEquivalent:@"q"];
    quit.target=NSApp;
    self.item.menu=menu;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        @autoreleasepool {
            fcc::LanguageScope language(chinese ? fcc::Language::Chinese : fcc::Language::English);
            NSString *message=nil;
            int result=1;
            try {
                result=fcc::run({"FactoryCC","--quiet"});
            }catch(const std::exception& e){
                message=[NSString stringWithUTF8String:e.what()];
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                self.finished=YES;
                self.exitCode=result;
                if(message&&!self.stopping){
                    NSAlert *alert=[NSAlert new];
                    alert.messageText=@"FactoryCC";
                    alert.informativeText=message;
                    [alert runModal];
                }
                if(self.stopping)[NSApp replyToApplicationShouldTerminate:YES];
                else [NSApp terminate:nil];
            });
        }
    });
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
    if(self.finished)return NSTerminateNow;
    self.stopping=YES;
    fcc::requestShutdown();
    return NSTerminateLater;
}
@end

namespace fcc {
int menuApplication(){
    @autoreleasepool {
        NSApplication *application=NSApplication.sharedApplication;
        FCCDelegate *delegate=[FCCDelegate new];
        application.delegate=delegate;
        [application run];
        return delegate.exitCode;
    }
}
}
