#include "Resource/RecordIO.h"

#include "Core/Common/Identifier.h"

namespace schuimm {

AssetPath RecordBlank<AssetPath>::make()
{
    static const AssetPath placeholder = AssetPath::parse("_").value();
    return placeholder;
}

Status RecordReader::identifier(std::string_view name, std::string& value)
{
    if (!in_.string(value, maxRecordStringBytes)) return badString(name);
    if (!isValidIdentifier(value)) {
        return fail(name, concat("'", value, "' is not an identifier (letters, digits and '_', not starting with a digit)"));
    }
    return {};
}

Status RecordReader::path(std::string_view name, AssetPath& value)
{
    std::string text;
    if (!in_.string(text, maxRecordStringBytes)) return badString(name);
    auto parsed = AssetPath::parse(text);
    if (!parsed) return fail(name, concat("invalid asset path '", text, "': ", parsed.error().message));
    value = std::move(*parsed);
    return {};
}

Status RecordReader::finish() const
{
    if (!in_.atEnd()) return fail({}, concat(in_.remaining(), " unexpected bytes at offset ", in_.offset()));
    return {};
}

std::unexpected<Error> RecordReader::fail(std::string_view name, std::string_view reason) const
{
    std::string field = path_;
    if (!name.empty()) {
        if (!field.empty()) field += '.';
        field += name;
    }
    return std::unexpected(Error{ErrorCode::InvalidData,
                                 field.empty() ? concat(source_, ": ", what_, ": ", reason)
                                               : concat(source_, ": ", what_, ": ", field, ": ", reason)});
}

Status RecordReader::itemCount(std::string_view name, std::size_t limit, std::uint32_t& count)
{
    if (!in_.u32(count)) return truncated(name);
    if (count > limit) return fail(name, concat(count, " entries exceed the limit of ", limit));
    if (!in_.plausibleCount(count, 1)) return truncated(name);
    return {};
}

std::unexpected<Error> RecordReader::truncated(std::string_view name) const
{
    return fail(name, concat("truncated at offset ", in_.offset()));
}

std::unexpected<Error> RecordReader::badString(std::string_view name) const
{
    return fail(name, concat("truncated or invalid string at offset ", in_.offset()));
}

} // namespace schuimm
