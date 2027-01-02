#include "Editor/Playback.h"
#include <algorithm>

namespace schuimm::editor::visual {
using animation::PlaybackStatus;
using animation::timelineUnitsPerFrame;

void PreviewPlayback::reset(const Timing& timing)
{
    player_.stop();
    still_=0;
    placed_=false;
    loop_.reset();
    range_.reset();
    passed_.clear();
    timing_=timing;
    rebuild();
}
void PreviewPlayback::update(const Timing& timing)
{
    if (timing==timing_) return;
    // The place is read with the old timing, but must lie within the new clip.
    const auto now=frame();
    if (timing.events!=timing_.events) passed_.clear();
    timing_=timing;
    if (timing_.length<=now) { player_.stop(); still_=timing_.length ? timing_.length-1 : 0; placed_=true; }
    setRange(range_);
}
bool PreviewPlayback::playable() const
{
    return timing_.length && timing_.length<=animation::maxClipLength &&
           timing_.fps>=animation::minClipFps && timing_.fps<=animation::maxClipFps;
}
// Stays within the limits of AnimationPlayer::fits().
void PreviewPlayback::place(PlaybackStatus status,std::uint64_t position,std::uint32_t remainder,bool startPending)
{
    auto state=player_.state();
    state.hasClip=clip_.isValid();
    state.status=status;
    state.position=position;
    state.remainder=remainder;
    state.startPending=startPending;
    player_.restoreState(clip_,state);
}
// In frames of the range. The end of a clip that plays once may have events. They happen when the
// preview gets there. When it repeats, that is the moment before its first frame comes again, which is
// how the runtime's traversal orders an event at the very end.
std::vector<animation::ClipEvent> PreviewPlayback::eventsInRange() const
{
    const auto [start,end]=range();
    const bool ending=end==timing_.length && !timing_.loop;
    std::vector<animation::ClipEvent> out;
    for (const auto& event : timing_.events)
        if (event.frame>=start && (event.frame<end || (ending && event.frame==end))) out.push_back({std::uint32_t(event.frame-start),event.name});
    return out;
}
void PreviewPlayback::rebuild()
{
    const auto before=player_.state();
    const auto at=position(),now=frame();
    clip_={};
    if (playable()) {
        const auto [start,end]=range();
        auto resource=std::make_shared<animation::AnimationResource>();
        auto& clip=resource->clips.emplace_back();
        clip.name="preview";
        clip.fps=std::uint32_t(timing_.fps);
        clip.loop=loop();
        clip.length=std::uint32_t(end-start);
        clip.events=eventsInRange();
        clip_=*animation::AnimationClipRef::find(std::move(resource),"preview");
    }
    offset_=range().start;
    still_=now;
    place(PlaybackStatus::Stopped,0,0,false);
    if (!clip_.isValid()) return;
    const bool moving=before.status==PlaybackStatus::Playing || before.status==PlaybackStatus::Paused;
    const auto first=range().start*timelineUnitsPerFrame,last=range().end*timelineUnitsPerFrame;
    if (moving && at>=first && at<last)
        place(before.status,at-first,before.remainder,before.startPending && at==first && !before.remainder);
    else if (before.status==PlaybackStatus::Playing) player_.restart();
}
std::uint64_t PreviewPlayback::position() const
{
    return player_.status()==PlaybackStatus::Stopped ? still_*timelineUnitsPerFrame : offset_*timelineUnitsPerFrame+player_.position();
}
std::uint64_t PreviewPlayback::frame() const
{
    if (player_.status()==PlaybackStatus::Stopped) return still_;
    // A finished clip stays on its last frame.
    return offset_+std::min<std::uint64_t>(player_.timelineFrame(),player_.clip().length()-1);
}
void PreviewPlayback::play()
{
    if (!clip_.isValid() || playing()) return;
    const auto [start,end]=range();
    const auto now=frame();
    if (player_.status()==PlaybackStatus::Finished || now<start || now>=end ||
        (!loop() && placed_ && now==end-1)) { restart(); return; }
    if (player_.status()==PlaybackStatus::Stopped) seek(now);
    placed_=false;
    player_.resume();
}
void PreviewPlayback::pause() { player_.pause(); }
void PreviewPlayback::stop()
{
    player_.stop();
    passed_.clear();
    still_=range().start;
    placed_=false;
}
void PreviewPlayback::restart()
{
    passed_.clear();
    placed_=false;
    player_.restart();
}
void PreviewPlayback::seek(std::uint64_t frame)
{
    passed_.clear();
    still_=timing_.length ? std::min(frame,timing_.length-1) : 0;
    placed_=true;
    const auto [start,end]=range();
    if (!clip_.isValid() || still_<start || still_>=end) place(PlaybackStatus::Stopped,0,0,false);
    else place(PlaybackStatus::Paused,(still_-start)*timelineUnitsPerFrame,0,still_==start);
}
animation::EventTraversal PreviewPlayback::advance(std::uint64_t flicks)
{
    if (!playing()) return {};
    for (auto& entry : passed_) entry.ago+=flicks;
    const auto stretch=player_.advance(flicks);
    return animation::forEachCrossedEvent(clip_,stretch,animation::maxEventsPerAdvance,[this](const animation::ClipEvent& event) {
        if (passed_.size()==maxPassed) passed_.pop_front();
        passed_.push_back({{std::uint32_t(event.frame+offset_),event.name},0});
    });
}
void PreviewPlayback::setLoop(bool loop)
{
    loop_=loop;
    rebuild();
}
void PreviewPlayback::setSpeed(std::uint32_t units) { player_.setSpeed(units); }
void PreviewPlayback::setRange(std::optional<Range> range)
{
    if (range) {
        range->end=std::min(range->end,timing_.length);
        if (range->start>=range->end || *range==Range{0,timing_.length}) range.reset();
    }
    range_=range;
    rebuild();
}
void PreviewPlayback::startHere()
{
    const auto now=frame();
    const auto end=range().end;
    setRange(Range{now,end>now ? end : timing_.length});
}
void PreviewPlayback::endHere()
{
    const auto now=frame();
    const auto start=range().start;
    setRange(Range{start<=now ? start : 0,now+1});
}
} // namespace schuimm::editor::visual
