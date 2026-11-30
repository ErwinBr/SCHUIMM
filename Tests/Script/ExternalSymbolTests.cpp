// External symbols: read-only names the host declares and resolves (Language.md, "Authored
// identifiers"). The compiler knows only their names and types; the host binds a resolver per
// type when the program is linked, and every read asks it for the current value.

#include "ScriptTestSupport.h"

#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/Disassembler.h"

#include <algorithm>

using namespace schuimm;
using namespace schuimm::script;
using namespace schuimm::script::test;

namespace {

const std::vector<ExternalSymbol> gameSymbols = {
    {"hero", ScriptType::Actor, "actor 'hero' (Rooms/Hall.room.json)"},
    {"cook", ScriptType::Actor, "actor 'cook' (Rooms/Kitchen.room.json)"},
    {"radio", ScriptType::Object, "object 'radio' (Rooms/Kitchen.room.json)"},
    {"brass_key", ScriptType::Item, "item 'brass_key' (Items/Key.item.json)"},
    {"inventory", ScriptType::Interface, "interface 'inventory' (UI/Inventory.interface.json)"},
};

Compiled compileWith(std::string text, std::vector<ExternalSymbol> externals = gameSymbols, bool optimize = true)
{
    CompileOptions options;
    options.optimize = optimize;
    options.externals = std::move(externals);
    return compileSource(std::move(text), options);
}

bool hasWarning(const Compiled& compiled, std::string_view text)
{
    const auto& all = compiled.result.diagnostics.all();
    return std::any_of(all.begin(), all.end(), [&](const Diagnostic& d) {
        return d.severity == Severity::Warning && d.message.find(text) != std::string::npos;
    });
}

// A host with actors only: slot i resolves to handles[i] (0 = no such actor right now).
struct ActorHost {
    std::vector<std::string> ids;
    std::vector<std::uint64_t> handles;
    int loads = 0;

    ExternalResolver resolver()
    {
        ExternalResolver result;
        result.slot = [this](std::string_view id) -> Result<std::uint32_t> {
            const auto found = std::find(ids.begin(), ids.end(), id);
            if (found == ids.end()) return makeError(ErrorCode::NotFound, concat("no actor '", id, "'"));
            return static_cast<std::uint32_t>(found - ids.begin());
        };
        result.load = [this](std::uint32_t slot) {
            ++loads;
            return Value::fromActor(ObjectRef{handles[slot]});
        };
        return result;
    }
};

} // namespace

SCHUIMM_TEST(External_SymbolsHaveTheirTypesAndModulesListOnlyTheOnesRead)
{
    const Compiled ok = compileWith("func main():\n\tvar a: actor = hero\n\tvar o: object = radio\n"
                                    "\tvar i: item = brass_key\n\tvar s: interface = inventory\n\tvar e: entity = hero\n",
                                    gameSymbols, false); // Unoptimised: the unused reads stay.
    if (!ok.result.success) std::fprintf(stderr, "%s", ok.diagnostics().c_str());
    REQUIRE(ok.result.success);
    REQUIRE(ok.result.semantics.externals().size() == gameSymbols.size());
    CHECK(ok.result.semantics.externals()[0].type == Type::Actor);
    CHECK(ok.result.semantics.externals()[3].type == Type::Item);
    // cook is never read: the module does not depend on it.
    const Module& module = ok.result.module;
    REQUIRE(module.externals.size() == 4);
    CHECK_EQ(module.string(module.externals[0].nameIndex), std::string("hero"));
    CHECK(module.externals[0].type == ScriptType::Actor);
    CHECK(module.externals[2].type == ScriptType::Item);
    const std::string listing = disassemble(module);
    CHECK(listing.find("externals:") != std::string::npos);
    CHECK(listing.find("LoadExternal") != std::string::npos);
    CHECK(listing.find("x0 (hero)") != std::string::npos);
    // The bytecode keeps the table.
    const auto bytes = writeBytecode(module);
    REQUIRE(bytes.has_value());
    const auto read = readBytecode(*bytes);
    REQUIRE(read.has_value());
    REQUIRE(read->externals.size() == 4);
    CHECK_EQ(read->string(read->externals[3].nameIndex), std::string("inventory"));

    const Compiled wrong = compileWith("func main():\n\tvar o: object = hero\n");
    CHECK(wrong.has("Cannot assign a value of type 'actor' to variable 'o' of type 'object'", 2));
}

SCHUIMM_TEST(External_SymbolsAreReadOnly)
{
    const Compiled assign = compileWith("func main():\n\thero = None\n");
    CHECK(assign.has("Cannot assign to 'hero': it is an authored identifier.", 2));
    CHECK(assign.diagnostics().find("actor 'hero' (Rooms/Hall.room.json)") != std::string::npos);
    CHECK(assign.diagnostics().find("var my_hero = hero") != std::string::npos);
    const Compiled component = compileWith("func main():\n\thero.x = 1.0\n");
    CHECK(component.has("Cannot assign to 'hero'", 2));
    const Compiled call = compileWith("func main():\n\thero()\n");
    CHECK(call.has("'hero' is a variable, not a function.", 2));
}

SCHUIMM_TEST(External_ScriptDeclarationsMayNotReuseASymbol)
{
    const Compiled global = compileWith("var hero: int = 1\n");
    CHECK(global.has("Global variable 'hero' has the same name as an authored identifier.", 1));
    CHECK(global.diagnostics().find("'hero' is the authored identifier of actor 'hero' (Rooms/Hall.room.json)") !=
          std::string::npos);
    const Compiled function = compileWith("func radio():\n\tpass\n");
    CHECK(function.has("Function 'radio' has the same name as an authored identifier.", 1));
    const Compiled enumeration = compileWith("enum cook:\n\tA\n");
    CHECK(enumeration.has("Duplicate declaration of 'cook'.", 1));
}

SCHUIMM_TEST(External_LocalsAndInstanceVariablesShadowWithAWarning)
{
    const Compiled local = compileWith("func main(cook: int):\n\tvar hero = 1\n\tprint(hero + cook)\n");
    REQUIRE(local.result.success);
    CHECK(hasWarning(local, "Variable 'hero' shadows the authored identifier 'hero'."));
    CHECK(hasWarning(local, "Parameter 'cook' shadows the authored identifier 'cook'."));
    // Inside the declaration the local wins.
    CHECK(local.result.module.externals.empty());
    const Compiled instance = compileWith("object stove:\n\tvar radio: int = 0\n\n\tfunc use():\n\t\tradio += 1\n");
    REQUIRE(instance.result.success);
    CHECK(hasWarning(instance, "Instance variable 'radio' shadows the authored identifier 'radio'."));
}

SCHUIMM_TEST(External_InvalidSymbolsAreReported)
{
    const auto fails = [](std::vector<ExternalSymbol> symbols, std::string_view message) {
        const Compiled c = compileWith("func main():\n\tpass\n", std::move(symbols));
        if (c.result.success || !c.has(message)) {
            std::fprintf(stderr, "%s", c.diagnostics().c_str());
            return false;
        }
        return true;
    };
    CHECK(fails({{"for", ScriptType::Actor, "actor 'for' (r.room.json)"}}, "'for' (actor 'for' (r.room.json)) cannot be used as a script identifier."));
    CHECK(fails({{"2nd", ScriptType::Object, {}}}, "'2nd' cannot be used as a script identifier."));
    CHECK(fails({{"actor", ScriptType::Actor, {}}}, "'actor' cannot be used as a script identifier."));
    CHECK(fails({{"print", ScriptType::Object, "object 'print' (r.room.json)"}}, "is the name of a built-in function."));
    CHECK(fails({{"hero", ScriptType::Actor, "actor 'hero' (a)"}, {"hero", ScriptType::Object, "object 'hero' (b)"}},
                "Two entities have the identifier 'hero' (object 'hero' (b))."));
    CHECK(fails({{"count", ScriptType::Int, {}}}, "must have a reference type"));
}

SCHUIMM_TEST(External_AScriptCompiledOnItsOwnHasNoSymbols)
{
    const Compiled alone = compileSource("func main():\n\tprint(hero)\n");
    CHECK(alone.has("Undefined variable 'hero'.", 2));
    const Compiled plain = compileSource("func main():\n\tprint(1)\n");
    REQUIRE(plain.result.success);
    CHECK(plain.result.module.externals.empty());
}

SCHUIMM_TEST(External_EveryReadAsksTheResolverForTheCurrentValue)
{
    const Compiled c = compileWith(R"(var remembered: actor

func capture():
	remembered = hero

func check():
	print(hero == None)
	print(remembered == hero)
	print(cook == None)
)");
    REQUIRE(c.result.success);
    ActorHost host{{"hero", "cook"}, {7, 0}};
    NativeRegistry natives;
    std::vector<std::string> output;
    REQUIRE(registerStandardNatives(natives, [&](std::string_view, std::string_view text) { output.emplace_back(text); })
                .has_value());
    REQUIRE(natives.bindExternals(ScriptType::Actor, host.resolver()).has_value());
    auto program = Program::link(c.result.module, natives);
    REQUIRE(program.has_value());
    auto globals = GlobalState::create(*program);
    const auto run = [&](std::string_view function) {
        ScriptScheduler scheduler;
        REQUIRE(scheduler.start(globals, function).has_value());
        scheduler.update(0.0);
    };
    run("capture");
    run("check");
    CHECK(output == std::vector<std::string>({"False", "True", "True"}));
    // The entity was replaced: the identifier names the new one, the captured reference does not.
    output.clear();
    host.handles = {8, 9};
    run("check");
    CHECK(output == std::vector<std::string>({"False", "False", "False"}));
    // No entity has the identifier right now: the null reference.
    output.clear();
    host.handles = {0, 0};
    run("check");
    CHECK(output == std::vector<std::string>({"True", "False", "True"}));
    CHECK(host.loads > 0);
}

SCHUIMM_TEST(External_LinkingNeedsAResolverThatKnowsTheName)
{
    const Compiled c = compileWith("func main():\n\tprint(hero == None)\n");
    REQUIRE(c.result.success);
    NativeRegistry withoutResolver;
    REQUIRE(registerStandardNatives(withoutResolver, [](std::string_view, std::string_view) {}).has_value());
    auto missing = Program::link(c.result.module, withoutResolver);
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("names the actor 'hero', but the engine resolves no authored identifiers") !=
          std::string::npos);

    ActorHost host{{"cook"}, {1}};
    NativeRegistry natives;
    REQUIRE(registerStandardNatives(natives, [](std::string_view, std::string_view) {}).has_value());
    REQUIRE(natives.bindExternals(ScriptType::Actor, host.resolver()).has_value());
    auto unknown = Program::link(c.result.module, natives);
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().message.find("names the actor 'hero': no actor 'hero'") != std::string::npos);

    // One resolver per reference type.
    CHECK(!natives.bindExternals(ScriptType::Actor, host.resolver()).has_value());
    CHECK(!natives.bindExternals(ScriptType::Int, host.resolver()).has_value());
    CHECK(!natives.bindExternals(ScriptType::Object, ExternalResolver{}).has_value());
}

SCHUIMM_TEST(External_ValidationRejectsMalformedTables)
{
    const Compiled c = compileWith("func main():\n\tprint(hero == None)\n");
    REQUIRE(c.result.success);
    Module duplicate = c.result.module;
    duplicate.externals.push_back(duplicate.externals.front());
    CHECK(!validateModule(duplicate).has_value());
    Module untyped = c.result.module;
    untyped.externals.front().type = ScriptType::Int;
    CHECK(!validateModule(untyped).has_value());
    Module mismatched = c.result.module;
    mismatched.externals.front().type = ScriptType::Object;
    const auto status = validateModule(mismatched);
    REQUIRE(!status.has_value());
    CHECK(status.error().message.find("register") != std::string::npos);
    Module missingName = c.result.module;
    missingName.externals.front().nameIndex = 100000;
    CHECK(!validateModule(missingName).has_value());
}
