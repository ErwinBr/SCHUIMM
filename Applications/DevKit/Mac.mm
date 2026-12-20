#include "Design.h"
#import <Cocoa/Cocoa.h>

namespace kit {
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
