#include "Artwork.h"
#include "Editor/Inventory.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageDecoder.h"

namespace kit {
Color ink(Role role, float alpha)
{
    auto c = colour(role);
    return {c.Red()/255.f,c.Green()/255.f,c.Blue()/255.f,alpha};
}
void line(Renderer2D& r, Vec2 a, Vec2 b, float width, Color color)
{
    const auto v = b-a;
    const auto n = static_cast<float>(length(v));
    if (n < .001f) return;
    Sprite s;
    s.destination = {a.x,a.y-width*.5f,n,width};
    s.origin = {0,width*.5f};
    s.rotation = std::atan2(v.y,v.x);
    s.tint = color;
    r.drawSprite(s);
}
void outline(Renderer2D& r, const std::array<Vec2,4>& points, float width, Color c)
{
    for (std::size_t i = 0; i < 4; ++i) line(r,points[i],points[(i+1)%4],width,c);
}
void checkerboard(Renderer2D& r, RectF area, Vec2 extent, float tile)
{
    const Vec2 a{area.x,area.y},b{area.x+area.width,area.y+area.height};
    for (float y=std::max(a.y,0.f);y<std::min(b.y,extent.y);y+=tile)
        for (float x=std::max(a.x,0.f);x<std::min(b.x,extent.x);x+=tile)
            if ((int(x/tile)+int(y/tile))%2==0)
                r.fillRect({x,y,std::min(tile,b.x-x),std::min(tile,b.y-y)},ink(Role::Grid,.32f));
}
void pivotMarker(Renderer2D& r, Vec2 at, float arm, float width, bool hot)
{
    for (Vec2 axis : {Vec2{arm,0},Vec2{0,arm}}) {
        line(r,at-axis,at+axis,width*2,Color{0,0,0,.8f});
        line(r,at-axis,at+axis,width,hot ? Color{1,1,1,1} : Color{1,.08f,.08f,1});
    }
}
void handleBox(Renderer2D& r, Vec2 at, float half, float edge, Color c)
{
    const float outer=half+edge;
    r.fillRect({at.x-outer,at.y-outer,outer*2,outer*2},ink(Role::Canvas));
    r.fillRect({at.x-half,at.y-half,half*2,half*2},c);
}
Result<std::vector<std::byte>> readAsset(const Project& project, const std::string& file, std::uint64_t fingerprint,
                     const std::shared_ptr<std::atomic_bool>& stop)
{
    if (project.assets != ".") {
        if (auto safe = checkChain(path::parent(project.descriptor),project.assets); !safe)
            return std::unexpected(safe.error());
    }
    if (auto safe = checkChain(project.assetRoot(),file); !safe) return std::unexpected(safe.error());
    auto bytes = fs::readFile(path::join(project.assetRoot(),file),128ull*1024*1024);
    if (!bytes) return std::unexpected(bytes.error());
    if (*stop || sourceRevision({reinterpret_cast<const char*>(bytes->data()),bytes->size()}) != fingerprint)
        return makeError(ErrorCode::InvalidState,"Artwork changed. Refresh the project.");
    return bytes;
}
Result<Image> decodeArtwork(const Project& project, const std::string& file, std::uint64_t fingerprint,
                     const std::shared_ptr<std::atomic_bool>& stop)
{
    auto bytes = readAsset(project,file,fingerprint,stop);
    if (!bytes) return std::unexpected(bytes.error());
    auto header = readImageInfo(*bytes,file);
    if (!header) return std::unexpected(header.error());
    if (std::uint64_t(header->size.width)*std::uint64_t(header->size.height) > 64ull*1024*1024)
        return makeError(ErrorCode::InvalidData,"Image exceeds the preview texture limit.");
    return decodeImage(*bytes,file);
}
} // namespace kit
