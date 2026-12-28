// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Preview.h"
#include "RoomGraphics/RoomRenderer.h"
#include "VisualPanel.h"
#include "GraphicsResources/GlyphMetricsCache.h"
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
Result<Image> decode(const Project& project, const std::string& file, std::uint64_t fingerprint,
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
    struct Typeface {
        std::uint64_t fingerprint = 0;
        std::shared_ptr<FontFace> face;
        std::unique_ptr<GlyphMetricsCache> metrics;
        std::unique_ptr<Font> font;
        std::string error;
    };
    using FontKey = std::pair<std::string,int>;
    std::map<FontKey,Typeface> fonts;
    std::future<Result<FontFace>> loading;
    FontKey requested;
    std::uint64_t requestedRevision = 0;
    bool fontReady() const
    {
        return loading.valid() && loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    Keys currentImages, blockedImages;
    std::set<FontKey> blockedFonts;

    // Reserve capacity for the current frame before retaining cached pages.
    // Budget exclusions are transient, independent of file and decoder errors.
    bool reserve(const Scene& scene, const Keys& hidden, const Index& index)
    {
        Keys images, deniedImages;
        std::set<FontKey> sizes, deniedFonts;
        for (const auto& e : scene.elements) {
            if (!e.visible || hidden.contains(e.pointer) || e.placeholder) continue;
            if (!e.artwork.empty()) images.insert(e.artwork);
            if (!e.appearance) continue;
            for (const auto& part : e.appearance->parts)
                if (part.image) images.insert(part.image->string());
            if (e.appearance->text) sizes.emplace(e.appearance->font,e.appearance->pixels);
        }
        auto allocate = [&](auto& cache, const auto& active, auto& denied, std::uint64_t remaining,
                            auto file, auto cost) {
            auto admit = [&](const auto& key) {
                auto it = index.find(file(key));
                if (it == index.end()) return false;
                const auto amount = cost(it->second);
                if (amount > remaining) return false;
                remaining -= amount;
                return true;
            };
            for (const auto& key : active) {
                if (admit(key)) cache.try_emplace(key);
                else if (index.contains(file(key))) denied.insert(key);
            }
            std::erase_if(cache,[&](const auto& pair) {
                const auto& key = pair.first;
                if (active.contains(key)) return denied.contains(key) || !index.contains(file(key));
                const auto it = index.find(file(key));
                return it == index.end() || it->second.fingerprint != pair.second.fingerprint || !admit(key);
            });
        };
        allocate(assets,images,deniedImages,256ull*1024*1024,
            [](const std::string& name) -> const auto& { return name; },
            [](const Entry& entry) {
                const auto size = entry.dimensions;
                return std::uint64_t(size.width)*std::uint64_t(size.height)*4;
            });
        allocate(fonts,sizes,deniedFonts,16,
            [](const FontKey& key) -> const auto& { return key.first; },
            [](const Entry&) { return 1ull; });
        const bool changed = deniedImages != blockedImages || deniedFonts != blockedFonts;
        blockedImages = std::move(deniedImages);
        blockedFonts = std::move(deniedFonts);
        currentImages = std::move(images);
        return changed;
    }

    static bool budgetSmoke()
    {
        // Use the real reservation pass with synthetic dimensions, no GPU allocations.
        Scene scene;
        Index index;
        Artwork cache;
        for (int i = 0; i < 5; ++i) {
            auto& e = scene.elements.emplace_back();
            e.pointer = e.artwork = std::to_string(i);
            index[e.artwork].dimensions = {4096,4096};
        }
        index["font"] = {};
        for (int i = 1; i <= 17; ++i) {
            auto& e = scene.elements.emplace_back();
            e.pointer = "label"+std::to_string(i);
            e.appearance = std::make_shared<Appearance>();
            e.appearance->text.emplace();
            e.appearance->font = "font";
            e.appearance->pixels = i;
        }
        if (!cache.reserve(scene,{},index) || !cache.blockedImages.contains("4") ||
            !cache.blockedFonts.contains({"font",17})) return false;
        if (cache.reserve(scene,{},index)) return false;
        scene.elements[2].visible = false;
        if (!cache.reserve(scene,{"1","label1"},index) || !cache.blockedImages.empty() ||
            !cache.blockedFonts.empty() || !cache.assets.contains("4") || !cache.fonts.contains({"font",17}) ||
            cache.assets.size() != 4 || cache.fonts.size() != 16 || cache.fonts.contains({"font",1})) return false;
        // A spare page is retained until all four slots are needed again.
        if (cache.currentImages.size() != 3 || cache.currentImages.contains("1") ||
            cache.currentImages.contains("2")) return false;
        scene.elements[2].visible = true;
        cache.reserve(scene,{"0","label17"},index);
        return !cache.assets.contains("0") && cache.assets.size() == 4 &&
               cache.fonts.contains({"font",1}) && !cache.fonts.contains({"font",17});
    }

    bool typeset(Renderer2D& r, Scene& scene, const Session& owner, const Keys& hidden)
    {
        bool changed = false;
        if (fontReady()) {
            auto result = loading.get();
            auto it = fonts.find(requested);
            if (it != fonts.end() && it->second.fingerprint == requestedRevision) {
                if (result) it->second.face = std::make_shared<FontFace>(std::move(*result));
                else { it->second.error = result.error().message; changed = true; }
            }
        }
        for (auto& e : scene.elements) {
            if (!e.appearance || !e.appearance->text || !e.visible || hidden.contains(e.pointer)) continue;
            auto& a = *e.appearance;
            FontKey key{a.font,a.pixels};
            if (!fonts.contains(key)) continue;
            auto it = owner.index().find(a.font);
            if (it == owner.index().end()) continue;
            auto& f = fonts.at(key);
            if (f.fingerprint != it->second.fingerprint) {
                f = {};
                f.fingerprint = it->second.fingerprint;
                a.block.reset();
            }
            if (!f.error.empty()) continue;
            if (!f.face && !loading.valid()) {
                requested = key;
                requestedRevision = f.fingerprint;
                try {
                    loading = std::async(std::launch::async,[project=owner.project(),name=a.font,hash=f.fingerprint,
                                         cancelled=stop]() -> Result<FontFace> {
                        try {
                            auto bytes = readAsset(project,name,hash,cancelled);
                            if (!bytes) return std::unexpected(bytes.error());
                            return FontFace::load(std::move(*bytes),name);
                        } catch (const std::bad_alloc&) {
                            return makeError(ErrorCode::InvalidState,"Insufficient memory for preview font.");
                        }
                    });
                } catch (const std::system_error&) { f.error = "Could not start font decoder."; changed = true; }
            }
            if (!f.face) continue;
            if (!f.font) {
                auto metrics = GlyphMetricsCache::create(f.face,a.pixels);
                if (!metrics) { f.error = metrics.error().message; changed = true; continue; }
                Font::Settings settings;
                settings.pixelSize = a.pixels;
                settings.preloadLatin1 = false;
                auto font = Font::create(r,f.face,settings);
                if (!font) { f.error = font.error().message; changed = true; continue; }
                f.font = std::move(*font);
                f.metrics = std::move(*metrics);
            }
            if (!a.block) a.block = layoutTextBlock(*f.metrics,a.text->value,room::layoutSettings(*a.text));
            if (a.block->size.x > 0) {
                e.size = a.block->size;
                e.offset = alignBlock({},e.size,a.text->horizontal,a.text->vertical);
            }
        }
        return changed;
    }
    void release()
    {
        assets.clear();
        fonts.clear();
    }
    bool ready() const
    {
        return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    bool prepare(Renderer2D& renderer, const Session& owner)
    {
        bool changed = false;
        for (auto& [name,a] : assets) {
            const auto revision = owner.index().at(name).fingerprint;
            if (a.fingerprint != revision) {
                a = {};
                a.fingerprint = revision;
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
        if (!job.valid()) for (auto& [name,a] : assets) if (currentImages.contains(name) && !a.texture && a.error.empty()) {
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
    options.mappingChanged = [this](const std::optional<CanvasMapping>& mapping) {
        if (drag_ != Tool::Idle) cancel();
        if (!mapping) return;
        view_.extent = {float(mapping->target.width),float(mapping->target.height)};
        if (fit_) view_.fit(scene_.size,dip(16));
    };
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
        const auto now = std::chrono::steady_clock::now();
        if (suspended_) return;
        if (!canvas_->IsShownOnScreen()) { suspend(); return; }
        if (art_->ready() || art_->fontReady() || playing_) {
            if (playing_ && drag_ == Tool::Idle) {
                const double elapsed = std::chrono::duration<double>(now-lastFrame_).count();
                for (auto& item : scene_.elements) advance(item,elapsed);
            }
            canvas_->Refresh(false);
        }
        lastFrame_ = now;
    },poll_.GetId());
    Bind(wxEVT_SHOW,&VisualPanel::onShow,this);
    sync(false);
}
void VisualPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) resume();
    else suspend();
    event.Skip();
}

void VisualPanel::resume()
{
    if (suspended_) {
        lastFrame_ = std::chrono::steady_clock::now();
        suspended_ = false;
    }
    refresh();
}

void VisualPanel::suspend()
{
    suspended_ = true;
    cancel();
    poll_.Stop();
    suspendCanvas(*canvas_);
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
        else if (e.placeholder) add(e.note,e.pointer + (e.form == Form::Sprite ? "/sprite" : ""),Severity::Warning);
        else if (e.appearance && e.appearance->text) {
            auto f = art_->fonts.find({e.appearance->font,e.appearance->pixels});
            if (f != art_->fonts.end() && !f->second.error.empty()) add(f->second.error,e.pointer+"/text/font",Severity::Warning);
        }
        else if (!e.note.empty() && (e.collection == "/objects" || e.collection == "/layers"))
            add(e.note,e.pointer,Severity::Info);
        if (e.visible && !selection_.hidden.contains(e.pointer)) {
            const auto& a = e.appearance;
            if (a && a->text && art_->blockedFonts.contains({a->font,a->pixels}))
                add("Preview limited to 16 font sizes per room.",e.pointer+"/text/font",Severity::Warning);
            if (art_->blockedImages.contains(e.artwork) || (a && std::ranges::any_of(a->parts,[&](const auto& part) {
                return part.image && art_->blockedImages.contains(part.image->string());
            }))) add("Preview texture limit reached (256 MiB). Hide artwork or use smaller images.",e.pointer,Severity::Warning);
        }
        if (e.appearance) for (const auto& part : e.appearance->parts) if (part.image) {
            auto page = art_->assets.find(part.image->string());
            if (page != art_->assets.end() && !page->second.error.empty()) { add(page->second.error,e.pointer,Severity::Warning); break; }
        }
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
    if (readOnly_ || changed || (!gesture_.preview.empty() && gesture_.documentPath() != doc_->path)) cancel();
    if (changed || synced_ != owner_.revision()) {
        auto inputs = previewInputs(owner_,doc_->path);
        synced_ = owner_.revision();
        if (!changed && inputs == inputs_) { refresh(); return; }
        if (!gesture_.preview.empty()) cancel();
        inputs_ = std::move(inputs);
        auto next = read_(owner_,doc_->path);
        selection_.reconcile(scene_,next);
        if (next.size != scene_.size) { fit_ = true; view_.fit(next.size,dip(16)); }
        scene_ = std::move(next);
        ++generation_;
        if (!std::ranges::any_of(scene_.elements,[](const auto& e) { return e.appearance && e.appearance->player; })) {
            playing_ = false;
            play_->SetLabel("Play");
        }
    }
    refresh();
}
float VisualPanel::dip(float value) const
{
    return value * static_cast<float>(canvas_->FromDIP(100)) / 100.f *
           static_cast<float>(canvas_->GetContentScaleFactor());
}

Status VisualPanel::draw(Renderer2D& r)
{
    const auto extent = view_.extent;
    r.clear(ink(Role::Canvas));
    if (suspended_ || !doc_->model.supported || scene_.revision != sourceRevision(doc_->text)) return {};
    bool changed = art_->reserve(scene_,selection_.hidden,owner_.index());
    changed |= art_->prepare(r,owner_);
    changed |= art_->typeset(r,scene_,owner_,selection_.hidden);
    if (changed) changed_();
    for (auto& e : scene_.elements) if (e.form == Form::Marker ||
        (e.form == Form::Text && e.appearance && e.appearance->block && e.appearance->block->size.x == 0)) {
        const float side = dip(16)/view_.zoom;
        e.size = {side/e.placement.scale.x,side/e.placement.scale.y};
        e.offset = e.size * -.5f;
    }
    if (art_->job.valid() || art_->loading.valid() || playing_) { if (!poll_.IsRunning()) poll_.Start(30); }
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
        if (e->form == Form::Marker || (e->appearance && e->appearance->block && e->appearance->block->size.x == 0)) {
            auto q = e->corners();
            for (auto& v : q) v = camera.apply(v);
            outline(r,q,dip(3),ink(Role::Canvas));
            outline(r,q,dip(1.5f),ink(Role::Focus));
            auto c = camera.apply(e->placement.position);
            r.fillRect({c.x-dip(2),c.y-dip(2),dip(4),dip(4)},ink(Role::Focus));
            continue;
        }
        if (e->appearance && e->appearance->text && e->appearance->block) {
            const auto& appearance = *e->appearance;
            auto f = art_->fonts.find({appearance.font,appearance.pixels});
            if (f != art_->fonts.end() && f->second.font) {
                r.setView(*s.transform);
                drawTextBlock(r,*f->second.font,*appearance.block,e->offset,room::textPaint(*appearance.text,0,e->tint,e->opacity));
                r.resetView();
                continue;
            }
        }
        if (e->appearance && !e->appearance->parts.empty()) {
            bool complete = true;
            for (const auto& part : e->appearance->parts) {
                auto page = part.image ? art_->assets.find(part.image->string()) : art_->assets.end();
                if (page == art_->assets.end() || !page->second.texture) { complete = false; continue; }
                Sprite node;
                node.texture = page->second.texture.get();
                node.destination = part.destination;
                const auto& src = part.source;
                node.source = RectF{float(src.x),float(src.y),float(src.width),float(src.height)};
                node.flipX = part.flipX;
                node.flipY = part.flipY;
                node.transform = part.transform ? *s.transform * *part.transform : *s.transform;
                node.tint = room::tintColor(e->tint,e->opacity*part.opacity,part.tint);
                r.drawSprite(node);
            }
            if (complete) continue;
        }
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
        if (selection_.locked.contains(e->pointer) || readOnly_) continue;
        const auto anchor = camera.apply(e->placement.position);
        for (auto handle : handles(*e)) {
            const auto v = camera.apply(handle.point);
            const float h = dip(4);
            r.fillRect({v.x-h-1,v.y-h-1,2*h+2,2*h+2},ink(Role::Canvas));
            r.fillRect({v.x-h,v.y-h,2*h,2*h},c);
        }
        const bool pivot = e->capabilities.pivot && selected().size() == 1;
        const Color center = !pivot ? ink(Role::Focus) : pivotHot_ || drag_ == Tool::Pivot ?
            Color{1,1,1,1} : Color{1,.08f,.08f,1};
        for (Vec2 axis : {Vec2{dip(7),0},Vec2{0,dip(7)}}) {
            line(r,anchor-axis,anchor+axis,dip(4),Color{0,0,0,.8f});
            line(r,anchor-axis,anchor+axis,dip(2),center);
        }
    }
    if (drag_ == Tool::Marquee) {
        const auto u = camera.apply(start_), v = camera.apply(pointer_);
        outline(r,{u,{u.x,v.y},v,{v.x,u.y}},dip(2),ink(Role::Focus));
    }
    const auto label = wxString::Format("%d x %d px    %.1f%%    %zu selected",int(scene_.size.x),int(scene_.size.y),
                                        static_cast<double>(view_.zoom)*100,selection_.selected.size());
    const auto message = label + (art_->job.valid() ? "    Loading artwork..." :
        scene_.size == Vec2{} ? "    Repair room size in JSON" : playing_ ? "    Playing preview" : "    Manual scale / unlit");
    if (status_->GetLabel() != message) status_->SetLabelText(message);
    return {};
}
bool VisualPanel::resumeSmoke(const std::function<void()>& activate)
{
    const auto now = std::chrono::steady_clock::now();
    if (!suspended_ || !playing_ || poll_.IsRunning() || now-lastFrame_ < std::chrono::milliseconds(100)) return false;
    for (const auto& e : scene_.elements) if (e.appearance && e.appearance->player) {
        auto player = e.appearance->player;
        const auto key = e.pointer;
        // Emulate a port that only reports the notebook selection event.
        Unbind(wxEVT_SHOW,&VisualPanel::onShow,this);
        activate();
        Bind(wxEVT_SHOW,&VisualPanel::onShow,this);
        const auto* current = scene_.find(key);
        return !suspended_ && playing_ && lastFrame_ >= now && current && current->appearance &&
               current->appearance->player == player;
    }
    return false;
}

bool VisualPanel::appearanceReady(bool rig)
{
    verifyCanvasFrame(*canvas_);
    if (failed_ || art_->job.valid() || art_->loading.valid() || art_->assets.empty()) return false;
    bool found = false;
    for (auto& e : scene_.elements) {
        if (e.placeholder) return false;
        if (!e.appearance) continue;
        const auto& a = *e.appearance;
        if (!rig && a.text && a.block && !a.block->glyphs.empty() && e.offset.x < 0) found = true;
        if (rig && e.id == "puppet" && a.parts.size() > 1) found = true;
        for (const auto& part : a.parts) if (part.image) {
            auto page = art_->assets.find(part.image->string());
            if (page == art_->assets.end() || !page->second.texture) return false;
        }
    }
    if (!found || doc_->modified() || !Artwork::budgetSmoke()) return false;
    wxCommandEvent toggle(wxEVT_BUTTON,play_->GetId());
    play_->GetEventHandler()->ProcessEvent(toggle);
    return playing_ && !doc_->modified();
}
} // namespace kit
