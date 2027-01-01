#pragma once
#include "Editor/ClipEvents.h"
#include "Editor/Playback.h"
#include "Editor/Timeline.h"
#include <wx/window.h>

class wxDC;
namespace kit {
// The events of a clip as flags on a timeline, for exposures and keyframes alike. Events on one
// frame share a flag. The strip is part of the window of its timeline. It reports finished gestures
// and never edits anything itself.
class EventStrip {
public:
    using Indices = schuimm::editor::visual::Indices;
    using Marks = std::vector<schuimm::editor::visual::ClipMark>;
    struct Edits {
        std::function<void(Indices selected, std::uint64_t frame)> pick;
        // `to` is the new frame of the event under the mouse.
        std::function<void(Indices moved, std::int64_t by, std::uint64_t to)> move;
        std::function<void(std::uint64_t frame)> add;
        std::function<void()> open;
    };
    EventStrip(wxWindow& host, const schuimm::editor::visual::TimelineScale& scale, Edits edits);
    // The events belong to the caller and stay valid until the next call. True when a gesture
    // cannot go on.
    bool show(const Marks* events, Indices selected, schuimm::editor::visual::EventRules rules, bool writable);
    // Highlights events that the preview just passed. True when that changes something.
    bool flash(std::vector<schuimm::animation::ClipEvent> passed);
    void paint(wxDC& dc, const wxRect& area) const;
    bool press(const wxMouseEvent& event); // True when a gesture starts.
    wxString drag(wxPoint point);          // Returns a readout.
    void release();
    void drop();
    bool moving() const { return moving_; }
    void doubleClick(wxPoint point);
    void pickAt(wxPoint point); // For a menu: keeps a selection that includes the event.
    wxString tip(wxPoint point) const;
    int x(int event) const; // For the smoke test.
private:
    struct Flag { std::uint64_t frame = 0; std::vector<int> events; };
    int place(std::uint64_t frame) const;
    wxString label(const Flag& flag) const;
    int hit(wxPoint point) const; // A flag, or -1.
    std::uint64_t frameAt(int x) const;
    wxWindow& host_;
    const schuimm::editor::visual::TimelineScale& scale_;
    Edits edits_;
    const Marks* events_ = nullptr;
    std::vector<Flag> flags_; // By frame.
    Indices selected_;
    schuimm::editor::visual::EventRules rules_;
    std::vector<schuimm::animation::ClipEvent> passed_;
    bool writable_ = false, moving_ = false;
    wxPoint start_;
    double startFrame_ = 0;
    int grabbed_ = -1, anchor_ = -1;
    std::int64_t by_ = 0;
};
} // namespace kit
