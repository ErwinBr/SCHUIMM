// RecordIO (Resource/RecordIO.h): a list or map over its limit is refused by the writer as it is
// by the reader, so a record the reader would reject is never written.
#include "TestFramework.h"

#include "Core/Common/BinaryIO.h"
#include "Resource/RecordIO.h"

#include <map>
#include <string>
#include <vector>

using namespace schuimm;

SCHUIMM_TEST(RecordIO_WriterRefusesCollectionsOverTheirLimit)
{
    const std::vector<std::string> names{"a", "b", "c"};
    {
        ByteWriter out;
        RecordWriter writer(out);
        CHECK(writer.list("names", names, 3).has_value());
    }
    {
        ByteWriter out;
        RecordWriter writer(out);
        const Status over = writer.list("names", names, 2);
        REQUIRE(!over.has_value());
        CHECK(over.error().code == ErrorCode::InvalidData);
        CHECK(over.error().message == "names: 3 entries exceed the limit of 2");
    }
    const std::map<std::string, std::string, std::less<>> map{{"a", "x"}, {"b", "y"}};
    ByteWriter out;
    RecordWriter writer(out);
    CHECK(writer.map("map", map, 2).has_value());
    const Status over = writer.map("map", map, 1);
    REQUIRE(!over.has_value());
    CHECK(over.error().message == "map: 2 entries exceed the limit of 1");
}
