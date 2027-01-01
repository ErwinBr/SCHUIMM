#pragma once
#include "Editor/Animations.h"
#include "Editor/Timeline.h"
#include "Thumbnails.h"
#include <functional>
#include <wx/scrolbar.h>
#include <wx/window.h>

namespace kit {
// The exposures of a clip as adjacent blocks. The width of a block is its hold. The lane reports
// finished gestures and never edits anything itself.
class ExposureLane final : public wxWindow {
public:
    using Indices = schuimm::editor::visual::Indices;
    struct Actions {
        std::function<void(Indices selected, std::uint64_t frame)> pick;
        std::function<void(Indices moved, int to)> move;
        std::function<void(int exposure, int hold)> hold;
        std::function<void()> menu, open;
        std::function<void(wxKeyEvent&)> key;
        std::function<void(const wxString&)> say; // A readout during a gesture, empty afterwards.
    };
    ExposureLane(wxWindow* parent, const schuimm::editor::Session& owner, Actions actions);
    // The clip belongs to the caller and stays valid until the next call.
    void show(const schuimm::editor::visual::ClipView* clip, Indices selected, std::uint64_t frame, bool writable);
    void reveal(const Indices& exposures);
    void cancel();
    bool dragging() const { return drag_!=Drag::None; }
    // Where something dropped at this point is inserted.
    int boundary(wxPoint point) const;
    wxPoint centre(int exposure) const; // For the smoke test.
    wxPoint edge(int exposure) const;
private:
    enum class Drag { None, Press, Move, Hold };
    void paint();
    void down(wxMouseEvent& event);
    void motion(wxMouseEvent& event);
    void up(wxMouseEvent& event);
    void wheel(wxMouseEvent& event);
    void fitScroll();
    wxRect lane() const;
    wxRect block(const schuimm::editor::visual::Exposure& exposure) const; // Limited to the lane.
    int hit(wxPoint point) const;     // The exposure at a point, or -1.
    int edgeAt(wxPoint point) const;  // The exposure whose end is at a point, or -1.
    Actions actions_;
    std::unique_ptr<Thumbnails> pictures_;
    wxScrollBar* bar_;
    const schuimm::editor::visual::ClipView* clip_ = nullptr;
    Indices selected_;
    std::uint64_t frame_ = 0;
    schuimm::editor::visual::TimelineScale scale_;
    bool writable_ = false, keep_ = false;
    Drag drag_ = Drag::None;
    wxPoint start_;
    int grabbed_ = -1, anchor_ = -1, to_ = -1, hold_ = 0;
};
} // namespace kit
