#include "Adventure/GameFonts.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::adventure {

Result<std::unique_ptr<GameFonts>> GameFonts::load(const AssetLocator& locator, std::span<const FontDefinition> fonts,
                                                   Logger* logger)
{
    auto result = std::unique_ptr<GameFonts>(new GameFonts());
    result->logger_ = logger;
    for (const FontDefinition& definition : fonts) {
        auto face = loadFontFace(locator, definition.file);
        if (!face) return makeError(face.error().code, concat("font '", definition.id, "': ", face.error().message));
        auto shared = std::make_shared<const FontFace>(std::move(*face));
        auto metrics = GlyphMetricsCache::create(shared, definition.size);
        if (!metrics) return makeError(metrics.error().code, concat("font '", definition.id, "': ", metrics.error().message));
        result->entries_.push_back({definition.id, definition.size, std::move(shared), std::move(*metrics), nullptr, nullptr});
    }
    return result;
}

GameFonts::Entry* GameFonts::find(std::string_view font) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.id == font) return &entry;
    }
    return nullptr;
}

const GameFonts::Entry* GameFonts::find(std::string_view font) const noexcept
{
    for (const Entry& entry : entries_) {
        if (entry.id == font) return &entry;
    }
    return nullptr;
}

GlyphMetrics* GameFonts::metrics(std::string_view font)
{
    Entry* entry = find(font);
    return entry != nullptr ? entry->metrics.get() : nullptr;
}

Font* GameFonts::font(std::string_view font, Renderer2D& renderer)
{
    Entry* entry = find(font);
    if (entry == nullptr) return nullptr;
    if (entry->drawing && entry->renderer == &renderer) return entry->drawing.get();
    Font::Settings settings;
    settings.pixelSize = entry->size;
    settings.preloadLatin1 = false; // Glyphs are rasterised by index when text uses them.
    settings.maxPages = 8;
    settings.logger = logger_;
    settings.name = entry->id;
    auto created = Font::create(renderer, entry->face, settings);
    if (!created) return nullptr;
    entry->drawing = std::move(*created);
    entry->renderer = &renderer;
    return entry->drawing.get();
}

room::FontLookup GameFonts::lookup(Renderer2D& renderer)
{
    return [this, &renderer](std::string_view id) { return font(id, renderer); };
}

void GameFonts::releaseDrawingFonts() noexcept
{
    for (Entry& entry : entries_) {
        entry.drawing.reset();
        entry.renderer = nullptr;
    }
}

} // namespace schuimm::adventure
