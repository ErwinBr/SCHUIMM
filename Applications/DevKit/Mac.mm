#include "Design.h"
#import <Cocoa/Cocoa.h>

namespace kit {
void applyAppearance(const std::string& appearance)
{
    if (@available(macOS 10.14, *)) {
        NSApp.appearance = appearance == "system" ? nil :
            [NSAppearance appearanceNamed:appearance == "dark" ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    }
}

bool supportsAppearance()
{
    if (@available(macOS 10.14, *)) return true;
    return false;
}
} // namespace kit
