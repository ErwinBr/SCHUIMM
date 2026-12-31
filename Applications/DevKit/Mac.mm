#include "Design.h"
#import <Cocoa/Cocoa.h>

namespace kit {
void matchButtonBezel(wxWindow& toggle, wxButton& reference)
{
    auto* button = static_cast<NSButton*>(toggle.GetHandle());
    auto* sample = static_cast<NSButton*>(reference.GetHandle());
    // Retain the native on/off behaviour and let AppKit tint the selected icon.
    button.bezelStyle = sample.bezelStyle;
    [button.image setTemplate:YES];
    toggle.InvalidateBestSize();
}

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

bool preciseScrolling()
{
    NSEvent* event = NSApp.currentEvent;
    return event && event.type == NSEventTypeScrollWheel && event.hasPreciseScrollingDeltas;
}

bool supportsAppearance()
{
    if (@available(macOS 10.14, *)) return true;
    return false;
}
} // namespace kit
