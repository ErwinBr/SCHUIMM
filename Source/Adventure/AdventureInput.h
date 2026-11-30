#pragma once

#include "Adventure/AdventureInterface.h"
#include "Graphics/Common/Camera2D.h"
#include "Graphics/Interface/Presentation.h"
#include "Platform/Interface/WindowEvent.h"
#include "Script/Runtime/Value.h"

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace schuimm::adventure {

struct AdventureInputEvent {
    InputHandler handler;
    Vec2 value; // Room position for motion and buttons, delta for wheel.
    std::uint32_t ordinal = 0;
    script::Value target{}; // Captured entity for a mouse button transition.
};

// Collects native events after the platform's event pump. The state reflects the latest
// transition, while queued button events keep their room position and picked entity.
class AdventureInput {
public:
    void configure(Extent2D window, Extent2D framebuffer, PresentationSettings presentation, bool focused,
                   bool minimized);
    void collect(const WindowEvent& event, const Camera2D* camera, bool hasRoom,
                 const std::function<script::Value(Vec2)>& pick);
    // Seed the current pointer on startup or restoration without emitting a motion event.
    void syncPointer(std::optional<Vec2> position);
    void roomChanged();
    [[nodiscard]] std::vector<AdventureInputEvent> takeEvents();

    [[nodiscard]] std::optional<Vec2> screenPosition() const noexcept;
    [[nodiscard]] Extent2D screenSize() const noexcept { return presentation_.virtualResolution; }
    [[nodiscard]] bool isDown(Key key) const noexcept;
    [[nodiscard]] bool isDown(MouseButton button) const noexcept;

private:
    void updatePointer(Vec2 position);
    void clearPointer();
    void clearInput();

    Extent2D window_;
    Extent2D framebuffer_;
    PresentationSettings presentation_;
    bool focused_ = false;
    bool minimized_ = false;
    std::optional<Vec2> pointer_;
    std::array<bool, keyCount> keys_{};
    std::array<bool, mouseButtonCount> buttons_{};
    std::vector<AdventureInputEvent> events_;
    struct Move {
        std::size_t insertion;
        Vec2 roomPosition;
    };
    std::optional<Move> move_;
};

} // namespace schuimm::adventure
