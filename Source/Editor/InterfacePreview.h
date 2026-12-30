#pragma once
#include "Editor/Geometry.h"
#include "Room/AlphaMask.h"
#include <functional>

namespace schuimm::editor::visual {
struct SampleImage {
    std::string file;
    Vec2 size{};
};
struct SampleItem {
    std::string file;
    Vec2 position;
    std::string animation;
};
// Owned by one Design tab. No document, history or writable session access.
struct InterfacePreview {
    std::string background;
    std::vector<std::string> scenes;
    std::map<std::string,std::string> text;
    std::map<std::string,SampleImage> images;
    std::vector<SampleItem> items;
    bool isolated=false;
    void clearSamples();
    void inputs(const Session&,Inputs&) const;
    void compose(const Session&,Scene&) const;
};
using MaskLookup=std::function<const room::AlphaMask*(const std::string&)>;
std::string pickInterface(const Scene&,Vec2,const Keys&,const MaskLookup&);
} // namespace schuimm::editor::visual
