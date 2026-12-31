#include "Core/Text/Utf8.h"
// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Preview.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Room/AlphaMask.h"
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
        std::unique_ptr<room::AlphaMask> alpha;
        std::optional<Image> pixels;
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
            if (!e.appearance || e.imageSample()) continue;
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
            if (e.imageSample() || !e.appearance || !e.appearance->text || !e.visible || hidden.contains(e.pointer)) continue;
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
            if (!a.block) {
                a.block = layoutTextBlock(*f.metrics,a.text->value,room::layoutSettings(*a.text));
                if (e.pointer=="@definition" || e.pointer=="@speech") {
                    std::string_view remaining=a.text->value;
                    char32_t cp{};
                    while (!remaining.empty() && schuimm::utf8::decodeNext(remaining,cp)) {
                        if (cp>=32 && !f.face->glyphIndex(cp)) {
                            e.note="Some sample characters are unavailable in "+a.font;
                            changed=true;
                            break;
                        }
                    }
                }
            }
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
    bool prepare(Renderer2D& renderer, const Session& owner,const std::string& inspect)
    {
        bool changed = false;
        for (auto& [name,a] : assets) {
            const auto revision = owner.index().at(name).fingerprint;
            if (name!=inspect) a.pixels.reset();
            if (a.fingerprint != revision || (name==inspect && a.texture && !a.pixels)) {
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
                    if (uploaded) {
                        a.texture=std::move(*uploaded);
                        a.alpha=std::make_unique<room::AlphaMask>(*data);
                        if (inspect==pending) a.pixels=std::move(*data);
                    }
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
    if (specialised()) selection_.selected={"@definition"};
    controls();
    status_ = new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);
    CanvasOptions options;
    options.mappingChanged = [this](const std::optional<CanvasMapping>& mapping) {
        if (drag_ != Tool::Idle || tools_.dragging || tools_.creating) interrupt();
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
        if (audio_) status_->SetLabelText(text(audio_->status()));
        if (tools_.validating.valid() && tools_.validating.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            auto checked=tools_.validating.get();
            tools_.info.clear();
            auto edit=std::move(tools_.pendingEdit);
            tools_.pendingEdit.reset();
            if (!checked) tools_.info=checked.error().message;
            else if (!readOnly_ && edit) {
                auto status=edit->setting(owner_,"scale_map",tools_.candidate,&*checked);
                if (status) {
                    auto& grey=tools_.grey;
                    if (!grey.loading.valid()) {
                        grey.file=checked->file;
                        grey.stamp=checked->revision;
                        grey.data=checked->data;
                        grey.issue.clear();
                    }
                    applySetting(status,nodeKey()==perspectiveNode ? mapNode : "");
                } else tools_.info=status.error().message;
            }
            refresh();
        }
        if (tools_.follow) tools_.camera.follow(*tools_.follow,std::chrono::duration<double>(now-lastFrame_).count(),
                                                  tools_.env.initial.smoothing,tools_.env.initial.deadZone);
        if (tools_.busy() || art_->ready() || art_->fontReady() || playing_) {
            if (playing_ && drag_ == Tool::Idle) {
                const double elapsed = std::chrono::duration<double>(now-lastFrame_).count();
                for (auto& item : scene_.elements) advance(item,elapsed*subject_.rate);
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
        audioSync();
    }
    refresh();
}

void VisualPanel::suspend()
{
    audio_.reset();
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
    auto preview=[&](const std::string& message) {
        add("Preview: "+message,{},Severity::Warning);
    };
    for (const auto& warning : scene_.previewWarnings) preview(warning);
    auto roomIssue=[&](const std::string& message,const std::string& pointer) {
        if (message.empty()) return;
        if (isInterface()) preview(context_.background+" "+message);
        else add(message,pointer,Severity::Warning);
    };
    roomIssue(tools_.cycle,tools_.boundary);
    roomIssue(tools_.grey.issue,"/scale_map/image");
    roomIssue(tools_.rgb.issue,"/light_maps");
    if (!tools_.navIssue.empty() && tools_.navIssue!="No walkable areas.")
        add(tools_.navIssue,walks,Severity::Error);
    for (const auto& e : scene_.elements) {
        auto warn=[&](const std::string& message,const std::string& suffix="") {
            if (specialised() || e.contextual() || e.sample) preview(e.pointer+" "+message);
            else add(message,e.pointer+suffix,Severity::Warning);
        };
        if (specialised() || e.contextual()) {
            if (!e.note.empty()) warn(e.note);
        } else if (e.note.starts_with("Repair ") || e.note.starts_with("Expected ")) add(e.note,e.pointer,Severity::Error);
        else if (e.placeholder && !e.note.empty()) warn(e.note,e.form==Form::Sprite ? "/sprite" : "");
        else if (!e.note.empty() && (e.collection=="/objects" || e.collection=="/layers"))
            add(e.note,e.pointer,Severity::Info);
        if (!e.visible || selection_.hidden.contains(e.pointer)) continue;
        auto imageIssue=[&](const std::string& path,const std::string& suffix) {
            if (path.empty()) return;
            auto asset=art_->assets.find(path);
            if (art_->blockedImages.contains(path))
                warn(path+" exceeds the 256 MiB preview texture budget. Hide artwork or use smaller images.",suffix);
            else if (asset!=art_->assets.end() && !asset->second.error.empty())
                warn(path+": "+asset->second.error,suffix);
            else if (!owner_.index().contains(path) && !e.placeholder)
                warn("Missing artwork: "+path,suffix);
        };
        imageIssue(e.artwork,"/sprite");
        if (!e.appearance || e.imageSample()) continue;
        const auto& a=*e.appearance;
        if (a.text) {
            auto f=art_->fonts.find({a.font,a.pixels});
            if (art_->blockedFonts.contains({a.font,a.pixels}))
                warn("Preview limited to 16 font sizes per tab.","/text/font");
            else if (f!=art_->fonts.end() && !f->second.error.empty())
                warn(a.font+": "+f->second.error,"/text/font");
        }
        for (const auto& part : a.parts) if (part.image) imageIssue(part.image->string(),"");
    }
    return out;
}

std::string VisualPanel::pickAt(Vec2 point) const
{
    return pickInterface(scene_,point,selection_.hidden,[this](const std::string& path) {
        auto it=art_->assets.find(path);
        return it==art_->assets.end() ? nullptr : it->second.alpha.get();
    });
}
void VisualPanel::inspectPixel(Vec2 point)
{
    if (scene_.elements.empty()) return;
    auto& e=scene_.elements.front();
    if (subject_.cursor) {
        subject_.pointer=point;
        if (environment(owner_,json::Json::object()).snap) point={std::round(point.x),std::round(point.y)};
        e.placement.position=point;
    }
    pivotHot_=!subject_.cursor && e.form==Form::Sprite && subject_.raw.empty() &&
              length(point-e.placement.position)*double(view_.zoom)<=double(dip(10));
    canvas_->SetCursor(pivotHot_ ? wxCursor(wxCURSOR_CROSS) : wxNullCursor);
    auto file=art_->assets.find(subject_.raw);
    if (file!=art_->assets.end() && file->second.pixels) {
        pixelInfo_.clear();
        if (point.x>=0 && point.x<e.size.x && point.y>=0 && point.y<e.size.y) {
            auto pixel=file->second.pixels->pixel(int(point.x),int(point.y));
            pixelInfo_=utf8(wxString::Format("%d, %d    RGBA %d %d %d %d",int(point.x),int(point.y),
                int(pixel[0]),int(pixel[1]),int(pixel[2]),int(pixel[3])));
        }
    }
    canvas_->Refresh(false);
}
void VisualPanel::reloadContext()
{
    inputs_.clear();
    synced_=~owner_.revision();
    sync(readOnly_);
    ++generation_;
    picked_();
}
void VisualPanel::sync(bool readOnly)
{
    readOnly_ = readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const bool changed = scene_.revision != sourceRevision(doc_->text);
    if (changed || (!gesture_.preview.empty() && gesture_.documentPath() != doc_->path)) cancel();
    else if (readOnly_) interrupt();
    if (changed || synced_ != owner_.revision()) {
        // An array index can identify a different declaration after a source edit.
        if (classify(doc_->path)==Kind::Game && !subject_.node.empty()) {
            const auto group=subject_.node.substr(0,subject_.node.find('/',1)+1);
            auto key=std::exchange(subject_.node,{});
            for (const auto& [pointer,id] : doc_->model.declarations) {
                if (declarationID_.empty() ? pointer==key : pointer.starts_with(group) && id==declarationID_) {
                    subject_.node=pointer;
                    declarationID_=id;
                    break;
                }
            }
            if (subject_.node.empty()) { declarationID_.clear(); subject_={}; }
        }
        auto inputs = previewInputs(owner_,doc_->path);
        if (isInterface()) context_.inputs(owner_,inputs);
        if (!subject_.raw.empty()) inputs.merge(previewInputs(owner_,subject_.raw));
        if (subject_.node.starts_with("/cursors/") || subject_.node.starts_with("/audio/")) {
            for (const auto& reference : doc_->model.references)
                if (reference.pointer.starts_with(subject_.node.substr(0,subject_.node.size()-2)))
                    inputs.merge(previewInputs(owner_,reference.target));
        }
        synced_ = owner_.revision();
        if (!changed && inputs == inputs_) {
            if (specialised()) ++generation_;
            refresh();
            return;
        }
        if (!gesture_.preview.empty() || tools_.dragging || tools_.creating) interrupt();
        inputs_ = std::move(inputs);
        auto next = specialised() ? subject_.read(owner_,doc_->path) : read_(owner_,doc_->path);
        if (specialised()) {
            if (next.size!=scene_.size) { fit_=true; view_.fit(next.size,dip(16)); }
            scene_=std::move(next);
            selection_.selected={"@definition"};
            nodes_=definitionTree(roomSource(doc_->text),classify(doc_->path));
            tools_.mode=RoomTools::Mode::Artwork;
            tools_.info.clear();
            if (scene_.elements.empty() || !scene_.elements.front().appearance) playing_=false;
            audioSync();
            ++generation_;
            refresh();
            return;
        }
        if (isInterface()) context_.compose(owner_,next);
        auto previous=nodes_.find(nodeKey());
        const bool env=primary()=="/environment";
        selection_.reconcile(scene_,next);
        if (env) selection_.selected={"/environment"};
        if (next.size != scene_.size) { fit_ = true; view_.fit(next.size,dip(16)); }
        scene_ = std::move(next);
        auto projected=roomTree(roomSource(doc_->text),isInterface());
        if (previous && previous->key!=previous->owner) {
            auto target=nodes_.reconcile(*previous,projected,primary());
            detail_=target==primary() ? "" : target;
            auto nextNode=projected.find(target);
            if (tools_.mode==RoomTools::Mode::Shape) {
                if (!nextNode || !nextNode->shape) tools_.mode=RoomTools::Mode::Artwork;
                tools_.vertex=nextNode ? nextNode->index : -1;
            }
        }
        nodes_=std::move(projected);
        resetRoom();
        ++generation_;
        if (!std::ranges::any_of(scene_.elements,[](const auto& e) { return e.appearance && e.appearance->player; })) {
            playing_ = false;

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
    auto& t=tools_;
    bool changed=classify(doc_->path)==Kind::Room && t.pollMap();
    auto request=[&](RoomTools::MapJob& job,std::string file,bool grey) {
        auto it=owner_.index().find(file);
        auto stamp=it==owner_.index().end() ? 0 : it->second.fingerprint;
        if (job.file!=file || job.stamp!=stamp) {
            job.data.reset();
            job.issue.clear();
            changed=true;
            if (job.loading.valid()) {
                if (job.loading.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
                (void)job.loading.get();
            }
            job.file=file;
            job.stamp=stamp;
            if (file.empty()) return;
            if (it==owner_.index().end() || it->second.kind!=Kind::Image || !it->second.issue.empty()) {
                job.issue="Missing or unreadable map: "+file;
                return;
            }
            try {
                job.loading=std::async(std::launch::async,[project=owner_.project(),file,stamp,grey,stop=art_->stop]()->Result<RoomTools::ImageMap> {
                    try {
                        if (*stop) return makeError(ErrorCode::InvalidState,"Preview closed.");
                        auto map=loadMap(project,file,stamp,grey);
                        if (!map) return std::unexpected(map.error());
                        return map->data;
                    } catch (const std::bad_alloc&) {
                        return makeError(ErrorCode::InvalidState,"Insufficient memory for environment preview.");
                    }
                });
            } catch (const std::system_error&) { job.issue="Cannot start map decoder."; }
        }
        if (job.loading.valid() && job.loading.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            auto result=job.loading.get();
            if (result) job.data=*result;
            else job.issue=result.error().message;
            changed=true;
            if (t.dragging || !gesture_.preview.empty()) cancel();
        }
    };
    request(t.grey,t.env.scale && t.env.scale->image ? t.env.scale->image->string() : "",true);
    auto light=previewMap();
    request(t.rgb,t.env.lights.contains(light) ? t.env.lights.at(light) : "",false);
    auto evaluateRoom=[&](Scene& scene) {
        if (!specialised() && (!isInterface() || scene.backgroundSize!=Vec2{}))
            evaluate(scene,t.scale(isInterface() ? scene.backgroundSize : scene.size),t.lighting ? t.rgb.data.get() : nullptr,
                     t.cameraView || isInterface() ? &t.camera : nullptr);
        scene.projectInterfaces();
    };
    changed |= art_->reserve(scene_,selection_.hidden,owner_.index());
    changed |= art_->prepare(r,owner_,subject_.raw);
    changed |= art_->typeset(r,scene_,owner_,selection_.hidden);
    for (auto& e : scene_.elements) if (!e.imageSample() && (e.form == Form::Marker ||
        (e.form == Form::Text && e.appearance && e.appearance->block && e.appearance->block->size.x == 0))) {
        const float side = dip(16)/view_.zoom;
        e.size = {side/e.placement.scale.x,side/e.placement.scale.y};
        e.offset = e.size * -.5f;
    }
    evaluateRoom(scene_);
    if (specialised() && scene_.elements.size()==2 && scene_.elements.back().pointer=="@speech")
        scene_.elements.back().placement.position=speechAnchor(scene_.elements.front());
    if (audio_ || t.busy() || art_->job.valid() || art_->loading.valid() || playing_) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();
    auto display=view_;
    if (t.cameraView) display.fit({float(t.env.screen.width),float(t.env.screen.height)},0);
    const auto camera = display.view();
    const auto a = camera.apply({});
    const auto b = camera.apply(scene_.size);
    r.fillRect({a.x,a.y,b.x-a.x,b.y-a.y},ink(Role::Grid,.36f));
    if (specialised() && (subject_.contrast || classify(subject_.raw)==Kind::Image)) {
        const auto tile=dip(14);
        if (subject_.contrast) r.fillRect({a.x,a.y,b.x-a.x,b.y-a.y},{.08f,.08f,.08f,1});
        else for (float y=std::max(a.y,0.f);y<std::min(b.y,extent.y);y+=tile)
            for (float x=std::max(a.x,0.f);x<std::min(b.x,extent.x);x+=tile)
                if ((int(x/tile)+int(y/tile))%2==0)
                    r.fillRect({x,y,std::min(tile,b.x-x),std::min(tile,b.y-y)},ink(Role::Grid,.32f));
    }
    Scene preview;
    if (!gesture_.preview.empty()) {
        preview = scene_;
        for (auto& e : preview.elements) if (auto it = gesture_.preview.find(e.pointer); it != gesture_.preview.end())
            e.previewPlacement(it->second);
    }
    if (!gesture_.preview.empty()) evaluateRoom(preview);
    const auto& visible = gesture_.preview.empty() ? scene_ : preview;
    std::string conflict;
    auto order = visible.order(&conflict,selection_.hidden,&t.boundary);
    if (specialised()) {
        order.clear();
        for (const auto& element : visible.elements) order.push_back(&element);
    }
    if (gesture_.preview.empty() && t.cycle!=conflict) { t.cycle=conflict; changed=true; }
    if (changed) changed_();
    for (const auto* e : order) {
        if (selection_.hidden.contains(e->pointer)) continue;
        Sprite s;
        s.destination = e->artworkRect();
        s.transform = camera * e->artworkTransform();
        if (!e->imageSample() && (e->form == Form::Marker || (e->appearance && e->appearance->block && e->appearance->block->size.x == 0))) {
            if (e->contextual()) continue;
            auto q = e->corners();
            for (auto& v : q) v = camera.apply(v);
            outline(r,q,dip(3),ink(Role::Canvas));
            outline(r,q,dip(1.5f),ink(Role::Focus));
            auto c = camera.apply(e->projection.apply(e->placement.position));
            r.fillRect({c.x-dip(2),c.y-dip(2),dip(4),dip(4)},ink(Role::Focus));
            continue;
        }
        if (!e->imageSample() && e->appearance && e->appearance->text && e->appearance->block) {
            const auto& appearance = *e->appearance;
            auto f = art_->fonts.find({appearance.font,appearance.pixels});
            if (f != art_->fonts.end() && f->second.font) {
                r.setView(*s.transform);
                drawTextBlock(r,*f->second.font,*appearance.block,e->offset,room::textPaint(*appearance.text,0,e->tint,e->opacity,e->light));
                r.resetView();
                continue;
            }
        }
        if (!e->imageSample() && e->appearance && !e->appearance->parts.empty()) {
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
                node.tint = room::tintColor(e->tint,e->opacity*part.opacity,e->light);
                node.tint.r*=part.tint[0];
                node.tint.g*=part.tint[1];
                node.tint.b*=part.tint[2];
                r.drawSprite(node);
            }
            if (complete) continue;
        }
        const auto it = art_->assets.find(e->artwork);
        if (it != art_->assets.end()) s.texture = it->second.texture.get();
        if (s.texture) {
            s.tint = room::tintColor(e->tint,e->opacity,e->light);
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
    if (isInterface() && overlays_) for (const auto* e : order) if (e->sample) {
        auto q=e->corners();
        for (auto& v : q) v=camera.apply(v);
        outline(r,q,dip(1),ink(Role::Modified));
    }
    if (settings_.grid && !t.cameraView) {
        const auto step = view_.gridStep(settings_.spacing,dip(10))*view_.zoom;
        for (float x = std::fmod(a.x,step); x < extent.x; x += step)
            line(r,{x,0},{x,extent.y},1,ink(Role::Grid,.68f));
        for (float y = std::fmod(a.y,step); y < extent.y; y += step)
            line(r,{0,y},{extent.x,y},1,ink(Role::Grid,.68f));
    }
    if (!t.cameraView) outline(r,{a,{b.x,a.y},b,{a.x,b.y}},dip(1),ink(Role::Grid));
    drawTools(r,visible,camera);
    if (specialised() && overlays_ && !visible.elements.empty() && subject_.raw.empty() &&
        !subject_.node.starts_with("/fonts/")) {
        const auto anchor=camera.apply(visible.elements.front().placement.position);
        for (auto v : {Vec2{dip(8),0},Vec2{0,dip(8)}}) {
            line(r,anchor-v,anchor+v,dip(4),ink(Role::Canvas));
            line(r,anchor-v,anchor+v,dip(2),pivotHot_ || hotspotDrag_ ? Color{1,1,1,1} : Color{1,.12f,.1f,1});
        }
    }
    if (!specialised() && overlays_ && !t.cameraView && t.mode==RoomTools::Mode::Artwork && nodeKey()==primary()) for (const auto* e : order) {
        if (!selection_.selected.contains(e->pointer) || selection_.hidden.contains(e->pointer)) continue;
        auto q = e->corners();
        for (auto& v : q) v = camera.apply(v);
        const auto c = ink(selection_.locked.contains(e->pointer) ? Role::Disabled : Role::Selection);
        outline(r,q,dip(3),ink(Role::Canvas));
        outline(r,q,dip(1.5f),c);
        if (selection_.locked.contains(e->pointer) || readOnly_) continue;
        const auto anchor = camera.apply(e->projection.apply(e->placement.position));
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
    auto message = label + (art_->job.valid() ? "    Loading artwork..." :
        scene_.size == Vec2{} ? "    Repair room size in JSON" : playing_ ? "    Playing preview" : "");
    if (t.mode==RoomTools::Mode::Shape)
        message=t.creating ? "Click to add points. Enter finishes, Esc cancels." : "Drag a point or edge. Double-click an edge to insert a point. Esc exits.";
    if (isInterface()) {
        if (!context_.background.empty()) message+=text("   Background: "+context_.background);
        if (!context_.scenes.empty()) message+=context_.isolated ? wxString("   Other interfaces hidden") :
            wxString::Format("   +%zu interfaces",context_.scenes.size());
        if (!context_.text.empty() || !context_.images.empty() || !context_.items.empty()) message+="   Sample content";
    }
    if (specialised() && t.mode==RoomTools::Mode::Artwork) {
        message=wxString::Format("%.1f%%   ",double(view_.zoom)*100);
        if (!subject_.raw.empty()) message+=text(subject_.raw+"   "+pixelInfo_);
        else if (!scene_.elements.empty()) {
            const auto& e=scene_.elements.front();
            message+=text(e.placeholder ? e.note : e.id+"  "+channelInfo(e));
            if (e.form==Form::Animated) message+=wxString::Format("   Pivot %.2f, %.2f",-double(e.offset.x),-double(e.offset.y));
        } else message+="Select a font, audio or cursor declaration in Project Explorer.";
        if (audio_) message=text(audio_->status());
    }
    if (!t.info.empty()) message=text(t.info);
    if (t.cameraView || t.mode==RoomTools::Mode::Camera || t.mode==RoomTools::Mode::Follow) {
        auto p=t.camera.position();
        message=wxString::Format("Camera %.1f, %.1f   Zoom %.3f",double(p.x),double(p.y),double(t.camera.zoom()));
        if (p!=t.camera.requestedPosition()) message+="   Clamped";
    }
    if (primary()=="/environment" || t.mode==RoomTools::Mode::Sample) {
        if (t.grey.data) message+=wxString::Format("   Scale %dx%d",t.grey.data->size().width,t.grey.data->size().height);
        if (t.rgb.data) message+=text("   "+light)+wxString::Format(" %dx%d",t.rgb.data->size().width,t.rgb.data->size().height);
    }
    if (status_->GetLabel() != message) status_->SetLabelText(message);
    return {};
}
void VisualPanel::drawTools(Renderer2D& r,const Scene& scene,const Transform2D& camera)
{
    auto& t=tools_;
    auto rect=[&](Vec2 a,Vec2 b,Role role) {
        outline(r,{a,{b.x,a.y},b,{a.x,b.y}},dip(1.5f),ink(role));
    };
    auto dotAt=[&](Vec2 v,Color c,float size=4) {
        float d=dip(size);
        r.fillRect({v.x-d-1,v.y-d-1,2*d+2,2*d+2},ink(Role::Canvas));
        r.fillRect({v.x-d,v.y-d,2*d,2*d},c);
    };
    if (t.cameraView) {
        const auto a=camera.apply({}),b=camera.apply({float(t.env.screen.width),float(t.env.screen.height)});
        r.fillRect({0,0,a.x,view_.extent.y},ink(Role::Canvas));
        r.fillRect({b.x,0,view_.extent.x-b.x,view_.extent.y},ink(Role::Canvas));
        r.fillRect({0,0,view_.extent.x,a.y},ink(Role::Canvas));
        r.fillRect({0,b.y,view_.extent.x,view_.extent.y-b.y},ink(Role::Canvas));
        if (overlays_) rect(a,b,Role::Grid);
    }
    const auto selectedNode=nodes_.find(nodeKey());
    const bool geometry=selectedNode && selectedNode->kind==NodeKind::Geometry;
    if (!showingOverlays() && !geometry && nodeKey()!=cameraNode && !nodeKey().starts_with(std::string(mapNode)+"/")) return;
    if (!isInterface() && !t.cameraView && scene.size.x>0 && scene.size.y>0) {
        const Extent2D size{int(scene.size.x),int(scene.size.y)};
        // A bounded inspection lattice. Artwork itself uses the exact anchor sample.
        auto overlay=[&](const RoomTools::ImageMap& map) {
            if (!map) return;
            Vec2 step=scene.size/48.f;
            for (int i=0;i<48;++i) for (int j=0;j<48;++j) {
                Vec2 p{float(i)*step.x,float(j)*step.y};
                auto rgb=map->sample(size,p+step*.5f);
                auto v=camera.apply(p);
                r.fillRect({v.x,v.y,step.x*camera.a,step.y*camera.a},{rgb[0],rgb[1],rgb[2],.42f});
            }
        };
        if (overlays_ && t.showLight) overlay(t.rgb.data);
        const bool guide=selectedNode && selectedNode->kind==NodeKind::ScalePoint;
        if ((overlays_ && t.showScale) || guide) {
            overlay(t.grey.data);
            if (t.env.scale && !t.env.scale->image) {
                float maximum=0;
                for (auto v : t.env.scale->points) maximum=std::max(maximum,v.scale);
                std::optional<Vec2> last;
                int index=0;
                for (auto v : t.env.scale->points) {
                    const bool highlight=guide && selectedNode->index==index++;
                    if (highlight) line(r,camera.apply({0,v.y}),camera.apply({scene.size.x,v.y}),dip(4),ink(Role::Modified));
                    auto p=camera.apply({scene.size.x*v.scale/maximum,v.y});
                    line(r,camera.apply({0,v.y}),camera.apply({scene.size.x,v.y}),dip(1),ink(Role::Focus));
                    if (last) line(r,*last,p,dip(2),ink(Role::Selection));
                    dotAt(p,ink(Role::Focus));
                    last=p;
                }
            }
        }
        if (nodeKey()==cameraNode || (overlays_ && t.bounds) || t.mode==RoomTools::Mode::Camera || t.mode==RoomTools::Mode::Follow) {
            auto b=t.camera.visibleWorldRect();
            rect(camera.apply({b.x,b.y}),camera.apply({b.x+b.width,b.y+b.height}),Role::Modified);
        }
        if (t.follow) dotAt(camera.apply(*t.follow),ink(Role::Focus));
    }
    if ((t.follow || t.mode==RoomTools::Mode::Follow) && t.env.initial.deadZone!=Vec2{}) {
        Vec2 half{float(t.env.screen.width)*.5f,float(t.env.screen.height)*.5f};
        auto world=[&](Vec2 v) { return camera.apply(t.cameraView ? v : t.camera.screenToWorld(v)); };
        rect(world(half-t.env.initial.deadZone),world(half+t.env.initial.deadZone),Role::Warning);
    }
    auto drawShape=[&](const Shape& s,Transform2D transform,bool active,Role role) {
        const auto points=s.outline();
        auto color=ink(active && t.info.starts_with("Invalid") ? Role::Error : role);
        const auto map=camera*transform;
        for (std::size_t i=1;i<points.size();++i)
            line(r,map.apply(points[i-1]),map.apply(points[i]),dip(active ? 2.5f : 1.5f),color);
        if (!points.empty() && s.closed() && (!active || !t.creating || s.rectangle))
            line(r,map.apply(points.back()),map.apply(points.front()),dip(2),color);
        if (active && t.creating && !points.empty() && !s.rectangle)
            line(r,map.apply(points.back()),camera.apply(t.cursor),dip(1),color);
        if (active && !t.cameraView) {
            int index=0;
            auto handle=[&](Vec2 p) {
                dotAt(map.apply(p),index==t.hot || index==t.vertex ? ink(Role::Focus) : color);
                ++index;
            };
            for (std::size_t i=0;i<points.size();++i) {
                handle(points[i]);
                if (s.rectangle) handle((points[i]+points[(i+1)%points.size()])*.5f);
            }
        }
    };
    for (const auto& e : scene.elements) {
        if (e.contextual() || !e.features || selection_.hidden.contains(e.pointer)) continue;
        const auto& f=*e.features;
        const bool current=!geometry && selection_.selected.contains(e.pointer);
        auto focused=[&](ShapeKind kind) {
            return geometry && selectedNode->owner==e.pointer && selectedNode->shape==kind;
        };
        const bool editing=t.mode==RoomTools::Mode::Shape && t.owner==e.pointer;
        auto draw=[&](const Shape& s,Role role,bool show) {
            bool active=editing && t.shape.kind==s.kind;
            const bool route=t.mode==RoomTools::Mode::Path && s.kind==ShapeKind::Walk;
            if (!active && !route && !focused(s.kind) && (!overlays_ || !show)) return;
            auto map=shapeTransform(e,s.kind);
            if (s.kind==ShapeKind::Walk || s.kind==ShapeKind::Region)
                map=t.cameraView ? t.camera.viewTransform() : Transform2D{};
            drawShape(active ? t.shape : s,map,active,focused(s.kind) ? Role::Focus : role);
        };
        if (e.collection==walks || e.collection==regions) {
            draw(f.hit,e.collection==walks ? Role::Success : Role::Modified,current ||
                 (e.collection==walks ? t.showWalk || t.mode==RoomTools::Mode::Path : t.showRegions));
            continue;
        }
        if (!e.visible) continue;
        draw(f.hit,Role::Selection,current || t.showHits || e.form==Form::Marker);
        draw(f.depth,Role::Warning,current || t.showDepth);
        if (e.collection!="/actors" && e.collection!="/objects") continue;
        for (auto* marker : {&f.approach,&f.speech}) {
            const bool active=editing && t.shape.kind==marker->kind;
            auto& s=active ? t.shape : *marker;
            if (s.malformed) continue;
            const bool speech=s.kind==ShapeKind::Speech;
            bool show=speech ? t.speeches : t.approaches;
            if (!active && !focused(s.kind) && (!overlays_ || (!show && (!current || (s.points.empty() && s.direction.empty()))))) continue;
            auto pos=s.points.empty() && speech ? speechAnchor(e) :
                shapeTransform(e,s.kind).apply(s.points.empty() ? Vec2{} : s.points[0]);
            auto anchor=camera.apply(e.projection.apply(e.placement.position));
            auto v=camera.apply(pos);
            auto color=ink(focused(s.kind) ? Role::Focus : speech ? Role::Modified : Role::Success);
            line(r,anchor,v,dip(1),color);
            dotAt(v,color);
            if (speech) rect(v-Vec2{dip(7),dip(10)},v+Vec2{dip(7),0},Role::Modified);
            if (auto facing=room::parseFacing(s.direction)) {
                float angle=float(room::facingIndex(*facing))*.7853981634f;
                Vec2 d{std::sin(angle),-std::cos(angle)},n{-d.y,d.x};
                auto end=v+d*dip(22);
                line(r,v,end,dip(2),color);
                for (float sign : {-1.f,1.f}) line(r,end,end-d*dip(6)+n*dip(5*sign),dip(2),color);
            }
        }
    }
    if (t.creating && (t.owner==walks || t.owner==regions))
        drawShape(t.shape,{},true,t.owner==walks ? Role::Success : Role::Modified);
    if (t.mode==RoomTools::Mode::Path) {
        auto project=[&](Vec2 p) { return camera.apply(t.cameraView ? t.camera.worldToScreen(p) : p); };
        if (t.path) {
            auto& list=t.path->path.waypoints;
            for (std::size_t i=1;i<list.size();++i) {
                line(r,project(list[i-1]),project(list[i]),dip(2),ink(Role::Success));
                dotAt(project(list[i]),ink(Role::Success),3);
            }
            dotAt(project(t.path->destination),ink(Role::Success),6);
        }
        if (t.from) dotAt(project(*t.from),ink(Role::Selection));
        if (t.to) dotAt(project(*t.to),ink(Role::Warning),3);
    }
}

bool VisualPanel::mediaReady(int stage)
{
    // A non-interactive Windows desktop may never dispatch a paint event.
    // Drive the same renderer as the room and interface checks.
    verifyCanvasFrame(*canvas_);
    if (failed_ || suspended_ || tools_.building.valid() || !tools_.navIssue.empty()) return false;
    if (stage>=24) {
        if (!audio_) return false;
        auto state=audio_->status();
        if (stage==24 || stage==28) {
            if (!state.contains(" Hz") || !state.contains("Stopped")) return false;
            audio_=std::make_unique<RecordingPreview>(owner_.project(),audioFile_,audioStamp_,true);
            audio_->request=RecordingPreview::Play;
        } else if (stage==25 || stage==29) {
            if (!state.contains("Playing")) return false;
            audio_->request=RecordingPreview::Pause;
        } else if (stage==26 || stage==30) {
            if (!state.contains("Paused")) return false;
            audio_->request=RecordingPreview::Stop;
        } else if (!state.contains("Stopped")) return false;
        return true;
    }
    if (scene_.elements.empty() || scene_.elements.front().placeholder) return false;
    const auto& e=scene_.elements.front();
    if (stage==20) return e.appearance && e.appearance->block && !e.appearance->block->glyphs.empty();
    if (art_->job.valid() || art_->currentImages.empty()) return false;
    for (const auto& file : art_->currentImages)
        if (!art_->assets.contains(file) || !art_->assets.at(file).texture) return false;
    if (stage==23) {
        inspectPixel({1,1});
        return !pixelInfo_.empty();
    }
    return !e.artwork.empty() || (e.appearance && !e.appearance->parts.empty());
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

bool VisualPanel::interfaceSmoke(bool setup)
{
    if (!isInterface() || failed_ || scene_.planes.empty() || doc_->modified()) return false;
    if (setup) {
        revealNode({});
        if (visibility_.size()!=2 || !std::ranges::any_of(current_,[](const auto& c){return c.label=="Move Interface";}))
            return false;
        if (doc_->path.ends_with("Dialogue.interface.json")) context_.text["reply_1"]="First line\nSecond line";
        if (doc_->path.ends_with("VerbBar.interface.json")) context_.background="Rooms/Kitchen.room.json";
        if (doc_->path.ends_with("Inventory.interface.json") || doc_->path.ends_with("Saves.interface.json")) {
            context_.background="Rooms/Kitchen.room.json";
            context_.scenes={"Interface/VerbBar.interface.json"};
            context_.items={{"Items/Coins.item.json",{10,30},{}},{"Items/Orb/Orb.item.json",{80,30},"glow"}};
        }
        if (doc_->path.ends_with("Saves.interface.json")) {
            context_.text["saves_row_1"]="Preview only\nA second line";
            context_.images["saves_thumb_1"]={"Interface/menu-panel.png",{80,45}};
        }
        reloadContext();
    }
    verifyCanvasFrame(*canvas_);
    if (setup) return !failed_ && !doc_->modified();
    if (art_->job.valid() || art_->loading.valid() || scene_.planes.size()!=2 || scene_.backgroundSize.x<=0) return false;
    auto* label=scene_.find("/objects/2");
    auto* image=scene_.find("/objects/1");
    auto* orb=scene_.find("@item/Items/Orb/Orb.item.json");
    const bool ready=label && label->appearance && label->appearance->block && !label->appearance->block->glyphs.empty() &&
           image && image->sample && image->size==Vec2(80,45) && orb && orb->appearance && !orb->appearance->parts.empty() &&
           !doc_->text.contains("Preview only") && !doc_->modified();
    if (!ready) return false;

    const auto source=doc_->text;
    const auto initial=scene_.origin();
    // Inject failures after loading to exercise the same warnings as a real
    // budget exclusion, failed sample upload or failed contextual decoder.
    const auto page=orb->appearance->parts.front().image;
    if (!page || !art_->assets.contains(page->string()) || !art_->assets.contains(image->artwork)) return false;
    const auto font=std::ranges::find_if(scene_.elements,[](const Element& e) {
        return e.contextual() && e.visible && e.appearance && e.appearance->text && e.appearance->block;
    });
    if (font==scene_.elements.end()) return false;
    const Artwork::FontKey face{font->appearance->font,font->appearance->pixels};
    art_->assets.at(page->string()).error="Animation upload failed";
    art_->assets.at(image->artwork).error="Sample upload failed";
    art_->fonts.at(face).error="Context font failed";
    art_->blockedImages.insert("PreviewBudget.png");
    scene_.previewWarnings.push_back("Missing preview room");
    const auto artwork=font->artwork;
    font->artwork="PreviewBudget.png";
    auto issues=diagnostics();
    font->artwork=artwork;
    scene_.previewWarnings.pop_back();
    art_->blockedImages.erase("PreviewBudget.png");
    art_->assets.at(page->string()).error.clear();
    art_->assets.at(image->artwork).error.clear();
    art_->fonts.at(face).error.clear();
    for (auto message : {"Animation upload failed","Sample upload failed","Context font failed",
                         "PreviewBudget.png","Missing preview room"}) {
        if (!std::ranges::any_of(issues,[&](const Problem& issue) {
            return issue.severity==Severity::Warning && issue.pointer.empty() &&
                   issue.message.starts_with("Design: Preview: ") && issue.message.contains(message);
        })) return false;
    }
    const auto local=label->placement.position;
    auto move=std::ranges::find(current_,wxString("Move Interface"),&Command::label);
    if (move==current_.end() || !move->enabled) return false;
    const auto run=move->run;
    const auto middle=wxPoint(canvas_->GetClientSize().x/2,canvas_->GetClientSize().y/2);
    wxMouseEvent press(wxEVT_LEFT_DOWN),drag(wxEVT_MOTION),release(wxEVT_LEFT_UP);
    press.SetPosition(middle);
    drag.SetPosition(middle+wxPoint(22,16));
    release.SetPosition(drag.GetPosition());
    run();
    down(press);
    motion(drag);
    if (scene_.origin()==initial || doc_->modified()) return false;
    cancel();
    if (scene_.origin()!=initial || doc_->text!=source) return false;
    run();
    down(press);
    up(release);
    const auto* after=scene_.find("/objects/2");
    if (!after || after->placement.position!=local || initial==scene_.origin() ||
        !doc_->modified() || !owner_.undo() || doc_->text!=source) return false;
    sync(false);
    return !doc_->modified();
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
    playback();
    return playing_ && !doc_->modified();
}
} // namespace kit
