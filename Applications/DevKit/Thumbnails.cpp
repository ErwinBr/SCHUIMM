#include "Artwork.h"
#include "Thumbnails.h"
#include "Editor/Thumbnail.h"
#include <wx/dc.h>
#include <wx/image.h>

namespace kit {
namespace {
constexpr std::size_t mostPictures = 512;
wxBitmap bitmapOf(const Image& image, double scale)
{
    if (image.isEmpty()) return {};
    wxImage out(image.width(),image.height(),false);
    out.InitAlpha();
    for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x) {
        const auto p=image.pixel(x,y);
        out.SetRGB(x,y,p[0],p[1],p[2]);
        out.SetAlpha(x,y,p[3]);
    }
    return wxBitmap(out,wxBITMAP_SCREEN_DEPTH,scale);
}
} // namespace

Thumbnails::Thumbnails(const Session& owner, int size, double scale, std::function<void()> ready)
    : owner_(owner), size_(size), scale_(scale), ready_(std::move(ready)), poll_(this)
{
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) { receive(); },poll_.GetId());
}
Thumbnails::~Thumbnails()
{
    poll_.Stop();
    *stop_=true; // The future waits for its worker, which reads nothing of this object.
}
const wxBitmap* Thumbnails::find(const animation::SpriteDefinition& sprite)
{
    const auto file=owner_.index().find(sprite.image.string());
    if (file==owner_.index().end()) return nullptr;
    const auto& r=sprite.source;
    auto& entry=kept_[{file->first,file->second.fingerprint,r.x,r.y,r.width,r.height}];
    entry.used=++clock_;
    if (entry.done) return entry.picture.IsOk() ? &entry.picture : nullptr;
    // Painting asks for many pictures. They start together, after the paint.
    if (!poll_.IsRunning()) poll_.Start(20);
    return nullptr;
}
void Thumbnails::start()
{
    // The image that was asked for last, with everything that is wanted from it.
    const std::pair<const Key,Entry>* next=nullptr;
    for (const auto& item : kept_) if (!item.second.done && (!next || item.second.used>next->second.used)) next=&item;
    if (!next) { poll_.Stop(); return; }
    Batch batch;
    const auto& [file,fingerprint,x,y,w,h]=next->first;
    for (const auto& [key,entry] : kept_)
        if (!entry.done && std::get<0>(key)==file && std::get<1>(key)==fingerprint) batch.keys.push_back(key);
    try {
        job_=std::async(std::launch::async,[project=owner_.project(),batch,size=size_,stop=stop_]() mutable {
            batch.pictures.resize(batch.keys.size());
            try {
                const auto image=decodeArtwork(project,std::get<0>(batch.keys.front()),std::get<1>(batch.keys.front()),stop);
                if (image) for (std::size_t i=0;i<batch.keys.size() && !*stop;++i) {
                    const auto& key=batch.keys[i];
                    batch.pictures[i]=thumbnail(*image,{std::get<2>(key),std::get<3>(key),std::get<4>(key),std::get<5>(key)},size);
                }
            } catch (const std::bad_alloc&) {} // Shown as missing.
            return batch;
        });
    } catch (const std::system_error&) {
        for (const auto& key : batch.keys) kept_[key].done=true;
    }
}
void Thumbnails::receive()
{
    if (job_.valid()) {
        if (job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        const auto batch=job_.get();
        for (std::size_t i=0;i<batch.keys.size();++i) if (const auto it=kept_.find(batch.keys[i]); it!=kept_.end()) {
            it->second.picture=bitmapOf(batch.pictures[i],scale_);
            it->second.done=true;
        }
        if (kept_.size()>mostPictures) {
            std::vector<std::uint64_t> ages;
            for (const auto& [key,entry] : kept_) ages.push_back(entry.used);
            const auto oldest=ages.end()-std::ptrdiff_t(mostPictures);
            std::ranges::nth_element(ages,oldest);
            std::erase_if(kept_,[limit=*oldest](const auto& item) { return item.second.used<limit; });
        }
        ready_();
    }
    start();
}
void Thumbnails::draw(wxDC& dc, const wxRect& area, const std::optional<animation::SpriteDefinition>& sprite)
{
    const auto* picture=sprite ? find(*sprite) : nullptr;
    if (picture) {
        const auto size=picture->GetLogicalSize();
        dc.DrawBitmap(*picture,area.x+(area.width-int(size.x))/2,area.y+(area.height-int(size.y))/2,true);
        return;
    }
    if (sprite) return; // On its way.
    dc.SetPen(wxPen(colour(Role::Error)));
    dc.SetBrush(*wxTRANSPARENT_BRUSH);
    dc.DrawRectangle(area);
    dc.DrawLine(area.GetTopLeft(),area.GetBottomRight());
    dc.DrawLine(area.GetBottomLeft(),area.GetTopRight());
}
} // namespace kit
