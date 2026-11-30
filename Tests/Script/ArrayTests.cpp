#include "ScriptTestSupport.h"

#include "Script/Runtime/ScriptState.h"

#include <algorithm>

using namespace schuimm;
using namespace schuimm::script;
using namespace schuimm::script::test;

SCHUIMM_TEST(Arrays_AliasesCopiesAndIterationSnapshots)
{
    constexpr const char* source = R"(func extend(values: array[int]) -> array[int]:
	append(values, 40)
	return values

func empty() -> array[float]:
	return []

func accepts(values: array[float]):
	print(len(values))

func main():
	var a: array[int] = [
		10, 20,
		30,
	]
	var b = extend(a)
	b[1] = 25
	insert(a, 0, 5)
	insert(b, len(b), 50)
	remove_at(b, 2)
	print(len(a))
	print(40 in a)
	print(25 in a)
	var saved = copy(a)
	for value in a:
		clear(a)
		append(a, 99)
		print(value)
	print(a[0])
	for i in range(len(saved)):
		print(saved[i])
	var next: array[int]
	print(len(next))
	accepts(empty())
	accepts([])
	accepts([1, 2.5])
	b = []
	print(len(b))
)";
    for (const bool optimize : {false, true}) {
        const auto run = runScript(source, {.optimize = optimize});
        if (!run.compiled) std::fprintf(stderr, "%s", run.diagnostics.c_str());
        REQUIRE(run.compiled);
        REQUIRE(run.errors.empty());
        CHECK_EQ(run.joined(), std::string("5\nTrue\nFalse\n5\n10\n30\n40\n50\n99\n5\n10\n30\n40\n50\n0\n0\n0\n2\n0\n"));
    }
}

SCHUIMM_TEST(Arrays_MembershipPreservesEntityKindsAndTypedNulls)
{
    NativeRegistry natives;
    REQUIRE(natives.add({"current_actor", {}, ScriptType::Actor, [](NativeContext&, std::span<const Value>) {
        return NativeResult::returnValue(Value::fromActor({42}));
    }}).has_value());
    REQUIRE(natives.add({"current_object", {}, ScriptType::Object, [](NativeContext&, std::span<const Value>) {
        return NativeResult::returnValue(Value::fromObject({42}));
    }}).has_value());
    const auto run = runScript(R"(extern func current_actor() -> actor
extern func current_object() -> object

func main():
	var a = current_actor()
	var o = current_object()
	var absent: object
	var values: array[entity] = [a, None]
	print(o in values)
	print(a in values)
	print(absent in values)
	var saved = copy(values)
	append(values, o)
	print(o in values)
	print(o in saved)
)", {}, &natives);
    if (!run.compiled) std::fprintf(stderr, "%s", run.diagnostics.c_str());
    REQUIRE(run.compiled);
    REQUIRE(run.errors.empty());
    CHECK_EQ(run.joined(), std::string("False\nTrue\nTrue\nTrue\nFalse\n"));
}

SCHUIMM_TEST(Arrays_TypeErrorsAndBoundsAreReported)
{
    struct InvalidSource {
        const char* line;
        const char* message;
    };
    for (const auto& [line, message] : {
             InvalidSource{"var a = []", "Cannot infer a common array element type"},
             InvalidSource{"var a: array[bool] = [1]", "Array element has type 'int', expected 'bool'"},
             InvalidSource{"var a: array[array[int]]", "Nested arrays are not supported"},
             InvalidSource{"print([1][0.5])", "Array indices must have type 'int'"},
             InvalidSource{"[1][0] = \"bad\"", "Cannot assign 'string' to array element"},
             InvalidSource{"append([1], True)", "Array element has type 'bool', expected 'int'"},
             InvalidSource{"print(True in [1])", "Operator 'in' cannot be applied"},
             InvalidSource{"for value in 3:\n\t\tpass", "A for loop needs an array"},
         }) {
        const auto compiled = compileSource(std::string("func main():\n\t") + line + "\n");
        CHECK(!compiled.result.success);
        CHECK(compiled.has(message));
    }
    for (const char* instruction : {"print(a[-1])", "a[1] = 3", "remove_at(a, 1)", "insert(a, 2, 3)"}) {
        const auto run = runScript(std::string("func main():\n\tvar a = [2]\n\t") + instruction + "\n");
        REQUIRE(run.compiled);
        REQUIRE(run.errors.size() == 1);
        CHECK(run.errors[0].kind == ScriptErrorKind::Runtime);
        CHECK(run.errors[0].message.contains("out of bounds for length 1"));
    }
}

SCHUIMM_TEST(Arrays_PersistentInitializersCreateFreshStorage)
{
    const auto baseline = ArrayObject::liveCount();
    {
        const auto compiled = compileSource(R"(enum Colour:
	RED
	BLUE

var members: array[Colour] = [Colour.RED]
var refs: array[entity] = [None]

object door:
	var words: array[string] = ["start"]

	func inspect():
		append(words, "another")

func main():
	append(members, Colour.BLUE)
)");
        REQUIRE(compiled.result.success);
        NativeRegistry natives;
        const auto bytes = writeBytecode(compiled.result.module);
        REQUIRE(bytes.has_value());
        const auto program = Program::load(*bytes, natives);
        REQUIRE(program.has_value());
        auto first = GlobalState::create(*program);
        auto second = GlobalState::create(*program);
        const auto index = (*program)->findBehaviour(BehaviourKind::Object, {}, "door");
        REQUIRE(index.has_value());
        auto door = BehaviourInstance::create(first, *index, Value::fromObject({1}));
        auto other = BehaviourInstance::create(first, *index, Value::fromObject({2}));
        REQUIRE(door.has_value());
        REQUIRE(other.has_value());
        ScriptScheduler scheduler;
        REQUIRE(scheduler.start(first, "main").has_value());
        REQUIRE(scheduler.dispatch(*door, "inspect")->handled);
        scheduler.update(0.0);
        CHECK_EQ(first->find("members")->asArray().values().size(), std::size_t{2});
        CHECK_EQ(second->find("members")->asArray().values().size(), std::size_t{1});
        CHECK(first->find("refs")->asArray().values()[0].asReference().isNull());
        CHECK_EQ((*door)->find("words")->asArray().values().size(), std::size_t{2});
        CHECK_EQ((*other)->find("words")->asArray().values().size(), std::size_t{1});
    }
    CHECK_EQ(ArrayObject::liveCount(), baseline);
}

SCHUIMM_TEST(Arrays_AliasingAcrossSuspensionAndCancellation)
{
    const auto baseline = ArrayObject::liveCount();
    const auto run = runScript(R"(func worker(values: array[int]):
	append(values, 2)
	wait(60.0)
	print("worker should have been cancelled")

func main():
	var values = [1]
	var task = spawn worker(values)
	yield()
	yield()
	print(len(values))
	print(values[1])
	cancel(task)
)");
    REQUIRE(run.compiled);
    REQUIRE(run.errors.empty());
    CHECK_EQ(run.joined(), std::string("2\n2\n"));
    CHECK_EQ(run.stillActive, std::size_t{0});
    CHECK_EQ(ArrayObject::liveCount(), baseline);
}

SCHUIMM_TEST(Arrays_BytecodeRejectsInvalidElementTypesAndIndexedOperands)
{
    const auto compiled = compileSource(R"(var names: array[string] = ["a"]

func main():
	print(names[0])
)");
    REQUIRE(compiled.result.success);
    auto module = compiled.result.module;
    module.globals[0].type = TypeRef::arrayOf(ScriptType::Any);
    CHECK(!validateModule(module).has_value());
    module = compiled.result.module;
    module.globals[0].arrayInitial[0].stringIndex = noString;
    CHECK(!validateModule(module).has_value());
    module = compiled.result.module;
    auto& function = module.functions[0];
    auto access = std::find_if(function.code.begin(), function.code.end(), [](const Instruction& instruction) {
        return instruction.opcode == Opcode::ArrayGet;
    });
    REQUIRE(access != function.code.end());
    access->c = access->b; // An array where the index should be.
    CHECK(!validateModule(module).has_value());
}
