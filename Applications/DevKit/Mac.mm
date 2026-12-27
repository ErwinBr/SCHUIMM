#include "Design.h"
#import <Cocoa/Cocoa.h>

namespace kit {
void activatePlaytest(int pid)
{
    // Do not steal focus if the designer switched to another app while building.
    if (pid <= 0 || !NSApp.active) return;
    NSRunningApplication* player = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!player || player.terminated || player.active) return;
    if (@available(macOS 14.0, *)) {
        [NSApp yieldActivationToApplication:player];
        [player activateFromApplication:NSRunningApplication.currentApplication options:0];
    } else {
        [player activateWithOptions:0];
    }
}

bool playtestIsFrontmost(int pid)
{
    return pid > 0 && NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == pid;
}

void applyAppearance(const std::string& appearance)
{
    if (@available(macOS 10.14, *)) {
        NSApp.appearance = appearance == "system" ? nil :
            [NSAppearance appearanceNamed:appearance == "dark" ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        notifyAppearance();
    }
}

void detachPreviewContext(void* handle)
{
    NSOpenGLContext* context = static_cast<NSOpenGLContext*>(handle);
    if ([NSOpenGLContext currentContext] == context) [NSOpenGLContext clearCurrentContext];
    [context clearDrawable];
}

bool supportsAppearance()
{
    if (@available(macOS 10.14, *)) return true;
    return false;
}
} // namespace kit
