#include "TestFramework.h"

#include "Resource/Json/JsonDecoder.h"

using namespace schuimm;
using schuimm::json::Json;

namespace {
Result<Json> parse(std::string_view text)
{
    return json::Decoder("Test").parse(std::as_bytes(std::span(text)));
}
std::string failure(std::string_view text)
{
    const auto parsed = parse(text);
    return parsed ? "" : parsed.error().message;
}
} // namespace

SCHUIMM_TEST(JsonDecoder_ReadsEveryKindOfValue)
{
    const auto parsed = parse(R"({"a": [1, -2, 2.5, true, null, "x", [], {}, [[3], {"b": {"c": [4]}}]], "d": "\u00e9", "e": 18446744073709551615})");
    REQUIRE(parsed.has_value());
    const Json expected{{"a", {1, -2, 2.5, true, nullptr, "x", Json::array(), Json::object(), {Json::array({3}), {{"b", {{"c", Json::array({4})}}}}}}},
                        {"d", "\xc3\xa9"},
                        {"e", 18446744073709551615ULL}};
    CHECK(*parsed == expected);
    CHECK(parse("7").value_or(Json{}) == Json(7));
    CHECK((*parsed)["a"][1].is_number_integer() && (*parsed)["e"].is_number_unsigned());
}

SCHUIMM_TEST(JsonDecoder_ReportsDuplicatesWithTheirPath)
{
    CHECK(failure(R"({"a": 1, "a": 2})").find("duplicate property 'a'") != std::string::npos);
    const auto nested = failure(R"({"list": [0, {"x": [1, {"k": {}, "k": 1}]}], "list": 1})");
    CHECK(nested.find("list[1].x[1].k") != std::string::npos); // The first one in the file.
    CHECK(nested.find("duplicate property 'k'") != std::string::npos);
    CHECK(parse(R"([{"a": 1}, {"a": 1}])").has_value());
}

SCHUIMM_TEST(JsonDecoder_ReportsThePlaceOfASyntaxError)
{
    const auto parsed = parse("{\n  \"a\": [1,,2]\n}");
    REQUIRE(!parsed.has_value());
    CHECK_EQ(parsed.error().location.line, std::size_t{2});
    CHECK_EQ(parsed.error().location.column, std::size_t{11});
    for (const auto* text : {"", "{", "[1", "{\"a\"}", "1 2", "{\"a\": 1,}", "1e999"}) CHECK(!parse(text).has_value());
}

// No time limit: an accidentally quadratic step makes this test take minutes.
SCHUIMM_TEST(JsonDecoder_ReadsLargeObjects)
{
    constexpr int members = 50'000;
    std::string text = "{";
    for (int i = 0; i < members; ++i) text += (i ? ",\"k" : "\"k") + std::to_string(i) + "\": {\"n\": [" + std::to_string(i) + "]}";
    const auto parsed = parse(text + "}");
    REQUIRE(parsed.has_value());
    CHECK_EQ(parsed->size(), std::size_t{members});
    CHECK(parsed->at("k49999").at("n").at(0) == Json(49'999));
}
