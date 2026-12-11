#include "Room/AnimationEndLoader.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::room {

Status readChannels(const json::Decoder& decoder, const json::Json& value, const std::string& path,
                    std::vector<std::string>& out)
{
    SCHUIMM_JSON_TRY(decoder.readArray(value, path));
    for (std::size_t i = 0; i < value.size(); ++i) {
        std::string name;
        SCHUIMM_JSON_TRY(decoder.readString(value[i], json::element(path, i), name));
        out.push_back(std::move(name));
    }
    if (auto status = checkChannelNames(out); !status) {
        // "[1]: reason" names an entry; other messages describe the whole list.
        const std::string& message = status.error().message;
        const std::size_t colon = message.find("]: ");
        if (message.starts_with("[") && colon != std::string::npos) {
            return decoder.fail(concat(path, message.substr(0, colon + 1)), message.substr(colon + 3));
        }
        return decoder.fail(path, message);
    }
    return {};
}

Status readAnimationEnd(const json::Decoder& decoder, const json::Json& value, const std::string& path, AnimationEnd& out)
{
    std::string name;
    SCHUIMM_JSON_TRY(decoder.readString(value, path, name));
    const auto end = parseAnimationEnd(name);
    if (!end) return decoder.fail(path, concat("unknown completion '", name, "' (expected \"hold\" or \"release\")"));
    out = *end;
    return {};
}

} // namespace schuimm::room
