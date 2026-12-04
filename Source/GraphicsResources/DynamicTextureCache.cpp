#include "GraphicsResources/DynamicTextureCache.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm {

namespace {

// Whether `entry` still refers to `image` (an address can be reused once an image is gone).
bool sameImage(const std::weak_ptr<const Image>& entry, const std::shared_ptr<const Image>& image) noexcept
{
    return !entry.owner_before(image) && !image.owner_before(entry) && !entry.expired();
}

} // namespace

DynamicTextureCache::DynamicTextureCache(Renderer2D& renderer, TextureSettings settings)
    : renderer_(renderer)
    , settings_(settings)
{
}

Result<const Texture*> DynamicTextureCache::acquire(const std::shared_ptr<const Image>& image)
{
    if (!image) return makeError(ErrorCode::InvalidArgument, "no image");
    if (const Texture* texture = find(image)) return texture;
    auto texture = renderer_.createTexture(*image, settings_, TextureUsage::Static);
    if (!texture) {
        return makeError(texture.error().code, concat("cannot create a texture for a ", image->width(), " x ", image->height(),
                                                      " image: ", texture.error().message));
    }
    ++uploads_;
    Entry& entry = entries_[image.get()];
    entry.image = image;
    entry.texture = std::move(*texture);
    return entry.texture.get();
}

const Texture* DynamicTextureCache::find(const std::shared_ptr<const Image>& image) const noexcept
{
    if (!image) return nullptr;
    const auto entry = entries_.find(image.get());
    if (entry == entries_.end() || !sameImage(entry->second.image, image)) return nullptr;
    return entry->second.texture.get();
}

std::size_t DynamicTextureCache::purge()
{
    return std::erase_if(entries_, [](const auto& entry) { return entry.second.image.expired(); });
}

} // namespace schuimm
