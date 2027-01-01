#include "Editor/Timeline.h"
#include <algorithm>

namespace schuimm::editor::visual {
void TimelineScale::clamp(std::uint64_t length,double width)
{
    left=std::max(0.,std::min(left,double(length)-visible(width)));
}
void TimelineScale::reveal(double from,double to,std::uint64_t length,double width)
{
    if (to>left+visible(width)) left=to-visible(width);
    if (from<left) left=from;
    clamp(length,width);
}
} // namespace schuimm::editor::visual
