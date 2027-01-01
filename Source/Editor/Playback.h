#pragma once
#include "Animation/AnimationPlayer.h"
#include <cstdint>
#include <optional>

namespace schuimm::editor::visual {
// Preview playback of a clip with exposures or keyframes. It knows only the timing. The runtime's
// AnimationPlayer plays the preview range as a clip of its own, so every position is exact and
// equal to the game's. Nothing here belongs to a document.
//
// The range includes its start and excludes its end. A repeating preview goes from the end
// directly to the start: what lies outside the range is never passed.
class PreviewPlayback {
public:
    // What the clip says.
    struct Timing {
        std::uint64_t length=0; // Timeline frames.
        int fps=0;              // 0 while the clip has none that can be used.
        bool loop=false;
        friend bool operator==(const Timing&,const Timing&)=default;
    };
    struct Range {
        std::uint64_t start=0,end=0;
        friend bool operator==(const Range&,const Range&)=default;
    };
    // Another clip: stopped at frame 0, without a range, repeating as the clip does. Keeps the speed.
    void reset(const Timing&);
    // The same clip after an edit. Playback goes on where it was, if that place still exists.
    void update(const Timing&);
    bool playable() const;
    const Timing& timing() const { return timing_; }

    // From the playhead. From the start of the range when the playhead is outside it, or was put on
    // the last frame of a preview that does not repeat.
    void play();
    void pause();
    void stop(); // And back to the start of the range.
    void restart();
    void seek(std::uint64_t frame); // Pauses. Any frame of the clip, also outside the range.
    void advance(std::uint64_t flicks);

    bool playing() const { return player_.status()==animation::PlaybackStatus::Playing; }
    std::uint64_t frame() const;    // The timeline frame to show, always within the clip.
    std::uint64_t position() const; // In 1/timelineUnitsPerFrame frames from the start of the clip.

    bool loop() const { return loop_.value_or(timing_.loop); }
    void setLoop(bool);
    std::uint32_t speed() const { return player_.speed(); }
    void setSpeed(std::uint32_t units); // Requires isPlaybackSpeed(units).
    Range range() const { return range_.value_or(Range{0,timing_.length}); }
    bool limited() const { return range_.has_value(); }
    void setRange(std::optional<Range>); // Limited to the clip. An empty or complete one is no range.
    // The playhead's frame becomes the first or last one. The other side moves out of the way.
    void startHere();
    void endHere();
private:
    void rebuild();
    void place(animation::PlaybackStatus,std::uint64_t position,std::uint32_t remainder,bool startPending);
    Timing timing_;
    std::optional<bool> loop_;
    std::optional<Range> range_;
    animation::AnimationClipRef clip_; // The range.
    animation::AnimationPlayer player_;
    std::uint64_t offset_=0; // Where the player's clip starts.
    std::uint64_t still_=0;  // The playhead while the player is stopped.
};
} // namespace schuimm::editor::visual
