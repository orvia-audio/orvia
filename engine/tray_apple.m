#import <AppKit/AppKit.h>
#include <stdint.h>

static NSStatusItem *item;
static NSInteger selected;
static int language = -1;

@interface OrviaActions : NSObject
- (void)select:(NSMenuItem *)sender;
@end
@implementation OrviaActions
- (void)select:(NSMenuItem *)sender { selected = sender.tag; }
@end

static void setup(void) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];
    item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSImage *icon = [NSImage imageWithSize:NSMakeSize(18,18) flipped:NO drawingHandler:^BOOL(NSRect r) {
        [[NSColor blackColor] setStroke];
        for (CGFloat inset = 1; inset < 8; inset += 4) {
            NSBezierPath *ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, inset, inset)];
            ring.lineWidth = 1.7;
            [ring stroke];
        }
        return YES;
    }];
    icon.template = YES;
    item.button.image = icon;
    item.button.toolTip = @"Orvia";
    static OrviaActions *actions;
    actions = [OrviaActions new];
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Orvia"];
    for (int i=1; i<=2; ++i) {
        NSMenuItem *entry = [menu addItemWithTitle:@"" action:@selector(select:) keyEquivalent:@""];
        entry.target = actions;
        entry.tag = i;
    }
    item.menu = menu;
}

uint32_t orvia_tray_poll(uint32_t ja, uint32_t ms) {
    @autoreleasepool {
        if (!item) setup();
        if (language != (int)ja) {
            [item.menu itemAtIndex:0].title = ja ? @"Orvia を開く" : @"Open Orvia";
            [item.menu itemAtIndex:1].title = ja ? @"Orvia を終了" : @"Quit Orvia";
            language = ja;
        }
        NSDate *until = [NSDate dateWithTimeIntervalSinceNow:ms/1000.0];
        NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until
                                               inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event) [NSApp sendEvent:event];
        [NSApp updateWindows];
        uint32_t result = (uint32_t)selected;
        selected = 0;
        return result;
    }
}

void orvia_tray_close(void) {
    @autoreleasepool {
        if (item) [NSStatusBar.systemStatusBar removeStatusItem:item];
        item = nil;
    }
}
