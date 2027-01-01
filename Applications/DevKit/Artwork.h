#pragma once
// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Preview.h"
#include "Room/AlphaMask.h"
#include "Room/TextAppearance.h"
#include "RoomGraphics/RoomRenderer.h"
#include "GraphicsResources/GlyphMetricsCache.h"
#include "Core/Image/Image.h"
#include "Core/Text/Utf8.h"
#include "Design.h"
#include <array>
#include <atomic>
#include <chrono>
#include <future>

// Only the canvases include this header; like them, it reads the engine names directly.
namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
// Overlay drawing shared by the design canvases, in render-target pixels.
Color ink(Role role, float alpha = 1);
void line(Renderer2D& r, Vec2 a, Vec2 b, float width, Color color);
void outline(Renderer2D& r, const std::array<Vec2,4>& points, float width, Color c);
void checkerboard(Renderer2D& r, RectF area, Vec2 extent, float tile);
// The red pivot marker. `hot` while it is hovered or dragged.
void pivotMarker(Renderer2D& r, Vec2 at, float arm, float width, bool hot);
// A resize handle with an edge of the canvas colour.
void handleBox(Renderer2D& r, Vec2 at, float half, float edge, Color c);
// Project files are read through the inventory: links that leave the project are refused, and
// contents that differ from `fingerprint` are stale.
Result<std::vector<std::byte>> readAsset(const Project& project, const std::string& file, std::uint64_t fingerprint,
                                         const std::shared_ptr<std::atomic_bool>& stop);
Result<Image> decodeArtwork(const Project& project, const std::string& file, std::uint64_t fingerprint,
                            const std::shared_ptr<std::atomic_bool>& stop);

// At most one bounded decoder job per canvas. No worker holds a Session,
// wx window or GL object. An obsolete result is discarded before upload.
struct Artwork {
    static constexpr std::uint64_t imageBudget = 256ull*1024*1024;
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
        allocate(assets,images,deniedImages,imageBudget,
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
    // `first` is decoded before the other images of the scene.
    bool prepare(Renderer2D& renderer, const Session& owner,const std::string& inspect,const std::string& first = {})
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
        auto waits = [&](const auto& entry) { return currentImages.contains(entry.first) && !entry.second.texture && entry.second.error.empty(); };
        const auto urgent = assets.find(first);
        const bool preferred = urgent != assets.end() && waits(*urgent);
        if (!job.valid()) for (auto& [name,a] : assets) if (waits(std::pair<const std::string&,const Asset&>(name,a)) && (!preferred || name == first)) {
            pending = name;
            fingerprint = a.fingerprint;
            try {
                job = std::async(std::launch::async,[project = owner.project(), file = name,
                                 digest = fingerprint, cancelled = stop]() -> Result<Image> {
                    try {
                        return decodeArtwork(project,file,digest,cancelled);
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
} // namespace kit
