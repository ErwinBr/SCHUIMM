#include "Editor/Timeline.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace schuimm::editor::visual {
namespace {
// 1, 2, 5, 10, 20, 50 and so on.
std::uint64_t following(std::uint64_t step)
{
    auto lead=step;
    while (lead>=10) lead/=10;
    return lead==2 ? step/2*5 : step*2;
}
} // namespace
void TimelineScale::clamp(std::uint64_t length,double width)
{
    left=std::max(0.,std::min(left,double(length)-visible(width)));
}
void TimelineScale::reveal(double from,double to,std::uint64_t length,double width)
{
    if (to>left+visible(width)) left=to-visible(width);
    if (from<left) left=from;
    clamp(length,width);
}
void TimelineScale::zoom(double factor,double x,std::uint64_t length,double width,double widest)
{
    if (!std::isfinite(factor) || factor<=0 || width<=0) return;
    const double at=frame(x),whole=length ? width/double(length) : widest;
    pixels=std::clamp(pixels*factor,std::min(whole,widest/32),widest);
    left=at-x/pixels;
    clamp(length,width);
}
void TimelineScale::fit(std::uint64_t length,double width,double widest)
{
    if (width>0) pixels=length ? std::min(width/double(length),widest) : widest;
    left=0;
}
RulerSteps rulerSteps(double pixels,double labelWidth,double tickWidth)
{
    constexpr auto most=std::numeric_limits<std::uint64_t>::max()/10;
    RulerSteps out;
    while (double(out.label)*pixels<labelWidth && out.label<most) out.label=following(out.label);
    while (out.tick<out.label && (double(out.tick)*pixels<tickWidth || out.label%out.tick)) out.tick=following(out.tick);
    return out;
}
std::uint64_t moved(TimelineMove move,std::uint64_t frame,std::uint64_t length,std::span<const std::uint64_t> boundaries)
{
    if (!length) return 0;
    const auto last=length-1;
    frame=std::min(frame,last);
    switch (move) {
        case TimelineMove::Start: return 0;
        case TimelineMove::End: return last;
        case TimelineMove::PreviousFrame: return frame ? frame-1 : 0;
        case TimelineMove::NextFrame: return std::min(frame+1,last);
        case TimelineMove::PreviousBoundary: {
            const auto at=std::ranges::lower_bound(boundaries,frame);
            return at==boundaries.begin() ? frame : *std::prev(at);
        }
        case TimelineMove::NextBoundary: {
            const auto at=std::ranges::upper_bound(boundaries,frame);
            return at==boundaries.end() || *at>last ? frame : *at;
        }
    }
    return frame;
}
std::string secondsText(std::uint64_t frames,int fps)
{
    char out[48];
    std::snprintf(out,sizeof out,"%.3f s",fps>0 ? double(frames)/fps : 0.);
    return out;
}
} // namespace schuimm::editor::visual
