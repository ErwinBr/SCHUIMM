#pragma once
#include "Editor/Animations.h"
#include "Thumbnails.h"
#include "TimelineView.h"

namespace kit {
// The exposures of a clip as adjacent blocks. The width of a block is its hold. The lane reports
// finished gestures and never edits anything itself.
class ExposureLane final : public TimelineView {
public:
    using Indices = schuimm::editor::visual::Indices;
    struct Edits {
        std::function<void(Indices selected, std::uint64_t frame)> pick;
        std::function<void(Indices moved, int to)> move;
        std::function<void(int exposure, int hold)> hold;
        std::function<void()> menu, open;
    };
    ExposureLane(wxWindow* parent, const schuimm::editor::Session& owner, Actions actions, Edits edits, EventStrip::Edits events);
    // The clip belongs to the caller and stays valid until the next call.
    void show(const schuimm::editor::visual::ClipView* clip, Indices selected, std::uint64_t frame, bool writable);
    void revealExposures(const Indices& exposures);
    // Where something dropped at this point is inserted.
    int boundary(wxPoint point) const;
    wxPoint centre(int exposure) const; // For the smoke test.
    wxPoint edge(int exposure) const;
private:
    enum class Drag { None, Press, Move, Hold };
    std::vector<std::uint64_t> boundaries() const override;
    void paintLane(wxDC& dc, const wxRect& area) override;
    bool press(wxMouseEvent& event) override;
    void drag(wxPoint point) override;
    void release() override;
    void dropped() override { drag_ = Drag::None; }
    bool scrolls() const override { return drag_ != Drag::Press; }
    void hover(wxPoint point) override;
    void fitPictures();
    wxRect block(const schuimm::editor::visual::Exposure& exposure) const; // Limited to the lane.
    int hit(wxPoint point) const;     // The exposure at a point, or -1.
    int edgeAt(wxPoint point) const;  // The exposure whose end is at a point, or -1.
    const schuimm::editor::Session& owner_;
    Edits edits_;
    std::unique_ptr<Thumbnails> pictures_;
    int pictureSide_ = 0;
    const schuimm::editor::visual::ClipView* clip_ = nullptr;
    Indices selected_;
    bool writable_ = false, keep_ = false;
    Drag drag_ = Drag::None;
    wxPoint start_;
    double startFrame_ = 0; // Under the mouse when the gesture started.
    int grabbed_ = -1, anchor_ = -1, to_ = -1, hold_ = 0;
};
} // namespace kit
