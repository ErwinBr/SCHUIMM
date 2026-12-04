#pragma once

// GPU textures for images made at run time (script `image` values shown by objects, see
// Adventure.md, "Dynamic images"), as TextureCache is for image assets.
//
// Identity is the Image object: every object showing the same image shares one texture, uploaded
// once on first use. The cache does not keep an image alive (it holds a weak reference): once
// nothing else holds the image, purge() releases its texture. Images never change, so a texture
// never needs updating. Every texture, and therefore the cache, must go before the
// GraphicsDevice. Not thread-safe.

#include "Core/Common/Error.h"
#include "Core/Image/Image.h"
#include "Graphics/Interface/Renderer2D.h"
#include "Graphics/Interface/Texture.h"

#include <cstddef>
#include <memory>
#include <unordered_map>

namespace schuimm {

class DynamicTextureCache {
public:
    // `renderer` must outlive the cache.
    explicit DynamicTextureCache(Renderer2D& renderer, TextureSettings settings = {});
    DynamicTextureCache(const DynamicTextureCache&) = delete;
    DynamicTextureCache& operator=(const DynamicTextureCache&) = delete;

    // The texture of `image` (not null), uploaded if it has none yet. Errors: the renderer's
    // (an image larger than the maximum texture size, for instance).
    [[nodiscard]] Result<const Texture*> acquire(const std::shared_ptr<const Image>& image);
    // The texture of `image` if it has one; nullptr otherwise.
    [[nodiscard]] const Texture* find(const std::shared_ptr<const Image>& image) const noexcept;
    // Releases the textures of images nothing else holds any more; returns how many.
    std::size_t purge();

    [[nodiscard]] Renderer2D& renderer() const noexcept { return renderer_; }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    // Textures created so far (tests, diagnostics).
    [[nodiscard]] std::size_t uploads() const noexcept { return uploads_; }

private:
    struct Entry {
        std::weak_ptr<const Image> image;
        std::unique_ptr<Texture> texture;
    };

    Renderer2D& renderer_;
    TextureSettings settings_;
    std::unordered_map<const Image*, Entry> entries_;
    std::size_t uploads_ = 0;
};

} // namespace schuimm
