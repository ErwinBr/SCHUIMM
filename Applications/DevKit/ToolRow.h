#pragma once
#include "Design.h"
#include <functional>
#include <vector>
#include <wx/sizer.h>
#include <wx/tglbtn.h>

namespace kit {
// Toolbar pieces shared by the design views. A toggle takes the metrics of `reference`, a native
// push button of the same row, for the current theme and DPI.
wxToggleButton* textToggle(wxWindow* parent, const wxString& label, wxButton& reference);
// `path` is the outline of a 24 x 24 icon (SVG path data), drawn in the button text colour.
wxBitmapToggleButton* iconToggle(wxWindow* parent, const wxString& label, const char* path, wxButton& reference);
wxButton* iconButton(wxWindow* parent, const wxString& label, const char* path);
void setIcon(wxButton& control, const wxString& label, const char* path); // Of an iconButton.
// Offers a control that does not fit its row as an item of a "..." menu.
void overflowItem(wxMenu& popup, wxWindow* control);

struct Command {
    wxString label;
    std::function<void()> run;
    bool enabled = true;
    wxString section;
    bool toolbar = true;
    void append(wxMenu& menu) const;
};
using Commands = std::vector<Command>;

// Shows as many controls of a row as fit, and `more` (the row's last control) when some do not.
void fitRow(wxWindow& host, wxBoxSizer& row, wxButton& more);
// Buttons for the current selection's commands. Those that do not fit move to a "..." menu.
class ActionRow {
public:
    // `after` runs once a command has finished. `others` adds the hidden controls that share the
    // row to its menu.
    ActionRow(wxWindow* host, std::function<void()> after, std::function<void(wxMenu&)> others = {});
    wxBoxSizer* sizer() const { return row_; }
    int reserve() const; // The width of the "..." button.
    // True when the commands changed: the host has to fit the row again.
    bool show(Commands next, const std::function<wxString(const Command&)>& unavailable);
    // `clipped`: other controls of the row are already hidden.
    void fit(int available, bool clipped = false);
    const Commands& commands() const { return current_; }
    wxButton* button(std::size_t index) const { return slots_.at(index); }
    bool reachable() const { return visible_ == current_.size() || more_->IsShown(); }
private:
    wxWindow* host_;
    std::function<void()> after_;
    std::function<void(wxMenu&)> others_;
    wxBoxSizer* row_;
    wxButton* more_;
    std::vector<wxButton*> slots_;
    Commands current_;
    std::size_t visible_ = 0;
};
} // namespace kit
