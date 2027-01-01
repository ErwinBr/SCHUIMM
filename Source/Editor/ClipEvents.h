#pragma once
#include "Editor/Values.h"
#include <map>
#include <set>

// The events of any animation clip, with exposures or keyframes. They know a clip only by its
// length and whether it loops. Its JSON has them in `events`, in file order, which is also the order
// of events on one timeline frame.
namespace schuimm::editor::visual {
using Indices=std::set<int>;

struct ClipMark { // An animation event.
    std::string key;
    int index=0;
    std::optional<std::uint32_t> frame;
    std::string name, defect;
};
// Where the runtime accepts events.
struct EventRules {
    std::uint64_t length=0;
    bool loop=false;
    // The end of a clip that plays once may have events. The end of a loop is its frame 0.
    std::uint64_t last() const { return loop && length ? length-1 : length; }
    bool allows(std::uint64_t frame) const { return frame<=last(); }
};
// The events that share a frame with `event`, in the order in which they happen.
std::vector<int> sharedFrame(const std::vector<ClipMark>& events,int event);
// Indices in timeline order. Events without a usable frame come last.
std::vector<int> timelineOrder(const std::vector<ClipMark>& events);

// Changes of a clip's JSON. They check what they write and return where the events are afterwards.
// An event that comes to a frame by itself happens after the events that are already there.
namespace events {
Result<Indices> add(json::Json& clip,const EventRules&,std::uint64_t frame,const std::string& name);
Status rename(json::Json& clip,const Indices&,const std::string& name);
Result<Indices> setFrame(json::Json& clip,const EventRules&,const Indices&,std::uint64_t frame);
Result<Indices> move(json::Json& clip,const EventRules&,const Indices&,std::int64_t by);
// The first copy comes at `frame`, the others at the same distances.
Result<Indices> duplicate(json::Json& clip,const EventRules&,const Indices&,std::uint64_t frame);
Result<Indices> order(json::Json& clip,int event,int step); // Among the events of its frame.
Status remove(json::Json& clip,const Indices&);
// Gives events new frames, where they happen before or after the events that are already there. Those
// that come to the same frame keep the order that they had in time.
struct Destination { std::uint32_t frame=0; bool before=false; };
Result<Indices> place(json::Json& clip,const std::map<int,Destination>&);
// Calls visit(index, frame, name) for the events with a usable frame.
void each(const json::Json& clip,const std::function<void(int,std::uint32_t,const std::string&)>& visit);
} // namespace events
} // namespace schuimm::editor::visual
