#include "sync/enemies/EnemyMirror.h"
#include "actor/ActorDeath.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorRegistry.h"
#include "actor/EnemyHUD.h"
#include "actor/EnemyRules.h"
#include "actor/HeldActors.h"
#include "actor/LocalPlacement.h"
#include "actor/RagdollTransfer.h"
#include "actor/SharedActorList.h"
#include "config/PluginConfig.h"
#include "forms/FormLookup.h"
#include "protocol/EnemyState.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/enemies/EnemyCopy.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace EnemyMirror
{
    namespace
    {
        using Multiplayer::EnemyID;

        constexpr float kHoldScanIntervalSeconds = 0.5F;
        constexpr float kSummaryIntervalSeconds = 5.0F;
        // A held copy follows its enemy in steps, so its quest markers point near the enemy and it
        // is released where the enemy was.
        constexpr float kFollowIntervalSeconds = 0.5F;
        constexpr float kFollowDistance = 256.0F;
        // A woken copy whose graph is still inactive this long dies anyway, or is frozen again in
        // its furniture.
        constexpr float kGraphWaitSeconds = 1.0F;
        // A hidden stand-in takes the place of the member's own copy that still shows by then, ready
        // or not.
        constexpr float kHandoffMaximumSeconds = 2.0F;
        // A listed copy the member's own rules hold shows, frozen, this long for its enemy's
        // stand-in, which the leader's scan and the spawn bring a fraction of a second later, before
        // it is hidden.
        constexpr float kOwnHoldShownSeconds = 1.0F;
        // Engine update passes, not time, that a woken copy lives where it was moved. A held
        // copy's graph does not drive its bone bodies, so they stay where it was last in play, and
        // a copy killed in the pass it moved started its ragdoll there. StopInteractingQuick queues
        // the rest of a furniture exit, which runs on the actor's next updates and puts its bodies
        // back on the biped layer; run after a death, it took the ragdoll off the dead layer, and
        // the corpse was thrown by character controllers. A copy frozen again before that would
        // keep the unfinished exit frozen.
        constexpr std::uint32_t kPlacementPasses = 2;

        // The member's own copy of a leader's enemy, which dies with it under [Gameplay] CountPartyKills.
        enum class LocalDeath : std::uint8_t
        {
            kWaiting,
            kKilled,
            // Without a copy that may die: none, already dead, or essential or protected.
            kKept
        };

        struct Enemy
        {
            Multiplayer::EnemyInfo info;
            EnemyCopy::State copy;
            LocalDeath localDeath{ LocalDeath::kWaiting };
            // The leader's enemy is dead and its copy was tried; hold scans retry a copy not loaded.
            bool deathSeen{ false };
            // The member's own reference of the enemy while the hold has it; set by hold scans.
            RE::ActorHandle heldCopy;
            // Its copy was woken to die, and the stand-in lives on until the copy takes its place.
            bool killWaiting{ false };
            // The member's own copy, still in play when the stand-in spawned, shows until the
            // hidden stand-in is ready to take its place.
            RE::ActorHandle shownCopy;
            float handoffElapsed{ 0.0F };
            // Its copy's furniture exit failed; the copy stays held in its furniture.
            bool furnitureExitFailed{ false };
        };

        std::uint64_t s_connectionGeneration = 0;
        Multiplayer::EnemyScope s_scope;
        std::unordered_map<EnemyID, Enemy> s_enemies;
        // Copies of enemies that died while their copy was not loaded and that left the roster; they
        // die once loaded, while the member still holds.
        std::vector<Multiplayer::FormReference> s_pendingKills;

        // A copy woken in the hold to die once its graph, inactive while frozen, takes events again,
        // so it can leave its furniture and play its death; shown once it is in the stand-in's place.
        struct KillWait
        {
            RE::ActorHandle copy;
            Multiplayer::FormReference reference;
            // 0 for a copy without an enemy in the roster.
            EnemyID enemy{ 0 };
            Multiplayer::EnemyEpoch epoch{ 0 };
            float elapsed{ 0.0F };
            // Out of any furniture and in the stand-in's place, alive until its graph has run there.
            bool placed{ false };
            std::uint32_t placedPasses{ 0 };
            // Of the stand-in's skeleton: stays hidden through its placement and death, and its
            // ragdoll takes the stand-in's bodies once simulated.
            bool takesRagdoll{ false };
            // Dead and hidden, waiting for its ragdoll to be simulated.
            bool killedHidden{ false };
            float ragdollWaitElapsed{ 0.0F };
        };
        std::vector<KillWait> s_killWaits;

        // A living held copy in furniture whose enemy is elsewhere, woken in the hold so its graph
        // takes the furniture exit, and frozen again once the exit has run.
        struct FurnitureExit
        {
            RE::ActorHandle copy;
            EnemyID enemy{ 0 };
            Multiplayer::EnemyEpoch epoch{ 0 };
            float elapsed{ 0.0F };
            // Out of its furniture and in the stand-in's place, alive until its graph has run there.
            bool placed{ false };
            std::uint32_t placedPasses{ 0 };
            // The exit was run a second time, on a copy whose furniture it set again.
            bool leftAgain{ false };
        };
        std::vector<FurnitureExit> s_furnitureExits;

        // Copies the member's own rules hold that still show, waiting for a stand-in.
        struct ShownHold
        {
            RE::ActorHandle copy;
            float elapsed{ 0.0F };
        };
        std::vector<ShownHold> s_shownHolds;

        float s_holdScanElapsed = kHoldScanIntervalSeconds;
        float s_followElapsed = 0.0F;
        std::atomic<bool> s_holdScanRequested{ false };
        bool s_excludedFromSaves = false;
        bool s_paused = false;
        // The sample time of the leader's newest EnemyStates batch, which the replay measures its
        // events' age by.
        std::optional<std::uint32_t> s_leaderTime;
        float s_summaryElapsed = 0.0F;
        std::uint32_t s_batches = 0;
        std::uint32_t s_states = 0;
        std::uint32_t s_unknownStates = 0;
        std::uint32_t s_events = 0;
        std::uint32_t s_added = 0;
        std::uint32_t s_removed = 0;
        std::uint32_t s_followed = 0;

        void ResetCounters()
        {
            s_summaryElapsed = 0.0F;
            s_batches = 0;
            s_states = 0;
            s_unknownStates = 0;
            s_events = 0;
            s_added = 0;
            s_removed = 0;
            s_followed = 0;
        }

        enum class CopyRemoval
        {
            kRemove,
            kForget,
        };

        void RemoveCopies(CopyRemoval a_removal = CopyRemoval::kRemove)
        {
            for (auto& [id, enemy] : s_enemies)
            {
                if (a_removal == CopyRemoval::kForget)
                {
                    EnemyCopy::Forget(enemy.copy);
                }
                else
                {
                    EnemyCopy::Remove(enemy.copy);
                }
                enemy.shownCopy = {};
            }
            EnemyHUD::SetFighting({});
        }

        bool IsInAttachedCell(const RE::Actor& a_actor)
        {
            const auto* cell = a_actor.GetParentCell();
            return cell && cell->IsAttached();
        }

        bool IsDeadForLeader(const EnemyCopy::State& a_copy)
        {
            return a_copy.sampleTime && (a_copy.to.flags & Multiplayer::EnemyFlags::kDead) != 0;
        }

        void KeepPendingKill(const Enemy& a_enemy)
        {
            if (a_enemy.deathSeen && a_enemy.localDeath == LocalDeath::kWaiting
                && !std::ranges::contains(s_pendingKills, a_enemy.info.reference))
            {
                s_pendingKills.push_back(a_enemy.info.reference);
            }
        }

        // Where the enemy shows: its ready stand-in, which a_standIn keeps alive while the place
        // names it, or else the leader's latest position.
        LocalPlacement::Place FindEnemyPlace(const EnemyCopy::State& a_copy, RE::NiPointer<RE::Actor>& a_standIn)
        {
            LocalPlacement::Place place;
            if (a_copy.actor && a_copy.actor->ready)
            {
                a_standIn = a_copy.actor->handle.get();
                place.placeOf = a_standIn.get();
            }
            // An enemy shared already dead, such as one killed at once, never had a stand-in: its
            // copy goes where the leader's game has the body, which the scope keeps in this space.
            if (!place.placeOf && a_copy.sampleTime)
            {
                place.position = a_copy.to.position;
                place.heading = a_copy.to.heading;
            }
            return place;
        }

        struct Placement
        {
            bool standIn{ false };
            bool inFurniture{ false };
            bool left{ false };
            bool moved{ false };
        };

        // A woken copy leaves any furniture and moves where its enemy shows, or else stays; one
        // still held stays hidden.
        Placement PlaceWokenCopy(RE::Actor& a_actor, const Enemy* a_enemy)
        {
            RE::NiPointer<RE::Actor> standIn;
            const auto place = a_enemy ? FindEnemyPlace(a_enemy->copy, standIn) : LocalPlacement::Place{};
            Placement result{ .standIn = standIn != nullptr,
                .inFurniture = ActorFurniture::OccupiesLocalFurniture(a_actor) };
            result.left = !result.inFurniture || ActorFurniture::LeaveLocalFurniture(a_actor);
            if (result.left)
            {
                result.moved = HeldActors::IsHeldHandle(a_actor.GetHandle()) ? HeldActors::Move(a_actor, place)
                                                                               : LocalPlacement::Move(a_actor, place);
            }
            return result;
        }

        enum class KillResult : std::uint8_t
        {
            kStarted,
            kKept,
            kNotLoaded
        };

        // The member's own reference of a leader's enemy that died is killed by the local player, so
        // its quests and locations count the kill; woken here, and shown and killed by FinishKills.
        KillResult StartLocalKill(
            const Multiplayer::FormReference& a_reference, EnemyID a_id, Multiplayer::EnemyEpoch a_epoch)
        {
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_reference);
            if (actor && (actor->IsDeleted() || ActorRegistry::IsRegistered(actor) || actor->IsDead()))
            {
                return KillResult::kKept;
            }
            if (!actor || actor->IsDisabled() || !actor->Is3DLoaded() || !IsInAttachedCell(*actor))
            {
                return KillResult::kNotLoaded;
            }
            // Its quests in the member's world may still need it.
            if (actor->IsEssential() || actor->IsProtected())
            {
                logs::debug(
                    "Kept essential local copy of a dead leader enemy: enemy={:08X} actor={:08X} "
                    "essential={} protected={}",
                    a_id, actor->GetFormID(), actor->IsEssential(), actor->IsProtected());
                return KillResult::kKept;
            }
            // A held copy stays hidden while its graph wakes, and the stand-in shows until the copy
            // is in its place; one in play, such as a copy whose enemy left the roster, stays so.
            HeldActors::Conceal(*actor, "leader enemy died");
            HeldActors::SetAwake(*actor, true, "leader enemy died");
            KillWait wait{ .copy = actor->GetHandle(), .reference = a_reference, .enemy = a_id, .epoch = a_epoch };
            // A copy in its furniture exit continues it and dies once the exit has run.
            const auto exit = std::ranges::find(s_furnitureExits, wait.copy, &FurnitureExit::copy);
            if (exit != s_furnitureExits.end())
            {
                wait.elapsed = exit->elapsed;
                wait.placed = exit->placed;
                wait.placedPasses = exit->placedPasses;
                s_furnitureExits.erase(exit);
            }
            s_killWaits.push_back(wait);
            return KillResult::kStarted;
        }

        // A shown, living stand-in other than a wisp, whose bodies a copy's ragdoll may take.
        RE::NiPointer<RE::Actor> GetRagdollSource(const EnemyCopy::State& a_copy)
        {
            if (!a_copy.actor || !a_copy.actor->ready || a_copy.hidden || a_copy.wisp)
            {
                return nullptr;
            }
            auto standIn = a_copy.actor->handle.get();
            return standIn && !standIn->IsDead() && standIn->Is3DLoaded() ? standIn : nullptr;
        }

        void ShowCopy(RE::Actor& a_actor)
        {
            if (auto* root = a_actor.Get3D())
            {
                root->SetAppCulled(false);
            }
        }

        void EndKillWait(std::unordered_map<EnemyID, Enemy>::iterator a_enemy)
        {
            if (a_enemy != s_enemies.end())
            {
                EnemyCopy::Remove(a_enemy->second.copy);
                a_enemy->second.killWaiting = false;
            }
        }

        // Dead and hidden, the copy shows once its ragdoll is simulated, which the death action
        // starts on a later graph update; before then its graph keyframes the bodies to its own
        // pose and would overwrite them. Its bodies then take the stand-in's, which is removed in
        // that pass, so the corpse continues from where and how the stand-in's body was.
        bool FinishRagdollTransfer(KillWait& a_wait, std::unordered_map<EnemyID, Enemy>::iterator a_enemy,
            RE::Actor* a_actor, float a_delta)
        {
            a_wait.ragdollWaitElapsed += FrameTime::Clamp(a_delta);
            const auto standIn = a_enemy != s_enemies.end() ? GetRagdollSource(a_enemy->second.copy) : nullptr;
            if (!a_actor || !a_actor->Is3DLoaded())
            {
                // Without the corpse to show, the stand-in dies in its place.
                if (a_enemy != s_enemies.end())
                {
                    EnemyCopy::SetPassable(a_enemy->second.copy, false);
                    a_enemy->second.killWaiting = false;
                }
                logs::debug("Local corpse of a leader enemy unloaded before its ragdoll: enemy={:08X} actor={:08X}",
                    a_wait.enemy, a_wait.copy.native_handle());
                return true;
            }
            const bool simulated = RagdollTransfer::IsSimulated(*a_actor);
            if (standIn && !simulated && a_wait.ragdollWaitElapsed < kGraphWaitSeconds)
            {
                return false;
            }
            const auto match = standIn && simulated ? RagdollTransfer::Transfer(*standIn, *a_actor)
                                                    : RagdollTransfer::Match{};
            ShowCopy(*a_actor);
            EndKillWait(a_enemy);
            logs::debug(
                "Local corpse of a leader enemy took its stand-in's ragdoll: enemy={:08X} actor={:08X} standIn={} "
                "simulated={} waited={:.2f} bodies={}/{} matched={} written={}",
                a_wait.enemy, a_actor->GetFormID(), standIn != nullptr, simulated, a_wait.ragdollWaitElapsed,
                match.sourceBodies, match.targetBodies, match.matched, match.Complete());
            return true;
        }

        // The copy dies hidden behind its stand-in, which can no longer push its ragdoll; false
        // leaves the copy alive for a shown kill.
        bool StartHiddenKill(KillWait& a_wait, std::unordered_map<EnemyID, Enemy>::iterator a_enemy, RE::Actor& a_actor,
            RE::PlayerCharacter& a_player)
        {
            if (a_enemy == s_enemies.end() || !GetRagdollSource(a_enemy->second.copy))
            {
                logs::debug("Local copy of a dead leader enemy lost its ragdoll source: enemy={:08X} actor={:08X}",
                    a_wait.enemy, a_actor.GetFormID());
                return false;
            }
            HeldActors::Release(a_actor, "leader enemy died");
            // Released before it dies, so the corpse has its activation and collision back; culled
            // again in the same pass.
            if (auto* root = a_actor.Get3D())
            {
                root->SetAppCulled(true);
            }
            EnemyCopy::SetPassable(a_enemy->second.copy, true);
            const bool killed = ActorDeath::KillLocal(a_actor, &a_player, true);
            logs::debug("Killed local copy of a leader enemy hidden: enemy={:08X} actor={:08X} waited={:.2f} killed={}",
                a_wait.enemy, a_actor.GetFormID(), a_wait.elapsed, killed);
            if (!killed)
            {
                ShowCopy(a_actor);
                EndKillWait(a_enemy);
                return true;
            }
            a_wait.killedHidden = true;
            return true;
        }

        // A copy moves alive onto the enemy's stand-in, or else to the enemy's latest position, and
        // dies there, so the member's corpse with its own inventory lies where the enemy fell. One
        // of the stand-in's skeleton stays hidden and takes the stand-in's ragdoll; any other shows
        // in the stand-in's place, which is removed, before it dies.
        bool FinishKill(KillWait& a_wait, RE::PlayerCharacter& a_player, float a_delta)
        {
            a_wait.elapsed += FrameTime::Clamp(a_delta);
            const auto enemy = a_wait.enemy != 0 && a_wait.epoch == s_scope.epoch ? s_enemies.find(a_wait.enemy)
                                                                                     : s_enemies.end();
            const auto actor = a_wait.copy.get();
            if (a_wait.killedHidden)
            {
                return FinishRagdollTransfer(a_wait, enemy, actor.get(), a_delta);
            }
            if (!actor || actor->IsDead() || !actor->Is3DLoaded())
            {
                logs::debug("Local copy of a dead leader enemy left before its kill: enemy={:08X} actor={:08X}",
                    a_wait.enemy, a_wait.copy.native_handle());
                if (actor)
                {
                    HeldActors::SetAwake(*actor, false, "kill dropped");
                }
                if (enemy != s_enemies.end())
                {
                    enemy->second.killWaiting = false;
                }
                return true;
            }
            if (!a_wait.placed)
            {
                const bool active = ActorDeath::IsGraphActive(*actor);
                if (!active && a_wait.elapsed < kGraphWaitSeconds)
                {
                    return false;
                }
                const auto placement =
                    PlaceWokenCopy(*actor, enemy != s_enemies.end() ? &enemy->second : nullptr);
                const auto source = enemy != s_enemies.end() && placement.moved
                    ? GetRagdollSource(enemy->second.copy)
                    : nullptr;
                const auto match = source ? RagdollTransfer::MatchBodies(*source, *actor) : RagdollTransfer::Match{};
                a_wait.takesRagdoll = match.Complete() && HeldActors::IsHeldHandle(actor->GetHandle());
                // The living copy takes the stand-in's place until its graph has run there: shown in
                // the pass the stand-in goes, unless it stays hidden to take the stand-in's ragdoll.
                if (!a_wait.takesRagdoll)
                {
                    HeldActors::Release(*actor, "leader enemy died");
                    if (enemy != s_enemies.end())
                    {
                        EnemyCopy::Remove(enemy->second.copy);
                    }
                }
                a_wait.placed = true;
                logs::debug(
                    "Local copy of a dead leader enemy took its place: enemy={:08X} actor={:08X} standIn={} "
                    "graphActive={} waited={:.2f} furniture={} left={} moved={} takesRagdoll={} bodies={}/{} "
                    "matched={} scaleMatches={}",
                    a_wait.enemy, actor->GetFormID(), placement.standIn, active, a_wait.elapsed,
                    placement.inFurniture, placement.left, placement.moved, a_wait.takesRagdoll, match.sourceBodies,
                    match.targetBodies, match.matched, match.scaleMatches);
                return false;
            }
            if (++a_wait.placedPasses < kPlacementPasses)
            {
                return false;
            }
            if (a_wait.takesRagdoll && StartHiddenKill(a_wait, enemy, *actor, a_player))
            {
                return !a_wait.killedHidden;
            }
            // Dies where it was moved, shown.
            HeldActors::Release(*actor, "leader enemy died");
            const bool killed = ActorDeath::KillLocal(*actor, &a_player);
            EndKillWait(enemy);
            logs::debug("Killed local copy of a leader enemy: enemy={:08X} actor={:08X} waited={:.2f} killed={}",
                a_wait.enemy, actor->GetFormID(), a_wait.elapsed, killed);
            return true;
        }

        void FinishKills(RE::PlayerCharacter& a_player, float a_delta)
        {
            std::erase_if(s_killWaits,
                [&a_player, a_delta](KillWait& a_wait) { return FinishKill(a_wait, a_player, a_delta); });
        }

        // Before a load or when the member stops holding, which releases the held copies: the living
        // copies stay alive, and one still in the roster or pending is tried again later; one already
        // dead and hidden for its ragdoll shows as it lies.
        void DropKillWaits()
        {
            for (const auto& wait : s_killWaits)
            {
                const auto enemy = wait.enemy != 0 && wait.epoch == s_scope.epoch ? s_enemies.find(wait.enemy)
                                                                                   : s_enemies.end();
                if (enemy != s_enemies.end())
                {
                    EnemyCopy::SetPassable(enemy->second.copy, false);
                    enemy->second.killWaiting = false;
                }
                if (wait.killedHidden)
                {
                    if (const auto actor = wait.copy.get())
                    {
                        ShowCopy(*actor);
                    }
                    continue;
                }
                if (enemy != s_enemies.end())
                {
                    enemy->second.localDeath = LocalDeath::kWaiting;
                }
                else if (!std::ranges::contains(s_pendingKills, wait.reference))
                {
                    s_pendingKills.push_back(wait.reference);
                }
            }
            s_killWaits.clear();
        }

        // Woken in the hold, or shown, for a kill or a furniture exit.
        bool IsWokenCopy(RE::ActorHandle a_handle)
        {
            return std::ranges::contains(s_killWaits, a_handle, &KillWait::copy)
                || std::ranges::contains(s_furnitureExits, a_handle, &FurnitureExit::copy);
        }

        // For the furniture exit logs: what the copy occupies and the package that may take it back.
        struct FurnitureTrace
        {
            RE::FormID furniture{ 0 };
            std::uint32_t sitSleepState{ 0 };
            RE::FormID package{ 0 };
        };

        FurnitureTrace TraceFurniture(RE::Actor& a_actor)
        {
            const auto furniture = a_actor.GetOccupiedFurniture().get();
            const auto* actorState = a_actor.AsActorState();
            const auto* package = a_actor.GetCurrentPackage();
            return { .furniture = furniture ? furniture->GetFormID() : 0,
                .sitSleepState = actorState ? static_cast<std::uint32_t>(actorState->GetSitSleepState()) : 0,
                .package = package ? package->GetFormID() : 0 };
        }

        void StartFurnitureExit(EnemyID a_id, Enemy& a_enemy, RE::Actor& a_actor, float a_distance)
        {
            const auto trace = TraceFurniture(a_actor);
            HeldActors::SetAwake(a_actor, true, "furniture exit");
            s_furnitureExits.push_back(
                FurnitureExit{ .copy = a_actor.GetHandle(), .enemy = a_id, .epoch = s_scope.epoch });
            a_enemy.heldCopy = {};
            logs::debug("Local copy of a leader enemy leaves its furniture to follow: enemy={:08X} actor={:08X} "
                        "distance={:.0f} furniture={:08X} sitSleepState={} package={:08X}",
                a_id, a_actor.GetFormID(), a_distance, trace.furniture, trace.sitSleepState, trace.package);
        }

        // The hidden copy leaves its furniture once its graph is active, moves where its enemy shows,
        // and is frozen again after the exit has run; one whose exit fails is frozen in its furniture.
        bool FinishFurnitureExit(FurnitureExit& a_exit, float a_delta)
        {
            a_exit.elapsed += FrameTime::Clamp(a_delta);
            const auto enemy = a_exit.epoch == s_scope.epoch ? s_enemies.find(a_exit.enemy) : s_enemies.end();
            const auto actor = a_exit.copy.get();
            if (!actor || actor->IsDead() || !actor->Is3DLoaded())
            {
                logs::debug("Local copy of a leader enemy left before its furniture exit: enemy={:08X} actor={:08X}",
                    a_exit.enemy, a_exit.copy.native_handle());
                return true;
            }
            // A copy whose cell detached was released meanwhile.
            const auto hold = [&](const char* a_reason) {
                if (!HeldActors::SetAwake(*actor, false, a_reason))
                {
                    HeldActors::Hold(*actor, a_reason);
                }
                if (enemy != s_enemies.end() && HeldActors::IsHeldHandle(a_exit.copy))
                {
                    enemy->second.heldCopy = a_exit.copy;
                }
            };
            if (enemy == s_enemies.end())
            {
                hold("furniture exit dropped");
                return true;
            }
            if (a_exit.placed)
            {
                if (++a_exit.placedPasses < kPlacementPasses)
                {
                    return false;
                }
                const auto trace = TraceFurniture(*actor);
                logs::debug("Local copy of a leader enemy ran its furniture exit: enemy={:08X} actor={:08X} "
                            "furniture={:08X} sitSleepState={} package={:08X}",
                    a_exit.enemy, actor->GetFormID(), trace.furniture, trace.sitSleepState, trace.package);
                // The exit's queued work set a frostbite spider's furniture again with its sit state
                // normal, and the follow then took it out a second time.
                if (!a_exit.leftAgain && ActorFurniture::OccupiesLocalFurniture(*actor))
                {
                    a_exit.leftAgain = true;
                    a_exit.placedPasses = 0;
                    ActorFurniture::LeaveLocalFurniture(*actor);
                    return false;
                }
                hold("furniture exit done");
                return true;
            }
            const bool active = ActorDeath::IsGraphActive(*actor);
            if (!active && a_exit.elapsed < kGraphWaitSeconds)
            {
                return false;
            }
            // Without an active graph the copy would keep its seated pose.
            const auto placement =
                active ? PlaceWokenCopy(*actor, &enemy->second) : Placement{ .inFurniture = true };
            logs::debug(
                "Local copy of a leader enemy left its furniture: enemy={:08X} actor={:08X} standIn={} "
                "graphActive={} waited={:.2f} left={} moved={}",
                a_exit.enemy, actor->GetFormID(), placement.standIn, active, a_exit.elapsed, placement.left,
                placement.moved);
            if (!placement.left)
            {
                enemy->second.furnitureExitFailed = true;
                hold("furniture exit failed");
                return true;
            }
            a_exit.placed = true;
            return false;
        }

        void FinishFurnitureExits(float a_delta)
        {
            std::erase_if(
                s_furnitureExits, [a_delta](FurnitureExit& a_exit) { return FinishFurnitureExit(a_exit, a_delta); });
        }

        // Before a load or when the member stops holding, which releases the held copies: the copies
        // stay where the exit left them, and a later hold scan holds them again.
        void DropFurnitureExits()
        {
            s_furnitureExits.clear();
            s_shownHolds.clear();
        }

        // A copy that a stand-in's handoff waits for ages only once that handoff ends. One in its
        // furniture does not age: the leader shares a listed actor only once out of furniture, which
        // can be seconds after the member's own copy turned hostile there.
        void ConcealShownHolds(float a_delta)
        {
            std::erase_if(s_shownHolds, [a_delta](ShownHold& a_hold) {
                const auto actor = a_hold.copy.get();
                if (!actor || !HeldActors::IsShownHandle(a_hold.copy))
                {
                    return true;
                }
                const auto waitedFor = std::ranges::any_of(
                    s_enemies, [&a_hold](const auto& a_entry) { return a_entry.second.shownCopy == a_hold.copy; });
                if (waitedFor || ActorFurniture::OccupiesLocalFurniture(*actor))
                {
                    return false;
                }
                a_hold.elapsed += FrameTime::Clamp(a_delta);
                if (a_hold.elapsed < kOwnHoldShownSeconds)
                {
                    return false;
                }
                HeldActors::Conceal(*actor, "no stand-in came");
                return true;
            });
        }

        // At the first pass that finds the leader's enemy dead, and again on each hold scan while its
        // copy is not loaded.
        void TakeDeath(EnemyID a_id, Enemy& a_enemy, bool a_counts, bool a_retry)
        {
            if (!IsDeadForLeader(a_enemy.copy))
            {
                a_enemy.deathSeen = false;
                return;
            }
            const bool first = !a_enemy.deathSeen;
            if (!first && !a_retry)
            {
                return;
            }
            a_enemy.deathSeen = true;
            if (a_enemy.localDeath != LocalDeath::kWaiting)
            {
                return;
            }
            if (a_enemy.info.reference.IsEmpty())
            {
                a_enemy.localDeath = LocalDeath::kKept;
                return;
            }
            if (!a_counts)
            {
                return;
            }
            switch (StartLocalKill(a_enemy.info.reference, a_id, s_scope.epoch))
            {
                case KillResult::kStarted:
                    a_enemy.localDeath = LocalDeath::kKilled;
                    a_enemy.killWaiting = true;
                    // Still held while it wakes, but no longer the hold's to follow.
                    a_enemy.heldCopy = {};
                    break;
                case KillResult::kKept:
                    a_enemy.localDeath = LocalDeath::kKept;
                    break;
                case KillResult::kNotLoaded:
                    if (first)
                    {
                        logs::debug("Local copy of a dead leader enemy is not loaded: enemy={:08X} reference={}|{:06X}",
                            a_id, a_enemy.info.reference.plugin, a_enemy.info.reference.localFormID);
                    }
                    break;
            }
        }

        // A stand-in spawned while the member's own copy still shows, in play or just held by the
        // member's own rules, stays hidden until it can take the copy's place, so neither a gap nor
        // both show.
        void StartHandoff(EnemyID a_id, Enemy& a_enemy)
        {
            if (a_enemy.info.reference.IsEmpty() || a_enemy.localDeath == LocalDeath::kKilled
                || IsDeadForLeader(a_enemy.copy))
            {
                return;
            }
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_enemy.info.reference);
            if (!actor || actor->IsDisabled() || actor->IsDeleted() || ActorRegistry::IsRegistered(actor)
                || !actor->Is3DLoaded() || !IsInAttachedCell(*actor))
            {
                return;
            }
            const auto handle = actor->GetHandle();
            if ((HeldActors::IsHeldHandle(handle) && !HeldActors::IsShownHandle(handle)) || IsWokenCopy(handle))
            {
                return;
            }
            a_enemy.shownCopy = handle;
            a_enemy.handoffElapsed = 0.0F;
            EnemyCopy::SetHidden(a_enemy.copy, true);
            logs::debug("Enemy stand-in waits hidden for its copy's place: enemy={:08X} actor={:08X}", a_id,
                actor->GetFormID());
        }

        // The copy is held and the stand-in shown in the same pass.
        void CompleteHandoff(EnemyID a_id, Enemy& a_enemy, const char* a_reason)
        {
            const auto handle = std::exchange(a_enemy.shownCopy, {});
            const auto actor = handle.get();
            if (actor && !IsWokenCopy(handle))
            {
                HeldActors::Hold(*actor, "leader roster");
                HeldActors::Conceal(*actor, "stand-in shown");
                if (HeldActors::IsHeldHandle(handle))
                {
                    a_enemy.heldCopy = handle;
                }
            }
            EnemyCopy::SetHidden(a_enemy.copy, false);
            logs::debug("Enemy stand-in took its copy's place: enemy={:08X} actor={:08X} waited={:.2f} reason={}",
                a_id, actor ? actor->GetFormID() : 0, a_enemy.handoffElapsed, a_reason);
        }

        // After the stand-in's sync this pass.
        void AdvanceHandoff(EnemyID a_id, Enemy& a_enemy, float a_delta)
        {
            if (!a_enemy.copy.actor)
            {
                // A stand-in lost before it showed: the copy stays in play until a hold scan or the
                // next stand-in takes it.
                a_enemy.shownCopy = {};
                EnemyCopy::SetHidden(a_enemy.copy, false);
                return;
            }
            a_enemy.handoffElapsed += FrameTime::Clamp(a_delta);
            if (EnemyCopy::IsReadyToShow(a_enemy.copy))
            {
                CompleteHandoff(a_id, a_enemy, "ready");
            }
            else if (a_enemy.handoffElapsed >= kHandoffMaximumSeconds)
            {
                CompleteHandoff(a_id, a_enemy, "timeout");
            }
        }

        bool CountsPartyKills()
        {
            return Config::Get()->gameplay.countPartyKills;
        }

        // The leader's world decides who fights: a stand-in counts as fighting the local player
        // while its enemy is in combat there, with the leader or any member.
        void PublishFighting()
        {
            static std::vector<RE::ActorHandle> fighting;
            fighting.clear();
            for (const auto& [id, enemy] : s_enemies)
            {
                const auto& actor = enemy.copy.actor;
                const auto flags = enemy.copy.to.flags;
                if (actor && actor->ready && !actor->dead && !enemy.copy.hidden
                    && (flags & Multiplayer::EnemyFlags::kInCombat) != 0
                    && (flags & Multiplayer::EnemyFlags::kDead) == 0)
                {
                    fighting.push_back(actor->handle);
                }
            }
            EnemyHUD::SetFighting(fighting);
        }

        void SetScope(const Multiplayer::EnemyScope& a_scope, const char* a_reason)
        {
            if (a_scope.leader == s_scope.leader && a_scope.epoch == s_scope.epoch)
            {
                return;
            }
            logs::debug("Enemy scope: leader={} epoch={} previousEpoch={} roster={} reason={}", a_scope.leader,
                a_scope.epoch, s_scope.epoch, s_enemies.size(), a_reason);
            RemoveCopies();
            for (const auto& [id, enemy] : s_enemies)
            {
                KeepPendingKill(enemy);
            }
            s_enemies.clear();
            s_scope = a_scope;
            s_paused = false;
            s_leaderTime.reset();
            ResetCounters();
        }

        void Accept(Multiplayer::EnemyInfo&& a_info)
        {
            const auto [entry, added] = s_enemies.try_emplace(a_info.id);
            auto& enemy = entry->second;
            const auto& equipment = a_info.equipment;
            if (added)
            {
                ++s_added;
                logs::debug(
                    "Leader enemy received: enemy={:08X} reference={}|{:06X} base={}|{:06X} race={}|{:06X} "
                    "female={} level={} scale={:.2f} armor={} right={}|{:06X} left={}|{:06X}",
                    a_info.id, a_info.reference.plugin, a_info.reference.localFormID, a_info.base.plugin,
                    a_info.base.localFormID, a_info.race.plugin, a_info.race.localFormID, a_info.female, a_info.level,
                    a_info.scale, equipment.armor.size(), equipment.rightHand ? equipment.rightHand->form.plugin : "",
                    equipment.rightHand ? equipment.rightHand->form.localFormID : 0,
                    equipment.leftHand ? equipment.leftHand->form.plugin : "",
                    equipment.leftHand ? equipment.leftHand->form.localFormID : 0);
            }
            else
            {
                logs::debug("Leader enemy info changed: enemy={:08X} equipmentRevision={} effects={}", a_info.id,
                    equipment.revision, a_info.effects.size());
            }
            enemy.info = std::move(a_info);
            EnemyCopy::AcceptInfo(enemy.copy, enemy.info);
        }

        void Accept(Multiplayer::EnemyRemove&& a_remove)
        {
            const auto enemy = s_enemies.find(a_remove.id);
            if (enemy == s_enemies.end())
            {
                return;
            }
            EnemyCopy::Remove(enemy->second.copy);
            KeepPendingKill(enemy->second);
            s_enemies.erase(enemy);
            ++s_removed;
            logs::debug("Leader enemy removed: enemy={:08X}", a_remove.id);
        }

        void Accept(Multiplayer::EnemyStates&& a_states)
        {
            ++s_batches;
            s_leaderTime = a_states.sampleTime;
            if (a_states.paused != s_paused)
            {
                logs::debug("Leader enemies paused: paused={} epoch={}", a_states.paused, s_scope.epoch);
                s_paused = a_states.paused;
            }
            for (const auto& state : a_states.enemies)
            {
                const auto enemy = s_enemies.find(state.id);
                if (enemy == s_enemies.end())
                {
                    ++s_unknownStates;
                    continue;
                }
                ++s_states;
                EnemyCopy::AcceptState(enemy->second.copy, state, a_states.sampleTime);
            }
        }

        void Accept(Multiplayer::EnemyActions&& a_actions)
        {
            // The server relays a batch's actions after its states, which the stand-ins have taken,
            // so the newest batch's time is the events'.
            for (auto& graphEvents : a_actions.enemies)
            {
                s_events += static_cast<std::uint32_t>(graphEvents.events.size());
                const auto enemy = s_enemies.find(graphEvents.id);
                if (enemy != s_enemies.end() && !s_paused && s_leaderTime)
                {
                    EnemyCopy::AcceptEvents(enemy->second.copy, std::move(graphEvents.events), *s_leaderTime);
                }
            }
        }

        void Accept(Multiplayer::EnemyEvent&& a_event)
        {
            std::visit(
                [](auto&& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Multiplayer::EnemyScope>)
                    {
                        SetScope(a_value, "server");
                    }
                    else if constexpr (!std::is_same_v<T, Multiplayer::EnemyAudience>)
                    {
                        if (s_scope.epoch != 0 && a_value.epoch == s_scope.epoch)
                        {
                            Accept(std::move(a_value));
                        }
                    }
                },
                std::move(a_event));
        }

        // The held actors' frozen AI is part of what Skyrim keeps for a cell it unloads, so they
        // are released before a loading screen and held again after it.
        void ReleaseForLoad(std::string_view a_reason, CopyRemoval a_removal)
        {
            DropKillWaits();
            DropFurnitureExits();
            HeldActors::ReleaseAll(a_reason);
            RemoveCopies(a_removal);
            s_holdScanElapsed = kHoldScanIntervalSeconds;
        }

        class MenuEventSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            static MenuEventSink* GetSingleton()
            {
                static MenuEventSink singleton;
                return std::addressof(singleton);
            }

            // Off the main-loop thread, SyncPaused releases them on the next paused pass.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (a_event && a_event->opening
                    && std::string_view{ a_event->menuName.c_str() } == RE::LoadingMenu::MENU_NAME
                    && GameThread::IsAuthoritative())
                {
                    ReleaseForLoad("loading screen", CopyRemoval::kRemove);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        class CombatEventSink final : public RE::BSTEventSink<RE::TESCombatEvent>
        {
        public:
            static CombatEventSink* GetSingleton()
            {
                static CombatEventSink singleton;
                return std::addressof(singleton);
            }

            // May fire off the main-loop thread: only requests the next pass's scan.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>*) override
            {
                if (a_event && a_event->newState.get() == RE::ACTOR_COMBAT_STATE::kCombat && a_event->targetActor
                    && a_event->targetActor->IsPlayerRef())
                {
                    s_holdScanRequested.store(true, std::memory_order_relaxed);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        // A member, not the leader, of a party that shares enemies: the leader's own enemies are the
        // shared ones.
        bool IsHoldingMember()
        {
            const auto& party = PartySync::GetParty();
            return party.id != 0 && party.sharedEnemies && party.leader != ChatRoster::GetLocalSession();
        }

        // a_shown: a listed actor, which shows frozen while its stand-in comes.
        bool ShouldHold(RE::Actor& a_actor, RE::PlayerCharacter& a_player, const char*& a_reason, bool& a_shown)
        {
            a_shown = false;
            if (a_actor.IsDisabled() || a_actor.IsDeleted() || a_actor.IsDead()
                || ActorRegistry::IsRegistered(&a_actor)
                || IsWokenCopy(a_actor.GetHandle()))
            {
                return false;
            }
            // The member's own summons stay: they are not followers.
            if (a_actor.IsPlayerTeammate() && !a_actor.IsCommandedActor())
            {
                a_reason = "follower";
                return true;
            }
            if (EnemyRules::IsEnemy(a_actor, a_player))
            {
                a_reason = "hostile";
            }
            else if (EnemyRules::IsDormantEnemy(a_actor, a_player))
            {
                a_reason = "dormant";
            }
            else if (EnemyRules::IsListedEnemy(a_actor, a_player))
            {
                a_reason = "listed";
            }
            else
            {
                return false;
            }
            a_shown = SharedActorList::Contains(a_actor);
            return true;
        }

        // The member's own hostile, dormant, and listed enemies and followers wherever it is, and the
        // references the leader's roster names, alive or dead.
        void HoldLocalActors(RE::PlayerCharacter& a_player)
        {
            PROFILE_FUNCTION();
            const auto before = HeldActors::Count();
            HeldActors::Refresh();
            if (CountsPartyKills())
            {
                std::erase_if(s_pendingKills, [](const Multiplayer::FormReference& a_reference) {
                    return StartLocalKill(a_reference, 0, 0) != KillResult::kNotLoaded;
                });
                for (auto& [id, enemy] : s_enemies)
                {
                    TakeDeath(id, enemy, true, true);
                }
            }
            if (auto* lists = RE::ProcessLists::GetSingleton())
            {
                for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles })
                {
                    for (const auto& handle : *handles)
                    {
                        const auto actor = handle.get();
                        const char* reason = nullptr;
                        bool shown = false;
                        if (actor && !HeldActors::IsHeldHandle(handle) && ShouldHold(*actor, a_player, reason, shown))
                        {
                            HeldActors::Hold(*actor, reason, shown);
                            if (HeldActors::IsShownHandle(handle))
                            {
                                s_shownHolds.push_back({ .copy = handle });
                            }
                        }
                    }
                }
            }
            for (auto& [id, enemy] : s_enemies)
            {
                enemy.heldCopy = {};
                if (enemy.info.reference.IsEmpty() || enemy.localDeath == LocalDeath::kKilled)
                {
                    continue;
                }
                auto* actor = FormLookup::ResolveForm<RE::Actor>(enemy.info.reference);
                if (!actor || ActorRegistry::IsRegistered(actor))
                {
                    continue;
                }
                const auto handle = actor->GetHandle();
                if (IsWokenCopy(handle))
                {
                    continue;
                }
                if (!HeldActors::IsHeldHandle(handle) && actor->Is3DLoaded() && handle != enemy.shownCopy)
                {
                    HeldActors::Hold(*actor, "leader roster");
                }
                // A copy held showing waits only for a stand-in still to come.
                if (HeldActors::IsShownHandle(handle) && handle != enemy.shownCopy
                    && (enemy.copy.actor || IsDeadForLeader(enemy.copy)))
                {
                    HeldActors::Conceal(*actor, "leader roster");
                }
                if (HeldActors::IsHeldHandle(handle) && !HeldActors::IsShownHandle(handle))
                {
                    enemy.heldCopy = handle;
                }
            }
            if (HeldActors::Count() != before)
            {
                logs::debug("Held local actors changed: held={} previous={}", HeldActors::Count(), before);
            }
        }

        // Living held copies, a step behind their enemies; a dead one keeps where it died.
        void FollowEnemies()
        {
            PROFILE_FUNCTION();
            for (auto& [id, enemy] : s_enemies)
            {
                if (!enemy.heldCopy)
                {
                    continue;
                }
                const auto actor = enemy.heldCopy.get();
                if (!actor || !HeldActors::IsHeld(actor.get()) || actor->IsDead())
                {
                    continue;
                }
                RE::NiPointer<RE::Actor> standIn;
                const auto place = FindEnemyPlace(enemy.copy, standIn);
                const auto target = place.placeOf ? std::optional{ place.placeOf->GetPosition() } : place.position;
                const auto distanceSquared = target ? actor->GetPosition().GetSquaredDistance(*target) : 0.0F;
                if (!target || distanceSquared < kFollowDistance * kFollowDistance)
                {
                    continue;
                }
                // A seated or lying actor's graph holds that state, which only an exit with the
                // graph active leaves, and a held actor's graph is inactive.
                if (ActorFurniture::OccupiesLocalFurniture(*actor))
                {
                    if (!enemy.furnitureExitFailed)
                    {
                        StartFurnitureExit(id, enemy, *actor, std::sqrt(distanceSquared));
                    }
                    continue;
                }
                if (HeldActors::Move(*actor, place))
                {
                    ++s_followed;
                }
            }
        }

        void LogSummary(float a_delta)
        {
            s_summaryElapsed += FrameTime::Clamp(a_delta);
            if (s_summaryElapsed < kSummaryIntervalSeconds)
            {
                return;
            }
            if (s_batches != 0 || s_added != 0 || s_removed != 0)
            {
                std::size_t standIns = 0;
                std::size_t dead = 0;
                for (const auto& [id, enemy] : s_enemies)
                {
                    standIns += enemy.copy.actor ? 1 : 0;
                    dead += (enemy.copy.to.flags & Multiplayer::EnemyFlags::kDead) != 0 ? 1 : 0;
                }
                const auto replay = EnemyCopy::ConsumeReplayCounts();
                logs::debug(
                    "Leader enemies: epoch={} roster={} standIns={} dead={} held={} followed={} added={} removed={} "
                    "batches={} states={} unknownStates={} events={} replayed={} skipped={} dropped={} stale={} "
                    "seconds={:.1f} paused={}",
                    s_scope.epoch, s_enemies.size(), standIns, dead, HeldActors::Count(), s_followed, s_added,
                    s_removed, s_batches, s_states, s_unknownStates, s_events, replay.replayed, replay.skipped,
                    replay.dropped, replay.stale, s_summaryElapsed, s_paused);
            }
            else
            {
                (void)EnemyCopy::ConsumeReplayCounts();
            }
            ResetCounters();
        }
    }

    void RegisterEventSinks()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }
        auto* ui = RE::UI::GetSingleton();
        if (!ui)
        {
            logs::critical("Unable to register the shared enemy menu event sink");
            return;
        }
        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Unable to register the shared enemy combat event sink");
            return;
        }
        ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuEventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESCombatEvent>(CombatEventSink::GetSingleton());
        registered = true;
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        PROFILE_FUNCTION();
        if (!a_changes.connected || a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            SetScope({}, "connection");
        }
        if (a_changes.enemyEventsLost && s_scope.epoch != 0)
        {
            logs::warn("Leader enemy messages were lost; the roster is incomplete: epoch={} roster={}", s_scope.epoch,
                s_enemies.size());
        }
        for (auto& event : a_changes.enemyEvents)
        {
            Accept(std::move(event));
        }
        a_changes.enemyEvents.clear();
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Enemies");
        if (!GameThread::Require("EnemyMirror::Sync"))
        {
            return;
        }
        const bool member = IsHoldingMember();
        if (!member)
        {
            DropKillWaits();
            DropFurnitureExits();
            HeldActors::ReleaseAll("not sharing a party's enemies");
            SetScope({}, "not sharing a party's enemies");
            s_pendingKills.clear();
            return;
        }
        if (!a_player || !a_inWorld)
        {
            ReleaseForLoad("out of the world", CopyRemoval::kRemove);
            return;
        }

        s_holdScanElapsed += FrameTime::Clamp(a_delta);
        if (s_holdScanElapsed >= kHoldScanIntervalSeconds || s_holdScanRequested.exchange(false))
        {
            s_holdScanElapsed = 0.0F;
            HoldLocalActors(*a_player);
        }
        // Also once the scope ended, for copies whose enemies it removed.
        FinishKills(*a_player, a_delta);
        FinishFurnitureExits(a_delta);
        if (s_scope.epoch == 0)
        {
            ConcealShownHolds(a_delta);
            return;
        }
        // Read only when an enemy dies or revives.
        std::optional<bool> counts;
        for (auto& [id, enemy] : s_enemies)
        {
            // Before the stand-in's own sync, which would kill the stand-in this pass.
            if (enemy.deathSeen != IsDeadForLeader(enemy.copy))
            {
                // The copy dies from the hold, so a stand-in still hidden shows until it takes over.
                if (enemy.shownCopy)
                {
                    CompleteHandoff(id, enemy, "enemy died");
                }
                if (!counts)
                {
                    counts = CountsPartyKills();
                }
                TakeDeath(id, enemy, *counts, false);
            }
            const bool hadStandIn = enemy.copy.actor.has_value();
            enemy.copy.deathDeferred = enemy.killWaiting;
            EnemyCopy::Sync(enemy.copy, enemy.info, s_leaderTime, a_delta);
            if (!hadStandIn && enemy.copy.actor)
            {
                StartHandoff(id, enemy);
            }
            if (enemy.shownCopy)
            {
                AdvanceHandoff(id, enemy, a_delta);
            }
        }
        // After this pass's handoffs took the copies their new stand-ins wait for.
        ConcealShownHolds(a_delta);
        // After the stand-ins moved this pass.
        s_followElapsed += FrameTime::Clamp(a_delta);
        if (s_followElapsed >= kFollowIntervalSeconds)
        {
            s_followElapsed = 0.0F;
            FollowEnemies();
        }
        PublishFighting();
        LogSummary(a_delta);
    }

    void SyncPaused()
    {
        auto* ui = RE::UI::GetSingleton();
        if (ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) && GameThread::Require("EnemyMirror::SyncPaused"))
        {
            ReleaseForLoad("loading screen", CopyRemoval::kRemove);
        }
    }

    void OnGameLoadStarted()
    {
        // The load destroys the stand-ins. Disabling one here queues a task that the load runs after
        // releasing the stand-in's form ID: the disable rebuilds its movement controller from form
        // ID 0, which resolves no actor, and the game crashes (41702 from 19801 via task 0x50).
        if (GameThread::IsAuthoritative())
        {
            ReleaseForLoad("save load", CopyRemoval::kForget);
        }
    }

    void OnGameSave()
    {
        if (!GameThread::Require("EnemyMirror::OnGameSave"))
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            EnemyCopy::SetExcludedFromSaves(enemy.copy, true);
        }
        s_excludedFromSaves = true;
        HeldActors::PrepareForSave();
    }

    void RestoreAfterSave()
    {
        HeldActors::RestoreAfterSave();
        if (!s_excludedFromSaves)
        {
            return;
        }
        auto* saveLoadGame = RE::BGSSaveLoadGame::GetSingleton();
        if (saveLoadGame && saveLoadGame->GetSaveGameSaving())
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            EnemyCopy::SetExcludedFromSaves(enemy.copy, false);
        }
        s_excludedFromSaves = false;
    }

    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles)
    {
        if (s_scope.epoch == 0)
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            const auto& actor = enemy.copy.actor;
            if (!actor || !actor->ready || actor->dead || enemy.copy.hidden || enemy.copy.maximumHealth <= 0.0F)
            {
                continue;
            }
            a_handles.push_back(actor->handle);
            a_targets.push_back(HitCapture::Target{ .actorHandle = actor->handle.native_handle(),
                .level = enemy.info.level,
                .damage = true,
                .enemy = id,
                .maximumHealth = enemy.copy.maximumHealth });
        }
    }

    bool IsPaused()
    {
        return s_paused;
    }

    void OnHitSent(Multiplayer::EnemyID a_id)
    {
        if (const auto enemy = s_enemies.find(a_id); enemy != s_enemies.end())
        {
            EnemyCopy::AcceptSentHit(enemy->second.copy);
        }
    }

    std::optional<Attacker> FindAttacker(Multiplayer::EnemyID a_id)
    {
        const auto enemy = s_enemies.find(a_id);
        if (enemy == s_enemies.end() || !enemy->second.copy.actor || !enemy->second.copy.actor->ready)
        {
            return std::nullopt;
        }
        auto standIn = enemy->second.copy.actor->handle.get();
        if (!standIn)
        {
            return std::nullopt;
        }
        return Attacker{ .standIn = std::move(standIn), .level = enemy->second.info.level };
    }
}
