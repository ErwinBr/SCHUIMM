// Milestone 4.8 Part II, stage B: snapshots of the script runtime (ScriptSnapshot.h). A session
// here is a scheduler, a program and its globals plus a few test natives that stand in for engine
// operations; a mapper stands in for the adventure layer's entity, pause-key and owner tables.
// The central check: running N updates gives the same output as running k updates, capturing,
// restoring into a fresh session and running the remaining N - k updates.

#include "ScriptTestSupport.h"

#include "Core/Image/Image.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/ScriptSnapshot.h"

#include <functional>
#include <map>

using namespace schuimm;
using namespace schuimm::script;
using namespace schuimm::script::snapshot;
using namespace schuimm::script::test;

namespace {

constexpr std::uint64_t restoredOffset = 1000; // Live entities and pause keys get id + 1000.
constexpr std::uint64_t staleBase = 900'000;   // Stale entities get 900000 + their stale id.

const char* const externs = "extern func begin_op() -> operation\n"
                            "extern func walk(id: int)\n"
                            "extern func fetch(id: int) -> int\n"
                            "extern func log(text: string)\n"
                            "extern func find_actor(n: int) -> actor\n"
                            "extern func make_image() -> image\n"
                            "extern func capture_now()\n";

// One script session: natives, scheduler, program, globals and the engine's operations.
struct Session {
    NativeRegistry natives;
    ScriptScheduler scheduler;
    std::shared_ptr<const Program> program;
    std::shared_ptr<GlobalState> globals;
    std::vector<CompletionRef> tokens; // Operations the "engine" holds (walk and fetch await them).
    std::vector<std::shared_ptr<BehaviourInstance>> instances; // Entity behaviours the "engine" holds.
    std::uint64_t entityOffset = 0;    // actor(n) is actor#(n + entityOffset).
    std::string output;
    int tick = 0;
    int abandoned = 0;
    std::function<void(Session&)> onCaptureNow;

    explicit Session(const std::string& source, SchedulerSettings settings = {})
        : scheduler(settings)
    {
        REQUIRE(registerStandardNatives(natives, [this](std::string_view, std::string_view text) { log(text); }).has_value());
        add("begin_op", {}, ScriptType::Operation, [this](NativeContext&, std::span<const Value>) {
            tokens.push_back(CompletionToken::create());
            return NativeResult::returnValue(Value::fromOperation(tokens.back()));
        });
        add("walk", {ScriptType::Int}, ScriptType::None, [this](NativeContext&, std::span<const Value> arguments) {
            const CompletionRef& token = tokens.at(static_cast<std::size_t>(arguments[0].asInt()));
            token->setAbandonHandler([this] { ++abandoned; });
            return NativeResult::await(token, true);
        });
        add("fetch", {ScriptType::Int}, ScriptType::Int, [this](NativeContext&, std::span<const Value> arguments) {
            return NativeResult::await(tokens.at(static_cast<std::size_t>(arguments[0].asInt())));
        });
        add("log", {ScriptType::String}, ScriptType::None, [this](NativeContext&, std::span<const Value> arguments) {
            log(arguments[0].asString());
            return NativeResult::returnValue();
        });
        add("find_actor", {ScriptType::Int}, ScriptType::Actor, [this](NativeContext&, std::span<const Value> arguments) {
            return NativeResult::returnValue(
                Value::fromActor(ObjectRef{static_cast<std::uint64_t>(arguments[0].asInt()) + entityOffset}));
        });
        add("make_image", {}, ScriptType::Image, [](NativeContext&, std::span<const Value>) {
            auto image = Image::create(Extent2D{2, 1});
            REQUIRE(image.has_value());
            image->pixels()[0] = 200;
            image->pixels()[7] = 50;
            return NativeResult::returnValue(Value::fromImage(std::make_shared<const Image>(std::move(*image))));
        });
        add("capture_now", {}, ScriptType::None, [this](NativeContext&, std::span<const Value>) {
            if (onCaptureNow) onCaptureNow(*this);
            return NativeResult::returnValue();
        });
        const Compiled compiled = compileSource(std::string(externs) + source);
        if (!compiled.result.success) std::fprintf(stderr, "%s", compiled.diagnostics().c_str());
        REQUIRE(compiled.result.success);
        auto bytes = writeBytecode(compiled.result.module);
        REQUIRE(bytes.has_value());
        auto loaded = Program::load(*bytes, natives);
        if (!loaded) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        program = *loaded;
        globals = GlobalState::create(program);
    }

    void add(std::string name, std::vector<NativeType> parameters, NativeType result, NativeImplementation implementation)
    {
        REQUIRE(natives.add({std::move(name), std::move(parameters), std::move(result), std::move(implementation)}).has_value());
    }

    void log(std::string_view text) { output += std::to_string(tick) + ":" + std::string(text) + "\n"; }

    CoroutineHandle start(const char* function = "main", ExecutionOwner owner = noExecutionOwner, PauseContext pause = {})
    {
        auto handle = scheduler.start(globals, function, {}, owner, Suspension::Allowed, {}, pause);
        REQUIRE(handle.has_value());
        return *handle;
    }

    // One frame: the test's engine work, the script update, the host's reclamation.
    void run(int updates, const std::function<void(Session&)>& engine = {})
    {
        for (int i = 0; i < updates; ++i) {
            ++tick;
            if (engine) engine(*this);
            scheduler.update(0.25);
            scheduler.releaseFinished();
        }
    }

    [[nodiscard]] const Value& global(std::string_view name) const
    {
        const Value* value = globals->find(name);
        REQUIRE(value != nullptr);
        return *value;
    }
};

// The host's tables: entities 1..9 are alive in the captured session (others are destroyed),
// pause keys and owners map through tables.
struct Mapper final : CaptureMapper, RestoreMapper {
    std::map<std::pair<Domain, std::uint64_t>, Reference> captured;
    std::array<std::vector<std::uint64_t>, domainCount> liveKeys;
    std::array<std::size_t, domainCount> staleCounts{};
    std::vector<ExecutionOwner> restoredOwners; // Filled by the test (new owners of the target).

    Reference record(Domain domain, std::uint64_t key, bool live)
    {
        const auto found = captured.find({domain, key});
        if (found != captured.end()) return found->second;
        const std::size_t d = static_cast<std::size_t>(domain);
        const Reference reference = live ? Reference::live(domain, static_cast<SnapshotId>(liveKeys[d].size()))
                                         : Reference::stale(domain, static_cast<SnapshotId>(staleCounts[d]));
        if (live) liveKeys[d].push_back(key);
        else ++staleCounts[d];
        captured.emplace(std::pair{domain, key}, reference);
        return reference;
    }

    Result<Reference> captureReference(ScriptType kind, ObjectRef reference) override
    {
        return record(*referenceDomain(kind), reference.id, reference.id < 10 || reference.id % restoredOffset < 10);
    }
    Result<Reference> capturePauseKey(PauseKey key) override { return record(Domain::PauseKey, key, true); }
    Result<Reference> captureOwner(ExecutionOwner owner) override { return record(Domain::Owner, owner, true); }

    Result<ObjectRef> restoreReference(ScriptType, const Reference& reference) override
    {
        if (reference.state == Reference::State::Stale) return ObjectRef{staleBase + reference.id};
        return ObjectRef{liveKeys[static_cast<std::size_t>(reference.domain)].at(reference.id) % restoredOffset + restoredOffset};
    }
    Result<PauseKey> restorePauseKey(const Reference& reference) override
    {
        return liveKeys[static_cast<std::size_t>(Domain::PauseKey)].at(reference.id) + restoredOffset;
    }
    Result<ExecutionOwner> restoreOwner(const Reference& reference) override { return restoredOwners.at(reference.id); }

    [[nodiscard]] ReferenceShape shape() const
    {
        ReferenceShape shape;
        for (std::size_t d = 0; d < domainCount; ++d) {
            shape.live[d] = liveKeys[d].size();
            shape.stale[d] = staleCounts[d];
        }
        return shape;
    }
};

// What the host captured besides the script state: its operations and behaviour instances.
struct Captured {
    ScriptSnapshot script;
    std::vector<Reference> tokens;
    std::vector<Reference> instances;
};

Result<Captured> capture(Session& session, Mapper& mapper)
{
    ScriptCapture capture(session.scheduler, session.globals, mapper);
    if (!capture.status()) return std::unexpected(capture.status().error());
    Captured result;
    for (const CompletionRef& token : session.tokens) {
        auto reference = capture.token(token.get());
        if (!reference) return std::unexpected(reference.error());
        result.tokens.push_back(*reference);
    }
    for (const auto& instance : session.instances) {
        auto reference = capture.behaviour(instance);
        if (!reference) return std::unexpected(reference.error());
        result.instances.push_back(*reference);
    }
    auto script = capture.finish();
    if (!script) return std::unexpected(script.error());
    result.script = std::move(*script);
    return result;
}

// Validates and restores into `target` like the adventure layer: entity behaviours first (bound),
// then prepare, the engine's operations (with their abandon handlers again), then commit.
Status restore(const Captured& captured, Session& target, Mapper& mapper)
{
    if (auto valid = validateScriptSnapshot(captured.script, *target.program, mapper.shape(), target.scheduler.settings());
        !valid) {
        return valid;
    }
    mapper.restoredOwners.clear();
    for (std::size_t i = 0; i < mapper.liveKeys[static_cast<std::size_t>(Domain::Owner)].size(); ++i) {
        mapper.restoredOwners.push_back(target.scheduler.createOwner());
    }
    target.entityOffset = restoredOffset;
    ScriptRestore restore(captured.script, target.globals, mapper);
    std::vector<std::shared_ptr<BehaviourInstance>> instances;
    for (const Reference& reference : captured.instances) {
        const BehaviourRecord& record = captured.script.behaviours.at(reference.id);
        auto self = mapper.restoreReference(record.self.type, record.self.reference);
        if (!self) return std::unexpected(self.error());
        auto instance = BehaviourInstance::create(target.globals, record.behaviour, Value::fromObject(*self));
        if (!instance) return std::unexpected(instance.error());
        if (auto bound = restore.bindBehaviour(reference.id, *instance); !bound) return bound;
        instances.push_back(*instance);
    }
    if (auto prepared = restore.prepare(target.scheduler); !prepared) return prepared;
    std::vector<CompletionRef> tokens;
    for (const Reference& reference : captured.tokens) {
        auto token = restore.token(reference);
        if (!token) return std::unexpected(token.error());
        if ((*token)->isPending()) (*token)->setAbandonHandler([&target] { ++target.abandoned; });
        tokens.push_back(std::move(*token));
    }
    if (auto committed = restore.commit(target.scheduler); !committed) return committed;
    target.tokens = std::move(tokens);
    target.instances = std::move(instances);
    return {};
}

// Runs `source` for `total` frames straight, and again with a capture and restore after each
// frame k in [1, total): every run must log the same lines at the same frames.
void checkDeterministicContinuation(const std::string& source, int total, SchedulerSettings settings = {})
{
    Session straight(source, settings);
    straight.start();
    straight.run(total);
    for (int k = 1; k < total; ++k) {
        Session before(source, settings);
        before.start();
        before.run(k);
        Mapper mapper;
        auto captured = capture(before, mapper);
        REQUIRE(captured.has_value());
        Session after(source, settings);
        after.tick = before.tick;
        const auto restored = restore(*captured, after, mapper);
        if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
        REQUIRE(restored.has_value());
        after.run(total - k);
        CHECK_EQ(before.output + after.output, straight.output);
    }
}

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

} // namespace

// --- continuation ----------------------------------------------------------------------------------

SCHUIMM_TEST(ScriptSnapshot_NestedCallsWaitsYieldsAndOrderContinue)
{
    checkDeterministicContinuation("var counter: int = 0\n"
                                   "func step(name: string, t: float):\n\tlog(name + \" start\")\n\twait(t)\n"
                                   "\tcounter = counter + 1\n\tlog(name + \" after \" + str(counter))\n"
                                   "func worker(name: string):\n\tstep(name, 1.0)\n\tyield()\n\tlog(name + \" yielded\")\n"
                                   "\twait(0.0)\n\tstep(name, 0.5)\n\tlog(name + \" done\")\n"
                                   "func main():\n\tspawn worker(\"a\")\n\tspawn worker(\"b\")\n\tstep(\"main\", 0.75)\n"
                                   "\tlog(\"main done\")\n",
                                   14);
}

SCHUIMM_TEST(ScriptSnapshot_PreemptedCoroutinesContinueMidLoop)
{
    SchedulerSettings settings;
    settings.instructionBudget = 40;
    settings.budgetPolicy = BudgetPolicy::Preempt;
    checkDeterministicContinuation("var total: int = 0\n"
                                   "func main():\n\tvar i: int = 0\n\twhile i < 60:\n\t\ttotal = total + i\n\t\ti = i + 1\n"
                                   "\tlog(\"sum \" + str(total))\n",
                                   12, settings);
}

SCHUIMM_TEST(ScriptSnapshot_ARestoredCallDoesNotStartAgain)
{
    const std::string source = "func inner():\n\tlog(\"inner\")\n\twait(1.0)\n\tlog(\"inner done\")\n"
                               "func main():\n\tlog(\"main\")\n\tinner()\n\tlog(\"main done\")\n";
    Session before(source);
    before.start();
    before.run(2);
    CHECK_EQ(before.output, std::string("1:main\n1:inner\n"));
    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    REQUIRE(captured->script.coroutines.size() == 1);
    const CoroutineRecord& record = captured->script.coroutines[0];
    CHECK_EQ(record.frames.size(), std::size_t{2});
    CHECK(record.resume == ResumeKind::AfterNative);
    CHECK(record.timedWait);
    CHECK_EQ(record.waitRemaining, std::int64_t{750'000'000}); // 1 s minus one 0.25 s update.
    Session after(source);
    after.tick = before.tick;
    REQUIRE(restore(*captured, after, mapper).has_value());
    CHECK_EQ(after.scheduler.activeCount(), std::size_t{1});
    after.run(4);
    CHECK_EQ(after.output, std::string("5:inner done\n5:main done\n"));
}

// --- operations ------------------------------------------------------------------------------------

namespace {

const char* const fetchSource = "func main():\n\tvar v: int = fetch(0)\n\tlog(\"got \" + str(v))\n\twalk(1)\n\tlog(\"walked\")\n";

std::pair<std::unique_ptr<Session>, Mapper> fetchSession(const std::function<void(Session&)>& beforeCapture,
                                                         std::unique_ptr<Session>& after)
{
    auto before = std::make_unique<Session>(fetchSource);
    before->tokens.push_back(CompletionToken::create());
    before->tokens.push_back(CompletionToken::create());
    before->start();
    before->run(1);
    if (beforeCapture) beforeCapture(*before);
    Mapper mapper;
    auto captured = capture(*before, mapper);
    REQUIRE(captured.has_value());
    after = std::make_unique<Session>(fetchSource);
    after->tick = before->tick;
    const auto restored = restore(*captured, *after, mapper);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    return {std::move(before), std::move(mapper)};
}

} // namespace

SCHUIMM_TEST(ScriptSnapshot_APendingAwaitReceivesItsResultAfterRestore)
{
    std::unique_ptr<Session> after;
    auto [before, mapper] = fetchSession({}, after);
    CHECK_EQ(after->tokens[0]->waiterCount(), std::size_t{1});
    after->run(2);
    CHECK_EQ(after->output, std::string());
    after->tokens[0]->complete(Value::fromInt(7));
    after->run(1);
    CHECK_EQ(after->output, std::string("4:got 7\n"));
    // The engine's old token belongs to the old session: resolving it changes nothing here.
    before->tokens[0]->complete(Value::fromInt(99));
    after->run(1);
    CHECK_EQ(after->output, std::string("4:got 7\n"));
}

SCHUIMM_TEST(ScriptSnapshot_ARecordedResultIsDeliveredOnceAfterRestore)
{
    std::unique_ptr<Session> after;
    auto [before, mapper] = fetchSession([](Session& s) { s.tokens[0]->recordCompleted(Value::fromInt(5)); }, after);
    CHECK(!after->tokens[0]->isDelivered());
    CHECK(after->tokens[0]->state() == CompletionToken::State::Completed);
    after->run(1);
    CHECK_EQ(after->output, std::string()); // Recorded only: the waiter has not been told.
    after->tokens[0]->deliver();
    after->tokens[0]->deliver();
    after->run(2);
    CHECK_EQ(after->output, std::string("3:got 5\n"));
}

SCHUIMM_TEST(ScriptSnapshot_ADeliveredResultWaitsInTheReadyCoroutine)
{
    std::unique_ptr<Session> after;
    auto [before, mapper] = fetchSession([](Session& s) { s.tokens[0]->complete(Value::fromInt(3)); }, after);
    after->run(1);
    CHECK_EQ(after->output, std::string("2:got 3\n"));
    after->tokens[1]->complete();
    after->run(1);
    CHECK_EQ(after->output, std::string("2:got 3\n3:walked\n"));
}

SCHUIMM_TEST(ScriptSnapshot_CancellingARestoredWaiterAbandonsItsOperation)
{
    std::unique_ptr<Session> after;
    auto [before, mapper] = fetchSession([](Session& s) { s.tokens[0]->complete(Value::fromInt(1)); }, after);
    after->run(1); // Continues into walk(1), which abandons when cancelled.
    CHECK_EQ(after->abandoned, 0);
    CHECK_EQ(after->scheduler.activeCount(), std::size_t{1});
    after->scheduler.clear();
    CHECK_EQ(after->abandoned, 1);
    CHECK_EQ(before->abandoned, 0);
}

SCHUIMM_TEST(ScriptSnapshot_AFailedOperationFailsTheRestoredWaiter)
{
    std::unique_ptr<Session> after;
    ScriptError failure;
    failure.kind = ScriptErrorKind::Native;
    failure.message = "the oven exploded";
    auto [before, mapper] = fetchSession([&](Session& s) { s.tokens[0]->fail(failure); }, after);
    std::vector<std::string> errors;
    after->scheduler.setEventCallback([&](const CoroutineEvent& event) {
        if (event.error != nullptr) errors.push_back(event.error->message);
    });
    after->run(1);
    REQUIRE(errors.size() == 1);
    CHECK(contains(errors[0], "the oven exploded"));
}

// --- values and identity --------------------------------------------------------------------------

SCHUIMM_TEST(ScriptSnapshot_ValuesKeepTheirTypesAndShareIdentity)
{
    const std::string source = "enum Light:\n\tRED\n\tGREEN\n"
                               "var light: Light = Light.RED\n"
                               "var xs: array[int] = [1, 2]\n"
                               "var ys: array[int]\n"
                               "var img: image\n"
                               "var hero: actor\n"
                               "var ghost: actor\n"
                               "var c: coroutine\n"
                               "var where: vec2\n"
                               "var name: string = \"\"\n"
                               "var op: operation\n"
                               "func short():\n\tpass\n"
                               "func main():\n\tys = xs\n\tlight = Light.GREEN\n\timg = make_image()\n"
                               "\tvar local_img: image = img\n\thero = find_actor(1)\n\tghost = find_actor(12)\n"
                               "\tc = spawn short()\n\twhere = vec2(1.5, -2.0)\n\tname = \"Ünïcode\"\n"
                               "\top = begin_op()\n\twait(1.0)\n"
                               "\tappend(xs, 3)\n\tlog(str(len(ys)))\n\tlog(str(img == local_img))\n"
                               "\tlog(str(hero == find_actor(1)))\n\tlog(str(ghost == find_actor(12)))\n"
                               "\tlog(str(light == Light.GREEN))\n\tlog(name)\n\tlog(str(get_image_width(img)))\n";
    Session before(source);
    before.start();
    before.run(3); // main waits; short() has finished and been released: c is stale.
    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    CHECK_EQ(captured->script.arrays.size(), std::size_t{1}); // xs and ys are one array.
    CHECK_EQ(captured->script.images.size(), std::size_t{1});  // img and local_img are one image.
    CHECK_EQ(captured->script.staleCoroutines, std::uint32_t{1});
    REQUIRE(captured->script.images.size() == 1);
    CHECK_EQ(captured->script.images[0].pixels[0], std::uint8_t{200});

    Session after(source);
    after.tick = before.tick;
    REQUIRE(restore(*captured, after, mapper).has_value());
    CHECK(&after.global("xs").asArray() == &after.global("ys").asArray());
    CHECK(&after.global("xs").asArray() != &before.global("xs").asArray());
    CHECK_EQ(after.global("hero").asReference().id, std::uint64_t{1001});
    CHECK_EQ(after.global("ghost").asReference().id, staleBase);
    CHECK(!after.scheduler.state(after.global("c").asCoroutine()).has_value()); // Stale: never resolves.
    CHECK_EQ(after.global("where").vec2Y(), -2.0);
    CHECK(after.global("op").asOperation() != nullptr);
    CHECK(after.global("op").asOperation() != before.global("op").asOperation());
    after.run(4);
    CHECK_EQ(after.output, std::string("5:3\n5:True\n5:True\n5:False\n5:True\n5:Ünïcode\n5:2\n"));
}

SCHUIMM_TEST(ScriptSnapshot_BehavioursOwnersAndPauseContextsAreRestored)
{
    const std::string source = "object oven:\n\tvar heat: int = 0\n"
                               "\tfunc warm():\n\t\theat = heat + 1\n\t\twait(1.0)\n\t\theat = heat + 10\n"
                               "\t\tlog(\"oven \" + str(heat))\n";
    Session before(source);
    const auto behaviour = before.program->findBehaviour(BehaviourKind::Object, {}, "oven");
    REQUIRE(behaviour.has_value());
    auto instance = BehaviourInstance::create(before.globals, *behaviour, Value::fromObject(ObjectRef{5}));
    REQUIRE(instance.has_value());
    before.instances.push_back(*instance);
    const ExecutionOwner owner = before.scheduler.createOwner();
    const CompletionRef completion = CompletionToken::create();
    auto dispatched = before.scheduler.dispatch(*instance, "warm", {}, owner, completion, PauseContext{77, true});
    REQUIRE(dispatched.has_value());
    before.run(1);

    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    Session after(source);
    after.tick = before.tick;
    REQUIRE(restore(*captured, after, mapper).has_value());
    REQUIRE(after.instances.size() == 1);
    CHECK_EQ(after.instances[0]->find("heat")->asInt(), std::int64_t{1});
    CHECK_EQ(after.instances[0]->self().asReference().id, std::uint64_t{1005});

    REQUIRE(mapper.restoredOwners.size() == 1);
    const ExecutionOwner restoredOwner = mapper.restoredOwners[0];
    CHECK_EQ(after.scheduler.activeCount(restoredOwner), std::size_t{1});
    const auto context = after.scheduler.pauseContext({0, 1});
    REQUIRE(context.has_value());
    CHECK_EQ(context->key, PauseKey{1077});
    CHECK(context->override == std::optional<bool>(true));

    after.run(4);
    CHECK_EQ(after.output, std::string("5:oven 11\n"));
    // The invocation completion was restored and linked: it resolved when the handler ended.
    // (The original token belongs to the old session and stays pending.)
    CHECK(completion->isPending());
}

SCHUIMM_TEST(ScriptSnapshot_CancellingARestoredOwnerResolvesTheInvocationCompletion)
{
    const std::string source = "object oven:\n\tfunc warm():\n\t\twait(5.0)\n";
    Session before(source);
    const auto behaviour = before.program->findBehaviour(BehaviourKind::Object, {}, "oven");
    auto instance = BehaviourInstance::create(before.globals, *behaviour, Value::fromObject(ObjectRef{5}));
    REQUIRE(instance.has_value());
    before.instances.push_back(*instance);
    const ExecutionOwner owner = before.scheduler.createOwner();
    before.tokens.push_back(CompletionToken::create());
    REQUIRE(before.scheduler.dispatch(*instance, "warm", {}, owner, before.tokens[0]).has_value());
    before.run(1);
    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    Session after(source);
    REQUIRE(restore(*captured, after, mapper).has_value());
    REQUIRE(after.tokens.size() == 1);
    CHECK(after.tokens[0]->isPending());
    CHECK_EQ(after.scheduler.cancelOwner(mapper.restoredOwners.at(0)), std::size_t{1});
    CHECK(after.tokens[0]->state() == CompletionToken::State::Cancelled);
    CHECK(before.tokens[0]->isPending());
}

// --- eligibility -----------------------------------------------------------------------------------

SCHUIMM_TEST(ScriptSnapshot_CaptureDuringAnUpdateIsIneligible)
{
    Session session("func main():\n\tcapture_now()\n");
    std::optional<Error> error;
    session.onCaptureNow = [&](Session& s) {
        Mapper mapper;
        ScriptCapture capture(s.scheduler, s.globals, mapper);
        if (!capture.status()) error = capture.status().error();
    };
    session.start();
    session.run(1);
    REQUIRE(error.has_value());
    CHECK(error->code == ErrorCode::InvalidState);
    CHECK(contains(error->message, "snapshot ineligible: script"));

    session.scheduler.afterUpdate([] {});
    Mapper mapper;
    ScriptCapture queued(session.scheduler, session.globals, mapper);
    CHECK(!queued.status().has_value());
}

SCHUIMM_TEST(ScriptSnapshot_RestoringIntoABusySchedulerChangesNothing)
{
    const std::string source = "func main():\n\twait(1.0)\n\tlog(\"done\")\n";
    Session before(source);
    before.start();
    before.run(1);
    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    Session busy(source);
    busy.start();
    const auto restored = restore(*captured, busy, mapper);
    CHECK(!restored.has_value());
    CHECK_EQ(busy.scheduler.size(), std::size_t{1});
    busy.run(6);
    CHECK_EQ(busy.output, std::string("5:done\n"));
}

// --- validation ------------------------------------------------------------------------------------

namespace {

// Each corruption of a valid snapshot must be rejected by validation as invalid data, before
// anything changes.
void checkRejected(const std::function<void(ScriptSnapshot&)>& corrupt, std::string_view expected)
{
    const std::string source = "enum Light:\n\tRED\n\tGREEN\nvar light: Light = Light.RED\nvar xs: array[int] = [1]\n"
                               "func inner(n: int) -> int:\n\tvar v: int = fetch(0)\n\treturn v + n\n"
                               "func main():\n\tvar r: int = inner(1)\n\tlog(str(r))\n";
    Session before(source);
    before.tokens.push_back(CompletionToken::create());
    before.start();
    before.run(1);
    Mapper mapper;
    auto captured = capture(before, mapper);
    REQUIRE(captured.has_value());
    REQUIRE(validateScriptSnapshot(captured->script, *before.program, mapper.shape(), before.scheduler.settings()).has_value());
    corrupt(captured->script);
    Session target(source);
    const auto restored = restore(*captured, target, mapper);
    REQUIRE(!restored.has_value());
    CHECK(restored.error().code == ErrorCode::InvalidData);
    if (!contains(restored.error().message, expected)) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    CHECK(contains(restored.error().message, expected));
    CHECK_EQ(target.scheduler.size(), std::size_t{0});
    CHECK_EQ(target.global("light").enumOrdinal(), std::uint32_t{0});
}

} // namespace

SCHUIMM_TEST(ScriptSnapshot_ValidationRejectsCorruptSnapshots)
{
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].frames[1].ip = 9999; }, "frames[1].ip");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].frames[0].ip = 0; }, "frames[0].ip");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].frames[1].base += 1; }, "frames[1].base");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].frames[1].returnRegister = 0; }, "returnRegister");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].frames.pop_back(); }, "registers");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].registers.pop_back(); }, "registers");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].registers[0] = boolRecord(true); }, "registers[0]");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].resume = ResumeKind::Preempted; }, "resume");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].resume = ResumeKind::NotStarted; }, "resume");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].awaiting = Reference::null(Domain::Token); }, "awaiting");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].awaitResultRegister = 0; }, "awaitResultRegister");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].awaiting.id = 7; }, "awaiting");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].owner = Reference::live(Domain::Owner, 3); }, "owner");
    checkRejected(
        [](ScriptSnapshot& s) {
            TokenRecord& token = s.tokens[s.coroutines[0].awaiting.id];
            token.state = CompletionToken::State::Completed;
            token.result.type = ScriptType::String; // fetch() returns an int.
        },
        "result does not fit");
    checkRejected([](ScriptSnapshot& s) { s.tokens[0].delivered = true; }, "delivered");
    checkRejected([](ScriptSnapshot& s) { s.globals[0].ordinal = 2; }, "ordinal 2 out of range");
    checkRejected([](ScriptSnapshot& s) { s.globals.pop_back(); }, "globals");
    checkRejected([](ScriptSnapshot& s) { s.arrays[0].values[0].type = ScriptType::Float; }, "array 0");
    checkRejected([](ScriptSnapshot& s) { s.arrays[0].element = TypeRef(ScriptType::Array); }, "element");
    checkRejected([](ScriptSnapshot& s) { s.globals[1].reference = Reference::stale(Domain::Array, 0); }, "xs");
    checkRejected(
        [](ScriptSnapshot& s) {
            s.coroutines[0].registers[0].type = ScriptType::Coroutine;
            s.coroutines[0].registers[0].reference = Reference::stale(Domain::Coroutine, 4);
        },
        "registers[0]");
    checkRejected([](ScriptSnapshot& s) { s.images.push_back({3, 3, std::vector<std::uint8_t>(5)}); }, "image 0");
    checkRejected([](ScriptSnapshot& s) { s.coroutines[0].state = CoroutineState::Finished; }, "cannot be restored");
}

SCHUIMM_TEST(ScriptSnapshot_TokensAndValuesDoNotLeak)
{
    const std::int64_t tokens = CompletionToken::liveCount();
    const std::int64_t arrays = ArrayObject::liveCount();
    const std::int64_t images = ImageObject::liveCount();
    {
        std::unique_ptr<Session> after;
        auto [before, mapper] = fetchSession({}, after);
        after->tokens[0]->complete(Value::fromInt(1));
        after->run(2);
    }
    CHECK_EQ(CompletionToken::liveCount(), tokens);
    CHECK_EQ(ArrayObject::liveCount(), arrays);
    CHECK_EQ(ImageObject::liveCount(), images);
}
