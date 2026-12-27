// Write a Win32 .res file at engine build time. The resource compiler would
// interpret raw RT_ICON data as an old Windows icon rather than a reserved slot.
#include <cstdint>
#include <cstdio>

int main()
{
    auto* out = std::fopen("Brand.res", "wb");
    if (!out) return 1;
    auto word = [&](std::uint16_t value) { std::fwrite(&value, 2, 1, out); };
    auto slot = [&](std::uint16_t type, std::uint16_t id, std::uint32_t size) {
        std::fwrite(&size, 4, 1, out);
        word(32); word(0);
        word(65535); word(type); word(65535); word(id);
        word(0); word(0); word(type ? 48 : 0); word(type ? 1033 : 0);
        word(0); word(0); word(0); word(0);
        for (std::uint32_t i = 0; i < size; ++i) std::fputc('S', out);
    };
    slot(0, 0, 0);
    constexpr std::uint32_t sizes[]{4096, 8192, 12288, 16384, 32768, 98304, 327680};
    for (std::uint16_t i = 0; i < 7; ++i) slot(3, i + 1, sizes[i]);
    slot(14, 1, 256);
    slot(16, 1, 8192);
    return std::ferror(out) || std::fclose(out);
}
