#include "ExposureLane.h"
#include "Design.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <wx/control.h>
#include <wx/dc.h>
#include <wx/settings.h>

namespace kit {
using namespace schuimm::editor::visual;
namespace {
constexpr int laneHeight=78, grab=5, longest=int(schuimm::animation::maxClipLength);
}

ExposureLane::ExposureLane(wxWindow* parent, const schuimm::editor::Session& owner, Actions actions, Edits edits, EventStrip::Edits events)
    : TimelineView(parent,laneHeight,std::move(actions),std::move(events)), owner_(owner), edits_(std::move(edits))
{
    SetName("Exposures");
    fitPictures();
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) { e.Skip(); fitPictures(); });
    Bind(wxEVT_LEFT_DCLICK,[this](wxMouseEvent& e) {
        if (hit(e.GetPosition())>=0) edits_.open();
        else e.Skip();
    });
    Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent& e) {
        cancel();
        const auto point=e.GetPosition()==wxDefaultPosition ? wxDefaultPosition : ScreenToClient(e.GetPosition());
        const int at=eventMenu(point) ? -1 : hit(point);
        if (at>=0 && !selected_.contains(at)) edits_.pick({at},clip_->exposures[std::size_t(at)].start);
        edits_.menu();
    });
}
// A taller timeline has larger pictures, in a few sizes so that resizing seldom makes new ones.
void ExposureLane::fitPictures()
{
    int side=40;
    for (int larger : {64,96,144}) if (lane().height>=FromDIP(larger+laneHeight-40)) side=larger;
    if (side==pictureSide_) return;
    pictureSide_=side;
    const double density=GetContentScaleFactor();
    pictures_=std::make_unique<Thumbnails>(owner_,int(std::lround(FromDIP(side)*density)),density,[this] { Refresh(false); });
}
void ExposureLane::show(const ClipView* clip, Indices selected, std::uint64_t frame, bool writable)
{
    // A scrub goes on in a document that cannot be edited.
    if (clip!=clip_ || (drag_!=Drag::None && !writable)) cancel();
    if (!clip) showEvents(nullptr,{},{},false); // They belong to the old clip.
    clip_=clip;
    selected_=std::move(selected);
    writable_=writable;
    if (selected_.empty()) anchor_=-1;
    else if (!selected_.contains(anchor_)) anchor_=*selected_.begin();
    if (clip) setClip(clip->length,frame);
    else Refresh(false); // Keep the scale and playhead while the document is read again.
}
void ExposureLane::revealExposures(const Indices& exposures)
{
    if (!clip_ || exposures.empty() || std::size_t(*exposures.rbegin())>=clip_->exposures.size()) return;
    const auto& first=clip_->exposures[std::size_t(*exposures.begin())];
    const auto& last=clip_->exposures[std::size_t(*exposures.rbegin())];
    reveal(double(first.start),double(last.start+last.hold));
}
std::vector<std::uint64_t> ExposureLane::boundaries() const
{
    std::vector<std::uint64_t> out;
    if (clip_) for (const auto& e : clip_->exposures) out.push_back(e.start);
    return out;
}
wxRect ExposureLane::block(const Exposure& e) const
{
    const auto area=lane();
    // Far edges stay within the range of native coordinates.
    const double from=std::max(scale().x(double(e.start)),-10.),to=std::min(scale().x(double(e.start+e.hold)),area.width+10.);
    const int left=int(std::lround(from));
    return {left,area.y,std::max(1,int(std::lround(to))-left),area.height};
}
int ExposureLane::hit(wxPoint p) const
{
    if (!clip_ || clip_->exposures.empty() || !lane().Contains(p)) return -1;
    const double frame=scale().frame(p.x);
    return frame>=double(clip_->length) ? -1 : clip_->at(std::uint64_t(std::max(0.,frame)))->index;
}
int ExposureLane::edgeAt(wxPoint p) const
{
    if (!clip_ || clip_->exposures.empty() || !lane().Contains(p)) return -1;
    const double reach=FromDIP(grab);
    const int before=hit({std::max(0,p.x-int(reach)),p.y});
    if (before<0) return -1;
    const auto& e=clip_->exposures[std::size_t(before)];
    return std::abs(scale().x(double(e.start+e.hold))-p.x)<=reach ? before : -1;
}
int ExposureLane::boundary(wxPoint p) const
{
    if (!clip_) return 0;
    const int at=hit({std::clamp(p.x,0,std::max(0,lane().width-1)),lane().y+lane().height/2});
    if (at<0) return int(clip_->exposures.size());
    const auto& e=clip_->exposures[std::size_t(at)];
    return scale().frame(p.x)*2<double(e.start*2+e.hold) ? at : at+1;
}
wxPoint ExposureLane::centre(int i) const
{
    const auto r=block(clip_->exposures.at(std::size_t(i)));
    return {r.x+r.width/2,r.y+r.height/2};
}
wxPoint ExposureLane::edge(int i) const
{
    const auto& e=clip_->exposures.at(std::size_t(i));
    return {int(std::lround(scale().x(double(e.start+e.hold)))),lane().y+lane().height/2};
}

void ExposureLane::paintLane(wxDC& dc, const wxRect& area)
{
    const auto background=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW),ink=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    if (!clip_ || clip_->exposures.empty()) {
        dc.SetTextForeground(colour(Role::Disabled));
        dc.DrawLabel(clip_ ? "Add artwork to this clip, or drop it here." : "Add a clip first.",area,wxALIGN_CENTRE);
        return;
    }
    const int pad=FromDIP(3),line=dc.GetCharHeight();
    // From the first visible block to the last one.
    for (auto i=std::size_t(clip_->at(std::uint64_t(scale().left))->index);i<clip_->exposures.size();++i) {
        const auto& e=clip_->exposures[i];
        const auto r=block(e);
        if (r.x>=area.width) break;
        const bool chosen=selected_.contains(e.index);
        dc.SetPen(wxPen(chosen ? colour(Role::Selection) : e.defect.empty() ? colour(Role::Grid) : colour(Role::Error),FromDIP(chosen ? 2 : 1)));
        dc.SetBrush(wxBrush(chosen ? colour(Role::Selection) : background));
        dc.DrawRectangle(wxRect(r).Deflate(1,FromDIP(2)));
        const wxDCClipper clip(dc,wxRect(r).Deflate(FromDIP(2)));
        // What a long block shows stays in view.
        wxRect inside(r);
        if (inside.x<0) { inside.width+=inside.x; inside.x=0; }
        const wxRect picture(inside.x+pad,inside.y+pad,std::min(inside.width-2*pad,FromDIP(pictureSide_)),FromDIP(pictureSide_));
        if (picture.width>0) pictures_->draw(dc,picture,e.drawing);
        dc.SetTextForeground(chosen ? wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT) : ink);
        const int below=inside.y+FromDIP(pictureSide_)+pad;
        dc.DrawText(wxControl::Ellipsize(text(e.title()),dc,wxELLIPSIZE_MIDDLE,std::max(1,inside.width-2*pad)),inside.x+pad,below);
        // The number alone when there is no room for the word.
        auto held=wxString::Format("Hold %u",e.hold);
        if (dc.GetTextExtent(held).x>inside.width-2*pad) held=held.Mid(5);
        if (below+2*line<=area.GetBottom()) dc.DrawText(held,inside.x+pad,below+line);
    }
    if (drag_==Drag::Move || drag_==Drag::Hold) {
        const auto& exposures=clip_->exposures;
        const auto frame=drag_==Drag::Hold ? exposures[std::size_t(grabbed_)].start+std::uint64_t(hold_) :
            std::size_t(to_)<exposures.size() ? exposures[std::size_t(to_)].start : clip_->length;
        const int x=int(std::lround(std::clamp(scale().x(double(frame)),1.,double(area.width-1))));
        dc.SetPen(wxPen(colour(Role::Selection),FromDIP(3)));
        dc.DrawLine(x,area.y,x,area.GetBottom());
    }
}

bool ExposureLane::press(wxMouseEvent& event)
{
    if (!clip_) return false;
    start_=event.GetPosition();
    startFrame_=scale().frame(start_.x);
    keep_=false;
    if (const int edge=edgeAt(start_); edge>=0 && writable_ && !event.HasModifiers() && !event.ShiftDown()) {
        grabbed_=edge;
        hold_=int(clip_->exposures[std::size_t(edge)].hold);
        drag_=Drag::Hold;
        return true;
    }
    const int at=hit(start_);
    if (at<0) { edits_.pick({},clip_->length); return false; }
    const auto frame=frameAt(start_.x);
    auto next=selected_;
    if (event.ShiftDown() && anchor_>=0) {
        next.clear();
        for (int i=std::min(anchor_,at);i<=std::max(anchor_,at);++i) next.insert(i);
    } else if (event.CmdDown()) {
        if (!next.erase(at)) next.insert(at);
        anchor_=at;
    } else if (!next.contains(at)) {
        next={at};
        anchor_=at;
    } else keep_=true; // A click without a drag leaves only this one.
    edits_.pick(std::move(next),frame);
    if (!clip_ || std::size_t(at)>=clip_->exposures.size()) return false;
    grabbed_=at;
    drag_=Drag::Press;
    return true;
}
void ExposureLane::hover(wxPoint p)
{
    SetCursor(writable_ && edgeAt(p)>=0 ? wxCursor(wxCURSOR_SIZEWE) : wxNullCursor);
    if (const int at=hit(p); at>=0) {
        const auto& e=clip_->exposures[std::size_t(at)];
        const auto tip=text(e.title())+wxString::Format("\nFrames %llu to %llu",static_cast<unsigned long long>(e.start),
            static_cast<unsigned long long>(e.start+e.hold-1))+(e.defect.empty() ? wxString() : "\n"+text(e.defect));
        if (GetToolTipText()!=tip) SetToolTip(tip);
    } else UnsetToolTip();
}
void ExposureLane::drag(wxPoint p)
{
    if (!clip_ || std::size_t(grabbed_)>=clip_->exposures.size()) { cancel(); return; }
    if (drag_==Drag::Hold) {
        const auto& e=clip_->exposures[std::size_t(grabbed_)];
        hold_=int(std::clamp(double(e.hold)+std::round(scale().frame(p.x)-startFrame_),1.,double(longest)));
        say(text(e.title())+wxString::Format("    Hold %d",hold_));
    } else {
        if (!writable_ || selected_.empty() || (drag_==Drag::Press && std::abs(p.x-start_.x)<FromDIP(grab))) return;
        drag_=Drag::Move;
        to_=boundary(p);
        say(wxString::Format("Move to position %d",to_+1));
    }
    Refresh(false);
}
void ExposureLane::release()
{
    const auto drag=std::exchange(drag_,Drag::None);
    if (!clip_) return;
    if (drag==Drag::Hold && hold_!=int(clip_->exposures[std::size_t(grabbed_)].hold)) edits_.hold(grabbed_,hold_);
    else if (drag==Drag::Hold) edits_.pick({grabbed_},clip_->exposures[std::size_t(grabbed_)].start);
    else if (drag==Drag::Move) {
        // Dropping a block where it is changes nothing.
        const int first=*selected_.begin(),last=*selected_.rbegin();
        const bool together=last-first+1==int(selected_.size());
        if (!together || to_<first || to_>last+1) edits_.move(selected_,to_);
    } else if (keep_) {
        anchor_=grabbed_;
        edits_.pick({grabbed_},frameAt(start_.x));
    }
}
} // namespace kit
