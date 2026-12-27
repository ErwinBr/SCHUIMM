#include "VisualPanel.h"
#include "Editor/Inventory.h"
#include "Resource/Image/ImageDecoder.h"
#include "Graphics/Interface/Presentation.h"
#include <algorithm>
#include <chrono>
#include <wx/wrapsizer.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
namespace {
Color ink(Role role, float alpha = 1)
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
Result<Image> decode(const Project& project, const std::string& file, std::uint64_t fingerprint,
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
    auto header = readImageInfo(*bytes,file);
    if (!header) return std::unexpected(header.error());
    if (std::uint64_t(header->size.width)*std::uint64_t(header->size.height) > 64ull*1024*1024)
        return makeError(ErrorCode::InvalidData,"Image exceeds the preview texture limit.");
    return decodeImage(*bytes,file);
}
} // namespace

// At most one bounded decoder job per canvas. No worker holds a Session,
// wx window or GL object. An obsolete result is discarded before upload.
struct VisualPanel::Artwork {
    struct Asset {
        std::uint64_t fingerprint = 0;
        std::unique_ptr<Texture> texture;
        std::string error;
    };
    std::map<std::string,Asset> assets;
    std::future<Result<Image>> job;
    std::string pending;
    std::uint64_t fingerprint = 0;
    std::shared_ptr<std::atomic_bool> stop = std::make_shared<std::atomic_bool>(false);
    void release()
    {
        for (auto& [file,asset] : assets) asset.texture.reset();
    }
    bool ready() const
    {
        return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    bool prepare(Renderer2D& renderer, const Scene& scene, const Session& owner)
    {
        Keys wanted;
        for (const auto& e : scene.elements)
            if (e.editable && e.visible && !e.placeholder) wanted.insert(e.artwork);
        std::erase_if(assets,[&](const auto& pair) { return !wanted.contains(pair.first); });
        bool changed = false;
        // Bound total decoded RGBA per tab, even for many highly compressed PNGs.
        std::uint64_t remaining = 256ull*1024*1024;
        for (const auto& name : wanted) {
            auto it = owner.index().find(name);
            if (it == owner.index().end()) { assets.erase(name); continue; }
            auto& a = assets[name];
            const auto size = it->second.dimensions;
            const auto bytes = std::uint64_t(size.width)*std::uint64_t(size.height)*4;
            if (bytes > remaining) {
                if (a.error.empty()) changed = true;
                a = {0,nullptr,"Preview texture limit reached (256 MiB). Use smaller images."};
                continue;
            }
            remaining -= bytes;
            if (a.fingerprint != it->second.fingerprint) {
                a = {};
                a.fingerprint = it->second.fingerprint;
            }
        }
        if (ready()) {
            auto data = job.get();
            if (auto i = assets.find(pending); i != assets.end() && i->second.fingerprint == fingerprint) {
                auto& a = i->second;
                if (data) {
                    auto uploaded = renderer.createTexture(*data);
                    if (uploaded) a.texture = std::move(*uploaded);
                    else a.error = uploaded.error().message;
                } else a.error = data.error().message;
                changed = !a.error.empty();
            }
        }
        if (!job.valid()) for (auto& [name,a] : assets) if (!a.texture && a.error.empty()) {
            pending = name;
            fingerprint = a.fingerprint;
            try {
                job = std::async(std::launch::async,[project = owner.project(), file = name,
                                 digest = fingerprint, cancelled = stop]() -> Result<Image> {
                    try {
                        return decode(project,file,digest,cancelled);
                    } catch (const std::bad_alloc&) {
                        return makeError(ErrorCode::InvalidState,"Insufficient memory for preview image.");
                    }
                });
            } catch (const std::system_error&) {
                a.error = "Unable to start artwork decoder. Close and reopen the room.";
                changed = true;
                continue;
            }
            break;
        }
        return changed;
    }
};

VisualPanel::VisualPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                         VisualPreferences& settings, Adapter read, std::function<void()> changed,
                         std::function<void()> picked)
    : wxPanel(parent), art_(std::make_shared<Artwork>()), owner_(owner), doc_(std::move(doc)),
      settings_(settings), read_(std::move(read)), changed_(std::move(changed)), picked_(std::move(picked))
{
    auto* layout = new wxBoxSizer(wxVERTICAL);
    SetSizer(layout);
    controls();
    status_ = new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);
    CanvasOptions options;
    options.releaseArtwork = [art = art_] { art->release(); };
    options.report = [this](bool ok, const std::string& message) {
        if (!ok) {
            *art_->stop = true;
            poll_.Stop();
            failed_ = true;
            failure_ = message;
            cancel();
            if (canvas_) { refresh(); changed_(); }
        }
    };
    if (wxTheApp->argc > 1 && wxString(wxTheApp->argv[1]) == "--test-design-failure")
        options.fault = PreviewFault::Unavailable;
    if (wxTheApp->argc > 1 && wxString(wxTheApp->argv[1]) == "--test-design") {
        options.capture = [this](const Image& image) {
            const auto pixels = image.pixels();
            for (std::size_t i = 0; i+3 < pixels.size(); i+=4) {
                if (pixels[i] == 221 && pixels[i+1] == 23 && pixels[i+2] == 85) { replaced_ = true; break; }
                if (pixels[i] == 17 && pixels[i+1] == 185 && pixels[i+2] == 71) { verified_ = true; break; }
            }
        };
    }
    canvas_ = createCanvas(this,[this](Renderer2D& r) { return draw(r); },options);
    canvas_->SetName("Design canvas");
    layout->Add(canvas_,1,wxEXPAND);
    layout->Add(status_,0,wxALL | wxEXPAND,FromDIP(gap));
    bindInput();
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        if (art_->ready() && canvas_->IsShownOnScreen()) canvas_->Refresh(false);
    },poll_.GetId());
    Bind(wxEVT_SHOW,&VisualPanel::onShow,this);
    sync(false);
}
void VisualPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) refresh();
    else cancel();
    event.Skip();
}

VisualPanel::~VisualPanel()
{
    // MSW sends a final hide message in wxWindow's base destructor, after
    // the gesture and other controller members have already been destroyed.
    Unbind(wxEVT_SHOW,&VisualPanel::onShow,this);
    poll_.Stop();
    *art_->stop = true;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    // Destroy the GL child while the callbacks' controller is still alive.
    delete canvas_;
}

std::vector<Problem> VisualPanel::diagnostics() const
{
    std::vector<Problem> out;
    auto add = [&](const std::string& message, const std::string& pointer, Severity severity) {
        Problem p{doc_->path,"Design: " + message,pointer};
        p.severity = severity;
        p.revision = scene_.revision;
        out.push_back(std::move(p));
    };
    if (failed_) add(failure_,{},Severity::Warning);
    for (const auto& e : scene_.elements) {
        if (e.note.starts_with("Repair ") || e.note.starts_with("Expected ")) add(e.note,e.pointer,Severity::Error);
        else if (e.placeholder) add(e.note,e.pointer + "/sprite",Severity::Warning);
        else if (!e.note.empty() && (e.collection == "/objects" || e.collection == "/layers"))
            add(e.note,e.pointer,Severity::Info);
        auto it = art_->assets.find(e.artwork);
        if (it != art_->assets.end() && !it->second.error.empty())
            add(it->second.error,e.pointer+"/sprite",Severity::Warning);
    }
    return out;
}

void VisualPanel::sync(bool readOnly)
{
    readOnly_ = readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const bool changed = scene_.revision != sourceRevision(doc_->text);
    if (readOnly_ || changed || (!gesture_.preview.empty() && gesture_.path != doc_->path)) cancel();
    if (changed || synced_ != owner_.revision()) {
        auto next = read_(owner_,doc_->path);
        selection_.reconcile(scene_,next);
        if (next.size != scene_.size) { fit_ = true; view_.fit(next.size,dip(16)); }
        scene_ = std::move(next);
        synced_ = owner_.revision();
    }
    refresh();
}
float VisualPanel::dip(float value) const
{
    return value * static_cast<float>(canvas_->FromDIP(100)) / 100.f *
           static_cast<float>(canvas_->GetContentScaleFactor());
}
Vec2 VisualPanel::client(wxPoint p) const
{
    const auto size = canvas_->GetClientSize();
    const auto scale = canvas_->GetContentScaleFactor();
    return windowToVirtual({float(p.x),float(p.y)},{size.x,size.y},
        {int(std::lround(size.x*scale)),int(std::lround(size.y*scale))},
        {int(view_.extent.x),int(view_.extent.y)},false);
}

Status VisualPanel::draw(Renderer2D& r)
{
    const auto target = r.targetSize();
    const Vec2 extent{float(target.width),float(target.height)};
    if (extent != view_.extent) {
        view_.extent = extent;
        if (fit_) view_.fit(scene_.size,dip(16));
    }
    r.clear(ink(Role::Canvas));
    if (!doc_->model.supported || scene_.revision != sourceRevision(doc_->text)) return {};
    if (art_->prepare(r,scene_,owner_)) changed_();
    if (art_->job.valid()) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();
    const auto camera = view_.view();
    const auto a = camera.apply({});
    const auto b = camera.apply(scene_.size);
    r.fillRect({a.x,a.y,b.x-a.x,b.y-a.y},ink(Role::Grid,.36f));
    Scene preview;
    if (!gesture_.preview.empty()) {
        preview = scene_;
        for (auto& e : preview.elements) if (auto it = gesture_.preview.find(e.pointer); it != gesture_.preview.end())
            e.placement = it->second;
    }
    const auto& visible = gesture_.preview.empty() ? scene_ : preview;
    const auto order = visible.order();
    for (const auto* e : order) {
        if (selection_.hidden.contains(e->pointer)) continue;
        Sprite s;
        s.destination = {0,0,e->size.x,e->size.y};
        s.transform = camera * e->placement.transform();
        const auto it = art_->assets.find(e->artwork);
        if (it != art_->assets.end()) s.texture = it->second.texture.get();
        if (s.texture) {
            s.tint = {float(e->tint>>24)/255.f,float((e->tint>>16)&255)/255.f,float((e->tint>>8)&255)/255.f,e->opacity};
            r.drawSprite(s);
        } else {
            auto corners = e->corners();
            for (auto& v : corners) v = camera.apply(v);
            const auto c = ink(e->placeholder || (it != art_->assets.end() && !it->second.error.empty()) ? Role::Error : Role::Grid);
            outline(r,corners,dip(2),c);
            line(r,corners[0],corners[2],dip(2),c);
            line(r,corners[1],corners[3],dip(2),c);
        }
    }
    if (settings_.grid) {
        const auto step = view_.gridStep(settings_.spacing,dip(10))*view_.zoom;
        for (float x = std::fmod(a.x,step); x < extent.x; x += step)
            line(r,{x,0},{x,extent.y},1,ink(Role::Grid,.68f));
        for (float y = std::fmod(a.y,step); y < extent.y; y += step)
            line(r,{0,y},{extent.x,y},1,ink(Role::Grid,.68f));
    }
    outline(r,{a,{b.x,a.y},b,{a.x,b.y}},dip(1),ink(Role::Grid));
    if (overlays_) for (const auto* e : order) {
        if (!selection_.selected.contains(e->pointer) || selection_.hidden.contains(e->pointer)) continue;
        auto q = e->corners();
        for (auto& v : q) v = camera.apply(v);
        const auto c = ink(selection_.locked.contains(e->pointer) ? Role::Disabled : Role::Selection);
        outline(r,q,dip(3),ink(Role::Canvas));
        outline(r,q,dip(1.5f),c);
        if (!selection_.movable(*e) || readOnly_) continue;
        const auto anchor = camera.apply(e->placement.position);
        line(r,anchor-Vec2{dip(7),0},anchor+Vec2{dip(7),0},dip(2),ink(Role::Focus));
        line(r,anchor-Vec2{0,dip(7)},anchor+Vec2{0,dip(7)},dip(2),ink(Role::Focus));
        if (selection_.selected.size() == 1) for (auto v : q) {
            const float h = dip(4);
            r.fillRect({v.x-h,v.y-h,2*h,2*h},c);
        }
    }
    if (drag_ == Tool::Marquee) {
        const auto u = camera.apply(start_), v = camera.apply(pointer_);
        outline(r,{u,{u.x,v.y},v,{v.x,u.y}},dip(2),ink(Role::Focus));
    }
    const auto label = wxString::Format("%d x %d px    %.1f%%    %zu selected",int(scene_.size.x),int(scene_.size.y),
                                        static_cast<double>(view_.zoom)*100,selection_.selected.size());
    const auto message = label + (art_->job.valid() ? "    Loading artwork..." :
        scene_.size == Vec2{} ? "    Repair room size in JSON" : "    Static artwork only");
    if (status_->GetLabel() != message) status_->SetLabelText(message);
    return {};
}
} // namespace kit
