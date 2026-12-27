#include "TestFramework.h"

#include "Platform/macOS/CocoaPlatform.h"
#include "Platform/macOS/CocoaWindow.h"

using namespace schuimm;

SCHUIMM_TEST(CocoaFocus_ReconcilesKeyStateBeforeFirstClickAndWhileIdle)
{
    @autoreleasepool {
        Logger logger(LogLevel::Info);
        cocoa::CocoaPlatform platform(logger);
        cocoa::CocoaWindow window(platform, logger, WindowDescription{});
        NSView* view = window.contentView();
        NSWindow* native = view.window;
        std::vector<WindowEvent> events;
        platform.pollEvents();
        window.drainEvents(events);
        events.clear();

        // Simulate a stale last notification without needing permission to switch apps or
        // requiring a foreground desktop on CI. The live key state is authoritative.
        bool key = native.keyWindow;
        const auto staleNotification = [&] {
            if (key) {
                [native.delegate windowDidResignKey:
                    [NSNotification notificationWithName:NSWindowDidResignKeyNotification object:native]];
            } else {
                [native.delegate windowDidBecomeKey:
                    [NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:native]];
            }
        };
        staleNotification();
        NSEvent* click = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(20, 20)
                                       modifierFlags:0 timestamp:0 windowNumber:native.windowNumber
                                             context:nil eventNumber:1 clickCount:1 pressure:1];
        [view mouseDown:click];
        window.drainEvents(events);
        bool focused = key;
        key = native.keyWindow; // A deliberate click can itself make the window key.
        bool clicked = false;
        for (const auto& event : events) {
            if (const auto* focus = std::get_if<FocusChangedEvent>(&event)) focused = focus->focused;
            if (std::holds_alternative<MouseButtonEvent>(event)) {
                CHECK(focused == key);
                clicked = true;
            }
        }
        CHECK(clicked);
        CHECK(focused == key);

        events.clear();
        staleNotification();
        window.drainEvents(events);
        for (const auto& event : events) {
            if (const auto* focus = std::get_if<FocusChangedEvent>(&event)) focused = focus->focused;
        }
        CHECK(focused == key);
        events.clear();
        window.drainEvents(events);
        CHECK(events.empty());
    }
}
