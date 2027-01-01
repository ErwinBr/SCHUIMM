#include "Editor/ClipEvents.h"
#include "Animation/AnimationResource.h"
#include "Resource/ResourceName.h"
#include <algorithm>
#include <limits>

namespace schuimm::editor::visual {
using json::Json;
using namespace values;
namespace {
constexpr int maxFrame=int(animation::maxClipLength);
std::optional<int> frameOf(const Json& entry) { return entry.is_object() ? integer(member(entry,"frame"),0,maxFrame) : std::nullopt; }

Result<Json*> listOf(Json& clip,const Indices& wanted={})
{
    if (!member(clip,"events")) clip["events"]=Json::array();
    Json& list=clip["events"];
    if (!list.is_array()) return reject("Repair the events of this clip in JSON first.");
    if (!wanted.empty() && (*wanted.begin()<0 || std::size_t(*wanted.rbegin())>=list.size())) return reject("Select events of this clip.");
    for (int i : wanted) if (!list[std::size_t(i)].is_object()) return reject("Repair event "+std::to_string(i+1)+" in JSON first.");
    return &list;
}
Status checkName(const std::string& name)
{
    if (!json::isValidIdentifier(name)) return reject(std::string("Choose an event name. ")+identifierHint);
    if (name.size()>animation::maxClipEventNameBytes)
        return reject("An event name has at most "+std::to_string(animation::maxClipEventNameBytes)+" characters.");
    return {};
}
Status checkFrame(const EventRules& rules,std::int64_t frame)
{
    if (frame>=0 && rules.allows(std::uint64_t(frame))) return {};
    auto message="Choose a frame from 0 to "+std::to_string(rules.last())+".";
    if (rules.loop && frame==std::int64_t(rules.length)) message+=" The end of a clip that loops is its frame 0.";
    return reject(std::move(message));
}
} // namespace

std::vector<int> sharedFrame(const std::vector<ClipMark>& events,int event)
{
    std::vector<int> out;
    if (event<0 || std::size_t(event)>=events.size()) return out;
    const auto frame=events[std::size_t(event)].frame;
    for (const auto& e : events) if (frame ? e.frame==frame : e.index==event) out.push_back(e.index);
    return out;
}
std::vector<int> timelineOrder(const std::vector<ClipMark>& events)
{
    std::vector<int> out;
    for (const auto& e : events) out.push_back(e.index);
    std::ranges::stable_sort(out,{},[&](int i) { return events[std::size_t(i)].frame.value_or(std::numeric_limits<std::uint32_t>::max()); });
    return out;
}

namespace events {
Result<Indices> add(Json& clip,const EventRules& rules,std::uint64_t frame,const std::string& name)
{
    auto list=listOf(clip);
    if (!list) return std::unexpected(list.error());
    if (auto good=checkName(name); !good) return std::unexpected(good.error());
    if (auto good=checkFrame(rules,std::int64_t(frame)); !good) return std::unexpected(good.error());
    (*list)->push_back({{"frame",frame},{"event",name}});
    return Indices{int((*list)->size())-1};
}
Status rename(Json& clip,const Indices& chosen,const std::string& name)
{
    if (chosen.empty()) return reject("Select events first.");
    auto list=listOf(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (auto good=checkName(name); !good) return good;
    for (int i : chosen) (**list)[std::size_t(i)]["event"]=name;
    return {};
}
Result<Indices> setFrame(Json& clip,const EventRules& rules,const Indices& chosen,std::uint64_t frame)
{
    if (chosen.empty()) return reject("Select events first.");
    if (auto good=checkFrame(rules,std::int64_t(frame)); !good) return std::unexpected(good.error());
    std::map<int,Destination> frames;
    for (int i : chosen) frames[i]={std::uint32_t(frame)};
    return place(clip,frames);
}
Result<Indices> move(Json& clip,const EventRules& rules,const Indices& chosen,std::int64_t by)
{
    if (chosen.empty()) return reject("Select events first.");
    auto list=listOf(clip,chosen);
    if (!list) return std::unexpected(list.error());
    std::map<int,Destination> frames;
    for (int i : chosen) {
        const auto frame=frameOf((**list)[std::size_t(i)]);
        if (!frame) return reject("Repair the frame of event "+std::to_string(i+1)+" first.");
        if (auto good=checkFrame(rules,*frame+by); !good) return std::unexpected(good.error());
        frames[i]={std::uint32_t(*frame+by)};
    }
    return by ? place(clip,frames) : Result<Indices>(chosen);
}
Result<Indices> duplicate(Json& clip,const EventRules& rules,const Indices& chosen,std::uint64_t frame)
{
    if (chosen.empty()) return reject("Select events first.");
    auto list=listOf(clip,chosen);
    if (!list) return std::unexpected(list.error());
    std::vector<std::pair<int,Json>> copies;
    for (int i : chosen) {
        const auto& entry=(**list)[std::size_t(i)];
        const auto at=frameOf(entry);
        if (!at) return reject("Repair the frame of event "+std::to_string(i+1)+" first.");
        copies.emplace_back(*at,entry);
    }
    std::ranges::stable_sort(copies,{},&std::pair<int,Json>::first);
    const auto by=std::int64_t(frame)-copies.front().first;
    Indices out;
    for (auto& [at,entry] : copies) {
        if (auto good=checkFrame(rules,at+by); !good) return std::unexpected(good.error());
        entry["frame"]=at+by;
        out.insert(int((*list)->size()));
        (*list)->push_back(std::move(entry));
    }
    return out;
}
Result<Indices> order(Json& clip,int event,int step)
{
    auto list=listOf(clip,{event});
    if (!list) return std::unexpected(list.error());
    const auto frame=frameOf((**list)[std::size_t(event)]);
    if (!frame) return reject("Repair the frame of this event first.");
    std::vector<int> group;
    for (std::size_t i=0;i<(*list)->size();++i) if (frameOf((**list)[i])==frame) group.push_back(int(i));
    const auto at=std::ranges::find(group,event)-group.begin();
    const auto to=at+step;
    if (to<0 || to>=std::ssize(group)) return reject("There is no other event on that side of this frame.");
    // One by one, so that the others keep their order.
    const int direction=step<0 ? -1 : 1;
    for (auto i=at;i!=to;i+=direction)
        std::swap((**list)[std::size_t(group[std::size_t(i)])],(**list)[std::size_t(group[std::size_t(i+direction)])]);
    return Indices{group[std::size_t(to)]};
}
Status remove(Json& clip,const Indices& chosen)
{
    if (chosen.empty()) return reject("Select events first.");
    const Json* list=member(clip,"events");
    if (!list || !list->is_array() || *chosen.begin()<0 || std::size_t(*chosen.rbegin())>=list->size()) return reject("Select events of this clip.");
    for (auto i=chosen.rbegin();i!=chosen.rend();++i) clip["events"].erase(std::size_t(*i));
    if (clip["events"].empty()) clip.erase("events");
    return {};
}
Result<Indices> place(Json& clip,const std::map<int,Destination>& frames)
{
    Indices chosen;
    for (const auto& entry : frames) chosen.insert(entry.first);
    auto found=listOf(clip,chosen);
    if (!found) return std::unexpected(found.error());
    Json& list=**found;
    constexpr int unknown=std::numeric_limits<int>::max();
    std::map<int,std::vector<int>> groups; // By new frame, in file order.
    std::vector<int> before;
    std::set<int> met;
    for (std::size_t i=0;i<list.size();++i) {
        const auto old=frameOf(list[i]);
        before.push_back(old.value_or(unknown));
        const auto to=frames.find(int(i));
        if (to!=frames.end()) { list[i]["frame"]=to->second.frame; met.insert(int(to->second.frame)); }
        if (to!=frames.end()) groups[int(to->second.frame)].push_back(int(i));
        else if (old) groups[*old].push_back(int(i));
    }
    std::map<int,int> where;
    for (int frame : met) {
        const auto& slots=groups[frame];
        auto order=slots;
        std::ranges::stable_sort(order,{},[&](int i) { 
            const auto to=frames.find(i);
            return std::pair{to==frames.end() ? 0 : to->second.before ? -1 : 1,before[std::size_t(i)]};
        });
        std::vector<Json> entries;
        for (int i : order) entries.push_back(list[std::size_t(i)]);
        for (std::size_t i=0;i<slots.size();++i) {
            list[std::size_t(slots[i])]=std::move(entries[i]);
            where[order[i]]=slots[i];
        }
    }
    Indices out;
    for (int i : chosen) out.insert(where.at(i));
    return out;
}
void each(const Json& clip,const std::function<void(int,std::uint32_t,const std::string&)>& visit)
{
    const Json* list=member(clip,"events");
    if (!list || !list->is_array()) return;
    for (std::size_t i=0;i<list->size();++i) if (const auto frame=frameOf((*list)[i])) {
        const Json* name=member((*list)[i],"event");
        visit(int(i),std::uint32_t(*frame),name && name->is_string() ? name->get<std::string>() : std::string{});
    }
}
} // namespace events
} // namespace schuimm::editor::visual
