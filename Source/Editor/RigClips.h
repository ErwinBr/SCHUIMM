#pragma once
#include "Editor/References.h"

// Keyframe clips name the nodes that they move, but not a rig. Only an actor connects the two. So before
// a node is renamed or deleted, this finds out which clips mean that node, and who else plays them.
namespace schuimm::editor::visual {
struct ClipTrack { int index=0; std::string node, property; }; // `property` as it is written.
struct ClipUser {
    std::string actor, rig;            // The rig as the project index writes it, empty without one.
    std::vector<std::string> mappings; // Pointers to the `clip` of every direction that plays it.
};
struct AffectedClip {
    // Own: only actors with this rig play it. Shared: actors with another rig, or without one, do too.
    // Unbound: no actor plays it, so a node with that name proves nothing.
    enum Standing { Own, Shared, Unbound } standing=Unbound;
    std::string path;
    std::vector<ClipTrack> tracks;       // Those with one of the names.
    std::vector<ClipUser> users, others; // Actors with this rig, and the others.
};
// Clips that only actors with another rig play are not in here: they mean another node.
struct ClipReport : ReferenceReport {
    std::vector<AffectedClip> clips;
    const AffectedClip* find(std::string_view path) const;
};
// Looks at unsaved documents too. Actors and clips that cannot be read are reported when their text has
// one of the names.
ClipReport affectedClips(const Session&,const std::string& rig,const Names& nodes);

// What the designer decides before nodes of a rig are renamed or deleted. Renamed nodes need nothing here,
// except for clips that are shared or unbound. No decision is ever assumed.
struct ClipResolution {
    std::map<std::string,std::string> replace{}; // Deleted node -> the node that takes over its tracks.
    Names discard{};                           // Deleted nodes whose tracks are deleted too.
    std::map<std::string,std::string> copies{};  // Shared clip -> path of a changed copy for this rig.
    std::map<std::string,bool> unbound{};        // Unbound clip -> whether it changes too.
    bool ignoreUnreadable=false;               // Resources that cannot be checked are accepted.
};
// A path for such a copy, next to the clip: "Nod_PuppetA.clip.json".
std::string copyOfClip(const Session&,const std::string& clip,const std::string& rig);

// Publishes the rig, the clips, the copies and the actors that play them as one undo step. Every shared
// clip stays as it is for the others. What the runtime accepted before, it has to accept afterwards.
Status publishRig(Session&,const std::string& rig,std::string text,const Names& nodes, // Nodes of the new rig.
                  const std::map<std::string,std::string>& renamed,const std::vector<std::string>& removed,const ClipResolution&);
} // namespace schuimm::editor::visual
