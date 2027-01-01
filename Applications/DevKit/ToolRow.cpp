#include "DesignView.h"
#include "ToolRow.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace kit {
namespace {
template<class Base>
class CompactToggle final : public Base {
public:
    CompactToggle(wxWindow* parent, const auto& label)
        : Base(parent,wxID_ANY,label,wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT)
    {
#ifdef __WXGTK3__
        // wxGTK only applies its exact-fit padding rule to ordinary buttons.
        this->GTKApplyCssStyle("* { padding:0 }");
        this->InvalidateBestSize();
#endif
    }
};

void matchButton(wxToggleButton& control, wxButton& reference, bool bitmap)
{
#ifdef __APPLE__
    // wxWidgets resets the bezel when it installs a new bitmap.
    matchButtonBezel(control,reference);
#endif
    const int height = reference.GetBestSize().y;
    const int width = bitmap ? std::max(height,control.FromDIP(30)) : wxDefaultCoord;
    control.SetMinSize({width,height});
}
void followDpi(wxToggleButton* control, wxButton& reference, bool bitmap)
{
    control->Bind(wxEVT_DPI_CHANGED,[control,&reference,bitmap](wxDPIChangedEvent& e) {
        e.Skip();
        control->CallAfter([control,&reference,bitmap] {
            matchButton(*control,reference,bitmap);
            control->GetParent()->Layout();
        });
    });
}
wxBitmapBundle drawnIcon(const char* path)
{
    auto stroke = utf8(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT).GetAsString(wxC2S_HTML_SYNTAX));
    auto svg = std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"><path fill="none" stroke=")") +
        stroke + R"(" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" d=")" + path + R"("/></svg>)";
    constexpr int toolIcon = 16;
    return wxBitmapBundle::FromSVG(svg.c_str(),wxSize(toolIcon,toolIcon));
}
} // namespace

wxToggleButton* textToggle(wxWindow* parent, const wxString& label, wxButton& reference)
{
    auto* control = new CompactToggle<wxToggleButton>(parent,label);
    onAppearance(*control,[control,&reference] { matchButton(*control,reference,false); });
    followDpi(control,reference,false);
    return control;
}
wxBitmapToggleButton* iconToggle(wxWindow* parent, const wxString& label, const char* path, wxButton& reference)
{
    auto* control = new CompactToggle<wxBitmapToggleButton>(parent,wxNullBitmap);
    control->SetName(label);
    control->SetToolTip(label);
    onAppearance(*control,[control,path,&reference] {
        control->SetBitmap(drawnIcon(path));
        matchButton(*control,reference,true);
    });
    followDpi(control,reference,true);
    return control;
}
wxButton* iconButton(wxWindow* parent, const wxString& label, const char* path)
{
    auto* control = new wxBitmapButton(parent,wxID_ANY,drawnIcon(path),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
    control->SetName(label);
    control->SetClientData(const_cast<char*>(path));
    onAppearance(*control,[control] { control->SetBitmap(drawnIcon(static_cast<const char*>(control->GetClientData()))); });
    return control;
}
void setIcon(wxButton& control, const wxString& label, const char* path)
{
    if (control.GetClientData()==path) return;
    control.SetClientData(const_cast<char*>(path));
    control.SetName(label);
    control.SetBitmap(drawnIcon(path));
}
void overflowItem(wxMenu& popup, wxWindow* control)
{
    auto* check=dynamic_cast<wxToggleButton*>(control);
    auto label=control->GetLabel();
    if (label.empty()) label=control->GetName();
    auto* item=check ? popup.AppendCheckItem(wxID_ANY,label) : popup.Append(wxID_ANY,label);
    if (check) item->Check(check->GetValue());
    item->Enable(control->IsEnabled());
    popup.Bind(wxEVT_MENU,[check,control](wxCommandEvent&) {
        wxCommandEvent click(check ? wxEVT_TOGGLEBUTTON : wxEVT_BUTTON,control->GetId());
        if (check) check->SetValue(!check->GetValue());
        click.SetEventObject(control);
        control->GetEventHandler()->ProcessEvent(click);
    },item->GetId());
}
void Command::append(wxMenu& menu) const
{
    auto* item=menu.Append(wxID_ANY,label);
    item->Enable(enabled);
    menu.Bind(wxEVT_MENU,[invoke=run](wxCommandEvent&) { invoke(); },item->GetId());
}
void fitRow(wxWindow& host, wxBoxSizer& row, wxButton& more)
{
    const auto padding=host.FromDIP(gap/2);
    const int reserve=more.GetBestSize().x+padding;
    int available=host.GetClientSize().x;
    bool clipped=false;
    for (auto* item : row.GetChildren()) {
        if (item->GetWindow()==&more) break;
        if (!item->IsWindow()) { available-=item->CalcMin().x; continue; }
        const int width=item->GetWindow()->GetEffectiveMinSize().x+padding;
        clipped|=available<width+reserve;
        item->Show(!clipped);
        available-=width;
    }
    more.Show(clipped);
    row.Layout();
}

ActionRow::ActionRow(wxWindow* host, std::function<void()> after, std::function<void(wxMenu&)> others)
    : host_(host), after_(std::move(after)), others_(std::move(others)), row_(new wxBoxSizer(wxHORIZONTAL)),
      more_(compactButton(host,"...","More actions for this selection"))
{
    more_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        if (others_) others_(popup);
        if (popup.GetMenuItemCount() && visible_<current_.size()) popup.AppendSeparator();
        for (auto i=visible_;i<current_.size();++i) {
            if (i>visible_ && current_[i-1].section!=current_[i].section) popup.AppendSeparator();
            current_[i].append(popup);
        }
        if (popup.GetMenuItemCount()) { more_->PopupMenu(&popup); after_(); }
    });
    row_->AddStretchSpacer();
    row_->Add(more_,0,wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT,host->FromDIP(gap/2));
}
int ActionRow::reserve() const { return more_->GetBestSize().x+host_->FromDIP(gap); }
bool ActionRow::show(Commands next, const std::function<wxString(const Command&)>& unavailable)
{
    std::erase_if(next,[](const Command& c) { return !c.toolbar; });
    const bool relayout=!std::ranges::equal(current_,next,{},&Command::label,&Command::label);
    current_=std::move(next);
    for (std::size_t i=0;i<current_.size();++i) {
        auto& c=current_[i];
        if (i==slots_.size()) {
            auto* b=compactButton(host_,c.label,c.label);
            slots_.push_back(b);
            row_->Insert(i,b,0,wxALIGN_CENTER_VERTICAL | wxLEFT);
            b->Bind(wxEVT_BUTTON,[this,i](wxCommandEvent&) {
                if (i>=current_.size() || !current_[i].enabled) return;
                auto invoke=current_[i].run;
                invoke();
                after_();
            });
        }
        auto* b=slots_[i];
        if (b->GetLabel()!=c.label) { b->SetName(c.label); b->SetLabel(c.label); b->InvalidateBestSize(); }
        const bool changed=b->Enable(c.enabled);
        if (relayout || changed) b->SetToolTip(c.enabled ? c.label : unavailable(c));
    }
    return relayout;
}
void ActionRow::fit(int available, bool clipped)
{
    const auto padding=host_->FromDIP(gap/2);
    visible_=0;
    for (std::size_t i=0;i<slots_.size();++i) {
        auto* b=slots_[i];
        const int space=i && i<current_.size() && current_[i-1].section!=current_[i].section ? host_->FromDIP(gap) : padding;
        row_->GetItem(b)->SetBorder(space);
        const int width=b->GetBestSize().x+space;
        const bool fits=i<current_.size() && available>=width+(i+1<current_.size() ? reserve() : 0);
        b->Show(fits);
        available-=width;
        if (fits) ++visible_;
        else available=0;
    }
    more_->Show(clipped || visible_<current_.size());
    // Only the tool row changes. A synthetic canvas resize would invalidate the pointer mapping.
    row_->Layout();
}

bool wheelNavigation(const wxMouseEvent& event, visual::Viewport& view, schuimm::Vec2 cursor, float unit)
{
    // macOS sends many small events per swipe, some of them without movement.
    if (!event.GetWheelRotation() || event.GetWheelDelta()<=0) return false;
    const float steps=float(event.GetWheelRotation())/float(event.GetWheelDelta());
    const bool horizontal=event.GetWheelAxis()==wxMOUSE_WHEEL_HORIZONTAL;
    bool touch=false;
#ifdef __WXOSX__
    touch=preciseScrolling() && !event.CmdDown();
#endif
    if (horizontal || touch) {
        const float distance=steps*unit*(touch ? 10.f : 40.f);
        view.pan(horizontal ? schuimm::Vec2{-distance,0} : schuimm::Vec2{0,distance});
    } else view.magnify(std::pow(1.15f,steps),cursor);
    return true;
}
} // namespace kit
