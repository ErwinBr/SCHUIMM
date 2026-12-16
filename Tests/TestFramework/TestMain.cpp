#include "TestFramework.h"

#include <charconv>
#include <cstring>

namespace schuimm::test {

int runAll(int argc, char** argv)
{
    Registry& registry = Registry::instance();
    std::string_view filter = argc > 1 ? std::string_view(argv[1]) : std::string_view();

    // "--shard I/N" runs every Nth test case from the Ith (1 to N): CTest runs the shards of a
    // large suite in parallel (schuimm_add_test SHARDS).
    std::size_t shard = 0;
    std::size_t shards = 1;
    if (filter == "--shard") {
        const std::string_view spec = argc > 2 ? std::string_view(argv[2]) : std::string_view();
        const std::size_t slash = spec.find('/');
        const auto parse = [](std::string_view text, std::size_t& value) {
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc() && end == text.data() + text.size();
        };
        if (slash == std::string_view::npos || !parse(spec.substr(0, slash), shard) || !parse(spec.substr(slash + 1), shards) ||
            shards == 0 || shard == 0 || shard > shards) {
            std::fprintf(stderr, "--shard needs I/N with 1 <= I <= N\n");
            return 1;
        }
        shard -= 1;
        filter = {};
    }

    if (filter == "--list") {
        for (const TestCase& testCase : registry.cases()) {
            std::printf("%s\n", testCase.name);
        }
        return 0;
    }

    int run = 0;
    int failed = 0;
    std::size_t index = 0;
    for (const TestCase& testCase : registry.cases()) {
        if (index++ % shards != shard) continue;
        if (!filter.empty() && std::string_view(testCase.name).find(filter) == std::string_view::npos) {
            continue;
        }
        ++run;
        registry.currentFailures_ = 0;
        std::printf("[ RUN  ] %s\n", testCase.name);
        std::fflush(stdout);
        try {
            testCase.function();
        } catch (const RequireFailure&) {
            // Already reported.
        } catch (const std::exception& exception) {
            registry.reportFailure(__FILE__, __LINE__, std::string("unexpected exception: ") + exception.what());
        } catch (...) {
            registry.reportFailure(__FILE__, __LINE__, "unexpected unknown exception");
        }
        const bool passed = registry.currentFailures_ == 0;
        registry.endCase(passed);
        failed += passed ? 0 : 1;
        std::printf("[ %s ] %s\n", passed ? " OK " : "FAIL", testCase.name);
    }

    std::printf("\n%d test(s) run, %d failed\n", run, failed);
    if (run == 0) {
        std::fprintf(stderr, "No tests matched filter '%.*s'\n", static_cast<int>(filter.size()), filter.data());
        return 1;
    }
    return failed == 0 ? 0 : 1;
}

} // namespace schuimm::test

int main(int argc, char** argv)
{
    return schuimm::test::runAll(argc, argv);
}
