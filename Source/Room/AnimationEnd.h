#pragma once

// What a resource says about playback channels and completion (AnimationChannels.h has the
// rules): the implicit "base" channel, declared channel names, and what a finished playback does.

#include "Core/Common/Error.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace schuimm::room {

inline constexpr std::string_view baseChannel = "base";
// Channels per entity, base included.
inline constexpr std::size_t maxAnimationChannels = 16;

// A logical animation's `on_finish`.
enum class AnimationEnd : std::uint8_t {
    Hold,    // A finished playback keeps contributing its last pose (the default).
    Release, // A finished playback stops contributing.
};

[[nodiscard]] const char* animationEndName(AnimationEnd end) noexcept;
[[nodiscard]] std::optional<AnimationEnd> parseAnimationEnd(std::string_view name) noexcept;

// Checks declared channel names (base excluded): identifiers, unique, not "base", at most
// maxAnimationChannels - 1. InvalidData; the message starts with the offending entry ("[1]: ...")
// or describes the count.
[[nodiscard]] Status checkChannelNames(std::span<const std::string> names);

} // namespace schuimm::room
