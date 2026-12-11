#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#include "app_loop.h"

namespace quantra {

void macos_run_loop() {
    @autoreleasepool {
        [NSApp finishLaunching];
        [NSApp run];
    }
}

void macos_terminate() {
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp terminate:nil];
    });
}

} // namespace quantra

#endif // __APPLE__
