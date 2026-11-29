#include "ScriptTestSupport.h"

#include <stdexcept>

using namespace schuimm;
using namespace schuimm::script;
using namespace schuimm::script::test;

namespace {

NativeFunction native(std::string name, std::vector<NativeType> parameters, NativeType returnType,
                      NativeImplementation implementation = [](NativeContext&, std::span<const Value>) {
                          return NativeResult::returnValue();
                      })
{
    return {std::move(name), std::move(parameters), std::move(returnType), std::move(implementation), {}};
}

} // namespace

SCHUIMM_TEST(Native_RegistrationIsValidated)
{
    NativeRegistry registry;
    CHECK(registry.add(native("play_sound", {ScriptType::String, ScriptType::Float}, ScriptType::None)).has_value());
    CHECK(registry.find("play_sound") != nullptr);
    CHECK(registry.find("missing") == nullptr);
    CHECK(!registry.add(native("play_sound", {ScriptType::String, ScriptType::Float}, ScriptType::Int)).has_value());
    CHECK(!registry.add(native("", {}, ScriptType::None)).has_value());
    CHECK(!registry.add(native("9lives", {}, ScriptType::None)).has_value());
    CHECK(!registry.add(native("has space", {}, ScriptType::None)).has_value());
    CHECK(!registry.add(native("bad", {ScriptType::None}, ScriptType::None)).has_value());
    CHECK(!registry.add(native("bad", {}, ScriptType::Any)).has_value());
    CHECK(!registry.add({"bad", {}, ScriptType::None, {}, {}}).has_value()); // no implementation
    CHECK(registry.add(native("log_any", {ScriptType::Any}, ScriptType::None)).has_value());
    CHECK(registry.names() == std::vector<std::string>({"log_any", "play_sound"}));
    CHECK(registry.add(native("entity_result", {}, ScriptType::Entity)).has_value());
    CHECK(!registry.add(native("bad", {NativeType(ScriptType::Enum, "test.Missing")}, ScriptType::None)).has_value());
    CHECK_EQ(formatSignature(native("wait", {ScriptType::Float}, ScriptType::None)), std::string("wait(float) -> None"));
}

SCHUIMM_TEST(Native_ExternFunctionsAreCalledWithTypedArguments)
{
    NativeRegistry registry;
    std::vector<std::string> calls;
    REQUIRE(registry
                .add(native("move_character", {ScriptType::String, ScriptType::Int, ScriptType::Float}, ScriptType::Bool,
                            [&](NativeContext& context, std::span<const Value> arguments) {
                                calls.push_back(std::string(arguments[0].asString()) + "," +
                                                std::to_string(arguments[1].asInt()) + "," +
                                                std::to_string(arguments[2].asFloat()) + " from " +
                                                std::string(context.script));
                                return NativeResult::returnValue(Value::fromBool(arguments[1].asInt() > 0));
                            }))
                .has_value());
    const ScriptRun run = runScript("extern func move_character(name: string, x: int, speed: float) -> bool\n"
                                    "func main():\n\tvar ok = move_character(\"Alex\", 3, 2)\n\tprint(ok)\n"
                                    "\tprint(move_character(\"Bo\", -1, 0.5))\n",
                                    {}, &registry);
    REQUIRE(run.errors.empty());
    CHECK_EQ(run.joined(), std::string("True\nFalse\n"));
    REQUIRE(calls.size() == 2);
    CHECK_EQ(calls[0], std::string("Alex,3,2.000000 from test.sch")); // int 2 widened to float
}

SCHUIMM_TEST(Native_LinkingChecksPresenceAndSignature)
{
    const Compiled c = compileSource("extern func say(text: string) -> int\nfunc main():\n\tsay(\"hi\")\n");
    REQUIRE(c.result.success);
    NativeRegistry empty;
    REQUIRE(registerStandardNatives(empty, {}).has_value());
    const auto missing = Program::link(c.result.module, empty);
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("say(string) -> int") != std::string::npos);

    NativeRegistry wrong;
    REQUIRE(wrong.add(native("say", {ScriptType::String}, ScriptType::None)).has_value());
    const auto mismatch = Program::link(c.result.module, wrong);
    REQUIRE(!mismatch.has_value());
    CHECK(mismatch.error().code == ErrorCode::InvalidData);
    CHECK(mismatch.error().message.find("engine provides say(string) -> None") != std::string::npos);

    // Unused extern declarations are not imported, so they need not exist at run time.
    const Compiled unused = compileSource("extern func later(x: int)\nfunc main():\n\tprint(1)\n");
    REQUIRE(unused.result.success);
    CHECK(Program::link(unused.result.module, empty).has_value());
}

SCHUIMM_TEST(Native_ErrorsAndWrongResultsAreReported)
{
    NativeRegistry registry;
    REQUIRE(registry
                .add(native("fail", {}, ScriptType::None,
                            [](NativeContext&, std::span<const Value>) { return NativeResult::error("sound not found"); }))
                .has_value());
    REQUIRE(registry
                .add(native("liar", {}, ScriptType::Int,
                            [](NativeContext&, std::span<const Value>) {
                                return NativeResult::returnValue(Value::fromString("not an int"));
                            }))
                .has_value());
    const ScriptRun a = runScript("extern func fail()\nfunc main():\n\tprint(\"a\")\n\tfail()\n\tprint(\"b\")\n", {}, &registry);
    REQUIRE(a.errors.size() == 1);
    CHECK(a.errors[0].kind == ScriptErrorKind::Native);
    CHECK_EQ(a.errors[0].message, std::string("fail(): sound not found"));
    CHECK_EQ(a.errors[0].position.line, std::uint32_t{4});
    CHECK_EQ(a.joined(), std::string("a\n"));
    NativeRegistry registry2;
    REQUIRE(registry2
                .add(native("liar", {}, ScriptType::Int,
                            [](NativeContext&, std::span<const Value>) { return NativeResult::returnValue(Value::fromString("x")); }))
                .has_value());
    const ScriptRun b = runScript("extern func liar() -> int\nfunc main():\n\tprint(liar())\n", {}, &registry2);
    REQUIRE(b.errors.size() == 1);
    CHECK(b.errors[0].message.find("returned string instead of int") != std::string::npos);
}

SCHUIMM_TEST(Native_PrintAcceptsEveryType)
{
    const ScriptRun run = runScript("func main():\n\tprint(1)\n\tprint(2.5)\n\tprint(True)\n\tprint(\"text\")\n");
    CHECK_EQ(run.joined(), std::string("1\n2.5\nTrue\ntext\n"));
    CHECK_EQ(toDisplayString(Value::none()), std::string("None"));
}

SCHUIMM_TEST(Native_NativesCanSuspend)
{
    NativeRegistry registry;
    REQUIRE(registry
                .add(native("pause", {ScriptType::Int}, ScriptType::None,
                            [](NativeContext&, std::span<const Value> arguments) {
                                return NativeResult::waitFor(arguments[0].asInt() * 1'000'000'000);
                            }))
                .has_value());
    RunConfig config;
    config.dt = 0.5;
    const ScriptRun run = runScript("extern func pause(seconds: int)\nfunc main():\n\tpause(2)\n\tprint(\"done\")\n", config, &registry);
    CHECK_EQ(run.joined(), std::string("done\n"));
    CHECK_EQ(run.updates, 5); // t = 0, 0.5, 1.0, 1.5, 2.0
}

SCHUIMM_TEST(Native_NativesWithResultsCannotSuspend)
{
    NativeRegistry registry;
    REQUIRE(registry
                .add(native("wait_for_choice", {}, ScriptType::Int,
                            [](NativeContext&, std::span<const Value>) { return NativeResult::waitFor(1'000'000); }))
                .has_value());
    REQUIRE(registry
                .add(native("yield_flag", {}, ScriptType::Bool,
                            [](NativeContext&, std::span<const Value>) { return NativeResult::yieldNow(); }))
                .has_value());
    const ScriptRun run = runScript("extern func wait_for_choice() -> int\nextern func yield_flag() -> bool\n"
                                    "func first():\n\tprint(\"a\")\n\tvar choice = wait_for_choice()\n\tprint(choice)\n"
                                    "func second():\n\tvar flag = yield_flag()\n",
                                    RunConfig{.entries = {"first", "second"}}, &registry);
    REQUIRE(run.errors.size() == 2);
    CHECK(run.errors[0].kind == ScriptErrorKind::Native);
    CHECK_EQ(run.errors[0].message, std::string("wait_for_choice(): a native function with a result cannot suspend (wait/yield)"));
    CHECK_EQ(run.errors[0].position.line, std::uint32_t{5});
    CHECK(run.errors[1].message.find("yield_flag(): a native function with a result cannot suspend") == 0);
    CHECK_EQ(run.joined(), std::string("a\n")); // The stale destination register is never used.
}

SCHUIMM_TEST(Native_ExceptionsBecomeNativeErrors)
{
    NativeRegistry registry;
    REQUIRE(registry
                .add(native("boom", {}, ScriptType::None,
                            [](NativeContext&, std::span<const Value>) -> NativeResult { throw std::runtime_error("boom"); }))
                .has_value());
    REQUIRE(registry
                .add(native("odd", {}, ScriptType::None, [](NativeContext&, std::span<const Value>) -> NativeResult { throw 42; }))
                .has_value());
    const ScriptRun run = runScript("extern func boom()\nextern func odd()\n"
                                    "func a():\n\tboom()\nfunc b():\n\todd()\n"
                                    "func c():\n\tfor i in range(3):\n\t\tprint(i)\n\t\tyield()\n",
                                    RunConfig{.entries = {"a", "b", "c"}}, &registry);
    REQUIRE(run.errors.size() == 2);
    CHECK_EQ(run.errors[0].message, std::string("boom(): threw an exception: boom"));
    CHECK_EQ(run.errors[0].position.line, std::uint32_t{4});
    CHECK_EQ(run.errors[1].message, std::string("odd(): threw an unknown exception"));
    CHECK_EQ(run.joined(), std::string("0\n1\n2\n")); // The other coroutine and later updates are unaffected.
    CHECK_EQ(run.stillActive, std::size_t{0});
}

SCHUIMM_TEST(Native_OverloadsPreferExactTypesAndLinkTheirResolvedSignatures)
{
    NativeInterface interface{"overloads", {}, {}};
    interface.functions = {
        {"select", {ScriptType::Int}, ScriptType::String},
        {"select", {ScriptType::Float}, ScriptType::String},
        {"select", {ScriptType::String, ScriptType::String}, ScriptType::String},
        {"select", {ScriptType::Entity}, ScriptType::String},
        {"select", {ScriptType::Actor}, ScriptType::String},
        {"floating", {ScriptType::Float}, ScriptType::Bool},
        {"empty_array", {NativeType::arrayOf(ScriptType::Float)}, ScriptType::Int},
    };
    auto conflict = interface;
    auto duplicate = interface.functions.front();
    duplicate.returnType = ScriptType::Bool;
    conflict.functions.push_back(duplicate);
    CHECK(checkInterface(conflict).contains("duplicate native signature"));

    NativeRegistry registry;
    REQUIRE(registry.bind(interface, {
        {"select", [](NativeContext&, std::span<const Value> arguments) {
            return NativeResult::returnValue(Value::fromString(toString(arguments[0].type())));
        }},
        {"floating", [](NativeContext&, std::span<const Value> arguments) {
            return NativeResult::returnValue(Value::fromBool(arguments[0].is(ScriptType::Float)));
        }},
        {"empty_array", [](NativeContext&, std::span<const Value> arguments) {
            return NativeResult::returnValue(Value::fromInt(static_cast<std::int64_t>(arguments[0].asArray().values().size())));
        }},
    }).has_value());
    CHECK_EQ(registry.overloads("select").size(), std::size_t{5});
    const auto run = runScript(R"(func main():
	var actor_ref: actor
	var object_ref: object
	print(select(1))
	print(select(1.0))
	print(select("any", "text"))
	print(select(actor_ref))
	print(select(object_ref))
	print(floating(1))
	print(empty_array([]))
	print(empty_array([1]))
)", {.interfaces = {&interface}}, &registry);
    if (!run.compiled) std::fprintf(stderr, "%s", run.diagnostics.c_str());
    REQUIRE(run.compiled);
    REQUIRE(run.errors.empty());
    CHECK_EQ(run.joined(), std::string("int\nfloat\nstring\nactor\nobject\nTrue\n0\n1\n"));

    const auto compiled = compileSource("func entry():\n\tselect(7)\n", CompileOptions{.interfaces = {&interface}});
    REQUIRE(compiled.result.success);
    NativeRegistry wrong;
    REQUIRE(wrong.add(native("select", {ScriptType::Float}, ScriptType::String)).has_value());
    const auto mismatch = Program::link(compiled.result.module, wrong);
    REQUIRE(!mismatch.has_value());
    CHECK(mismatch.error().message.contains("select(int)"));
}

SCHUIMM_TEST(Native_RejectsAmbiguousOverloadsAndInvalidArguments)
{
    NativeInterface interface{"overloads", {}, {}};
    interface.functions = {
        {"select", {ScriptType::Int, ScriptType::Float}, ScriptType::None},
        {"select", {ScriptType::Float, ScriptType::Int}, ScriptType::None},
        {"check_array", {NativeType::arrayOf(ScriptType::Int)}, ScriptType::None},
        {"check_array", {NativeType::arrayOf(ScriptType::Bool)}, ScriptType::None},
    };
    const auto result = compileSource(R"(func main():
	select(1, 1)
	select(True, 1)
	check_array([])
)", CompileOptions{.interfaces = {&interface}});
    CHECK(!result.result.success);
    CHECK(result.has("Ambiguous native call to 'select'", 2));
    CHECK(result.has("No native overload of 'select' accepts these arguments", 3));
    CHECK(result.has("Ambiguous native call to 'check_array'", 4));
}

SCHUIMM_TEST(Native_VariadicCallsPreserveArgumentTypesThroughBytecodeAndSpawn)
{
    using enum ScriptType;
    NativeInterface interface{"typed", {{"Mode", {"FIRST", "SECOND"}}}, {}};
    NativeDeclaration fixed{"relay", {Int}, None};
    NativeDeclaration variadic{"relay", {String}, None};
    variadic.variadic = true;
    NativeDeclaration enumArray{"array_echo", {NativeType::arrayOf({Enum, "Mode"})}, NativeType::arrayOf({Enum, "Mode"})};
    interface.functions = {fixed, variadic, enumArray};
    NativeRegistry registry;
    std::vector<std::vector<ScriptType>> calls;
    REQUIRE(registry.bind(interface, {
        {"relay", [&](NativeContext&, std::span<const Value> args) {
            auto& call = calls.emplace_back();
            for (const Value& value : args) call.push_back(value.type());
            return NativeResult::returnValue();
        }},
        {"array_echo", [](NativeContext&, std::span<const Value> args) {
            return NativeResult::returnValue(args.front());
        }},
    }).has_value());
    const auto run = runScript(R"(func main():
	var target: actor
	relay(9)
	relay("empty tail")
	relay("mixed", 10, True, Mode.SECOND, vec2(1, 2), [42], target)
	spawn relay("spawn one", 2.5)
	spawn relay("spawn two", False)
	print(array_echo([Mode.SECOND])[0])
)", {.interfaces = {&interface}}, &registry);
    if (!run.compiled) std::fprintf(stderr, "%s", run.diagnostics.c_str());
    REQUIRE(run.compiled);
    REQUIRE(run.errors.empty());
    CHECK_EQ(run.joined(), std::string("Mode.SECOND\n"));
    const std::vector<std::vector<ScriptType>> expected{
        {Int}, {String}, {String, Int, Bool, Enum, Vec2, Array, Actor}, {String, Float}, {String, Bool},
    };
    CHECK(calls == expected);

    const auto compiled = compileSource("func main():\n\trelay(\"value\", 1)\n",
                                        CompileOptions{.interfaces = {&interface}});
    REQUIRE(compiled.result.success);
    REQUIRE(compiled.result.module.imports.size() == 1);
    auto invalid = compiled.result.module;
    invalid.imports[0].variadicPrefix = std::uint8_t{3};
    CHECK(!validateModule(invalid).has_value());
    invalid = compiled.result.module;
    invalid.imports[0].parameters[1] = Any;
    CHECK(!validateModule(invalid).has_value());

    const auto rejected = compileSource("func main():\n\trelay(\"bad\", None)\n", CompileOptions{.interfaces = {&interface}});
    CHECK(!rejected.result.success);
    CHECK(rejected.has("No native overload of 'relay' accepts these arguments"));
}
