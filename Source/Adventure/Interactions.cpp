#include "Adventure/AdventureContext.h"

#include "Core/Common/GeometryPredicates.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <utility>

namespace schuimm::adventure {

namespace {

constexpr std::string_view ineligibleTarget = "target is hidden or non-interactive";

void failInteraction(script::CompletionToken& completion, const Error& error)
{
    script::ScriptError scriptError;
    scriptError.kind = script::ScriptErrorKind::Native;
    scriptError.message = concat("interact(): ", error.message);
    completion.fail(std::move(scriptError));
}

} // namespace

bool AdventureContext::eligibleInteractionTarget(const Entity& target) noexcept
{
    if (target.actor != nullptr) return target.actor->visible() && target.actor->interactive();
    return target.object->visible() && target.object->interactive();
}

script::NativeResult AdventureContext::interact(script::NativeContext& context, const script::Value& character,
                                                const script::Value& target, std::string_view event)
{
    const auto actor = resolve(character);
    if (!actor) return script::NativeResult::error(actor.error().message);
    const auto entity = resolve(target);
    if (!entity) return script::NativeResult::error(entity.error().message);
    if (entity->actor == actor->actor) return script::NativeResult::error("an actor cannot approach itself");
    if (context.scheduler == nullptr) return script::NativeResult::error("starting an interaction requires a scheduler");

    auto completion = script::CompletionToken::create();
    if (!eligibleInteractionTarget(*entity)) {
        completion->cancel(std::string(ineligibleTarget));
        return script::NativeResult::await(std::move(completion), true);
    }
    const auto pose = approachTarget(*entity);
    auto approach = startApproach(*actor->actor, target, *entity, true);
    if (!approach) return script::NativeResult::error(approach.error().message);

    const auto actorHandle = actor->actor->handle();
    cancelInteractions(actorHandle, InteractionSelection::PendingForActor, "replaced");
    completion->setAbandonHandler([this, identity = completion.get()] { cancelInteraction(identity, "cancelled"); });

    interactions_.push_back({actorHandle, target, std::string(event), context.scheduler, completion,
                             std::move(*approach), pose, actor->actor->movement().request, actor->actor->position(), {}});
    auto& interaction = interactions_.back();
    if (!interaction.approach) queueInteractionDispatch(interaction);
    return script::NativeResult::await(std::move(completion), true);
}

bool AdventureContext::interactionActive(script::ObjectRef actor, bool executing) const noexcept
{
    return std::any_of(interactions_.begin(), interactions_.end(), [&](const Interaction& interaction) {
        if (interaction.actor != actor || !interaction.completion->isPending()) return false;
        if (executing) return interaction.handler.isValid();
        return !interaction.handler.isValid() &&
               (!interaction.approach || interaction.approach->isPending() ||
                interaction.approach->state() == script::CompletionToken::State::Completed);
    });
}

void AdventureContext::cancelInteractions(script::ObjectRef entity, InteractionSelection selection, std::string_view reason)
{
    std::vector<script::CompletionRef> selected;
    for (const Interaction& interaction : interactions_) {
        const auto handle = selection == InteractionSelection::PendingForTarget ? interaction.target.asReference()
                                                                                : interaction.actor;
        if (handle == entity && interaction.completion->isPending() &&
            (selection == InteractionSelection::AllForActor || !interaction.handler.isValid())) {
            selected.push_back(interaction.completion);
        }
    }
    for (const auto& completion : selected) cancelInteraction(completion.get(), reason);
}

void AdventureContext::cancelInteraction(const script::CompletionToken* identity, std::string_view reason)
{
    const auto found = std::find_if(interactions_.begin(), interactions_.end(), [identity](const Interaction& entry) {
        return entry.completion.get() == identity;
    });
    if (found == interactions_.end() || !found->completion->isPending()) return;
    if (found->handler.isValid()) {
        found->scheduler->cancel(found->handler);
    } else {
        auto interaction = std::move(*found);
        interactions_.erase(found);
        if (interaction.approach) abandonWalk(interaction.approach.get());
        interaction.completion->cancel(std::string(reason));
    }
}

void AdventureContext::interactionArrived(const script::CompletionToken* approach, const ApproachTarget& pose,
                                          const room::ActorInstance& actor)
{
    const auto found = std::find_if(interactions_.begin(), interactions_.end(), [approach](const Interaction& entry) {
        return entry.approach.get() == approach;
    });
    if (found == interactions_.end()) return;
    found->arrival = pose;
    found->arrivalRequest = actor.movement().request;
    found->arrivalActorPosition = actor.position();
}

void AdventureContext::queueInteractionDispatch(Interaction& interaction)
{
    if (interaction.dispatchQueued) return;
    interaction.dispatchQueued = true;
    interaction.scheduler->afterUpdate([this, completion = interaction.completion] {
        // Room teardown and caller cancellation both resolve this token before a queued callback
        // can reach the adventure context.
        if (completion->isPending()) dispatchInteraction(completion);
    });
}

void AdventureContext::dispatchInteraction(const script::CompletionRef& completion)
{
    const auto found = std::find_if(interactions_.begin(), interactions_.end(), [&](const Interaction& entry) {
        return entry.completion.get() == completion.get();
    });
    if (found == interactions_.end()) return;
    Interaction& interaction = *found;
    interaction.dispatchQueued = false;
    const auto actor = room_ != nullptr ? room_->actor(interaction.actor) : nullptr;
    const auto target = resolve(interaction.target);
    if (actor == nullptr || !target) {
        completion->cancel("destroyed");
        return;
    }
    if (!eligibleInteractionTarget(*target)) {
        completion->cancel(std::string(ineligibleTarget));
        return;
    }
    if (actor->movement().request != interaction.arrivalRequest ||
        (interaction.arrival.position && distance(actor->position(), interaction.arrivalActorPosition) > geometryTolerance)) {
        completion->cancel("replaced");
        return;
    }
    const auto pose = approachTarget(*target);
    const bool moved = pose.position.has_value() != interaction.arrival.position.has_value() ||
                       (pose.position && interaction.arrival.position &&
                        distance(*pose.position, *interaction.arrival.position) > geometryTolerance);
    if (moved || pose.direction != interaction.arrival.direction ||
        (pose.direction && actor->facing() != *pose.direction)) {
        auto approach = startApproach(*actor, interaction.target, *target, true);
        if (!approach) {
            failInteraction(*completion, approach.error());
            return;
        }
        interaction.approach = std::move(*approach);
        interaction.arrival = pose;
        interaction.arrivalRequest = actor->movement().request;
        interaction.arrivalActorPosition = actor->position();
        if (interaction.approach) return;
    }

    auto dispatched = dispatchEvent(*target, interaction.event, interaction.completion, interaction.scheduler);
    if (!dispatched) {
        failInteraction(*completion, dispatched.error());
    } else if (dispatched->handled) {
        interaction.handler = dispatched->handle;
        interaction.approach = {};
    } else {
        completion->complete(false);
    }
}

void AdventureContext::publishInteractions()
{
    std::erase_if(interactions_, [](const Interaction& interaction) { return !interaction.completion->isPending(); });
    for (Interaction& interaction : interactions_) {
        if (interaction.handler.isValid()) continue;
        if (interaction.approach) {
            if (interaction.approach->isPending()) continue;
            if (const auto* error = interaction.approach->failure()) {
                interaction.completion->recordFailed(*error);
                recorded_.push_back(interaction.completion);
                continue;
            }
            if (interaction.approach->state() == script::CompletionToken::State::Cancelled) {
                interaction.completion->recordCancelled(interaction.approach->cancelReason());
                recorded_.push_back(interaction.completion);
                continue;
            }
        }
        queueInteractionDispatch(interaction);
    }
}

} // namespace schuimm::adventure
