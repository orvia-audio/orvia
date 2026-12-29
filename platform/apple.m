#import <AppKit/AppKit.h>
#include <stdint.h>

// The Core Audio callbacks run independently of the processing worker.
// Tell macOS about the worker's deadline while a live route is open. Keep
// normal idle sleep and balance every activity when its worker finishes.
void *audio_begin_activity(void) {
    @autoreleasepool {
        id token = [NSProcessInfo.processInfo
            beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
            reason:@"Processing live microphone audio"];
        return (__bridge_retained void *)token;
    }
}

void audio_end_activity(void *token) {
    @autoreleasepool {
        [NSProcessInfo.processInfo endActivity:(__bridge_transfer id)token];
    }
}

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
