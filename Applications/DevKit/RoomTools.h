#pragma once
#include "Editor/Geometry.h"
#include <future>
namespace kit {
namespace visual = schuimm::editor::visual;
struct RoomTools {
    enum class Mode { Artwork, Shape, Camera, Follow, Path, Sample };
    Mode mode = Mode::Artwork;
    visual::Environment env;
    schuimm::Camera2D camera;
    bool cameraView=false, bounds=true, showWalk=false, showRegions=false, showHits=false, showDepth=false;
    bool lighting=true, perspective=true, showLight=false, showScale=false, nearest=false;
    std::optional<std::string> previewLight;
    std::optional<schuimm::Vec2> from, to, follow;
    std::optional<visual::Route> path;
    std::string info, cycle, boundary, navIssue, owner;
    bool approaches=false, speeches=false;
    std::uint64_t navRevision=0, pending=0;
    visual::Map map;
    std::future<schuimm::Result<visual::Map>> building;
    schuimm::json::Json snapshot;
    visual::Shape shape, original;
    bool creating=false, dragging=false;
    int vertex=-1, hot=-1;
    schuimm::Vec2 start{}, cursor{}, cameraStart{};
    using ImageMap = std::shared_ptr<const schuimm::room::EnvironmentMap>;
    struct MapJob {
        std::string file, issue;
        std::uint64_t stamp=0;
        ImageMap data;
        std::future<schuimm::Result<ImageMap>> loading;
    } grey,rgb;
    std::future<schuimm::Result<visual::MapImage>> validating;
    std::optional<visual::RoomEdit> pendingEdit;
    schuimm::json::Json candidate;
    schuimm::room::Perspective scale(schuimm::Vec2 size) const;
    void testPath();
    bool pollMap();
    bool busy() const { return validating.valid() || grey.loading.valid() || rgb.loading.valid() || building.valid() || follow.has_value(); }
};
} // namespace kit
