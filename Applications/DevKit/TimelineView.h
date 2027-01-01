#pragma once
#include "Editor/Timeline.h"
#include <functional>
#include <span>
#include <vector>
#include <wx/panel.h>
#include <wx/scrolbar.h>
#include <wx/timer.h>

class wxBoxSizer;
class wxButton;
class wxDC;
class wxStaticText;
namespace kit {
// The shared part of a timeline: its ruler, playhead, zoom, scrolling and gestures. A derived view
// draws the contents of one kind of clip and handles the mouse there. Nothing here edits a resource
// and no window exists for a frame or a block.
class TimelineView : public wxWindow {
public:
    using Move = schuimm::editor::visual::TimelineMove;
    struct Actions {
        std::function<void(std::uint64_t frame)> seek; // The designer moved the playhead.
        std::function<void(wxKeyEvent&)> key;          // Keys that the timeline does not use.
        std::function<void(const wxString&)> say;      // A readout during a gesture, empty afterwards.
    };
    void go(Move move);
    void zoom(double factor); // Around the playhead, or the middle when it is out of view.
    void fit();
    void cancel(); // Ends a gesture without its result.
    bool dragging() const { return gesture_!=Gesture::None; }
    // A key that moves the playhead or zooms. Also for keys pressed in the preview.
    bool navigate(const wxKeyEvent& event);
    void scrollOn(); // Repeated while a gesture is held at an edge.
    void restart() { fresh_=true; } // Another clip: choose a new scale.
    std::uint64_t frame() const { return frame_; }
    const schuimm::editor::visual::TimelineScale& scale() const { return scale_; }
    wxRect ruler() const;
    wxRect lane() const; // The contents, below the ruler.
protected:
    TimelineView(wxWindow* parent, int laneHeight, Actions actions);
    void setClip(std::uint64_t length, std::uint64_t frame); // Shows the playhead when it moved.
    void reveal(double from, double to);
    std::uint64_t length() const { return length_; }
    std::uint64_t frameAt(int x) const; // Limited to the clip.
    void say(const wxString& message) { actions_.say(message); }

    virtual std::vector<std::uint64_t> boundaries() const = 0;
    virtual void paintLane(wxDC& dc, const wxRect& area) = 0;
    virtual bool press(wxMouseEvent& event) = 0;  // True when a gesture starts.
    virtual void drag(wxPoint point) = 0;         // Also repeated while the view scrolls by itself.
    virtual void release() = 0;                   // After the last drag(). The gesture is over.
    virtual void dropped() = 0;                   // The gesture was cancelled.
    virtual bool scrolls() const { return true; } // Whether the gesture scrolls at the edges.
    virtual void hover(wxPoint point) = 0;
private:
    enum class Gesture { None, Scrub, Lane };
    void paint();
    void paintRuler(wxDC& dc);
    void motion(wxPoint point);
    void wheel(wxMouseEvent& event);
    void zoomAt(double factor, double x);
    void fitScroll();
    void end();
    Actions actions_;
    wxScrollBar* bar_;
    wxTimer edge_{this};
    schuimm::editor::visual::TimelineScale scale_;
    std::uint64_t length_ = 0, frame_ = 0;
    bool fresh_ = true;
    Gesture gesture_ = Gesture::None;
    wxPoint last_;
};

// The buttons and readout that belong to a timeline.
class TimelineBar final : public wxPanel {
public:
    // `boundary` is what the timeline steps over: an exposure, or a keyframe.
    TimelineBar(wxWindow* parent, const wxString& boundary);
    void attach(TimelineView& view) { view_=&view; }
    void show(std::uint64_t frame, std::uint64_t length, int fps); // 0 when the FPS is unknown.
    wxButton* button(const wxString& name) const;
private:
    TimelineView* view_ = nullptr;
    wxBoxSizer* row_;
    wxButton* more_ = nullptr;
    wxStaticText* readout_ = nullptr;
};
} // namespace kit
