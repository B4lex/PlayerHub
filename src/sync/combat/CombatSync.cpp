#include "sync/combat/CombatSync.h"
#include "actor/ActorRegistry.h"
#include "actor/AimCapture.h"
#include "actor/AnimationEvents.h"
#include "actor/ArrowPresentation.h"
#include "actor/AttackDispatch.h"
#include "actor/HandPresentation.h"
#include "actor/HitCapture.h"
#include "actor/RemoteActor.h"
#include "actor/ShotCapture.h"
#include "actor/StaffSpell.h"
#include "network/ServerClient.h"
#include "runtime/FrameTime.h"
#include "runtime/Profiling.h"
#include "sync/party/PartyActors.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>
#include <vector>

namespace CombatSync
{
    namespace
    {
        constexpr float kAnimationActionTimeoutSeconds = 3.0F;
        constexpr std::uint32_t kMaximumAnimationActionAttempts = 4;
        constexpr float kMinimumAnimationActionRetrySeconds = 0.25F;
        constexpr std::size_t kMaximumQueuedAnimationActions = 32;
        constexpr std::size_t kMaximumQueuedShots = 8;
        // A peer's replaced attack clips can be faster than the vanilla NPC clips a
        // remote actor plays, so its swings arrive before the playing one reaches its
        // combo window. While the front attack waits behind a playing one, weapon
        // speed rises to the cap over this wait; a plain swing still waiting at the
        // drop bound is dropped so the attacks behind it keep pace.
        constexpr float kAttackCatchUpRampSeconds = 0.5F;
        constexpr float kMaximumAttackSpeedScale = 1.5F;
        constexpr float kLaggingAttackDropSeconds = 1.0F;

        std::deque<Network::Attack> s_pendingAttacks;
        std::vector<Multiplayer::Shot> s_pendingShots;
        Multiplayer::HandPresentation s_currentHandPresentation;
        Multiplayer::HandPresentation s_unpublishedHandPresentation;

        constexpr bool IsMeleeAttackState(RE::ATTACK_STATE_ENUM a_state)
        {
            switch (a_state)
            {
                case RE::ATTACK_STATE_ENUM::kDraw:
                case RE::ATTACK_STATE_ENUM::kSwing:
                case RE::ATTACK_STATE_ENUM::kHit:
                case RE::ATTACK_STATE_ENUM::kNextAttack:
                case RE::ATTACK_STATE_ENUM::kFollowThrough:
                    return true;
                default:
                    return false;
            }
        }

        bool IsHoldingRangedWeapon(const RE::Actor& a_actor)
        {
            const auto* rightHand = a_actor.GetEquippedObject(false);
            const auto* weapon = rightHand ? rightHand->As<RE::TESObjectWEAP>() : nullptr;
            return weapon && (weapon->IsBow() || weapon->IsCrossbow());
        }

        Network::PowerAttackDirection ToPowerAttackDirection(AnimationEvents::PowerAttackEventDirection a_direction)
        {
            switch (a_direction)
            {
                case AnimationEvents::PowerAttackEventDirection::kForward:
                    return Network::PowerAttackDirection::kForward;
                case AnimationEvents::PowerAttackEventDirection::kBackward:
                    return Network::PowerAttackDirection::kBackward;
                case AnimationEvents::PowerAttackEventDirection::kLeft:
                    return Network::PowerAttackDirection::kLeft;
                case AnimationEvents::PowerAttackEventDirection::kRight:
                    return Network::PowerAttackDirection::kRight;
                default:
                    return Network::PowerAttackDirection::kStanding;
            }
        }

        // The attack data is the race's entry for the graph event that started the attack.
        Network::Attack ClassifyAttack(const RE::BGSAttackData* a_attackData, RE::ATTACK_STATE_ENUM a_attackState)
        {
            Network::Attack attack{};
            if (a_attackData)
            {
                attack.power = a_attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
                if (attack.power)
                {
                    const auto* eventName = a_attackData->event.c_str();
                    attack.direction = ToPowerAttackDirection(
                        AnimationEvents::GetPowerAttackEventDirection(eventName ? eventName : ""));
                }
            }
            const bool bashData = a_attackData && a_attackData->data.flags.any(RE::AttackData::AttackFlag::kBashAttack);
            if (a_attackState == RE::ATTACK_STATE_ENUM::kBash || bashData)
            {
                attack.action = Network::AttackAction::kBash;
                // Attack data left over from a swing does not make the bash a power bash.
                attack.power = attack.power && bashData;
                attack.direction = Network::PowerAttackDirection::kStanding;
                return attack;
            }
            if (!a_attackData)
            {
                return attack;
            }
            const auto* eventName = a_attackData->event.c_str();
            switch (AnimationEvents::GetAttackEventHand(eventName ? eventName : ""))
            {
                case AnimationEvents::AttackEventHand::kDual:
                    attack.action = Network::AttackAction::kDual;
                    attack.direction = Network::PowerAttackDirection::kStanding;
                    break;
                case AnimationEvents::AttackEventHand::kLeft:
                    attack.action = Network::AttackAction::kLeft;
                    break;
                default:
                    attack.action
                        = a_attackData->IsLeftAttack() ? Network::AttackAction::kLeft : Network::AttackAction::kNormal;
                    break;
            }
            return attack;
        }

        constexpr bool IsBowDrawState(RE::ATTACK_STATE_ENUM a_state)
        {
            // Releasing and later states already let the arrow go.
            return a_state == RE::ATTACK_STATE_ENUM::kBowDraw || a_state == RE::ATTACK_STATE_ENUM::kBowAttached
                || a_state == RE::ATTACK_STATE_ENUM::kBowDrawn;
        }

        bool IsLauncherDrawn(RE::PlayerCharacter& a_player, const RE::TESObjectWEAP* a_weapon,
            RE::ATTACK_STATE_ENUM a_attackState)
        {
            if (!a_weapon)
            {
                return false;
            }
            if (a_weapon->IsBow())
            {
                return IsBowDrawState(a_attackState);
            }
            if (!a_weapon->IsCrossbow())
            {
                return false;
            }
            // ArrowAttachHandler (1.7.104 ID 42857) writes kBowAttached for a crossbow loaded with
            // bolts, and the vanilla crossbow release and reload clips attach the next bolt,
            // so the attack state reads as drawn while reloading. The graph holds bBowDrawn
            // from crossbowAttackStart until the release.
            static const RE::BSFixedString bowDrawnVariable{ "bBowDrawn" };
            bool drawn = false;
            return a_player.GetGraphVariableBool(bowDrawnVariable, drawn) && drawn;
        }

        constexpr bool IsCastingState(RE::MagicCaster::State a_state)
        {
            // From the cast request through charging, a charged hold, and release.
            // kNone is a readied hand that is not casting; kUnk08 and kUnk09 interrupt.
            switch (a_state)
            {
                case RE::MagicCaster::State::kUnk01:
                case RE::MagicCaster::State::kUnk02:
                case RE::MagicCaster::State::kReady:
                case RE::MagicCaster::State::kUnk04:
                case RE::MagicCaster::State::kCharging:
                case RE::MagicCaster::State::kCasting:
                case RE::MagicCaster::State::kUnk07:
                    return true;
                default:
                    return false;
            }
        }

        // MagicCaster::StartCast (ID 34445) enters kUnk04 when a charged hold is
        // released; a concentration cast releases itself once ready. Spell fire then
        // enters kCharging and FindTargets kCasting.
        constexpr bool IsReleasedCastState(RE::MagicCaster::State a_state)
        {
            switch (a_state)
            {
                case RE::MagicCaster::State::kUnk04:
                case RE::MagicCaster::State::kCharging:
                case RE::MagicCaster::State::kCasting:
                case RE::MagicCaster::State::kUnk07:
                    return true;
                default:
                    return false;
            }
        }

        // FindTargets (ID 34410) aims the player's Target Actor spell at the crosshair's target
        // (ID 34457 reads CrosshairPickData::target). A party member's stand-in is sent as its
        // member's session, which the receivers aim the native spell at.
        Multiplayer::SessionID GetCastTarget(const HandCast& a_left, const HandCast& a_right)
        {
            if (!(a_left.casting && a_left.targetsActor) && !(a_right.casting && a_right.targetsActor))
            {
                return 0;
            }
            const auto* pick = RE::CrosshairPickData::GetSingleton();
            const auto target = pick ? pick->GetActiveTarget().get() : nullptr;
            const auto* actor = target ? target->As<RE::Actor>() : nullptr;
            return actor ? HitCapture::FindSession(*actor) : 0;
        }

        // Actor::IsBlocking is false while a bash plays, even when the bash returns
        // to the block. The graph's bashExit chooses the block by iWantBlock, so a
        // bash from a still-held block counts as blocking.
        bool IsBlocking(RE::PlayerCharacter& a_player, RE::ATTACK_STATE_ENUM a_attackState)
        {
            if (IsHoldingRangedWeapon(a_player))
            {
                return false;
            }
            if (a_player.IsBlocking())
            {
                return true;
            }
            if (a_attackState != RE::ATTACK_STATE_ENUM::kBash)
            {
                return false;
            }
            static const RE::BSFixedString wantBlockVariable{ "iWantBlock" };
            std::int32_t wantBlock = 0;
            if (a_player.GetGraphVariableInt(wantBlockVariable, wantBlock))
            {
                return wantBlock != 0;
            }
            const auto* actorState = a_player.AsActorState();
            return actorState && actorState->actorState2.wantBlocking;
        }

        Multiplayer::HandPresentation GetHandPresentation(RE::PlayerCharacter& a_player)
        {
            const auto* actorState = a_player.AsActorState();
            if (!actorState || !actorState->IsWeaponDrawn())
            {
                return {};
            }
            const auto* rightHand = a_player.GetEquippedObject(false);
            const auto* weapon = rightHand ? rightHand->As<RE::TESObjectWEAP>() : nullptr;
            const auto leftCast = ReadHandCast(a_player, true);
            const auto rightCast = ReadHandCast(a_player, false);
            return Multiplayer::HandPresentation{ .bowDrawn
                = IsLauncherDrawn(a_player, weapon, actorState->GetAttackState()),
                .castingLeft = leftCast.casting,
                .castingRight = rightCast.casting,
                .castReleasedLeft = leftCast.released,
                .castReleasedRight = rightCast.released,
                // A dual cast runs on the left caster (Actor::TryDualCast, ID 38762).
                .dualCasting = leftCast.casting && a_player.IsDualCasting(),
                // The block button zooms a bow (BowZoom sends blockStart) and bashes
                // with a crossbow, so neither is presented as a block.
                .blocking = IsBlocking(a_player, actorState->GetAttackState()),
                .castTarget = GetCastTarget(leftCast, rightCast) };
        }
    }

    HandCast ReadHandCast(RE::Actor& a_actor, bool a_leftHand)
    {
        // A staff stays a weapon and casts on the same caster.
        const auto* equipped = a_actor.GetEquippedObject(a_leftHand);
        if (!equipped
            || !(equipped->Is(RE::FormType::Spell) || equipped->Is(RE::FormType::Scroll)
                || StaffSpell::GetSpell(a_actor, a_leftHand)))
        {
            return {};
        }
        const auto* caster = a_actor.GetMagicCaster(
            a_leftHand ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
        if (!caster)
        {
            return {};
        }
        const auto state = caster->state.get();
        const auto* spell = caster->currentSpell;
        return { .casting = IsCastingState(state),
            .released = IsReleasedCastState(state),
            .targetsActor = spell && spell->GetDelivery() == RE::MagicSystem::Delivery::kTargetActor };
    }

    namespace
    {
        // The local player, or another member's stand-in, which a heal reaches for show.
        RE::ObjectRefHandle ResolveCastTarget(Multiplayer::SessionID a_session)
        {
            const auto target = PartyActors::Resolve({ .session = a_session });
            return target ? target->GetHandle() : RE::ObjectRefHandle{};
        }

        void UpdateAttackCatchUp(
            const RemoteFrame& a_remote, RemoteState& a_state, RemoteActor& a_actor, bool a_playing)
        {
            auto& queue = a_state.pendingAnimationActions;
            if (a_playing && !queue.empty() && queue.front().dueElapsed >= kLaggingAttackDropSeconds
                && !queue.front().action.attack.power
                && queue.front().action.attack.action != Network::AttackAction::kBash)
            {
                const auto& dropped = queue.front();
                logs::debug(
                    "Animation sync dropped lagging queued attack: player={} actor={:08X} action={} actionSequence={} "
                    "waitedSeconds={:.3f} queued={}",
                    a_remote.playerID, a_actor.handle.native_handle(),
                    Network::GetAttackActionName(dropped.action.attack.action),
                    static_cast<unsigned long long>(dropped.action.actionSequence), dropped.dueElapsed,
                    queue.size() - 1);
                queue.pop_front();
            }

            const float lag = a_playing && !queue.empty() ? queue.front().dueElapsed : 0.0F;
            const float scale
                = 1.0F + (kMaximumAttackSpeedScale - 1.0F) * (std::min)(lag / kAttackCatchUpRampSeconds, 1.0F);
            if (scale == a_state.attackSpeedScale)
            {
                return;
            }
            if (a_state.attackSpeedScale == 1.0F)
            {
                logs::debug("Animation sync attack catch-up started: player={} actor={:08X} queued={}",
                    a_remote.playerID, a_actor.handle.native_handle(), queue.size());
                a_state.attackCatchUpPeakScale = 1.0F;
            }
            a_state.attackCatchUpPeakScale = (std::max)(a_state.attackCatchUpPeakScale, scale);
            if (scale == 1.0F)
            {
                logs::debug("Animation sync attack catch-up ended: player={} actor={:08X} peakSpeed={:.2f} queued={}",
                    a_remote.playerID, a_actor.handle.native_handle(), a_state.attackCatchUpPeakScale, queue.size());
            }
            a_state.attackSpeedScale = scale;
            ActorRegistry::SetAttackSpeedScale(a_actor, scale);
        }
    }

    std::optional<Network::Attack> CaptureLocalAttack(const LocalFrame& a_local)
    {
        PROFILE_FUNCTION();
        static RE::ATTACK_STATE_ENUM previousAttackState = RE::ATTACK_STATE_ENUM::kNone;
        static bool attackWindowActive = false;
        static bool attackPowerResolved = false;
        static bool playingPowerAttack = false;
        static bool startAwaitingSwing = false;

        const auto* actorState = a_local.player.AsActorState();
        const auto attackState = actorState ? actorState->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
        const bool bashing = attackState == RE::ATTACK_STATE_ENUM::kBash;
        // A bow or crossbow shot passes through kNextAttack and kFollowThrough too.
        const bool attackActive
            = bashing || (!IsHoldingRangedWeapon(a_local.player) && IsMeleeAttackState(attackState));
        const auto* process = a_local.player.GetActorRuntimeData().currentProcess;
        const auto* attackData = process && process->high ? process->high->attackData.get() : nullptr;
        const bool bashData = attackData && attackData->data.flags.any(RE::AttackData::AttackFlag::kBashAttack);

        // 1.7.104: the attack action's success path (ID 39004) writes kDraw, or kBash for
        // bash data, each time the graph accepts an attack event. Annotations only advance
        // the swing: weaponSwing and weaponLeftSwing write kSwing from any state, HitFrame
        // writes kHit only from kSwing, then attackWinStart kNextAttack, attackWinEnd
        // kFollowThrough, attackStop kNone. Chained swings were observed in game entering
        // kSwing with no kDraw between passes.
        const bool drawEntered = attackState == RE::ATTACK_STATE_ENUM::kDraw
            && previousAttackState != RE::ATTACK_STATE_ENUM::kDraw;
        // Vanilla plain attack clips swing and hit once (animation data), so a swing after
        // a hit starts a new attack, as in replacer clips without attackWinStart. Vanilla
        // power attacks can swing again after a hit, and the dual-wield bash clips swing
        // at their first frame.
        const bool swingRestarted = attackState == RE::ATTACK_STATE_ENUM::kSwing && !bashData
            && (previousAttackState == RE::ATTACK_STATE_ENUM::kNextAttack
                || previousAttackState == RE::ATTACK_STATE_ENUM::kFollowThrough
                || previousAttackState == RE::ATTACK_STATE_ENUM::kBash
                || (previousAttackState == RE::ATTACK_STATE_ENUM::kHit && !playingPowerAttack));
        const bool bashStarted = bashing && previousAttackState != RE::ATTACK_STATE_ENUM::kBash;
        // An accepted event and the swing it starts are one attack. A graph can accept the
        // next attack right after the hit and swing only after attackWinStart (observed in
        // game with replaced vanilla clips: kDraw from kHit, then kSwing from kNextAttack
        // about 0.75 s later), so that swing belongs to the attack captured from kDraw.
        const bool chainedEdge = (drawEntered || swingRestarted) && !startAwaitingSwing;
        const bool attackStarted = attackActive && (!attackWindowActive || chainedEdge || bashStarted);
        const auto priorAttackState = previousAttackState;

        attackWindowActive = attackActive;
        previousAttackState = attackState;
        if (attackStarted)
        {
            startAwaitingSwing = attackState == RE::ATTACK_STATE_ENUM::kDraw;
        }
        else if (attackState == RE::ATTACK_STATE_ENUM::kSwing)
        {
            startAwaitingSwing = false;
        }
        if (!attackActive)
        {
            attackPowerResolved = false;
            playingPowerAttack = false;
            startAwaitingSwing = false;
            return std::nullopt;
        }

        const auto* attackEvent = attackData ? attackData->event.c_str() : nullptr;
        if (!attackStarted)
        {
            // A held attack button starts the plain swing, and the engine replaces its
            // attack data with the power attack once the power attack delay passes
            // (observed in game). No attack state edge marks it.
            if (attackPowerResolved || bashing || !attackData
                || !attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack))
            {
                return std::nullopt;
            }
            attackPowerResolved = true;
            playingPowerAttack = true;
            const auto attack = ClassifyAttack(attackData, attackState);
            logs::debug(
                "Animation sync observed local power attack of the playing swing: state={} "
                "normalizedAction=attack/{} direction={} attackEvent={}",
                static_cast<std::underlying_type_t<RE::ATTACK_STATE_ENUM>>(attackState),
                Network::GetAttackActionName(attack.action), Network::GetPowerAttackDirectionName(attack.direction),
                attackEvent ? attackEvent : "<none>");
            return attack;
        }

        const auto attack = ClassifyAttack(attackData, attackState);
        attackPowerResolved = attack.power || attack.action == Network::AttackAction::kBash;
        playingPowerAttack = attack.power;
        logs::debug(
            "Animation sync observed local attack state edge: state={} previousState={} normalizedAction=attack/{} "
            "power={} direction={} attackEvent={} powerAttacking={}",
            static_cast<std::underlying_type_t<RE::ATTACK_STATE_ENUM>>(attackState),
            static_cast<std::underlying_type_t<RE::ATTACK_STATE_ENUM>>(priorAttackState),
            Network::GetAttackActionName(attack.action), attack.power,
            Network::GetPowerAttackDirectionName(attack.direction), attackEvent ? attackEvent : "<none>",
            a_local.player.IsPowerAttacking());
        return attack;
    }

    bool CaptureLocalHandPresentation(const LocalFrame& a_local)
    {
        const auto previous = s_currentHandPresentation;
        const auto current = GetHandPresentation(a_local.player);
        s_currentHandPresentation = current;
        s_unpublishedHandPresentation.bowDrawn |= current.bowDrawn;
        s_unpublishedHandPresentation.castingLeft |= current.castingLeft;
        s_unpublishedHandPresentation.castingRight |= current.castingRight;
        s_unpublishedHandPresentation.castReleasedLeft |= current.castReleasedLeft;
        s_unpublishedHandPresentation.castReleasedRight |= current.castReleasedRight;
        s_unpublishedHandPresentation.dualCasting |= current.dualCasting;
        s_unpublishedHandPresentation.blocking |= current.blocking;
        if (current.castTarget != 0)
        {
            s_unpublishedHandPresentation.castTarget = current.castTarget;
        }
        if (current == previous)
        {
            return false;
        }

        logs::debug(
            "Animation sync observed local hand presentation: bowDrawn={} castingLeft={} castingRight={} "
            "castReleasedLeft={} castReleasedRight={} dualCasting={} blocking={} castTarget={} attackState={}",
            current.bowDrawn, current.castingLeft, current.castingRight, current.castReleasedLeft,
            current.castReleasedRight, current.dualCasting, current.blocking,
            static_cast<unsigned long long>(current.castTarget),
            static_cast<std::underlying_type_t<RE::ATTACK_STATE_ENUM>>(a_local.player.AsActorState()
                    ? a_local.player.AsActorState()->GetAttackState()
                    : RE::ATTACK_STATE_ENUM::kNone));
        return (current.bowDrawn && !previous.bowDrawn) || (current.castingLeft && !previous.castingLeft)
            || (current.castingRight && !previous.castingRight) || (current.blocking && !previous.blocking);
    }

    Multiplayer::HandPresentation SampleLocalHandPresentation()
    {
        // Capture runs earlier in the same pass, so this always includes the current presentation.
        return std::exchange(s_unpublishedHandPresentation, {});
    }

    std::optional<Multiplayer::Offset> SampleLocalAim(const LocalFrame& a_local,
        const Multiplayer::HandPresentation& a_hands, const Multiplayer::VoicePresentation& a_voice,
        const RE::NiPoint3& a_position)
    {
        using CastingSource = RE::MagicSystem::CastingSource;
        // Two hands rarely cast different aimed spells, and then both go at the right one's point.
        const std::array<std::pair<bool, CastingSource>, 3> casts{ { { a_voice.shouting, CastingSource::kOther },
            { a_hands.castingRight, CastingSource::kRightHand }, { a_hands.castingLeft, CastingSource::kLeftHand } } };
        for (const auto& [casting, source] : casts)
        {
            if (const auto point = casting ? AimCapture::FindStrikePoint(a_local.player, source) : std::nullopt)
            {
                const auto offset = *point - a_position;
                return Multiplayer::Offset{ .x = offset.x, .y = offset.y, .z = offset.z };
            }
        }
        return std::nullopt;
    }

    void QueueLocalAttacks(std::optional<Network::Attack> a_capturedAttack, bool a_graphEpochChanged)
    {
        if (a_graphEpochChanged)
        {
            // An input from the previous graph cannot be attached to a checkpoint from this new epoch.
            s_pendingAttacks.clear();
        }
        if (a_capturedAttack && s_pendingAttacks.size() < kMaximumQueuedAnimationActions)
        {
            s_pendingAttacks.push_back(*a_capturedAttack);
        }
    }

    void QueueLocalShots(bool a_graphEpochChanged, float a_delta)
    {
        if (a_graphEpochChanged)
        {
            s_pendingShots.clear();
        }
        ShotCapture::TakePlayerShots(s_pendingShots, a_delta);
        if (!PartySync::IsInParty())
        {
            // Only party members' stand-ins launch them.
            s_pendingShots.clear();
        }
    }

    void DiscardLocalCombat()
    {
        s_pendingAttacks.clear();
        s_pendingShots.clear();
        ShotCapture::DiscardPlayerShots();
        s_unpublishedHandPresentation = s_currentHandPresentation;
    }

    void PublishLocalAttacks(const Network::PlayerTransform& a_checkpoint)
    {
        if (a_checkpoint.furniture.IsEmpty() && a_checkpoint.animationState.weaponDrawn)
        {
            for (const auto& shot : s_pendingShots)
            {
                Network::PublishLocalShotAction(shot, a_checkpoint.graphEpoch, a_checkpoint.sequence);
            }
        }
        s_pendingShots.clear();
        if (!a_checkpoint.furniture.IsEmpty())
        {
            s_pendingAttacks.clear();
        }
        else if (a_checkpoint.animationState.weaponDrawn)
        {
            for (const auto& attack : s_pendingAttacks)
            {
                Network::PublishLocalAttack(attack, a_checkpoint.graphEpoch, a_checkpoint.sequence);
            }
            s_pendingAttacks.clear();
        }
    }

    void OnCheckpointPlayed(RemoteState& a_state, const CheckpointUpdate& a_update)
    {
        if (!a_update.inserted && a_update.previous.graphEpoch != a_update.checkpoint.graphEpoch)
        {
            const auto newEpoch = a_update.checkpoint.graphEpoch;
            const auto removed
                = std::erase_if(a_state.pendingAnimationActions, [newEpoch](const PendingAnimationAction& a_pending) {
                      return a_pending.action.graphEpoch != newEpoch;
                  });
            if (removed != 0)
            {
                logs::debug(
                    "Animation sync rejected queued actions at graph-epoch boundary: player={} graphEpoch={} "
                    "rejected={}",
                    a_update.playerID, static_cast<unsigned long long>(newEpoch), removed);
            }
            std::erase_if(a_state.pendingShots,
                [newEpoch](const PendingShot& a_pending) { return a_pending.action.graphEpoch != newEpoch; });
        }
        if (!a_update.checkpoint.furniture.IsEmpty())
        {
            a_state.pendingShots.clear();
        }
        if (const auto& furniture = a_update.checkpoint.furniture;
            !furniture.IsEmpty() && !a_state.pendingAnimationActions.empty())
        {
            logs::debug(
                "Animation sync discarded queued attacks at furniture checkpoint: player={} furniture={}|{:06X} "
                "rejected={}",
                a_update.playerID, furniture.plugin, furniture.localFormID, a_state.pendingAnimationActions.size());
            a_state.pendingAnimationActions.clear();
        }
    }

    void AcceptRemoteAction(
        RemoteState* a_state, const Network::PlayerTransform* a_checkpoint, Network::AnimationAction&& a_action)
    {
        if (!a_state || !a_checkpoint || a_action.graphEpoch < a_checkpoint->graphEpoch
            || !a_checkpoint->furniture.IsEmpty())
        {
            logs::debug(
                "Animation sync rejected action without a compatible checkpoint: player={} actionSequence={} "
                "graphEpoch={}",
                a_action.playerID, static_cast<unsigned long long>(a_action.actionSequence),
                static_cast<unsigned long long>(a_action.graphEpoch));
            return;
        }
        if (a_action.shot)
        {
            if (a_state->pendingShots.size() >= kMaximumQueuedShots)
            {
                a_state->pendingShots.pop_front();
            }
            a_state->pendingShots.push_back(PendingShot{ .action = std::move(a_action) });
            return;
        }
        if (a_state->pendingAnimationActions.size() >= kMaximumQueuedAnimationActions)
        {
            logs::warn("Animation sync rejected action because the bounded queue is full: player={} actionSequence={}",
                a_action.playerID, static_cast<unsigned long long>(a_action.actionSequence));
            return;
        }
        a_state->pendingAnimationActions.push_back(PendingAnimationAction{ .action = std::move(a_action) });
    }

    void AgeRemoteActions(const RemoteFrame& a_remote, RemoteState& a_state, float a_delta)
    {
        for (auto& pending : a_state.pendingAnimationActions)
        {
            pending.age += FrameTime::Clamp(a_delta);
            if (pending.action.checkpointSequence <= a_remote.checkpoint.sequence)
            {
                pending.dueElapsed += FrameTime::Clamp(a_delta);
            }
            if (pending.dispatchAttempts != 0)
            {
                pending.retryElapsed += FrameTime::Clamp(a_delta);
            }
        }
        while (!a_state.pendingAnimationActions.empty()
            && a_state.pendingAnimationActions.front().age >= kAnimationActionTimeoutSeconds)
        {
            logs::warn("Animation sync timed out queued attack: player={} actionSequence={} graphEpoch={}",
                a_remote.playerID,
                static_cast<unsigned long long>(a_state.pendingAnimationActions.front().action.actionSequence),
                static_cast<unsigned long long>(a_state.pendingAnimationActions.front().action.graphEpoch));
            a_state.pendingAnimationActions.pop_front();
        }
        for (auto& pending : a_state.pendingShots)
        {
            pending.age += FrameTime::Clamp(a_delta);
        }
        while (!a_state.pendingShots.empty() && a_state.pendingShots.front().age >= kAnimationActionTimeoutSeconds)
        {
            a_state.pendingShots.pop_front();
        }
    }

    void ClearRemoteActions(RemoteState& a_state)
    {
        a_state.pendingAnimationActions.clear();
        a_state.pendingShots.clear();
        a_state.attackSpeedScale = 1.0F;
    }

    void ClearRemoteActions(RemoteState& a_state, RemoteActor& a_actor)
    {
        // The actor stays registered, so its weapon speed must return to Skyrim's.
        ClearRemoteActions(a_state);
        ArrowPresentation::Clear(a_actor);
        ActorRegistry::SetAttackSpeedScale(a_actor, 1.0F);
    }

    bool HasQueuedActions(const RemoteState& a_state)
    {
        return !a_state.pendingAnimationActions.empty();
    }

    void SyncCombat(const RemoteFrame& a_remote, RemoteState& a_state, RemoteActor& a_actor, bool a_handsSettled)
    {
        PROFILE_FUNCTION();
        const bool playing = AttackDispatch::IsPlaying(a_actor);
        UpdateAttackCatchUp(a_remote, a_state, a_actor, playing);
        if (a_state.pendingAnimationActions.empty())
        {
            return;
        }
        if (!playing && a_state.pendingAnimationActions.size() >= 2)
        {
            const auto& plain = a_state.pendingAnimationActions[0].action;
            const auto& power = a_state.pendingAnimationActions[1].action;
            if (!plain.attack.power && plain.attack.action != Network::AttackAction::kBash && power.attack.power
                && power.attack.action == plain.attack.action && power.graphEpoch == plain.graphEpoch)
            {
                logs::debug(
                    "Animation sync merged queued attack into its power attack: player={} action={} "
                    "actionSequence={} powerActionSequence={}",
                    a_remote.playerID, Network::GetAttackActionName(plain.attack.action),
                    static_cast<unsigned long long>(plain.actionSequence),
                    static_cast<unsigned long long>(power.actionSequence));
                a_state.pendingAnimationActions.pop_front();
            }
        }
        auto& pending = a_state.pendingAnimationActions.front();
        const auto& action = pending.action;
        const bool poweringUp = playing && AttackDispatch::CanPowerUp(a_actor, action.attack);
        const bool chaining = playing && !poweringUp;
        if (chaining && !AttackDispatch::CanChain(a_actor, action.attack))
        {
            return;
        }

        if (action.graphEpoch != a_remote.checkpoint.graphEpoch
            || action.checkpointSequence > a_remote.checkpoint.sequence || a_remote.checkpoint.animationState.jumping
            || !a_remote.checkpoint.furniture.IsEmpty() || !a_remote.checkpoint.animationState.weaponDrawn
            || !a_handsSettled || (!playing && !AttackDispatch::CanStart(a_actor, action.attack)))
        {
            return;
        }

        const bool accepted = AttackDispatch::Dispatch(a_actor, action.attack);
        if (!accepted && chaining)
        {
            // A closed combo window is not a rejection; the attack starts once the playing one completes.
            return;
        }
        ++pending.dispatchAttempts;
        if (accepted)
        {
            logs::debug(
                "Animation sync processed attack: player={} actor={:08X} action={} power={} direction={} "
                "actionSequence={} graphEpoch={} checkpointSequence={} poweredUp={} chained={} queued={}",
                a_remote.playerID, a_actor.handle.native_handle(), Network::GetAttackActionName(action.attack.action),
                action.attack.power, Network::GetPowerAttackDirectionName(action.attack.direction),
                static_cast<unsigned long long>(action.actionSequence),
                static_cast<unsigned long long>(action.graphEpoch),
                static_cast<unsigned long long>(action.checkpointSequence), poweringUp, chaining,
                a_state.pendingAnimationActions.size() - 1);
            a_state.pendingAnimationActions.pop_front();
        }
        else if (pending.dispatchAttempts >= kMaximumAnimationActionAttempts
            && pending.retryElapsed >= kMinimumAnimationActionRetrySeconds)
        {
            logs::warn(
                "Animation sync rejected attack after bounded retries: player={} actor={:08X} action={} power={} "
                "actionSequence={} attempts={} retrySeconds={:.3f}",
                a_remote.playerID, a_actor.handle.native_handle(), Network::GetAttackActionName(action.attack.action),
                action.attack.power, static_cast<unsigned long long>(action.actionSequence), pending.dispatchAttempts,
                pending.retryElapsed);
            a_state.pendingAnimationActions.pop_front();
        }
    }

    void SyncHandPresentation(const RemoteFrame& a_remote, RemoteActor& a_actor, bool a_handsSettled, float a_delta)
    {
        PROFILE_FUNCTION();
        const auto& checkpoint = a_remote.checkpoint;
        const auto& target = checkpoint.handPresentation;
        ActorRegistry::SetCastTarget(a_actor, ResolveCastTarget(target.castTarget));
        const bool stanceAllows = checkpoint.animationState.weaponDrawn && !checkpoint.animationState.jumping
            && checkpoint.furniture.IsEmpty();
        const bool mayStart = a_handsSettled && !AttackDispatch::IsPlaying(a_actor);

        // A bash plays from the held block, so the block only waits for other attacks to
        // start, never to be held.
        HandPresentation::ApplyBlock(a_actor, stanceAllows && target.blocking, mayStart, a_delta);
        HandPresentation::ApplyBowDraw(a_actor, stanceAllows && target.bowDrawn, mayStart, a_delta);
        for (const bool leftHand : { true, false })
        {
            const bool casting = stanceAllows && target.IsCasting(leftHand);
            HandPresentation::ApplySpellCast(a_actor,
                HandPresentation::CastRequest{ .leftHand = leftHand,
                    .casting = casting,
                    .released = casting && target.IsCastReleased(leftHand),
                    .dual = casting && leftHand && target.dualCasting },
                mayStart, a_delta);
        }
    }

    void SyncShots(const RemoteFrame& a_remote, RemoteState& a_state, RemoteActor& a_actor, float a_delta)
    {
        PROFILE_FUNCTION();
        if (!a_actor.partyMember)
        {
            // Outside a party a peer's shots launch nothing.
            a_state.pendingShots.clear();
            return;
        }
        while (!a_state.pendingShots.empty()
            && a_state.pendingShots.front().action.checkpointSequence <= a_remote.checkpoint.sequence)
        {
            if (a_actor.ready)
            {
                ArrowPresentation::QueueShot(a_actor, *a_state.pendingShots.front().action.shot);
            }
            a_state.pendingShots.pop_front();
        }
        ArrowPresentation::Update(a_actor, a_delta);
    }
}
