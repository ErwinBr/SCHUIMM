#include "Editor/Brand.h"
#include "Core/Text/Utf8.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace schuimm::editor {
namespace {
void put(Bytes& bytes, std::size_t offset, std::uint32_t value, int width = 4)
{
    for (int i = 0; i < width; ++i) bytes[offset + i] = std::byte((value >> (i * 8)) & 255);
}

struct Version {
    Bytes data;
    void word(std::uint32_t value)
    {
        data.push_back(std::byte(value & 255));
        data.push_back(std::byte((value >> 8) & 255));
    }
    void align() { while (data.size() % 4) data.push_back(std::byte{}); }
    void string(std::string_view text)
    {
        char32_t cp{};
        while (utf8::decodeNext(text, cp)) {
            if (cp <= 65535) word(cp);
            else { cp -= 65536; word(0xd800 + (cp >> 10)); word(0xdc00 + (cp & 1023)); }
        }
        word(0);
    }
    auto begin(std::string_view key, unsigned valueSize = 0, bool text = true)
    {
        align();
        const auto start = data.size();
        word(0); word(valueSize); word(text); string(key); align();
        return start;
    }
    void end(std::size_t start) { put(data, start, static_cast<unsigned>(data.size() - start), 2); }
    void field(std::string_view key, std::string_view value)
    {
        auto start = begin(key);
        auto at = data.size();
        string(value);
        put(data, start + 2, static_cast<unsigned>((data.size() - at) / 2), 2);
        end(start);
    }
    Bytes encode(const adventure::ExportSettings& game)
    {
        auto root = begin("VS_VERSION_INFO", 52, false);
        for (auto v : {0xfeef04bdu, 65536u, SCHUIMM_VERSION_MS, SCHUIMM_VERSION_LS,
                       SCHUIMM_VERSION_MS, SCHUIMM_VERSION_LS, 63u, 0u, 0x40004u, 1u, 0u, 0u, 0u}) {
            word(v); word(v >> 16);
        }
        auto strings = begin("StringFileInfo");
        auto lang = begin("040904B0");
        field("FileDescription", game.name);
        field("ProductName", game.name);
        field("InternalName", game.identifier);
        field("OriginalFilename", game.file + ".exe");
        field("FileVersion", SCHUIMM_VERSION);
        field("ProductVersion", SCHUIMM_VERSION);
        end(lang); end(strings);
        auto vars = begin("VarFileInfo");
        auto translation = begin("Translation", 4, false);
        word(1033); word(1200);
        end(translation); end(vars); end(root);
        return std::move(data);
    }
};
}

Status windowsBrand(Bytes& player, const adventure::ExportSettings* settings, const IconSet* icons)
{
    const auto bad = makeError(ErrorCode::InvalidData, "Expected unsigned Windows x64 GUI player with intact branding slots.");
    // Parse only the fixed resource schema produced by Slots.cpp and the MSVC linker.
    const auto read = [&](std::size_t at, int width = 4) {
        std::uint32_t value = 0;
        for (int i = 0; i < width; ++i) value |= std::to_integer<std::uint32_t>(player[at+i]) << (i * 8);
        return value;
    };
    if (player.size() < 512 || read(0, 2) != 0x5a4d) return bad;
    const std::size_t pe = read(60), opt = pe + 24;
    if (pe < 64 || opt + 240 > player.size() || read(pe) != 0x4550 || read(pe+4,2) != 0x8664 ||
        read(pe+20,2) != 240 || read(opt,2) != 523 || read(opt+68,2) != 2 || read(opt+108) != 16 ||
        read(opt+144) || read(opt+148)) return bad;
    const auto count = read(pe+6,2);
    const auto table = opt+240;
    const std::size_t length = read(opt+132), rva = read(opt+128);
    if (!count || count > 32 || table + 40*count > player.size() || length < 592) return bad;
    std::size_t base = 0, previous = table + 40*count;
    for (unsigned i = 0; i < count; ++i) {
        const auto section = table + i*40;
        const std::size_t raw = read(section+20), size = read(section+16);
        if (!size) continue;
        if (raw < previous || raw+size > player.size()) return bad;
        previous = raw+size;
        if (read(section+12) == rva) {
            if (base || std::memcmp(player.data()+section, ".rsrc\0\0\0", 8) || size < length ||
                read(section+8) < length || read(section+36) != 0x40000040) return bad;
            base = raw;
        }
    }
    if (!base) return bad;
    struct Slot { std::size_t header, payload, capacity; };
    std::array<Slot, 10> slots{};
    // Four types, ten leaves. Directories occupy [0,432), data headers [432,592).
    std::size_t next = 0, payload = 592;
    auto directory = [&](auto& self, std::size_t at, unsigned depth, unsigned type) -> bool {
        if (at+16 > 432 || read(base+at+12,2)) return false;
        const unsigned n = !depth ? 4 : depth == 1 && type == 3 ? 7 : 1;
        if (read(base+at+14,2) != n || at+16+n*8 > 432) return false;
        constexpr unsigned types[]{3,14,16,24};
        for (unsigned i = 0; i < n; ++i) {
            const auto entry = base+at+16+8*i;
            const auto id = read(entry), link = read(entry+4);
            if (id != (!depth ? types[i] : depth == 1 ? i+1 : 1033)) return false;
            if (depth < 2) {
                if (!(link >> 31) || !self(self, link & 0x7fffffffu, depth+1, depth ? type : id)) return false;
            } else {
                if (next >= slots.size() || link != 432+16*next) return false;
                const auto header = base+link;
                const auto capacity = read(header+4);
                if (!capacity || read(header) != rva+payload || payload+capacity > length) return false;
                slots[next++] = {header,base+payload,capacity};
                payload += capacity;
            }
        }
        return true;
    };
    if (!directory(directory,0,0,0) || next != slots.size()) return bad;
    constexpr unsigned sizes[]{4096,8192,12288,16384,32768,98304,327680,256,8192};
    for (unsigned i=0; i<9; ++i) {
        const auto& slot = slots[i];
        if (slot.capacity != sizes[i] || !std::all_of(player.begin()+slot.payload,
            player.begin()+slot.payload+slot.capacity, [](auto b) { return b == std::byte{'S'}; })) return bad;
    }
    if (!settings) return {};
    if (!icons) return bad;
    std::array<Bytes,9> resources;
    auto& group = resources[7];
    group.resize(6 + 14*7);
    put(group,2,1,2); put(group,4,7,2);
    for (unsigned i=0; i<7; ++i) {
        const auto* image = icons->find(iconSizes[i]);
        if (!image) return bad;
        resources[i] = image->png;
        const auto offset = 6+14*i;
        group[offset] = group[offset+1] = std::byte(image->size & 255);
        put(group,offset+4,1,2); put(group,offset+6,32,2);
        put(group,offset+8,static_cast<unsigned>(image->png.size())); put(group,offset+12,i+1,2);
    }
    resources[8] = Version{}.encode(*settings);
    for (unsigned i=0; i<9; ++i) {
        const auto& slot = slots[i];
        const auto& bytes = resources[i];
        if (bytes.empty() || bytes.size() > slot.capacity) return bad;
        std::copy(bytes.begin(),bytes.end(),player.begin()+slot.payload);
        put(player,slot.header+4,static_cast<unsigned>(bytes.size()));
        if (read(slot.header+4) != bytes.size() ||
            !std::equal(bytes.begin(),bytes.end(),player.begin()+slot.payload)) return bad;
    }
    return {};
}
} // namespace schuimm::editor
