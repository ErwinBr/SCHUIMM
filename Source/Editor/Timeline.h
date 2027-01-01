#pragma once
#include <cstdint>
#include <span>
#include <string>

// What every timeline shares, whether its clip has exposures or keyframes. Knows no resource.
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
    // Zooms around a pixel, from the whole clip (or less) up to frames of `widest` pixels.
    void zoom(double factor,double x,std::uint64_t length,double width,double widest);
    // The whole clip, in frames of at most `widest` pixels.
    void fit(std::uint64_t length,double width,double widest);
};
// Which frames a ruler marks: multiples of `tick`, with a number at multiples of `label`.
struct RulerSteps { std::uint64_t label=1,tick=1; };
RulerSteps rulerSteps(double pixels,double labelWidth,double tickWidth);

enum class TimelineMove { Start,PreviousBoundary,PreviousFrame,NextFrame,NextBoundary,End };
// Where the playhead goes. `boundaries` are sorted frames: the starts of exposures, or keyframes.
// Without a boundary on that side the playhead stays. The end is the last frame of the clip.
std::uint64_t moved(TimelineMove,std::uint64_t frame,std::uint64_t length,std::span<const std::uint64_t> boundaries);

std::string secondsText(std::uint64_t frames,int fps); // "0.250 s"
} // namespace schuimm::editor::visual
