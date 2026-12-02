// The interface lifecycle (Adventure.md, "Interface lifecycle"): persistent interfaces are
// created when the session starts, the others by load_interface(); unload_interface() and room
// transitions destroy them. A scene is created and initialised (init(), synchronously) at once;
// it is destroyed between script updates, after its exit() (synchronously too).

#include "Adventure/AdventureRuntime.h"
#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::adventure {

namespace {
constexpr const char* category = "Adventure";
}

Result<std::unique_ptr<InterfaceScene>> AdventureRuntime::createScene(const room::LoadedInterface& definition)
{
    // Each scene has an owner of its own: what its handlers start ends when it is destroyed.
    auto scene = InterfaceScene::create(definition, host_, host_.createOwner(), globals_, game_.pixelPerfect);
    if (!scene) return std::unexpected(scene.error());
    (*scene)->setTextMetrics(fonts_.get());
    return scene;
}

Status AdventureRuntime::initializeScene(InterfaceScene& scene)
{
    // Once: a persistent scene loaded by another one's init() at startup is initialised then,
    // and skipped when the startup order reaches it.
    if (scene.lifecycle() != InterfaceScene::Lifecycle::AwaitingInit) return {};
    const std::string id = scene.id();
    scene.setLifecycle(InterfaceScene::Lifecycle::Initializing);
    auto init = scene.invoke("init");
    if (!init) return makeError(init.error().code, concat("interface '", id, "': init(): ", init.error().message));
    if (init->handled && init->state != script::CoroutineState::Finished) {
        return makeError(ErrorCode::InvalidState,
                         concat("interface '", id, "': init() ",
                                init->error ? concat("failed: ", script::describe(*init->error)) : std::string("was cancelled")));
    }
    scene.setLifecycle(InterfaceScene::Lifecycle::Ready);
    return {};
}

Result<script::ObjectRef> AdventureRuntime::loadInterface(std::string_view id)
{
    if (failure_ || pendingFailure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    AdventureContext& context = natives_.context();
    if (InterfaceScene* loaded = context.findInterface(id)) {
        // load_interface() returns an initialised interface, or refuses.
        const bool unloading = std::ranges::any_of(pendingUnloads_, [&](const PendingUnload& p) { return p.scene == loaded->handle(); });
        switch (loaded->lifecycle()) {
        case InterfaceScene::Lifecycle::AwaitingInit:
            // A persistent interface whose init() has not run yet (startup order): now.
            if (auto initialized = initializeScene(*loaded); !initialized) {
                if (!pendingFailure_) pendingFailure_ = initialized.error().message;
                return std::unexpected(initialized.error());
            }
            return loaded->handle();
        case InterfaceScene::Lifecycle::Initializing:
            return makeError(ErrorCode::InvalidState,
                             concat("the interface '", id, "' cannot be loaded while its init() runs (a recursive load)"));
        case InterfaceScene::Lifecycle::Exiting:
            return makeError(ErrorCode::InvalidState, concat("the interface '", id, "' is being unloaded"));
        case InterfaceScene::Lifecycle::Ready: break;
        }
        if (unloading) return makeError(ErrorCode::InvalidState, concat("the interface '", id, "' is being unloaded"));
        return loaded->handle(); // Loaded: returned as it is, without a second init().
    }
    const auto definition = std::ranges::find_if(interfaceDefinitions_, [&](const room::LoadedInterface& d) { return d.resource->id == id; });
    if (definition == interfaceDefinitions_.end()) {
        return makeError(ErrorCode::NotFound, concat("unknown interface '", id, "' (declare it in the game's \"interfaces\")"));
    }
    if (destroyingTemporaryScenes_ && !definition->resource->persistent) {
        return makeError(ErrorCode::InvalidState,
                         concat("the interface '", id, "' cannot be loaded while a room transition destroys the temporary interfaces"));
    }
    auto scene = createScene(*definition);
    if (!scene) return std::unexpected(scene.error());
    InterfaceScene& created = **scene;
    interfaces_.push_back(std::move(*scene));
    context.setInterfaces(&interfaces_);
    context.refreshExternals();
    if (auto initialized = initializeScene(created); !initialized) {
        // A lifecycle failure: the session stops at the next safe point.
        if (!pendingFailure_) pendingFailure_ = initialized.error().message;
        return std::unexpected(initialized.error());
    }
    return created.handle();
}

Result<script::CompletionRef> AdventureRuntime::requestUnload(script::ObjectRef handle)
{
    if (failure_ || pendingFailure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    const InterfaceScene* scene = nullptr;
    for (const auto& loaded : interfaces_) {
        if (loaded->handle() == handle) scene = loaded.get();
    }
    if (scene == nullptr) return script::CompletionRef{}; // Not loaded (any more): nothing to do.
    if (scene->lifecycle() == InterfaceScene::Lifecycle::Initializing || scene->lifecycle() == InterfaceScene::Lifecycle::Exiting) {
        return makeError(ErrorCode::InvalidState, concat("the interface '", scene->id(), "' cannot be unloaded while its init() or exit() runs"));
    }
    for (const PendingUnload& pending : pendingUnloads_) {
        if (pending.scene == handle) return pending.done; // Already asked for: wait for the same.
    }
    auto done = script::CompletionToken::create();
    pendingUnloads_.push_back({handle, done});
    return done;
}

void AdventureRuntime::processUnloads()
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "interfaces are destroyed between script updates");
    while (!pendingUnloads_.empty()) {
        PendingUnload pending = std::move(pendingUnloads_.front());
        pendingUnloads_.erase(pendingUnloads_.begin());
        if (!destroyScene(pending.scene)) return; // A lifecycle failure stopped the session.
        if (pending.done->isPending()) {
            pending.done->recordCompleted();
            natives_.context().recorded_.push_back(std::move(pending.done)); // Delivered by this update's publish().
        }
    }
}

bool AdventureRuntime::destroyScene(script::ObjectRef handle)
{
    const auto found = std::ranges::find_if(interfaces_, [&](const auto& scene) { return scene->handle() == handle; });
    if (found == interfaces_.end()) return true;
    InterfaceScene& scene = **found;
    const std::string id = scene.id();
    // exit() first, while the scene is whole; then everything it owns ends.
    scene.setLifecycle(InterfaceScene::Lifecycle::Exiting);
    auto exit = scene.invoke("exit");
    if (!exit || (exit->handled && exit->state != script::CoroutineState::Finished)) {
        fail(concat("interface '", id, "': exit() ",
                    !exit ? exit.error().message
                          : (exit->error ? concat("failed: ", script::describe(*exit->error)) : std::string("was cancelled"))));
        return false;
    }
    AdventureContext& context = natives_.context();
    host_.cancelOwner(scene.owner());
    context.forgetScene(scene, "the interface was unloaded");
    // Its pending unload (if any) completes: callers of other owners go on.
    for (auto it = pendingUnloads_.begin(); it != pendingUnloads_.end();) {
        if (it->scene != handle) {
            ++it;
            continue;
        }
        it->done->recordCompleted();
        context.recorded_.push_back(std::move(it->done));
        it = pendingUnloads_.erase(it);
    }
    const auto again = std::ranges::find_if(interfaces_, [&](const auto& s) { return s->handle() == handle; });
    if (again != interfaces_.end()) {
        (*again)->setEventListener(nullptr);
        interfaces_.erase(again);
    }
    context.setInterfaces(&interfaces_);
    context.refreshExternals();
    host_.logger().debug(category, concat("Interface '", id, "' unloaded"));
    return true;
}

bool AdventureRuntime::destroyTemporaryScenes()
{
    destroyingTemporaryScenes_ = true;
    // Newest first; a scene's exit() may unload others, so look again each time.
    while (true) {
        const auto last = std::ranges::find_if(interfaces_.rbegin(), interfaces_.rend(), [](const auto& s) { return !s->persistent(); });
        if (last == interfaces_.rend()) break;
        if (!destroyScene((*last)->handle())) {
            destroyingTemporaryScenes_ = false;
            return false;
        }
    }
    destroyingTemporaryScenes_ = false;
    return true;
}

} // namespace schuimm::adventure
