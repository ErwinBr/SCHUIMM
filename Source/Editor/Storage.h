#pragma once

#include "Platform/FileSystem/FileSystem.h"
#include "Resource/Json/JsonDecoder.h"

namespace schuimm::editor {

inline Result<json::Json> readDocument(const std::string& file)
{
    auto bytes = fs::readFile(file, 1024 * 1024);
    if (!bytes) return std::unexpected(bytes.error());
    return json::Decoder(file).parse(*bytes);
}

inline Status publish(const std::string& file, std::string_view text, bool createOnly)
{
    fs::AtomicWriteOptions options;
    options.createOnly = createOnly;
    auto written = fs::writeFileAtomically(file, std::as_bytes(std::span(text)), options);
    if (!written) return std::unexpected(written.error());
    return {};
}

} // namespace schuimm::editor
