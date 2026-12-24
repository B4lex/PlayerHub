#include "sync/enemies/EnemyMirror.h"
#include "actor/ActorDeath.h"
#include "actor/ActorFlight.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorRegistry.h"
#include "actor/DragonCorpse.h"
#include "actor/EnemyHUD.h"
#include "actor/EnemyRules.h"
#include "actor/GameplayPolicy.h"
#include "actor/HeldActors.h"
#include "actor/LocalPlacement.h"
#include "actor/RagdollTransfer.h"
#include "actor/SharedActorList.h"
#include "forms/FormLookup.h"
#include "protocol/SharedActorState.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/party/PartySync.h"
#include "sync/sharedactors/SharedActorCopy.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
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
        using Multiplayer::SharedActorID;

        constexpr float kHoldScanIntervalSeconds = 0.5F;
        constexpr float kSummaryIntervalSeconds = 5.0F;
        // A woken copy whose graph is still inactive this long dies anyway.
        constexpr float kGraphWaitSeconds = 1.0F;
        // A hidden stand-in takes the place of the member's own copy that still shows by then, ready
        // or not.
        constexpr float kHandoffMaximumSeconds = 2.0F;
        // The member's companions fight an enemy this long after the member's side last hit it, though
        // it is in no combat, such as one that flees.
        constexpr float kHitEngagedSeconds = 10.0F;
        // Engine update passes, not time, that a woken copy lives where it was moved. A held
        // copy's graph does not drive its bone bodies, so they stay where it was last in play, and
        // a copy killed in the pass it moved started its ragdoll there. StopInteractingQuick queues
        // the rest of a furniture exit, which runs on the actor's next updates and puts its bodies
        // back on the biped layer; run after a death, it took the ragdoll off the dead layer, and
        // the corpse was thrown by character controllers.
        constexpr std::uint32_t kPlacementPasses = 2;

        // The member's own copy of a leader's enemy, which dies with it under [Gameplay] QuestingMode.
        enum class LocalDeath : std::uint8_t
        {
            kWaiting,
            kKilled,
            // Without a copy that may die: none, already dead, or essential or protected.
            kKept
        };

        struct Enemy
        {
            Multiplayer::SharedActorInfo info;
            SharedActorCopy::State copy;
            LocalDeath localDeath{ LocalDeath::kWaiting };
            // The leader's enemy is dead and its copy was tried; hold scans retry a copy not loaded.
            bool deathSeen{ false };
            // Its copy was woken to die, and the stand-in lives on until the copy takes its place.
            bool killWaiting{ false };
            // The member's own copy, still in play when the stand-in spawned, shows until the
            // hidden stand-in is ready to take its place.
            RE::ActorHandle shownCopy;
            float handoffElapsed{ 0.0F };
            // The member's own living copy as of the last hold scan that found it held, and the enemy's
            // health it was last given; none since it was held.
            RE::ActorHandle heldCopy;
            std::optional<std::uint16_t> copyHealth;
            // Left of kHitEngagedSeconds.
            float hitSeconds{ 0.0F };
        };

        std::uint64_t s_connectionGeneration = 0;
        Multiplayer::SharedActorScope s_scope;
        std::unordered_map<SharedActorID, Enemy> s_enemies;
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
            SharedActorID enemy{ 0 };
            Multiplayer::RosterEpoch epoch{ 0 };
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

        // A held copy woken to leave its furniture for the place of its stand-in, which has left the
        // roster and shows until the copy is there.
        struct Takeover
        {
            RE::ActorHandle copy;
            std::unordered_map<SharedActorID, Enemy>::node_type enemy;
            float elapsed{ 0.0F };
            bool placed{ false };
            std::uint32_t placedPasses{ 0 };
        };
        std::vector<Takeover> s_takeovers;

        // The wait's enemy in the current roster, or the end.
        std::unordered_map<SharedActorID, Enemy>::iterator FindEnemy(const KillWait& a_wait)
        {
            return a_wait.enemy != 0 && a_wait.epoch == s_scope.epoch ? s_enemies.find(a_wait.enemy) : s_enemies.end();
        }

        float s_holdScanElapsed = kHoldScanIntervalSeconds;
        std::atomic<bool> s_holdScanRequested{ false };
        bool s_excludedFromSaves = false;
        bool s_paused = false;
        // The sample time of the leader's newest SharedActorStates or SharedActorActions, which the replay
        // measures its events' age by.
        std::optional<std::uint32_t> s_leaderTime;
        float s_summaryElapsed = 0.0F;
        std::uint32_t s_batches = 0;
        std::uint32_t s_states = 0;
        std::uint32_t s_unknownStates = 0;
        std::uint32_t s_events = 0;
        std::uint32_t s_added = 0;
        std::uint32_t s_removed = 0;

        void ResetCounters()
        {
            s_summaryElapsed = 0.0F;
            s_batches = 0;
            s_states = 0;
            s_unknownStates = 0;
            s_events = 0;
            s_added = 0;
            s_removed = 0;
        }

        // A copy in play heals and gets up by itself, so one held again takes its enemy's health anew.
        void SetHeldCopy(Enemy& a_enemy, RE::ActorHandle a_handle)
        {
            if (a_enemy.heldCopy != a_handle)
            {
                a_enemy.heldCopy = a_handle;
                a_enemy.copyHealth.reset();
            }
        }

        enum class CopyRemoval
        {
            kRemove,
            kForget,
        };

        void RemoveStandIn(SharedActorCopy::State& a_copy, CopyRemoval a_removal)
        {
            if (a_removal == CopyRemoval::kForget)
            {
                SharedActorCopy::Forget(a_copy);
            }
            else
            {
                SharedActorCopy::Remove(a_copy);
            }
        }

        void RemoveCopies(CopyRemoval a_removal)
        {
            for (auto& [id, enemy] : s_enemies)
            {
                RemoveStandIn(enemy.copy, a_removal);
                enemy.shownCopy = {};
                SetHeldCopy(enemy, {});
            }
            EnemyHUD::SetFighting({});
        }

        bool IsDeadForLeader(const SharedActorCopy::State& a_copy)
        {
            return a_copy.sampleTime && (a_copy.to.flags & Multiplayer::SharedActorFlags::kDead) != 0;
        }

        // A living, shown stand-in that takes hits.
        bool IsInPlay(const Enemy& a_enemy)
        {
            const auto& actor = a_enemy.copy.actor;
            return actor && actor->ready && !actor->dead && !SharedActorCopy::IsConcealed(a_enemy.copy);
        }

        // It is in combat in the leader's world, with the leader or any member.
        bool IsInFight(const Enemy& a_enemy)
        {
            const auto flags = a_enemy.copy.to.flags;
            return IsInPlay(a_enemy) && (flags & Multiplayer::SharedActorFlags::kInCombat) != 0
                && (flags & Multiplayer::SharedActorFlags::kDead) == 0;
        }

        // The local player's companions fight it. In the leader's paused game it is frozen.
        bool IsEngaged(const Enemy& a_enemy)
        {
            const auto flags = a_enemy.copy.to.flags;
            return !s_paused && IsInPlay(a_enemy) && (flags & Multiplayer::SharedActorFlags::kDead) == 0
                && ((flags & Multiplayer::SharedActorFlags::kInCombat) != 0 || a_enemy.hitSeconds > 0.0F);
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
        LocalPlacement::Place FindEnemyPlace(const SharedActorCopy::State& a_copy, RE::NiPointer<RE::Actor>& a_standIn)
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
            const Multiplayer::FormReference& a_reference, SharedActorID a_id, Multiplayer::RosterEpoch a_epoch)
        {
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_reference);
            if (actor && (actor->IsDeleted() || ActorRegistry::IsRegistered(actor) || actor->IsDead()))
            {
                return KillResult::kKept;
            }
            if (!actor || actor->IsDisabled() || !actor->Is3DLoaded() || !LocalPlacement::IsInAttachedCell(*actor))
            {
                return KillResult::kNotLoaded;
            }
            // Its quests in the member's world may still need it.
            if (ActorDeath::IsKeptAlive(*actor))
            {
                logs::debug(
                    "Kept essential local copy of a dead leader enemy: enemy={:08X} actor={:08X} "
                    "essential={} protected={}",
                    a_id, actor->GetFormID(), actor->IsEssential(), actor->IsProtected());
                return KillResult::kKept;
            }
            // A held copy stays hidden while its graph wakes, and the stand-in shows until the copy
            // is in its place; one in play, such as a copy whose enemy left the roster, stays so.
            HeldActors::SetAwake(*actor, true, "leader enemy died");
            s_killWaits.push_back(
                KillWait{ .copy = actor->GetHandle(), .reference = a_reference, .enemy = a_id, .epoch = a_epoch });
            return KillResult::kStarted;
        }

        // A shown, living stand-in other than a substitute, whose bodies a copy's ragdoll may take.
        RE::NiPointer<RE::Actor> GetRagdollSource(const SharedActorCopy::State& a_copy)
        {
            if (!a_copy.actor || !a_copy.actor->ready || SharedActorCopy::IsConcealed(a_copy) || a_copy.substitute)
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

        void EndKillWait(std::unordered_map<SharedActorID, Enemy>::iterator a_enemy)
        {
            if (a_enemy != s_enemies.end())
            {
                SharedActorCopy::Remove(a_enemy->second.copy);
                a_enemy->second.killWaiting = false;
            }
        }

        // Dead and hidden, the copy shows once its ragdoll is simulated, which the death action
        // starts on a later graph update; before then its graph keyframes the bodies to its own
        // pose and would overwrite them. Its bodies then take the stand-in's, which is removed in
        // that pass, so the corpse continues from where and how the stand-in's body was.
        bool FinishRagdollTransfer(KillWait& a_wait, std::unordered_map<SharedActorID, Enemy>::iterator a_enemy,
            RE::Actor* a_actor, float a_delta)
        {
            a_wait.ragdollWaitElapsed += FrameTime::Clamp(a_delta);
            const auto standIn = a_enemy != s_enemies.end() ? GetRagdollSource(a_enemy->second.copy) : nullptr;
            if (!a_actor || !a_actor->Is3DLoaded())
            {
                // Without the corpse to show, the stand-in dies in its place.
                if (a_enemy != s_enemies.end())
                {
                    SharedActorCopy::SetPassable(a_enemy->second.copy, false);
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
            // Of the stand-in over the leader's enemy's last living position.
            const float rise = standIn ? standIn->GetPositionZ() - a_enemy->second.copy.to.position.z : 0.0F;
            ShowCopy(*a_actor);
            EndKillWait(a_enemy);
            logs::debug(
                "Local corpse of a leader enemy took its stand-in's ragdoll: enemy={:08X} actor={:08X} standIn={} "
                "simulated={} waited={:.2f} bodies={}/{} matched={} written={} rise={:.1f} maximumSpeed={:.0f}",
                a_wait.enemy, a_actor->GetFormID(), standIn != nullptr, simulated, a_wait.ragdollWaitElapsed,
                match.sourceBodies, match.targetBodies, match.matched, match.Complete(), rise, match.maximumSpeed);
            return true;
        }

        // The copy dies hidden behind its stand-in, which can no longer push its ragdoll; false
        // leaves the copy alive for a shown kill.
        bool StartHiddenKill(KillWait& a_wait, std::unordered_map<SharedActorID, Enemy>::iterator a_enemy,
            RE::Actor& a_actor, RE::PlayerCharacter& a_player)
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
            SharedActorCopy::SetPassable(a_enemy->second.copy, true);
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
            const auto enemy = FindEnemy(a_wait);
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
                        SharedActorCopy::Remove(enemy->second.copy);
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
                const auto enemy = FindEnemy(wait);
                if (enemy != s_enemies.end())
                {
                    SharedActorCopy::SetPassable(enemy->second.copy, false);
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

        // Woken in the hold, or shown, for a kill.
        bool IsWokenCopy(RE::ActorHandle a_handle)
        {
            return std::ranges::contains(s_killWaits, a_handle, &KillWait::copy);
        }

        // Why a held copy stays where it is as its stand-in goes, or null when it takes the
        // stand-in's place.
        const char* GetStayReason(RE::Actor& a_actor, const Enemy& a_enemy, const LocalPlacement::Place& a_place)
        {
            if (!LocalPlacement::IsReachable(a_actor, a_place)
                || (a_place.placeOf && !LocalPlacement::IsInAttachedCell(*a_place.placeOf)))
            {
                return "unreachable";
            }
            if (ActorFlight::IsFlyingRace(a_actor))
            {
                // Its frozen graph keeps its fly state: on the ground, it would fall from the air, and
                // on a perch, hold the perch's pose elsewhere.
                const auto own = ActorFlight::ReadFlyState(a_actor);
                const auto shown = Multiplayer::SharedActorFlags::GetFlyState(a_enemy.copy.to.flags);
                if (own == Multiplayer::FlyState::kPerching || shown == Multiplayer::FlyState::kPerching
                    || Multiplayer::IsAirborne(own) != Multiplayer::IsAirborne(shown))
                {
                    return "flight";
                }
            }
            const auto furniture = a_actor.GetOccupiedFurniture().get();
            return furniture && furniture->GetFormID() == a_enemy.copy.furniture ? "same furniture" : nullptr;
        }

        // Before an enemy's stand-in goes: under [Gameplay] QuestingMode its held copy moves there,
        // still hidden, so once released it goes on from where the member last saw the enemy. Returns
        // one that must first leave its furniture, over the next passes.
        RE::Actor* TakeStandInPlace(SharedActorID a_id, const Enemy& a_enemy)
        {
            if (a_enemy.info.reference.IsEmpty() || HeldActors::Count() == 0 || !GameplayPolicy::IsQuestingMode())
            {
                return nullptr;
            }
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_enemy.info.reference);
            if (!actor || !HeldActors::IsHeldHandle(actor->GetHandle()) || actor->IsDisabled() || actor->IsDead()
                || !actor->Is3DLoaded() || !LocalPlacement::IsInAttachedCell(*actor))
            {
                return nullptr;
            }
            RE::NiPointer<RE::Actor> standIn;
            const auto place = FindEnemyPlace(a_enemy.copy, standIn);
            const auto* stayReason = GetStayReason(*actor, a_enemy, place);
            const bool inFurniture = ActorFurniture::OccupiesLocalFurniture(*actor);
            const bool moved = !stayReason && !inFurniture && HeldActors::Move(*actor, place);
            logs::debug("Local copy at its enemy stand-in's end: enemy={:08X} actor={:08X} standIn={} moved={} "
                        "inFurniture={} stays={}",
                a_id, actor->GetFormID(), standIn != nullptr, moved, inFurniture, stayReason ? stayReason : "");
            // One woken for its kill leaves its furniture for that.
            return inFurniture && !stayReason && !IsWokenCopy(actor->GetHandle()) ? actor : nullptr;
        }

        // The enemy leaves the roster, and its stand-in goes unless its copy takes its place later.
        void RetireEnemy(std::unordered_map<SharedActorID, Enemy>::iterator a_enemy)
        {
            auto& [id, enemy] = *a_enemy;
            KeepPendingKill(enemy);
            auto* seated = TakeStandInPlace(id, enemy);
            if (!seated)
            {
                SharedActorCopy::Remove(enemy.copy);
                s_enemies.erase(a_enemy);
                return;
            }
            HeldActors::SetAwake(*seated, true, "enemy stand-in going");
            s_takeovers.push_back(Takeover{ .copy = seated->GetHandle(), .enemy = s_enemies.extract(a_enemy) });
        }

        bool FinishTakeover(Takeover& a_takeover, bool a_member, float a_delta)
        {
            a_takeover.elapsed += FrameTime::Clamp(a_delta);
            auto& enemy = a_takeover.enemy.mapped();
            const auto actor = a_takeover.copy.get();
            // One whose cell detached is released already; one woken for its kill belongs to that.
            const bool owned = actor && HeldActors::IsHeldHandle(a_takeover.copy) && !IsWokenCopy(a_takeover.copy);
            if (owned && !actor->IsDead())
            {
                if (!a_takeover.placed)
                {
                    const bool active = ActorDeath::IsGraphActive(*actor);
                    if (!active && a_takeover.elapsed < kGraphWaitSeconds)
                    {
                        return false;
                    }
                    const auto placement = PlaceWokenCopy(*actor, &enemy);
                    a_takeover.placed = true;
                    logs::debug("Local copy left its furniture for its enemy stand-in's place: enemy={:08X} "
                                "actor={:08X} standIn={} graphActive={} waited={:.2f} left={} moved={}",
                        a_takeover.enemy.key(), actor->GetFormID(), placement.standIn, active, a_takeover.elapsed,
                        placement.left, placement.moved);
                    return false;
                }
                if (++a_takeover.placedPasses < kPlacementPasses)
                {
                    return false;
                }
            }
            if (owned && a_member)
            {
                HeldActors::SetAwake(*actor, false, "took its enemy stand-in's place");
            }
            else if (owned)
            {
                HeldActors::Release(*actor, "took its enemy stand-in's place");
            }
            SharedActorCopy::Remove(enemy.copy);
            return true;
        }

        void FinishTakeovers(bool a_member, float a_delta)
        {
            std::erase_if(s_takeovers, [a_member, a_delta](Takeover& a_takeover) {
                return FinishTakeover(a_takeover, a_member, a_delta);
            });
        }

        // Every held actor but the copies still leaving their furniture.
        void ReleaseHeldCopies(std::string_view a_reason)
        {
            static std::vector<RE::ActorHandle> kept;
            kept.clear();
            std::ranges::transform(s_takeovers, std::back_inserter(kept), &Takeover::copy);
            HeldActors::ReleaseAll(a_reason, kept);
        }

        // The copies stay in their furniture.
        void DropTakeovers(CopyRemoval a_removal)
        {
            for (auto& takeover : s_takeovers)
            {
                RemoveStandIn(takeover.enemy.mapped().copy, a_removal);
            }
            s_takeovers.clear();
        }

        // The copy is held and the stand-in shown in the same pass.
        void CompleteHandoff(SharedActorID a_id, Enemy& a_enemy, const char* a_reason)
        {
            const auto handle = std::exchange(a_enemy.shownCopy, {});
            const auto actor = handle.get();
            if (actor && !IsWokenCopy(handle))
            {
                HeldActors::Hold(*actor, "leader roster");
            }
            SharedActorCopy::SetHidden(a_enemy.copy, false);
            logs::debug("Enemy stand-in took its copy's place: enemy={:08X} actor={:08X} waited={:.2f} reason={}",
                a_id, actor ? actor->GetFormID() : 0, a_enemy.handoffElapsed, a_reason);
        }

        // At the first pass that finds the leader's enemy dead, and again on each hold scan while its
        // copy is not loaded.
        void TakeDeath(SharedActorID a_id, Enemy& a_enemy, bool a_counts)
        {
            if (!IsDeadForLeader(a_enemy.copy))
            {
                a_enemy.deathSeen = false;
                return;
            }
            const bool first = !std::exchange(a_enemy.deathSeen, true);
            // The copy dies from the hold, so a stand-in still hidden shows until it takes over.
            if (first && a_enemy.shownCopy)
            {
                CompleteHandoff(a_id, a_enemy, "enemy died");
            }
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

        // The member's own copy gives its soul through its own death, under [Gameplay] QuestingMode; a
        // dragon without one, or whose copy the member's game does not show, such as every one created
        // at run time, gives it through its stand-in. Asked only while a stand-in is about to burn.
        bool MayAbsorbSoul(const Enemy& a_enemy)
        {
            const auto& copy = a_enemy.copy;
            if (!a_enemy.info.dragonScript || copy.burn.phase != DragonCorpse::Phase::kWaiting || !copy.actor
                || !copy.actor->dead || !GameplayPolicy::IsQuestingMode())
            {
                return false;
            }
            const auto* own = a_enemy.info.reference.IsEmpty()
                ? nullptr
                : FormLookup::ResolveForm<RE::Actor>(a_enemy.info.reference);
            return !own || (own->IsDisabled() && !own->IsDead());
        }

        // A stand-in spawned while the member's own copy is still in play stays hidden until it can
        // take the copy's place, so neither a gap nor both show.
        void StartHandoff(SharedActorID a_id, Enemy& a_enemy)
        {
            if (a_enemy.info.reference.IsEmpty() || a_enemy.localDeath == LocalDeath::kKilled
                || IsDeadForLeader(a_enemy.copy))
            {
                return;
            }
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_enemy.info.reference);
            if (!actor || actor->IsDisabled() || actor->IsDeleted() || ActorRegistry::IsRegistered(actor)
                || !actor->Is3DLoaded() || !LocalPlacement::IsInAttachedCell(*actor))
            {
                return;
            }
            const auto handle = actor->GetHandle();
            if (HeldActors::IsHeldHandle(handle) || IsWokenCopy(handle))
            {
                return;
            }
            a_enemy.shownCopy = handle;
            a_enemy.handoffElapsed = 0.0F;
            SharedActorCopy::SetHidden(a_enemy.copy, true);
            logs::debug("Enemy stand-in waits hidden for its copy's place: enemy={:08X} actor={:08X}", a_id,
                actor->GetFormID());
        }

        // After the stand-in's sync this pass.
        void AdvanceHandoff(SharedActorID a_id, Enemy& a_enemy, float a_delta)
        {
            if (!a_enemy.copy.actor)
            {
                // A stand-in lost before it showed: the copy stays in play until a hold scan or the
                // next stand-in takes it.
                a_enemy.shownCopy = {};
                SharedActorCopy::SetHidden(a_enemy.copy, false);
                return;
            }
            a_enemy.handoffElapsed += FrameTime::Clamp(a_delta);
            if (SharedActorCopy::IsReadyToShow(a_enemy.copy))
            {
                CompleteHandoff(a_id, a_enemy, "ready");
            }
            else if (a_enemy.handoffElapsed >= kHandoffMaximumSeconds)
            {
                CompleteHandoff(a_id, a_enemy, "timeout");
            }
        }

        // Under [Gameplay] QuestingMode the held copy's health follows its enemy's, so the member's
        // quests that wait for an actor to be worn down or brought down, rather than killed, see it.
        // Written on a change only: a frozen copy neither heals nor gets up by itself.
        void SyncCopyHealth(SharedActorID a_id, Enemy& a_enemy)
        {
            if (!a_enemy.heldCopy || !a_enemy.copy.sampleTime || a_enemy.localDeath == LocalDeath::kKilled)
            {
                return;
            }
            // A dead enemy may keep health, such as one a script killed; its copy that may not die goes
            // down all the same.
            const auto health = IsDeadForLeader(a_enemy.copy) ? std::uint16_t{ 0 } : a_enemy.copy.to.health;
            if (a_enemy.copyHealth == health)
            {
                return;
            }
            const auto share = static_cast<float>(health) / static_cast<float>(Multiplayer::kMaximumSharedActorHealth);
            const auto actor = a_enemy.heldCopy.get();
            const auto result = actor ? HeldActors::SetHealthShare(*actor, share) : std::nullopt;
            if (!result)
            {
                SetHeldCopy(a_enemy, {});
                return;
            }
            const auto previous = std::exchange(a_enemy.copyHealth, health);
            // A fight changes it many times a second: each tenth it crosses, and to and from 0.
            constexpr std::uint16_t kLogStep = Multiplayer::kMaximumSharedActorHealth / 10;
            if (!previous || *previous / kLogStep != health / kLogStep || (*previous == 0) != (health == 0))
            {
                logs::debug("Local copy took its enemy's health: enemy={:08X} actor={:08X} perMille={} "
                            "previous={} health={:.1f}/{:.1f} down={}",
                    a_id, actor->GetFormID(), health, previous ? static_cast<int>(*previous) : -1, result->value,
                    result->maximum, result->down);
            }
        }

        // The leader's world decides who fights: a stand-in counts as fighting the local player
        // while its enemy is in combat there, with the leader or any member.
        void PublishFighting()
        {
            static std::vector<RE::ActorHandle> fighting;
            fighting.clear();
            for (const auto& [id, enemy] : s_enemies)
            {
                if (IsInFight(enemy))
                {
                    fighting.push_back(enemy.copy.actor->handle);
                }
            }
            EnemyHUD::SetFighting(fighting);
        }

        void SetScope(const Multiplayer::SharedActorScope& a_scope, const char* a_reason)
        {
            if (a_scope.owner == s_scope.owner && a_scope.epoch == s_scope.epoch)
            {
                return;
            }
            logs::debug("Enemy scope: leader={} epoch={} previousEpoch={} roster={} reason={}", a_scope.owner,
                a_scope.epoch, s_scope.epoch, s_enemies.size(), a_reason);
            while (!s_enemies.empty())
            {
                RetireEnemy(s_enemies.begin());
            }
            EnemyHUD::SetFighting({});
            s_scope = a_scope;
            s_paused = false;
            s_leaderTime.reset();
            ResetCounters();
        }

        void Accept(Multiplayer::SharedActorInfo&& a_info)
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
            if (added && s_leaderTime)
            {
                SharedActorCopy::AnnounceArrival(enemy.copy);
            }
            enemy.info = std::move(a_info);
            SharedActorCopy::AcceptInfo(enemy.copy, enemy.info);
        }

        void Accept(Multiplayer::SharedActorRemove&& a_remove)
        {
            const auto enemy = s_enemies.find(a_remove.id);
            if (enemy == s_enemies.end())
            {
                return;
            }
            SharedActorCopy::PlayDeparture(enemy->second.copy, enemy->second.info);
            RetireEnemy(enemy);
            ++s_removed;
            logs::debug("Leader enemy removed: enemy={:08X}", a_remove.id);
        }

        void Accept(Multiplayer::SharedActorStates&& a_states)
        {
            ++s_batches;
            s_leaderTime = a_states.sampleTime;
            if (a_states.paused != s_paused)
            {
                logs::debug("Leader enemies paused: paused={} epoch={}", a_states.paused, s_scope.epoch);
                s_paused = a_states.paused;
            }
            for (const auto& state : a_states.actors)
            {
                const auto enemy = s_enemies.find(state.id);
                if (enemy == s_enemies.end())
                {
                    ++s_unknownStates;
                    continue;
                }
                ++s_states;
                SharedActorCopy::AcceptState(enemy->second.copy, state, a_states.sampleTime);
            }
        }

        void Accept(Multiplayer::SharedActorActions&& a_actions)
        {
            // The states sent before them may arrive only later, replaced by a newer batch, but no
            // message arrives after a newer one, so this is the leader's newest time. A paused leader
            // sends none: these play even while s_paused waits for the states that clear it.
            s_leaderTime = a_actions.sampleTime;
            for (auto& graphEvents : a_actions.actors)
            {
                s_events += static_cast<std::uint32_t>(graphEvents.events.size());
                const auto enemy = s_enemies.find(graphEvents.id);
                if (enemy != s_enemies.end())
                {
                    SharedActorCopy::AcceptEvents(
                        enemy->second.copy, std::move(graphEvents.events), a_actions.sampleTime);
                    SharedActorCopy::AcceptShots(enemy->second.copy, graphEvents.shots, a_actions.sampleTime);
                }
            }
        }

        // Moves out only what is of the enemies' roster.
        void Accept(Multiplayer::SharedActorEvent& a_event)
        {
            std::visit(
                [](auto& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Multiplayer::SharedActorScope>)
                    {
                        if (a_value.kind != Multiplayer::RosterKind::kEnemies)
                        {
                            return;
                        }
                        if (a_value.epoch != 0)
                        {
                            SetScope(a_value, "server");
                        }
                        else if (a_value.owner == s_scope.owner)
                        {
                            SetScope({}, "server");
                        }
                    }
                    else if constexpr (!std::is_same_v<T, Multiplayer::SharedActorAudience>)
                    {
                        if (s_scope.epoch != 0 && a_value.epoch == s_scope.epoch)
                        {
                            Accept(std::move(a_value));
                        }
                    }
                },
                a_event);
        }

        // The held actors' frozen AI is part of what Skyrim keeps for a cell it unloads, so they
        // are released before a loading screen and held again after it.
        void ReleaseForLoad(std::string_view a_reason, CopyRemoval a_removal)
        {
            DropKillWaits();
            DropTakeovers(a_removal);
            if (a_removal == CopyRemoval::kRemove)
            {
                for (const auto& [id, enemy] : s_enemies)
                {
                    // No pass is left for one that must leave its furniture first: it stays.
                    (void)TakeStandInPlace(id, enemy);
                }
            }
            HeldActors::ReleaseAll(a_reason);
            RemoveCopies(a_removal);
            s_holdScanElapsed = kHoldScanIntervalSeconds;
        }

        void SetStandInsExcludedFromSaves(bool a_excluded)
        {
            for (const auto& [id, enemy] : s_enemies)
            {
                SharedActorCopy::SetExcludedFromSaves(enemy.copy, a_excluded);
            }
            for (const auto& takeover : s_takeovers)
            {
                SharedActorCopy::SetExcludedFromSaves(takeover.enemy.mapped().copy, a_excluded);
            }
            s_excludedFromSaves = a_excluded;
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

        bool IsCommandedByHeld(const RE::Actor& a_actor)
        {
            const auto commander = EnemyRules::GetCommander(a_actor);
            return commander && HeldActors::IsHeldHandle(commander->GetHandle());
        }

        bool ShouldHold(RE::Actor& a_actor, RE::PlayerCharacter& a_player, const char*& a_reason)
        {
            if (a_actor.IsDisabled() || a_actor.IsDeleted() || a_actor.IsDead()
                || ActorRegistry::IsRegistered(&a_actor)
                || IsWokenCopy(a_actor.GetHandle()))
            {
                return false;
            }
            // The member's followers, summons, and raised dead stay in play.
            if (!EnemyRules::MayShare(a_actor, a_player))
            {
                return false;
            }
            if (EnemyRules::IsEnemy(a_actor, a_player))
            {
                a_reason = "hostile";
            }
            else if (EnemyRules::IsDormantEnemy(a_actor, a_player))
            {
                a_reason = "dormant";
            }
            else if (SharedActorList::Contains(a_actor))
            {
                a_reason = "listed";
            }
            // A held commander is hostile to nobody, so its summon is no longer found hostile through it.
            else if (IsCommandedByHeld(a_actor))
            {
                a_reason = "commander held";
            }
            else
            {
                return false;
            }
            return true;
        }

        // The member's own hostile, dormant, and listed enemies wherever it is, and the
        // references the leader's roster names, alive or dead.
        void HoldLocalActors(RE::PlayerCharacter& a_player)
        {
            PROFILE_FUNCTION();
            const auto before = HeldActors::Count();
            HeldActors::Refresh();
            if (GameplayPolicy::IsQuestingMode())
            {
                std::erase_if(s_pendingKills, [](const Multiplayer::FormReference& a_reference) {
                    return StartLocalKill(a_reference, 0, 0) != KillResult::kNotLoaded;
                });
                for (auto& [id, enemy] : s_enemies)
                {
                    TakeDeath(id, enemy, true);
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
                        if (actor && !HeldActors::IsHeldHandle(handle) && ShouldHold(*actor, a_player, reason))
                        {
                            HeldActors::Hold(*actor, reason);
                        }
                    }
                }
            }
            for (auto& [id, enemy] : s_enemies)
            {
                if (enemy.info.reference.IsEmpty() || enemy.localDeath == LocalDeath::kKilled)
                {
                    continue;
                }
                auto* actor = FormLookup::ResolveForm<RE::Actor>(enemy.info.reference);
                if (!actor || ActorRegistry::IsRegistered(actor))
                {
                    SetHeldCopy(enemy, {});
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
                SetHeldCopy(enemy,
                    HeldActors::IsHeldHandle(handle) && !actor->IsDead() ? handle : RE::ActorHandle{});
            }
            if (HeldActors::Count() != before)
            {
                logs::debug("Held local actors changed: held={} previous={}", HeldActors::Count(), before);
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
                    dead += (enemy.copy.to.flags & Multiplayer::SharedActorFlags::kDead) != 0 ? 1 : 0;
                }
                const auto replay = SharedActorCopy::ConsumeReplayCounts(Multiplayer::RosterKind::kEnemies);
                logs::debug(
                    "Leader enemies: epoch={} roster={} standIns={} dead={} held={} added={} removed={} "
                    "batches={} states={} unknownStates={} events={} replayed={} skipped={} dropped={} stale={} "
                    "seconds={:.1f} paused={}",
                    s_scope.epoch, s_enemies.size(), standIns, dead, HeldActors::Count(), s_added,
                    s_removed, s_batches, s_states, s_unknownStates, s_events, replay.replayed, replay.skipped,
                    replay.dropped, replay.stale, s_summaryElapsed, s_paused);
            }
            else
            {
                (void)SharedActorCopy::ConsumeReplayCounts(Multiplayer::RosterKind::kEnemies);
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
        if (a_changes.sharedActorEventsLost && s_scope.epoch != 0)
        {
            logs::warn("Shared actor messages were lost; the enemy roster may be incomplete: epoch={} roster={}",
                s_scope.epoch, s_enemies.size());
        }
        for (auto& event : a_changes.sharedActorEvents)
        {
            Accept(event);
        }
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Enemies");
        if (!GameThread::Require("EnemyMirror::Sync"))
        {
            return;
        }
        HeldActors::LogSettled(a_delta);
        const bool member = IsHoldingMember();
        if (!member)
        {
            DropKillWaits();
            // Before the release, so the copies show only in their stand-ins' places.
            SetScope({}, "not sharing a party's enemies");
            s_pendingKills.clear();
            FinishTakeovers(false, a_delta);
            ReleaseHeldCopies("not sharing a party's enemies");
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
        FinishTakeovers(true, a_delta);
        if (s_scope.epoch == 0)
        {
            return;
        }
        const bool questing = GameplayPolicy::IsQuestingMode();
        for (auto& [id, enemy] : s_enemies)
        {
            // Before the stand-in's own sync, which would kill the stand-in this pass.
            if (enemy.deathSeen != IsDeadForLeader(enemy.copy))
            {
                TakeDeath(id, enemy, questing);
            }
            if (questing)
            {
                SyncCopyHealth(id, enemy);
            }
            enemy.hitSeconds = (std::max)(enemy.hitSeconds - FrameTime::Clamp(a_delta), 0.0F);
            const bool hadStandIn = enemy.copy.actor.has_value();
            enemy.copy.deathDeferred = enemy.killWaiting;
            enemy.copy.absorbsSoul = MayAbsorbSoul(enemy);
            SharedActorCopy::Sync(enemy.copy, enemy.info, s_leaderTime, a_delta);
            if (!hadStandIn && enemy.copy.actor)
            {
                StartHandoff(id, enemy);
            }
            if (enemy.shownCopy)
            {
                AdvanceHandoff(id, enemy, a_delta);
            }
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
        SetStandInsExcludedFromSaves(true);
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
        SetStandInsExcludedFromSaves(false);
    }

    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles)
    {
        if (s_scope.epoch == 0)
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            if (!IsInPlay(enemy))
            {
                continue;
            }
            const auto handle = enemy.copy.actor->handle;
            a_handles.push_back(handle);
            a_targets.push_back(HitCapture::Target{ .actorHandle = handle.native_handle(),
                .level = enemy.info.level,
                .damage = true,
                .enemy = id,
                .engaged = IsEngaged(enemy) });
        }
    }

    bool IsFighting()
    {
        return std::ranges::any_of(s_enemies, [](const auto& a_entry) { return IsInFight(a_entry.second); });
    }

    void AppendEngaged(std::vector<RE::ActorHandle>& a_handles)
    {
        for (const auto& [id, enemy] : s_enemies)
        {
            if (IsEngaged(enemy))
            {
                a_handles.push_back(enemy.copy.actor->handle);
            }
        }
    }

    bool IsPaused()
    {
        return s_paused;
    }

    void OnHitSent(Multiplayer::SharedActorID a_id, bool a_byPlayer)
    {
        const auto enemy = s_enemies.find(a_id);
        if (enemy == s_enemies.end())
        {
            return;
        }
        enemy->second.hitSeconds = kHitEngagedSeconds;
        if (a_byPlayer)
        {
            SharedActorCopy::AcceptSentHit(enemy->second.copy);
        }
    }

    std::optional<Attacker> FindAttacker(Multiplayer::SharedActorID a_id)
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
