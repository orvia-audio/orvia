#import <AppKit/AppKit.h>
#include <stdint.h>

uint32_t orvia_host_japanese(void) {
    @autoreleasepool {
        return [NSLocale.preferredLanguages.firstObject hasPrefix:@"ja"];
    }
}

uint32_t orvia_host_visible(uint32_t raise) {
    @autoreleasepool {
        for (NSWindow *window in NSApp.windows) {
            if (![window.title hasPrefix:@"Orvia"]) continue;
            if (raise) {
                [NSApp unhide:nil];
                if (window.miniaturized) [window deminiaturize:nil];
                [window makeKeyAndOrderFront:nil];
                [NSApp activateIgnoringOtherApps:YES];
            }
            return window.visible && !window.miniaturized && !NSApp.hidden &&
                   (window.occlusionState & NSWindowOcclusionStateVisible) != 0;
        }
        return 1;
    }
}
