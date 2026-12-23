#include "actor/RemoteCollision.h"
#include "actor/ActorRegistry.h"
#include "actor/HeldActors.h"
#include "actor/RemoteActor.h"
#include "runtime/FrameTime.h"
#include "runtime/Profiling.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace RemoteCollision
{
    namespace
    {
        class PassThrough
        {
        public:
            PassThrough() = default;
            PassThrough(const PassThrough&) = delete;
            PassThrough& operator=(const PassThrough&) = delete;

            ~PassThrough()
            {
                for (std::size_t index = 0; index < _count; ++index)
                {
                    _filters[index]->SetNoCollision(false);
                }
            }

            void Add(RE::CFilter& a_filter)
            {
                if (a_filter.QNoCollision() || _count == _filters.size())
                {
                    return;
                }
                a_filter.SetNoCollision(true);
                _filters[_count++] = std::addressof(a_filter);
            }

        private:
            std::array<RE::CFilter*, 64> _filters{};
            std::size_t _count{ 0 };
        };

        bool IsCharacterLayer(RE::COL_LAYER a_layer)
        {
            return a_layer == RE::COL_LAYER::kCharController || a_layer == RE::COL_LAYER::kBiped
                || a_layer == RE::COL_LAYER::kBipedNoCC;
        }

        // Skyrim's movement update (ID 37356) moves an actor by its animation's
        // root motion through its character controller, which pushes out of and
        // pushes local bodies, and then feeds the achieved motion back into the
        // graph. For a network-placed actor all of that fights the network
        // transform, so it is skipped. Otherwise the character body a moving
        // controller bumped into ignores collision for that update when either
        // character is a passable remote actor.
        //
        // The player's proxy controller also collides with remote skeleton
        // bodies, such as a seated rider's legs at its mount's flanks. Its
        // phantom's overlap list holds every body its movement can touch, so the
        // remote skeleton bodies in it, and the character bodies of the remote actors
        // passable for the player, ignore collision for the player's update, and keep it for
        // everything else.
        //
        // The movement job (ID 41306) queues every actor of the high process list and
        // neither it nor the update checks kProcessMe, so an actor with its AI disabled is
        // still integrated with gravity. A held actor's body has no collision to stand on
        // and fell out of the world, and the post-simulation callback took the actor along.
        PROFILE_HOOK_COUNTER(s_updateMovementProfile, "movement isolation");

        struct UpdateMovementHook
        {
            static void AddBumpedCharacter(RE::Actor* a_mover, PassThrough& a_passThrough)
            {
                auto* controller = a_mover ? a_mover->GetCharController() : nullptr;
                auto* bumped = controller ? controller->bumpedCharCollisionObject.get() : nullptr;
                if (!bumped)
                {
                    return;
                }
                if (ActorRegistry::IsPassable(a_mover))
                {
                    a_passThrough.Add(bumped->collidable.broadPhaseHandle.collisionFilterInfo);
                    return;
                }
                auto* bumpedRef = RE::TESHavokUtilities::FindCollidableRef(bumped->collidable);
                const auto* bumpedActor = bumpedRef ? bumpedRef->As<RE::Actor>() : nullptr;
                if (a_mover->IsPlayerRef() ? ActorRegistry::IsPassableForPlayer(bumpedActor)
                                           : ActorRegistry::IsPassable(bumpedActor))
                {
                    a_passThrough.Add(bumped->collidable.broadPhaseHandle.collisionFilterInfo);
                }
            }

            static void AddRemoteBody(RE::hkpCollidable* a_collidable, PassThrough& a_passThrough)
            {
                if (!a_collidable)
                {
                    return;
                }
                auto& filter = a_collidable->broadPhaseHandle.collisionFilterInfo;
                const auto layer = filter.GetCollisionLayer();
                if (filter.QNoCollision() || !IsCharacterLayer(layer))
                {
                    return;
                }
                auto* ref = RE::TESHavokUtilities::FindCollidableRef(*a_collidable);
                auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
                if (layer == RE::COL_LAYER::kCharController ? ActorRegistry::IsPassableForPlayer(actor)
                                                            : ActorRegistry::IsRegistered(actor))
                {
                    a_passThrough.Add(filter);
                }
            }

            static void AddOverlappingRemoteBodies(RE::Actor& a_player, PassThrough& a_passThrough)
            {
                auto* controller = skyrim_cast<RE::bhkCharProxyController*>(a_player.GetCharController());
                auto* proxy = controller ? controller->GetCharacterProxy() : nullptr;
                auto* phantom = proxy ? proxy->shapePhantom : nullptr;
                if (!phantom)
                {
                    return;
                }
                switch (phantom->GetType())
                {
                    case RE::hkpPhantomType::kSimpleShape:
                        for (auto* collidable : static_cast<RE::hkpSimpleShapePhantom*>(phantom)->collisionDetails)
                        {
                            AddRemoteBody(collidable, a_passThrough);
                        }
                        break;
                    case RE::hkpPhantomType::kCachingShape:
                        for (auto& detail : static_cast<RE::hkpCachingShapePhantom*>(phantom)->collisionDetails)
                        {
                            AddRemoteBody(detail.collidable, a_passThrough);
                        }
                        break;
                    default:
                    {
                        static std::atomic_flag s_reported;
                        if (!s_reported.test_and_set())
                        {
                            logs::warn(
                                "Local player phantom has an unsupported type {}; remote skeletons may "
                                "body-block the player",
                                std::to_underlying(phantom->GetType()));
                        }
                        return;
                    }
                }
            }

            static void Thunk(RE::Actor* a_actor, float a_delta)
            {
                bool keepsPlace = false;
                {
                    PROFILE_HOOK(s_updateMovementProfile);
                    keepsPlace = ActorRegistry::IsNetworkPlaced(a_actor) || HeldActors::IsFrozen(a_actor);
                }
                if (keepsPlace)
                {
                    return;
                }

                PassThrough passThrough;
                {
                    PROFILE_HOOK_RESUME(s_updateMovementProfile);
                    AddBumpedCharacter(a_actor, passThrough);
                    if (a_actor && a_actor->IsPlayerRef())
                    {
                        AddOverlappingRemoteBodies(*a_actor, passThrough);
                    }
                }
                _original(a_actor, a_delta);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        void SetNetworkPlaced(RemoteActor& a_remote, bool a_networkPlaced, std::string_view a_owner)
        {
            if (a_remote.collision.networkPlaced == a_networkPlaced)
            {
                return;
            }
            a_remote.collision.networkPlaced = a_networkPlaced;
            ActorRegistry::SetNetworkPlaced(a_remote, a_networkPlaced);
            logs::debug("Remote actor placement owner changed: actor={:08X} owner={} engineMovement={}",
                a_remote.handle.native_handle(), a_owner, !a_networkPlaced);
        }

        // Skyrim gives every actor but the player a rigid-body controller (ID
        // 37171), whose character body is also its world collision: a body the
        // physics step simulates, which collides with and pushes local bodies and
        // triggers. It needs its collision only while Skyrim moves the actor, or while
        // the remote actor is solid.
        enum class BodyCollision
        {
            kIsolated,
            kSolid,
            kRestored,
        };

        std::string_view GetName(BodyCollision a_collision)
        {
            switch (a_collision)
            {
            case BodyCollision::kIsolated:
                return "disabled";
            case BodyCollision::kSolid:
                return "solid";
            case BodyCollision::kRestored:
            default:
                return "restored";
            }
        }

        void SetCharacterBodyCollision(RE::Actor& a_actor, BodyCollision a_collision, std::string_view a_owner)
        {
            auto* controller = a_actor.GetCharController();
            auto* body = controller ? controller->GetRigidBody() : nullptr;
            auto* filter = body ? std::addressof(body->collidable.broadPhaseHandle.collisionFilterInfo) : nullptr;
            const bool isolated = a_collision == BodyCollision::kIsolated;
            if (filter && filter->QNoCollision() != isolated)
            {
                filter->SetNoCollision(isolated);
                logs::debug("Remote actor character body collision {}: actor={:08X} owner={} controller={}",
                    GetName(a_collision), a_actor.GetHandle().native_handle(), a_owner,
                    skyrim_cast<RE::bhkCharProxyController*>(controller) ? "proxy" : "rigidBody");
            }
        }

        constexpr float kSkeletonRecheckSeconds = 0.5F;

        // A live skeleton's bone and weapon bodies, and a dead one's ragdoll.
        bool IsSkeletonLayer(RE::COL_LAYER a_layer)
        {
            return a_layer == RE::COL_LAYER::kBiped || a_layer == RE::COL_LAYER::kBipedNoCC
                || a_layer == RE::COL_LAYER::kDeadBip;
        }

        std::uint32_t SetSkeletonIsolated(RE::Actor& a_actor, bool a_isolated)
        {
            auto* root = a_actor.Get3D(false);
            if (!root)
            {
                return 0;
            }
            std::uint32_t changed = 0;
            RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_object) {
                auto* body = a_object->body.get();
                auto* worldObject = body ? static_cast<RE::hkpWorldObject*>(body->referencedObject.get()) : nullptr;
                if (!worldObject)
                {
                    return RE::BSVisit::BSVisitControl::kContinue;
                }
                auto& filter = worldObject->collidable.broadPhaseHandle.collisionFilterInfo;
                if (IsSkeletonLayer(filter.GetCollisionLayer()) && filter.QNoCollision() != a_isolated)
                {
                    filter.SetNoCollision(a_isolated);
                    ++changed;
                }
                return RE::BSVisit::BSVisitControl::kContinue;
            });
            return changed;
        }

        // Havok checks the filter of a body pair only as their bounds start to overlap, so a bare
        // write keeps a contact but brings none back. A copy's furniture exit (ID 39912) queues the
        // character body's filter as it was, the hold's bit included, through this task (ID 36928),
        // which also has Havok check every pair again (ID 37006): the body lost its contact with the
        // ground, and the actor sank into it once released. The queue keeps its order, so this write
        // runs after an exit's still in it.
        void QueueFilterUpdate(const RE::hkpRigidBody& a_body)
        {
            auto* queue = RE::TaskQueueInterface::GetSingleton();
            // Skyrim keeps a Havok body's own object as its user data.
            auto* object = reinterpret_cast<RE::bhkWorldObject*>(a_body.userData);
            if (!queue || !object)
            {
                return;
            }
            using QueueSetFilter = void(RE::TaskQueueInterface*, RE::bhkWorldObject*, std::uint32_t);
            static REL::Relocation<QueueSetFilter> queueSetFilter{ RELOCATION_ID(35953, 36928) };
            queueSetFilter(queue, object, a_body.collidable.broadPhaseHandle.collisionFilterInfo.filter);
        }

        // Every physics step, the rigid-body controller's post-simulation callback
        // (ID 79185) sends its body's position, with the body's rotation applied
        // to its center offset, to the actor's move-finish sink, which places the
        // actor there, unless kNoSim is set. Only the skipped update keeps that
        // body upright and on the actor, so a tumbling body would carry the actor
        // around a circle. Skyrim's own uses of kNoSim restore it afterwards.
        void SetBodyPlacesActor(RE::Actor& a_actor, bool a_placesActor)
        {
            auto* controller = a_actor.GetCharController();
            if (!controller || controller->flags.none(RE::CHARACTER_FLAGS::kNoSim) == a_placesActor)
            {
                return;
            }
            controller->flags.set(!a_placesActor, RE::CHARACTER_FLAGS::kNoSim);
            logs::debug("Remote actor character body {} the actor: actor={:08X}",
                a_placesActor ? "places" : "no longer places", a_actor.GetHandle().native_handle());
        }

        // Havok's setLinearVelocity (0xB99710 on 1.7.104), which the controller's
        // SetLinearVelocityImpl (0x109B1C0) calls, stores the character body's acceleration as the
        // velocity change over the controller's stepInfo.deltaTime, which only the skipped update
        // writes. Left at 0 it made the acceleration infinite, and with it the inverse-mass factor
        // Havok gives the character in a contact with a dynamic body (0x10E0580); nearby awake
        // bodies then kept drifting. A paused pass keeps the last step time.
        void KeepStepTime(RE::Actor& a_actor, float a_deltaTime)
        {
            const auto delta = FrameTime::Clamp(a_deltaTime);
            auto* controller = a_actor.GetCharController();
            if (!controller || delta <= 0.0F)
            {
                return;
            }
            controller->stepInfo.deltaTime = delta;
            controller->stepInfo.invDeltaTime = 1.0F / delta;
        }

        // Only the skipped update's controller integration measures support.
        // Skyrim ends swimming in the actor update (ID 37348) once the actor is
        // submerged below 70% of its height and its controller is supported; the
        // unsupported path waits for an in-air state that integration never applies.
        void ReportSupport(RE::Actor& a_actor, const RemoteActor& a_remote)
        {
            auto* controller = a_actor.GetCharController();
            if (!controller)
            {
                return;
            }
            const bool supported = !a_remote.movement.sourceSwimming;
            if (controller->flags.all(RE::CHARACTER_FLAGS::kSupport) == supported)
            {
                return;
            }
            controller->flags.set(supported, RE::CHARACTER_FLAGS::kSupport);
            const auto* actorState = a_actor.AsActorState();
            logs::debug("Remote actor controller support changed: actor={:08X} supported={} swimming={}",
                a_remote.handle.native_handle(), supported, actorState && actorState->IsSwimming());
        }
    }

    // Skyrim gives every actor but the player a rigid-body controller (ID 37171), whose character
    // body is also its world collision: a body the physics step simulates, which collides with and
    // pushes local bodies and triggers. A living actor's keyframed bone bodies are what ray picks
    // and projectiles find. The collision filter (ID 78553 on 1.7.104), used for body pairs and ray
    // casts alike, skips a body with the no-collision bit for every ray layer but 44. A dead actor's
    // ragdoll is simulated and would fall through the world without collision.
    void SetHeldBodiesIsolated(RE::Actor& a_actor, bool a_isolated, std::string_view a_owner)
    {
        auto* controller = a_actor.GetCharController();
        auto* body = controller ? controller->GetRigidBody() : nullptr;
        if (body)
        {
            auto& filter = body->collidable.broadPhaseHandle.collisionFilterInfo;
            if (filter.QNoCollision() != a_isolated)
            {
                filter.SetNoCollision(a_isolated);
                logs::debug("Character body collision {}: actor={:08X} owner={}", a_isolated ? "disabled" : "restored",
                    a_actor.GetHandle().native_handle(), a_owner);
            }
            if (!a_isolated && !a_actor.IsDead())
            {
                QueueFilterUpdate(*body);
            }
        }
        const bool skeletonIsolated = a_isolated && !a_actor.IsDead();
        if (const auto changed = SetSkeletonIsolated(a_actor, skeletonIsolated); changed > 0)
        {
            logs::debug("Skeleton collision {}: actor={:08X} owner={} bodies={}",
                skeletonIsolated ? "disabled" : "restored", a_actor.GetHandle().native_handle(), a_owner, changed);
        }
    }

    void InstallHooks()
    {
        // Actor movement update call (ID 37350 + 0xFB on 1.7.104, ID 36359 + 0xF0 on
        // SE), its only caller, as patched by powerofthree's Tweaks. write_call chains
        // onto another plugin's detour.
        const REL::RelocationID callerID{ 36359, 37350 };
        const auto callOffset = REL::Relocate(0xF0, 0xFB);
        const auto site = REL::Relocation<std::uintptr_t>{ callerID }.address() + callOffset;
        if (*reinterpret_cast<const std::uint8_t*>(site) != 0xE8)
        {
            logs::error("Did not install remote actor movement isolation hook: no call at ID {} + {:#x}", callerID.id(),
                callOffset);
            return;
        }
        UpdateMovementHook::_original
            = SKSE::GetTrampoline().write_call<5>(site, reinterpret_cast<std::uintptr_t>(&UpdateMovementHook::Thunk));
        logs::debug("Installed remote actor movement isolation hook");
    }

    void SetSolid(RemoteActor& a_remote, bool a_solid)
    {
        if (a_remote.collision.solid == a_solid)
        {
            return;
        }
        a_remote.collision.solid = a_solid;
        ActorRegistry::SetSolid(a_remote, a_solid);
        logs::debug("Remote actor collision changed: actor={:08X} solid={}", a_remote.handle.native_handle(), a_solid);
    }

    void PlaceByNetwork(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime)
    {
        PROFILE_FUNCTION();
        SetNetworkPlaced(a_remote, true, "network");
        SetBodyPlacesActor(a_actor, false);
        SetCharacterBodyCollision(
            a_actor, a_remote.collision.solid ? BodyCollision::kSolid : BodyCollision::kIsolated, "network");
        KeepStepTime(a_actor, a_deltaTime);
        ReportSupport(a_actor, a_remote);
    }

    void ReleaseToEngine(RE::Actor& a_actor, RemoteActor& a_remote, std::string_view a_owner, bool a_carried)
    {
        // Only on the change: Skyrim may set kNoSim itself while it owns the actor.
        if (a_remote.collision.networkPlaced)
        {
            SetBodyPlacesActor(a_actor, true);
        }
        SetNetworkPlaced(a_remote, false, a_owner);
        SetCharacterBodyCollision(a_actor, a_carried ? BodyCollision::kIsolated : BodyCollision::kRestored, a_owner);
        if (!a_carried && a_remote.collision.skeletonIsolated)
        {
            a_remote.collision.skeletonIsolated = false;
            const auto changed = SetSkeletonIsolated(a_actor, false);
            logs::debug("Remote actor skeleton collision restored: actor={:08X} owner={} bodies={}",
                a_remote.handle.native_handle(), a_owner, changed);
        }
    }

    void SetSkeletonIsolated(RE::Actor& a_actor, RemoteActor& a_remote, bool a_isolated, std::string_view a_owner)
    {
        auto& collision = a_remote.collision;
        if (collision.skeletonIsolated == a_isolated)
        {
            return;
        }
        collision.skeletonIsolated = a_isolated;
        collision.skeletonRecheckElapsed = 0.0F;
        const auto changed = SetSkeletonIsolated(a_actor, a_isolated);
        logs::debug("Remote actor skeleton collision {}: actor={:08X} owner={} bodies={}",
            a_isolated ? "disabled" : "restored", a_remote.handle.native_handle(), a_owner, changed);
    }

    void IsolateCarriedSkeleton(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime)
    {
        auto& collision = a_remote.collision;
        if (collision.skeletonIsolated)
        {
            collision.skeletonRecheckElapsed += FrameTime::Clamp(a_deltaTime);
            if (collision.skeletonRecheckElapsed < kSkeletonRecheckSeconds)
            {
                return;
            }
        }
        collision.skeletonRecheckElapsed = 0.0F;

        PROFILE_FUNCTION();
        const auto changed = SetSkeletonIsolated(a_actor, true);
        if (!collision.skeletonIsolated || changed > 0)
        {
            logs::debug("Remote actor skeleton collision {}: actor={:08X} bodies={}",
                collision.skeletonIsolated ? "reasserted" : "disabled", a_remote.handle.native_handle(), changed);
        }
        collision.skeletonIsolated = true;
    }
}
