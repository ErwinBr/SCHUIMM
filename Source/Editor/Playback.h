#pragma once
#include "Animation/AnimationPlayer.h"
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace schuimm::editor::visual {
// Preview playback of a clip with exposures or keyframes. It knows only the timing and
// the events. The runtime's
// AnimationPlayer plays the preview range as a clip of its own, so every position is exact and
// equal to the game's. Nothing here belongs to a document.
//
// The range includes its start and excludes its end. A repeating preview goes from the end
// directly to the start: what lies outside the range is never passed.
//
// Events are reported where the game would run their handlers, and nothing is run. Moving the playhead
// passes none.
class PreviewPlayback {
public:
    // What the clip says.
    struct Timing {
        std::uint64_t length=0; // Timeline frames.
        int fps=0;              // 0 while the clip has none that can be used.
        bool loop=false;
        std::vector<animation::ClipEvent> events{}; // Sorted by frame, as in the runtime.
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

    // From the playhead. From the start of the range when the preview has finished, when the playhead
    // is outside the range, or when it was put on the last frame of a preview that does not repeat.
    // After pause() it always goes on, also on the last frame.
    void play();
    void pause();
    void stop(); // And back to the start of the range.
    void restart();
    void seek(std::uint64_t frame); // Pauses. Any frame of the clip, also outside the range.
    // Passes events in the order of the game, at most animation::maxEventsPerAdvance. Returns their
    // number and how many more there were.
    animation::EventTraversal advance(std::uint64_t flicks);
    struct Passed {
        animation::ClipEvent event;
        std::uint64_t ago=0; // Flicks of playing time.
    };
    // The last events of this playback, the newest at the end.
    static constexpr std::size_t maxPassed=8;
    const std::deque<Passed>& passed() const { return passed_; }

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
    std::vector<animation::ClipEvent> eventsInRange() const;
    void place(animation::PlaybackStatus,std::uint64_t position,std::uint32_t remainder,bool startPending);
    Timing timing_;
    std::optional<bool> loop_;
    std::optional<Range> range_;
    animation::AnimationClipRef clip_; // The range.
    animation::AnimationPlayer player_;
    std::deque<Passed> passed_;
    std::uint64_t offset_=0; // Where the player's clip starts.
    std::uint64_t still_=0;  // The playhead while the player is stopped.
    bool placed_=false;      // Whether the playhead was put where it is. It did not get there by playing.
};
} // namespace schuimm::editor::visual
