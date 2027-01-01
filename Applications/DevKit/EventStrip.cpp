#include "EventStrip.h"
#include "Design.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <wx/control.h>
#include <wx/dc.h>
#include <wx/settings.h>

namespace kit {
using namespace schuimm::editor::visual;
namespace {
constexpr int reach=5, flagSize=8;
wxString number(std::uint64_t n) { return wxString::Format("%llu",static_cast<unsigned long long>(n)); }
wxString nameOf(const ClipMark& event) { return event.name.empty() ? wxString("(no name)") : text(event.name); }
}

EventStrip::EventStrip(wxWindow& host, const TimelineScale& scale, Edits edits) : host_(host), scale_(scale), edits_(std::move(edits)) {}
bool EventStrip::show(const Marks* events, Indices selected, EventRules rules, bool writable)
{
    const bool stale=events!=events_ || (moving_ && !writable);
    if (stale || rules_.length!=rules.length || rules_.loop!=rules.loop) {
        flags_.clear();
        // Events without a usable frame wait at the end of the clip, where they can be selected.
        if (events) for (int i : timelineOrder(*events)) {
            const auto frame=(*events)[std::size_t(i)].frame;
            const auto at=std::min<std::uint64_t>(frame.value_or(rules.length),rules.length);
            if (flags_.empty() || flags_.back().frame!=at) flags_.push_back({at,{}});
            flags_.back().events.push_back(i);
        }
    }
    events_=events;
    selected_=std::move(selected);
    rules_=rules;
    writable_=writable;
    if (selected_.empty()) anchor_=-1;
    else if (!selected_.contains(anchor_)) anchor_=*selected_.begin();
    return stale;
}
bool EventStrip::flash(std::vector<schuimm::animation::ClipEvent> passed)
{
    if (passed==passed_) return false;
    passed_=std::move(passed);
    return true;
}
// Far flags stay within the range of native coordinates.
int EventStrip::place(std::uint64_t frame) const
{
    return int(std::lround(std::clamp(scale_.x(double(frame)),-1e4,double(host_.GetClientSize().x)+1e4)));
}
int EventStrip::x(int event) const
{
    for (const auto& flag : flags_) if (std::ranges::contains(flag.events,event)) return place(flag.frame);
    return -1;
}
std::uint64_t EventStrip::frameAt(int x) const
{
    return std::min(std::uint64_t(std::max(0.,scale_.frame(x))),rules_.last());
}
wxString EventStrip::label(const Flag& flag) const
{
    const auto& marks=*events_;
    const auto chosen=std::ranges::count_if(flag.events,[&](int i) { return selected_.contains(i); });
    if (flag.events.size()>1 && chosen==1) {
        const auto at=std::ranges::find_if(flag.events,[&](int i) { return selected_.contains(i); });
        return nameOf(marks[std::size_t(*at)])+wxString::Format(" (%d of %zu)",int(at-flag.events.begin())+1,flag.events.size());
    }
    wxString out;
    for (std::size_t i=0;i<flag.events.size() && i<8;++i) out+=(i ? ", " : "")+nameOf(marks[std::size_t(flag.events[i])]);
    return out;
}
// The nearest pole, or else the name behind it.
int EventStrip::hit(wxPoint p) const
{
    if (!events_ || flags_.empty()) return -1;
    const auto after=std::ranges::upper_bound(flags_,p.x,{},[&](const Flag& flag) { return place(flag.frame); });
    const int next=after==flags_.end() ? -1 : int(after-flags_.begin()),before=int(after-flags_.begin())-1;
    const int close=host_.FromDIP(reach);
    const int left=before<0 ? close+1 : p.x-place(flags_[std::size_t(before)].frame);
    const int right=next<0 ? close+1 : place(flags_[std::size_t(next)].frame)-p.x;
    if (std::min(left,right)<=close) return left<=right ? before : next;
    if (before<0) return -1;
    return left<=host_.GetTextExtent(label(flags_[std::size_t(before)])).x+host_.FromDIP(flagSize) ? before : -1;
}
void EventStrip::paint(wxDC& dc, const wxRect& area) const
{
    const auto paper=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW),ink=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(paper));
    dc.DrawRectangle(area);
    dc.SetPen(wxPen(colour(Role::Grid)));
    dc.DrawLine(area.x,area.GetBottom(),area.GetRight()+1,area.GetBottom());
    if (!events_) return;
    const wxDCClipper clip(dc,area);
    const int size=host_.FromDIP(flagSize),pad=host_.FromDIP(3),top=area.y+(area.height-dc.GetCharHeight())/2;
    // At the right edge a flag points to the left, so that the one on the end of a clip is visible.
    auto pole=[&](int x,const wxColour& shade) {
        const bool turned=x+size>area.width;
        x=std::min(x,area.width-1);
        dc.SetPen(wxPen(shade,host_.FromDIP(1)));
        dc.DrawLine(x,area.y,x,area.GetBottom());
        dc.SetBrush(wxBrush(shade));
        const wxPoint cloth[]{{x,area.y+pad},{turned ? x-size : x+size,area.y+pad+size/2},{x,area.y+pad+size}};
        dc.DrawPolygon(3,cloth);
    };
    if (flags_.empty()) {
        dc.SetTextForeground(colour(Role::Disabled));
        if (rules_.length) dc.DrawText(writable_ ? "Double-click to add an event" : "No events",area.x+pad,top);
    }
    // From the flag whose name may reach into view.
    auto first=std::ranges::lower_bound(flags_,0,{},[&](const Flag& flag) { return place(flag.frame); });
    if (first!=flags_.begin()) --first;
    int drawn=-1;
    for (auto at=first;at!=flags_.end();++at) {
        const int x=place(at->frame);
        if (x>area.width) break;
        const bool chosen=std::ranges::any_of(at->events,[&](int i) { return selected_.contains(i); });
        const bool wrong=std::ranges::any_of(at->events,[&](int i) { return !(*events_)[std::size_t(i)].defect.empty(); });
        const bool passed=std::ranges::any_of(passed_,[&](const auto& event) { return event.frame==at->frame; });
        // Many flags on one pixel are one flag.
        if (x==drawn && !chosen && !wrong && !passed) continue;
        drawn=x;
        const auto shade=passed ? colour(Role::Success) : wrong ? colour(Role::Error) : chosen ? colour(Role::Selection) : ink;
        const auto next=std::next(at);
        int room=(next==flags_.end() ? area.width : std::min(area.width,place(next->frame)))-x-size-2*pad;
        int left=x+size+pad;
        if (room>size) {
            const auto name=wxControl::Ellipsize(label(*at),dc,wxELLIPSIZE_END,room);
            if (chosen || passed) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(shade));
                dc.DrawRectangle(x,area.y+1,left-x+dc.GetTextExtent(name).x+pad,area.height-2);
            }
            dc.SetTextForeground(passed ? paper : chosen ? wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT) : wrong ? shade : ink);
            dc.DrawText(name,left,top);
            pole(x,passed ? paper : chosen ? wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT) : shade);
        } else pole(x,shade);
    }
    if (moving_) for (const auto& flag : flags_)
        if (std::ranges::any_of(flag.events,[&](int i) { return selected_.contains(i); }))
            pole(place(std::uint64_t(std::int64_t(flag.frame)+by_)),colour(Role::Selection));
}

bool EventStrip::press(const wxMouseEvent& event)
{
    moving_=false;
    by_=0;
    grabbed_=-1;
    if (!events_) return false;
    start_=event.GetPosition();
    startFrame_=scale_.frame(start_.x);
    const int at=hit(start_);
    if (at<0) { edits_.pick({},frameAt(start_.x)); return false; }
    const auto flag=flags_[std::size_t(at)];
    auto next=selected_;
    if (event.ShiftDown() && anchor_>=0) {
        int from=at;
        for (std::size_t i=0;i<flags_.size();++i) if (std::ranges::contains(flags_[i].events,anchor_)) from=int(i);
        next.clear();
        for (int i=std::min(from,at);i<=std::max(from,at);++i) for (int e : flags_[std::size_t(i)].events) next.insert(e);
    } else if (event.CmdDown()) {
        const bool all=std::ranges::all_of(flag.events,[&](int i) { return next.contains(i); });
        for (int i : flag.events) if (all) next.erase(i); else next.insert(i);
        anchor_=flag.events.front();
    } else if (std::ranges::none_of(flag.events,[&](int i) { return next.contains(i); })) {
        next={flag.events.front()};
        anchor_=flag.events.front();
    } else grabbed_=at; // A click without a drag chooses among the events of this frame.
    const bool again=grabbed_>=0;
    edits_.pick(std::move(next),flag.frame);
    if (!events_ || std::size_t(at)>=flags_.size() || event.ShiftDown() || event.CmdDown()) { grabbed_=-1; return false; }
    grabbed_=at;
    if (!again) anchor_=-2; // Just selected: releasing changes nothing.
    return true;
}
wxString EventStrip::drag(wxPoint p)
{
    if (!writable_ || !events_ || grabbed_<0 || (!moving_ && std::abs(p.x-start_.x)<host_.FromDIP(reach))) return {};
    std::int64_t low=std::numeric_limits<std::int64_t>::max(),high=0;
    for (const auto& flag : flags_) if (std::ranges::any_of(flag.events,[&](int i) { return selected_.contains(i); })) {
        low=std::min(low,std::int64_t(flag.frame));
        high=std::max(high,std::int64_t(flag.frame));
    }
    if (high<low) return {};
    moving_=true;
    const auto last=std::int64_t(rules_.last());
    by_=std::clamp(std::int64_t(std::llround(scale_.frame(p.x)-startFrame_)),-low,std::max(-low,last-high));
    const auto to=std::uint64_t(std::int64_t(flags_[std::size_t(grabbed_)].frame)+by_);
    auto out=selected_.size()==1 ? nameOf((*events_)[std::size_t(*selected_.begin())]) : wxString::Format("%zu events",selected_.size());
    return out+"    Frame "+number(to)+(to==rules_.length ? ", the end of the clip" : "");
}
void EventStrip::release()
{
    const int at=std::exchange(grabbed_,-1);
    const bool moved=std::exchange(moving_,false);
    const auto by=std::exchange(by_,0);
    const bool fresh=anchor_==-2;
    if (fresh) anchor_=selected_.empty() ? -1 : *selected_.begin();
    if (!events_ || at<0) return;
    const auto flag=flags_[std::size_t(at)];
    const auto to=std::uint64_t(std::int64_t(flag.frame)+by);
    if (moved) { if (by) edits_.move(selected_,by,to); return; }
    if (fresh) return;
    // Clicking again goes to the next event of the frame. A larger selection becomes one event.
    const auto now=std::ranges::find_if(flag.events,[&](int i) { return selected_.contains(i); });
    const auto next=selected_.size()>1 || now==flag.events.end() || std::next(now)==flag.events.end() ? flag.events.begin() : std::next(now);
    anchor_=*next;
    edits_.pick({*next},flag.frame);
}
void EventStrip::drop()
{
    grabbed_=-1;
    moving_=false;
    by_=0;
}
void EventStrip::doubleClick(wxPoint p)
{
    if (!events_ || !writable_) return;
    if (hit(p)>=0) edits_.open();
    else edits_.add(frameAt(p.x));
}
void EventStrip::pickAt(wxPoint p)
{
    const int at=events_ ? hit(p) : -1;
    if (!events_) return;
    if (at<0) { edits_.pick({},frameAt(p.x)); return; }
    const auto flag=flags_[std::size_t(at)];
    if (std::ranges::none_of(flag.events,[&](int i) { return selected_.contains(i); })) edits_.pick({flag.events.front()},flag.frame);
}
wxString EventStrip::tip(wxPoint p) const
{
    const int at=hit(p);
    if (at<0) return {};
    const auto& flag=flags_[std::size_t(at)];
    wxString out;
    for (std::size_t n=0;n<flag.events.size() && n<20;++n) {
        const auto& event=(*events_)[std::size_t(flag.events[n])];
        out+=(n ? "\n" : "")+nameOf(event)+(event.frame ? "    Frame "+number(*event.frame) : wxString());
        if (!event.defect.empty()) out+="\n"+text(event.defect);
    }
    return out;
}
} // namespace kit
