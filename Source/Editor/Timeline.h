#pragma once
#include <cstdint>

namespace schuimm::editor::visual {
// Places timeline frames on a strip of pixels. Any clip length the runtime accepts is exact here.
struct TimelineScale {
    double left=0;    // The timeline frame at the left edge.
    double pixels=40; // The width of one timeline frame.
    double x(double frame) const { return (frame-left)*pixels; }
    double frame(double x) const { return left+x/pixels; }
    double visible(double width) const { return width/pixels; }
    // Keeps the strip filled while the clip is longer than the strip.
    void clamp(std::uint64_t length,double width);
    // Scrolls as little as possible to show [from, to). The start wins when both do not fit.
    void reveal(double from,double to,std::uint64_t length,double width);
};
} // namespace schuimm::editor::visual
