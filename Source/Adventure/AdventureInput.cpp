#include "Adventure/AdventureInput.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace schuimm::adventure {

void AdventureInput::configure(Extent2D window, Extent2D framebuffer, PresentationSettings presentation, bool focused,
                               bool minimized)
{
    window_ = window;
    framebuffer_ = framebuffer;
    presentation_ = presentation;
    focused_ = focused;
    minimized_ = minimized;
    if (!focused_ || minimized_) clearInput();
    if (minimized_) clearPointer();
    if (!screenPosition()) {
        buttons_.fill(false);
        move_.reset();
    }
}

std::optional<Vec2> AdventureInput::screenPosition() const noexcept
{
    if (!focused_ || minimized_ || !pointer_ || window_.isEmpty() || framebuffer_.isEmpty() ||
        presentation_.virtualResolution.isEmpty()) return std::nullopt;

    const Extent2D size = presentation_.virtualResolution;
    const Vec2 point = windowToVirtual(*pointer_, window_, framebuffer_, size, presentation_.integerScaling);
    if (point.x >= 0.0f && point.y >= 0.0f && point.x < static_cast<float>(size.width) &&
        point.y < static_cast<float>(size.height)) return point;
    return std::nullopt;
}

void AdventureInput::updatePointer(Vec2 position)
{
    pointer_ = position;
    if (!screenPosition()) {
        buttons_.fill(false);
        move_.reset();
    }
}

void AdventureInput::syncPointer(std::optional<Vec2> position)
{
    if (position) updatePointer(*position);
    else clearPointer();
}

void AdventureInput::clearPointer()
{
    pointer_.reset();
    buttons_.fill(false);
    move_.reset();
}

void AdventureInput::clearInput()
{
    buttons_.fill(false);
    move_.reset();
    keys_.fill(false);
}

bool AdventureInput::isDown(Key key) const noexcept
{
    const auto index = static_cast<std::size_t>(key);
    return index < keys_.size() && keys_[index];
}

bool AdventureInput::isDown(MouseButton button) const noexcept
{
    const auto index = static_cast<std::size_t>(button);
    return index < buttons_.size() && buttons_[index];
}

void AdventureInput::collect(const WindowEvent& event, const Camera2D* camera, bool hasRoom,
                             const std::function<script::Value(Vec2)>& pick)
{
    const auto toRoom = [&](Vec2 screen) { return hasRoom && camera != nullptr ? camera->screenToWorld(screen) : screen; };
    std::visit([&](const auto& e) {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, WindowResizedEvent>) {
            configure(e.windowSize, e.framebufferSize, presentation_, focused_, minimized_);
        } else if constexpr (std::is_same_v<T, FocusChangedEvent>) {
            focused_ = e.focused;
            if (!focused_) clearInput();
        } else if constexpr (std::is_same_v<T, MinimizedChangedEvent>) {
            minimized_ = e.minimized;
            if (minimized_) {
                clearInput();
                clearPointer();
            }
        } else if constexpr (std::is_same_v<T, MouseExitedEvent>) {
            clearPointer();
        } else if constexpr (std::is_same_v<T, KeyEvent>) {
            const auto index = static_cast<std::uint32_t>(e.key);
            if (focused_ && !minimized_ && e.key != Key::Unknown && index < keys_.size() &&
                !e.repeat && std::exchange(keys_[index], e.down) != e.down) {
                events_.push_back({e.down ? InputHandler::KeyPressed : InputHandler::KeyReleased, {}, index});
            }
        } else if constexpr (std::is_same_v<T, MouseButtonEvent>) {
            updatePointer(e.position);
            const auto index = static_cast<std::uint32_t>(e.button);
            if (const auto point = screenPosition(); point && index < buttons_.size() &&
                std::exchange(buttons_[index], e.down) != e.down) {
                events_.push_back({e.down ? InputHandler::MousePressed : InputHandler::MouseReleased,
                                   toRoom(*point), index, pick(*point)});
            }
        } else if constexpr (std::is_same_v<T, MouseMovedEvent>) {
            updatePointer(e.position);
            if (const auto point = screenPosition(); point && hasRoom) {
                move_ = Move{events_.size(), toRoom(*point)};
            }
        } else if constexpr (std::is_same_v<T, MouseWheelEvent>) {
            if (e.position) updatePointer(*e.position);
            if (hasRoom && screenPosition() && std::isfinite(e.delta.x) && std::isfinite(e.delta.y)) {
                events_.push_back({InputHandler::MouseScrolled, e.delta});
            }
        }
    }, event);
}

void AdventureInput::roomChanged()
{
    // Button transitions retain their original target, including references to the old room.
    std::erase_if(events_, [](const AdventureInputEvent& event) {
        return event.handler == InputHandler::MouseScrolled;
    });
    move_.reset();
}

std::vector<AdventureInputEvent> AdventureInput::takeEvents()
{
    std::vector<AdventureInputEvent> events;
    events.swap(events_);
    if (move_) {
        events.insert(events.begin() + static_cast<std::ptrdiff_t>(move_->insertion),
                      {InputHandler::MouseMoved, move_->roomPosition});
        move_.reset();
    }
    return events;
}

} // namespace schuimm::adventure
