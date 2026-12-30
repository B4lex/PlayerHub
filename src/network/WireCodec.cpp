#include "network/WireCodec.h"

#include <pb_decode.h>
#include <pb_encode.h>
#include <playerhub/v1/messages.pb.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <type_traits>
#include <utility>

namespace Network::Wire
{
    namespace
    {
        static_assert(CheckpointFlags::kGrounded
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_GROUNDED));
        static_assert(CheckpointFlags::kWeaponDrawn
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_WEAPON_DRAWN));
        static_assert(CheckpointFlags::kJumping
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_JUMPING));
        static_assert(CheckpointFlags::kBlocking
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_BLOCKING));
        static_assert(CheckpointFlags::kBowDrawn
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_BOW_DRAWN));
        static_assert(CheckpointFlags::kCastingLeft
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_CASTING_LEFT));
        static_assert(CheckpointFlags::kCastingRight
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_CASTING_RIGHT));
        static_assert(CheckpointFlags::kSwimming
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SWIMMING));
        static_assert(CheckpointFlags::kMounted
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_MOUNTED));
        static_assert(
            CheckpointFlags::kDead == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_DEAD));
        static_assert(CheckpointFlags::kLevitating
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_LEVITATING));
        static_assert(CheckpointFlags::kMistForm
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_MIST_FORM));
        static_assert(
            CheckpointFlags::kBats == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_BATS));
        static_assert(CheckpointFlags::kCastReleasedLeft
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_LEFT));
        static_assert(CheckpointFlags::kCastReleasedRight
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_RIGHT));
        static_assert(CheckpointFlags::kDualCasting
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_DUAL_CASTING));
        static_assert(CheckpointFlags::kShouting
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SHOUTING));
        static_assert(CheckpointFlags::kShoutReleased
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SHOUT_RELEASED));
        static_assert(CheckpointFlags::kShoutTwoWords
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SHOUT_TWO_WORDS));
        static_assert(CheckpointFlags::kShoutThreeWords
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SHOUT_THREE_WORDS));
        static_assert(CheckpointFlags::kShoutFailed
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_SHOUT_FAILED));
        static_assert(CheckpointFlags::kFlyingMount
            == static_cast<std::uint32_t>(playerhub_v1_CheckpointFlag_CHECKPOINT_FLAG_FLYING_MOUNT));
        static_assert(std::to_underlying(Multiplayer::kLastRosterKind) == playerhub_v1_RosterKind_ROSTER_KIND_COMPANIONS);
        static_assert(Multiplayer::SharedActorFlags::kSneaking
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_SNEAKING));
        static_assert(Multiplayer::SharedActorFlags::kCastingLeft
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_LEFT));
        static_assert(Multiplayer::SharedActorFlags::kCastReleasedRight
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_RIGHT));
        static_assert(Multiplayer::SharedActorFlags::kDualCasting
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_DUAL_CASTING));
        static_assert(Multiplayer::SharedActorFlags::kShouting
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING));
        static_assert(Multiplayer::SharedActorFlags::kShoutTwoWords
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_TWO_WORDS));
        static_assert(Multiplayer::SharedActorFlags::kShoutFailed
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_FAILED));
        static_assert(Multiplayer::SharedActorFlags::kGhost
            == static_cast<std::uint32_t>(playerhub_v1_SharedActorFlag_SHARED_ACTOR_FLAG_GHOST));
        static_assert(static_cast<int>(Multiplayer::kMaximumFlyState) == playerhub_v1_FlyState_FLY_STATE_ACTION);
        static_assert(static_cast<int>(Multiplayer::FlyState::kHovering) == playerhub_v1_FlyState_FLY_STATE_HOVERING);
        static_assert(static_cast<int>(Multiplayer::kMaximumWingState) == playerhub_v1_WingState_WING_STATE_FEATHERING);
        static_assert(static_cast<int>(Multiplayer::WingState::kGliding) == playerhub_v1_WingState_WING_STATE_GLIDING);
        static_assert(static_cast<int>(Multiplayer::ChatRejection::kNotInParty)
            == playerhub_v1_ChatRejection_CHAT_REJECTION_NOT_IN_PARTY);
        static_assert(static_cast<int>(Multiplayer::PartyInviteCloseReason::kDisconnected)
            == playerhub_v1_PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DISCONNECTED);
        static_assert(static_cast<int>(Multiplayer::PartyChange::kDisbanded)
            == playerhub_v1_PartyChange_PARTY_CHANGE_DISBANDED);
        static_assert(Multiplayer::kMaximumPartyMembers
            == sizeof(playerhub_v1_PartyState::members) / sizeof(playerhub_v1_PartyMember));
        static_assert(static_cast<int>(Multiplayer::FriendlyFire::kOn) == playerhub_v1_FriendlyFire_FRIENDLY_FIRE_ON);
        static_assert(static_cast<int>(Multiplayer::HitKind::kHeal) == playerhub_v1_HitKind_HIT_KIND_HEAL);
        static_assert(static_cast<int>(Multiplayer::HitEffectType::kHealth)
            == playerhub_v1_HitEffectType_HIT_EFFECT_TYPE_HEALTH);
        static_assert(Multiplayer::HitFlags::kPowerAttack == playerhub_v1_HitFlag_HIT_FLAG_POWER_ATTACK);
        static_assert(Multiplayer::HitFlags::kLeftHand == playerhub_v1_HitFlag_HIT_FLAG_LEFT_HAND);
        static_assert(Multiplayer::HitFlags::kTimedBash == playerhub_v1_HitFlag_HIT_FLAG_TIMED_BASH);
        static_assert(Multiplayer::HitFlags::kCritical == playerhub_v1_HitFlag_HIT_FLAG_CRITICAL);
        static_assert(Multiplayer::HitFlags::kSneak == playerhub_v1_HitFlag_HIT_FLAG_SNEAK);
        static_assert(Multiplayer::kMaximumHitEffects
            == sizeof(playerhub_v1_Hit::effects) / sizeof(playerhub_v1_HitEffect));
        static_assert(Multiplayer::kMaximumHitItems == sizeof(playerhub_v1_Hit::items) / sizeof(playerhub_v1_HitItem));
        static_assert(Multiplayer::kMaximumItemEffects
            == sizeof(playerhub_v1_HitItem::effects) / sizeof(playerhub_v1_ItemEffect));
        static_assert(Multiplayer::PlayerEffects::kMaximumEffects
            == sizeof(playerhub_v1_Effects::effects) / sizeof(playerhub_v1_ActiveEffect));
        static_assert(Multiplayer::PlayerEffects::kMaximumEffects
            == sizeof(playerhub_v1_SharedActorInfo::effects) / sizeof(playerhub_v1_ActiveEffect));

        // The generated ClientMessage union is large, so the envelope is written by hand.
        std::string EncodeClientMessage(pb_size_t a_tag, const pb_msgdesc_t* a_fields, const void* a_value)
        {
            pb_ostream_t sizing = PB_OSTREAM_SIZING;
            if (!pb_encode_tag(&sizing, PB_WT_STRING, a_tag) || !pb_encode_submessage(&sizing, a_fields, a_value))
            {
                return {};
            }
            std::string buffer(sizing.bytes_written, '\0');
            pb_ostream_t stream = pb_ostream_from_buffer(reinterpret_cast<pb_byte_t*>(buffer.data()), buffer.size());
            if (!pb_encode_tag(&stream, PB_WT_STRING, a_tag) || !pb_encode_submessage(&stream, a_fields, a_value))
            {
                return {};
            }
            return buffer;
        }

        template <std::size_t N>
        bool CopyString(char (&a_target)[N], std::string_view a_source)
        {
            if (a_source.size() >= N)
            {
                return false;
            }
            std::memcpy(a_target, a_source.data(), a_source.size());
            a_target[a_source.size()] = '\0';
            return true;
        }

        bool WriteFormReference(const Multiplayer::FormReference& a_reference, playerhub_v1_FormRef& a_result)
        {
            a_result.form_id = a_reference.localFormID;
            return CopyString(a_result.plugin, a_reference.plugin);
        }

        bool WriteOptionalFormReference(
            const Multiplayer::FormReference& a_reference, bool& a_has, playerhub_v1_FormRef& a_result)
        {
            a_has = !a_reference.IsEmpty();
            return !a_has || WriteFormReference(a_reference, a_result);
        }

        playerhub_v1_Color WriteColor(const Multiplayer::AppearanceColor& a_color)
        {
            return playerhub_v1_Color{ a_color.red, a_color.green, a_color.blue };
        }

        playerhub_v1_HandKind WriteHandKind(Multiplayer::EquipmentHandKind a_kind)
        {
            switch (a_kind)
            {
                case Multiplayer::EquipmentHandKind::kTorch:
                    return playerhub_v1_HandKind_HAND_KIND_TORCH;
                case Multiplayer::EquipmentHandKind::kSpell:
                    return playerhub_v1_HandKind_HAND_KIND_SPELL;
                default:
                    return playerhub_v1_HandKind_HAND_KIND_WEAPON;
            }
        }

        template <std::size_t N>
        bool WriteItemEffects(std::span<const Multiplayer::ItemEffect> a_effects, pb_size_t& a_count,
            playerhub_v1_ItemEffect (&a_result)[N])
        {
            if (a_effects.size() > N)
            {
                return false;
            }
            a_count = static_cast<pb_size_t>(a_effects.size());
            for (std::size_t i = 0; i < a_effects.size(); ++i)
            {
                const auto& effect = a_effects[i];
                auto& result = a_result[i];
                result = playerhub_v1_ItemEffect_init_zero;
                result.has_effect = true;
                result.magnitude = effect.magnitude;
                result.area = effect.area;
                result.duration = effect.duration;
                result.cost = effect.cost;
                if (!WriteFormReference(effect.effect, result.effect))
                {
                    return false;
                }
            }
            return true;
        }

        bool WriteHand(const Multiplayer::EquipmentHand& a_hand, playerhub_v1_Hand& a_result)
        {
            a_result.kind = WriteHandKind(a_hand.kind);
            a_result.weapon_type = a_hand.weaponType;
            return WriteOptionalFormReference(a_hand.form, a_result.has_form, a_result.form)
                && WriteOptionalFormReference(a_hand.castingArt, a_result.has_casting_art, a_result.casting_art)
                && WriteOptionalFormReference(a_hand.castingLight, a_result.has_casting_light, a_result.casting_light)
                && WriteOptionalFormReference(a_hand.enchantment, a_result.has_enchantment, a_result.enchantment);
        }

        bool WriteArmor(const Multiplayer::EquipmentArmor& a_armor, playerhub_v1_Armor& a_result)
        {
            a_result.slot_mask = a_armor.slotMask;
            a_result.has_form = true;
            return WriteFormReference(a_armor.form, a_result.form);
        }

        bool ReadFormReference(const playerhub_v1_FormRef& a_reference, Multiplayer::FormReference& a_result)
        {
            a_result.plugin = a_reference.plugin;
            a_result.localFormID = a_reference.form_id;
            return !a_result.plugin.empty() && Multiplayer::IsValidFormReference(a_result, false);
        }

        bool ReadOptionalFormReference(
            bool a_has, const playerhub_v1_FormRef& a_reference, Multiplayer::FormReference& a_result)
        {
            a_result = {};
            return !a_has || ReadFormReference(a_reference, a_result);
        }

        bool ReadItemEffects(
            const playerhub_v1_ItemEffect* a_effects, pb_size_t a_count, std::vector<Multiplayer::ItemEffect>& a_result)
        {
            a_result.clear();
            for (pb_size_t i = 0; i < a_count; ++i)
            {
                const auto& effect = a_effects[i];
                auto& read = a_result.emplace_back(Multiplayer::ItemEffect{ .magnitude = effect.magnitude,
                    .area = effect.area,
                    .duration = effect.duration,
                    .cost = effect.cost });
                if (!effect.has_effect || !ReadFormReference(effect.effect, read.effect))
                {
                    return false;
                }
            }
            return true;
        }

        bool ReadColor(const playerhub_v1_Color& a_color, Multiplayer::AppearanceColor& a_result)
        {
            if (a_color.r > 0xFF || a_color.g > 0xFF || a_color.b > 0xFF)
            {
                return false;
            }
            a_result = { static_cast<std::uint8_t>(a_color.r), static_cast<std::uint8_t>(a_color.g),
                static_cast<std::uint8_t>(a_color.b) };
            return true;
        }

        bool ReadContext(const playerhub_v1_Context& a_context, CheckpointContext& a_result)
        {
            a_result.graphEpoch = a_context.graph_epoch;
            static_assert(static_cast<int>(Multiplayer::kMaximumShapeshift) == playerhub_v1_Shapeshift_SHAPESHIFT_WEREBEAR);
            if (a_context.shapeshift < playerhub_v1_Shapeshift_SHAPESHIFT_NONE
                || a_context.shapeshift > playerhub_v1_Shapeshift_SHAPESHIFT_WEREBEAR)
            {
                return false;
            }
            a_result.shapeshift = static_cast<Multiplayer::Shapeshift>(a_context.shapeshift);
            const std::string_view idle{ a_context.idle };
            if (!idle.empty()
                && (!Multiplayer::IsValidHeldIdleEvent(idle) || a_context.has_furniture
                    || a_result.shapeshift != Multiplayer::Shapeshift::kNone))
            {
                return false;
            }
            a_result.idle = idle.empty() ? nullptr : std::make_shared<const std::string>(idle);
            return a_result.graphEpoch != 0 && !(a_context.has_interior_cell && a_context.has_worldspace)
                && ReadOptionalFormReference(
                    a_context.has_interior_cell, a_context.interior_cell, a_result.interiorCell)
                && ReadOptionalFormReference(a_context.has_worldspace, a_context.worldspace, a_result.worldspace)
                && ReadOptionalFormReference(a_context.has_location, a_context.location, a_result.location)
                && ReadOptionalFormReference(a_context.has_furniture, a_context.furniture, a_result.furniture);
        }

        QuantizedCheckpoint ReadCheckpoint(const playerhub_v1_Checkpoint& a_checkpoint)
        {
            QuantizedCheckpoint result{ .sequence = a_checkpoint.sequence,
                .x = a_checkpoint.x,
                .y = a_checkpoint.y,
                .z = a_checkpoint.z,
                .heading = a_checkpoint.heading,
                .pitch = a_checkpoint.pitch,
                .lookPitch = a_checkpoint.look_pitch,
                .aim = { .x = a_checkpoint.aim_x, .y = a_checkpoint.aim_y, .z = a_checkpoint.aim_z },
                .castTarget = a_checkpoint.cast_target,
                .speed = a_checkpoint.speed,
                .direction = a_checkpoint.direction,
                .flags = a_checkpoint.flags,
                .time = a_checkpoint.time };
            static_assert(sizeof(a_checkpoint.skeleton.bytes) == kMaximumSkeletonPoseBytes);
            std::copy_n(a_checkpoint.skeleton.bytes, a_checkpoint.skeleton.size, result.skeleton.bytes.begin());
            result.skeleton.size = static_cast<std::uint16_t>(a_checkpoint.skeleton.size);
            static_assert(sizeof(a_checkpoint.face.bytes) == kMaximumFacePoseBytes);
            std::copy_n(a_checkpoint.face.bytes, a_checkpoint.face.size, result.face.bytes.begin());
            result.face.size = static_cast<std::uint8_t>(a_checkpoint.face.size);
            return result;
        }

        std::optional<Multiplayer::Shot> ReadShot(const playerhub_v1_Shot& a_shot)
        {
            const QuantizedOffset origin{ .x = a_shot.origin_x, .y = a_shot.origin_y, .z = a_shot.origin_z };
            if (!Detail::IsValidQuantizedPitch(a_shot.pitch) || a_shot.heading >= kHeadingSteps || a_shot.power == 0
                || a_shot.power > kMaximumQuantizedShotPower || !origin.IsWithin(kMaximumShotOrigin))
            {
                return std::nullopt;
            }
            return Multiplayer::Shot{ .pitch = static_cast<float>(a_shot.pitch) / kPitchScale,
                .heading = DequantizeHeading(a_shot.heading),
                .power = static_cast<float>(a_shot.power) / static_cast<float>(kMaximumQuantizedShotPower),
                .origin = Dequantize(origin) };
        }

        playerhub_v1_Shot WriteShot(const Multiplayer::Shot& a_shot)
        {
            const auto origin = Quantize(a_shot.origin).Clamped(kMaximumShotOrigin);
            return playerhub_v1_Shot{ .pitch = Detail::QuantizePitch(a_shot.pitch),
                .heading = QuantizeHeading(a_shot.heading),
                .power = QuantizeShotPower(a_shot.power),
                .origin_x = origin.x,
                .origin_y = origin.y,
                .origin_z = origin.z };
        }

        std::expected<AnimationAction, std::string> ReadAction(
            Multiplayer::PeerSlot a_slot, const playerhub_v1_Action& a_action)
        {
            AnimationAction result{ .playerID = a_slot,
                .actionSequence = a_action.action_sequence,
                .graphEpoch = a_action.graph_epoch,
                .checkpointSequence = a_action.checkpoint_sequence };
            if (result.actionSequence == 0 || result.graphEpoch == 0 || result.checkpointSequence == 0)
            {
                return std::unexpected("action sequences");
            }
            if (a_action.which_kind == playerhub_v1_Action_beast_tag)
            {
                static_assert(static_cast<int>(Multiplayer::BeastAction::kVampireLordCastInterruptRight)
                    == playerhub_v1_BeastAction_BEAST_ACTION_VAMPIRE_LORD_CAST_INTERRUPT_RIGHT);
                const auto value = static_cast<std::uint32_t>(a_action.kind.beast);
                if (Multiplayer::GetBeastActionGraph(value) == Multiplayer::Shapeshift::kNone)
                {
                    return std::unexpected("beast action");
                }
                result.beast = static_cast<Multiplayer::BeastAction>(value);
                return result;
            }
            if (a_action.which_kind == playerhub_v1_Action_idle_tag)
            {
                const std::string_view idle{ a_action.kind.idle };
                if (!Multiplayer::IsValidIdleActionEvent(idle))
                {
                    return std::unexpected("idle");
                }
                result.idle = std::make_shared<const std::string>(idle);
                return result;
            }
            if (a_action.which_kind == playerhub_v1_Action_power_tag)
            {
                if (!ReadFormReference(a_action.kind.power, result.power))
                {
                    return std::unexpected("power");
                }
                return result;
            }
            if (a_action.which_kind == playerhub_v1_Action_shot_tag)
            {
                result.shot = ReadShot(a_action.kind.shot);
                if (!result.shot)
                {
                    return std::unexpected("shot");
                }
                return result;
            }
            if (a_action.which_kind != playerhub_v1_Action_attack_tag)
            {
                return std::unexpected("action kind");
            }
            const auto& attack = a_action.kind.attack;
            switch (attack.action)
            {
                case playerhub_v1_AttackAction_ATTACK_ACTION_NORMAL:
                    result.attack.action = AttackAction::kNormal;
                    break;
                case playerhub_v1_AttackAction_ATTACK_ACTION_LEFT:
                    result.attack.action = AttackAction::kLeft;
                    break;
                case playerhub_v1_AttackAction_ATTACK_ACTION_DUAL:
                    result.attack.action = AttackAction::kDual;
                    break;
                case playerhub_v1_AttackAction_ATTACK_ACTION_BASH:
                    result.attack.action = AttackAction::kBash;
                    break;
                default:
                    return std::unexpected("action");
            }
            const auto direction = static_cast<int>(attack.direction);
            if (direction > playerhub_v1_PowerDirection_POWER_DIRECTION_RIGHT || direction < 0)
            {
                return std::unexpected("direction");
            }
            result.attack.power = direction != playerhub_v1_PowerDirection_POWER_DIRECTION_NONE;
            if (result.attack.power)
            {
                result.attack.direction = static_cast<PowerAttackDirection>(
                    direction - playerhub_v1_PowerDirection_POWER_DIRECTION_STANDING);
            }
            return result;
        }

        bool ReadDefaultFace(const playerhub_v1_DefaultFace& a_face, Multiplayer::AppearanceDefaultFace& a_result)
        {
            using Multiplayer::AppearanceDefaultFace;
            a_result.female = a_face.female;
            for (pb_size_t i = 0; i < a_face.head_parts_count; ++i)
            {
                const auto& part = a_face.head_parts[i];
                auto& result = a_result.headParts.emplace_back();
                if (!part.has_form || !ReadFormReference(part.form, result.form))
                {
                    return false;
                }
                result.type = part.type;
            }
            if (a_face.has_hair_color && !ReadColor(a_face.hair_color, a_result.hairColor.emplace()))
            {
                return false;
            }
            if (!ReadOptionalFormReference(a_face.has_face_details, a_face.face_details, a_result.faceDetails)
                || !a_face.has_body_tint || !ReadColor(a_face.body_tint, a_result.bodyTint)
                || a_face.face_morphs_count != AppearanceDefaultFace::kFaceMorphCount
                || a_face.face_parts_count != AppearanceDefaultFace::kFacePartCount)
            {
                return false;
            }
            std::copy_n(a_face.face_morphs, AppearanceDefaultFace::kFaceMorphCount, a_result.faceMorphs.begin());
            for (std::size_t i = 0; i < AppearanceDefaultFace::kFacePartCount; ++i)
            {
                a_result.faceParts[i] = Multiplayer::ClampFacePart(a_face.face_parts[i]);
            }
            for (pb_size_t i = 0; i < a_face.tints_count; ++i)
            {
                const auto& tint = a_face.tints[i];
                auto& result = a_result.tints.emplace_back();
                if (tint.index > (std::numeric_limits<std::uint16_t>::max)()
                    || tint.type > Multiplayer::PlayerAppearance::kMaximumTintType || !tint.has_color
                    || !ReadColor(tint.color, result.color) || tint.texture[0] != '\0')
                {
                    return false;
                }
                result.index = static_cast<std::uint16_t>(tint.index);
                result.type = static_cast<std::uint8_t>(tint.type);
                result.alpha = tint.alpha;
            }
            return Multiplayer::IsValidDefaultFace(a_result);
        }

        bool WriteDefaultFace(const Multiplayer::AppearanceDefaultFace& a_face, playerhub_v1_DefaultFace& a_result)
        {
            using Multiplayer::AppearanceDefaultFace;
            static_assert(std::extent_v<decltype(playerhub_v1_DefaultFace::head_parts)> >= AppearanceDefaultFace::kMaximumHeadParts);
            static_assert(std::extent_v<decltype(playerhub_v1_DefaultFace::tints)> >= AppearanceDefaultFace::kMaximumTints);
            if (a_face.headParts.size() > AppearanceDefaultFace::kMaximumHeadParts
                || a_face.tints.size() > AppearanceDefaultFace::kMaximumTints)
            {
                return false;
            }
            a_result = playerhub_v1_DefaultFace_init_zero;
            a_result.female = a_face.female;
            bool written = WriteOptionalFormReference(a_face.faceDetails, a_result.has_face_details, a_result.face_details);
            for (const auto& headPart : a_face.headParts)
            {
                auto& part = a_result.head_parts[a_result.head_parts_count++];
                part.has_form = true;
                part.type = headPart.type;
                written = written && WriteFormReference(headPart.form, part.form);
            }
            if (a_face.hairColor)
            {
                a_result.has_hair_color = true;
                a_result.hair_color = WriteColor(*a_face.hairColor);
            }
            a_result.has_body_tint = true;
            a_result.body_tint = WriteColor(a_face.bodyTint);
            a_result.face_morphs_count = AppearanceDefaultFace::kFaceMorphCount;
            std::ranges::copy(a_face.faceMorphs, a_result.face_morphs);
            a_result.face_parts_count = AppearanceDefaultFace::kFacePartCount;
            std::ranges::copy(a_face.faceParts, a_result.face_parts);
            for (const auto& tint : a_face.tints)
            {
                auto& result = a_result.tints[a_result.tints_count++];
                result.index = tint.index;
                result.type = tint.type;
                result.has_color = true;
                result.color = WriteColor(tint.color);
                result.alpha = tint.alpha;
            }
            return written;
        }

        // A body morph or face slider list: Message is its nanopb element, Value the plain one.
        template <class Message, class Value>
        bool EncodeNamedValues(pb_ostream_t* a_stream, const pb_field_t* a_field, const std::vector<Value>& a_values,
            const pb_msgdesc_t* a_fields)
        {
            static_assert(std::extent_v<decltype(Message::name)> > Value::kMaximumNameLength);
            for (const auto& entry : a_values)
            {
                Message result{};
                result.value = entry.value;
                if (!CopyString(result.name, entry.name) || !pb_encode_tag_for_field(a_stream, a_field)
                    || !pb_encode_submessage(a_stream, a_fields, &result))
                {
                    return false;
                }
            }
            return true;
        }

        // The arg is a std::vector<Multiplayer::AppearanceBodyMorph>.
        bool EncodeBodyMorphs(pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg)
        {
            return EncodeNamedValues<playerhub_v1_BodyMorph>(a_stream, a_field,
                *static_cast<const std::vector<Multiplayer::AppearanceBodyMorph>*>(*a_arg),
                playerhub_v1_BodyMorph_fields);
        }

        // The arg is a std::vector<Multiplayer::AppearanceFaceSlider>.
        bool EncodeFaceSliders(pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg)
        {
            return EncodeNamedValues<playerhub_v1_FaceSlider>(a_stream, a_field,
                *static_cast<const std::vector<Multiplayer::AppearanceFaceSlider>*>(*a_arg),
                playerhub_v1_FaceSlider_fields);
        }

        // The callback fields as the decoder collected them. a_defaultFace is null
        // without one; an overflow flag is set when more than a list's maximum arrived.
        struct AppearanceCallbackFields
        {
            const playerhub_v1_DefaultFace* defaultFace{ nullptr };
            std::span<const Multiplayer::AppearanceBodyMorph> bodyMorphs;
            bool bodyMorphsOverflow{ false };
            std::span<const Multiplayer::AppearanceFaceSlider> faceSliders;
            bool faceSlidersOverflow{ false };
        };

        const char* ReadAppearance(const playerhub_v1_Appearance& a_appearance,
            const AppearanceCallbackFields& a_callbacks, Multiplayer::PlayerAppearance& a_result)
        {
            using Multiplayer::PlayerAppearance;
            a_result.revision = a_appearance.revision;
            a_result.name = a_appearance.name;
            if (a_appearance.level > (std::numeric_limits<std::uint16_t>::max)())
            {
                return "level";
            }
            a_result.level = static_cast<std::uint16_t>(a_appearance.level);
            if (!a_appearance.has_race || !ReadFormReference(a_appearance.race, a_result.race))
            {
                return "race";
            }
            a_result.female = a_appearance.female;
            a_result.weight = a_appearance.weight;
            a_result.height = a_appearance.height;

            a_result.headParts.clear();
            if (a_appearance.head_parts_count > PlayerAppearance::kMaximumHeadParts)
            {
                return "headParts";
            }
            for (pb_size_t i = 0; i < a_appearance.head_parts_count; ++i)
            {
                const auto& part = a_appearance.head_parts[i];
                auto& result = a_result.headParts.emplace_back();
                if (!part.has_form || !ReadFormReference(part.form, result.form))
                {
                    return "headParts";
                }
                result.type = part.type;
            }

            a_result.hairColor.reset();
            if (a_appearance.has_hair_color && !ReadColor(a_appearance.hair_color, a_result.hairColor.emplace()))
            {
                return "hairColor";
            }
            if (!ReadOptionalFormReference(a_appearance.has_face_details, a_appearance.face_details, a_result.faceDetails))
            {
                return "faceDetails";
            }
            if (!a_appearance.has_body_tint || !ReadColor(a_appearance.body_tint, a_result.bodyTint))
            {
                return "bodyTint";
            }
            if (a_appearance.face_morphs_count != PlayerAppearance::kFaceMorphCount)
            {
                return "faceMorphs";
            }
            std::copy_n(a_appearance.face_morphs, PlayerAppearance::kFaceMorphCount, a_result.faceMorphs.begin());
            if (a_appearance.face_parts_count != PlayerAppearance::kFacePartCount)
            {
                return "faceParts";
            }
            for (std::size_t i = 0; i < PlayerAppearance::kFacePartCount; ++i)
            {
                a_result.faceParts[i] = Multiplayer::ClampFacePart(a_appearance.face_parts[i]);
            }

            a_result.tints.clear();
            for (pb_size_t i = 0; i < a_appearance.tints_count; ++i)
            {
                const auto& tint = a_appearance.tints[i];
                auto& result = a_result.tints.emplace_back();
                if (tint.index > (std::numeric_limits<std::uint16_t>::max)() || tint.type > PlayerAppearance::kMaximumTintType
                    || !tint.has_color || !ReadColor(tint.color, result.color))
                {
                    return "tints";
                }
                result.index = static_cast<std::uint16_t>(tint.index);
                result.type = static_cast<std::uint8_t>(tint.type);
                result.alpha = tint.alpha;
                result.texture = tint.texture;
            }

            a_result.overlays.clear();
            for (pb_size_t i = 0; i < a_appearance.overlays_count; ++i)
            {
                const auto& overlay = a_appearance.overlays[i];
                auto& result = a_result.overlays.emplace_back();
                if (overlay.area < playerhub_v1_OverlayArea_OVERLAY_AREA_BODY
                    || overlay.area > playerhub_v1_OverlayArea_OVERLAY_AREA_FACE || !overlay.has_color
                    || !ReadColor(overlay.color, result.color) || !overlay.has_glow_color
                    || !ReadColor(overlay.glow_color, result.glowColor))
                {
                    return "overlays";
                }
                result.area = static_cast<Multiplayer::OverlayArea>(overlay.area);
                result.texture = overlay.texture;
                result.alpha = overlay.alpha;
                result.glowStrength = overlay.glow_strength;
            }

            a_result.defaultRace.reset();
            if (a_appearance.has_default_race && !ReadFormReference(a_appearance.default_race, a_result.defaultRace.emplace()))
            {
                return "defaultRace";
            }
            a_result.defaultFace.reset();
            if (a_callbacks.defaultFace && !ReadDefaultFace(*a_callbacks.defaultFace, a_result.defaultFace.emplace()))
            {
                return "defaultFace";
            }
            a_result.bodyMorphs.assign(a_callbacks.bodyMorphs.begin(), a_callbacks.bodyMorphs.end());
            if (a_callbacks.bodyMorphsOverflow || !Multiplayer::IsValidBodyMorphs(a_result.bodyMorphs))
            {
                return "bodyMorphs";
            }
            a_result.faceSliders.assign(a_callbacks.faceSliders.begin(), a_callbacks.faceSliders.end());
            if (a_callbacks.faceSlidersOverflow || !Multiplayer::IsValidFaceSliders(a_result.faceSliders))
            {
                return "faceSliders";
            }
            return Multiplayer::IsValidAppearance(a_result) ? nullptr : "value ranges";
        }

        bool ReadHand(const playerhub_v1_Hand& a_hand, Multiplayer::EquipmentHand& a_result)
        {
            switch (a_hand.kind)
            {
                case playerhub_v1_HandKind_HAND_KIND_WEAPON:
                    a_result.kind = Multiplayer::EquipmentHandKind::kWeapon;
                    break;
                case playerhub_v1_HandKind_HAND_KIND_TORCH:
                    a_result.kind = Multiplayer::EquipmentHandKind::kTorch;
                    break;
                case playerhub_v1_HandKind_HAND_KIND_SPELL:
                    a_result.kind = Multiplayer::EquipmentHandKind::kSpell;
                    break;
                default:
                    return false;
            }
            if (a_hand.weapon_type > (std::numeric_limits<std::uint8_t>::max)())
            {
                return false;
            }
            a_result.weaponType = static_cast<std::uint8_t>(a_hand.weapon_type);
            return ReadOptionalFormReference(a_hand.has_form, a_hand.form, a_result.form)
                && ReadOptionalFormReference(a_hand.has_casting_art, a_hand.casting_art, a_result.castingArt)
                && ReadOptionalFormReference(a_hand.has_casting_light, a_hand.casting_light, a_result.castingLight)
                && ReadOptionalFormReference(a_hand.has_enchantment, a_hand.enchantment, a_result.enchantment);
        }

        bool ReadArmor(const playerhub_v1_Armor& a_armor, Multiplayer::EquipmentArmor& a_result)
        {
            a_result.slotMask = a_armor.slot_mask;
            return a_armor.has_form && ReadFormReference(a_armor.form, a_result.form);
        }

        const char* ReadEquipment(const playerhub_v1_Equipment& a_equipment, Multiplayer::PlayerEquipment& a_result)
        {
            a_result.revision = a_equipment.revision;
            a_result.armor.clear();
            for (pb_size_t i = 0; i < a_equipment.armor_count; ++i)
            {
                if (!ReadArmor(a_equipment.armor[i], a_result.armor.emplace_back()))
                {
                    return "armor";
                }
            }
            a_result.rightHand.reset();
            if (a_equipment.has_right_hand && !ReadHand(a_equipment.right_hand, a_result.rightHand.emplace()))
            {
                return "rightHand";
            }
            a_result.leftHand.reset();
            if (a_equipment.has_left_hand && !ReadHand(a_equipment.left_hand, a_result.leftHand.emplace()))
            {
                return "leftHand";
            }
            if (!ReadOptionalFormReference(a_equipment.has_ammo, a_equipment.ammo, a_result.ammo))
            {
                return "ammo";
            }
            if (!ReadOptionalFormReference(a_equipment.has_shout, a_equipment.shout, a_result.shout))
            {
                return "shout";
            }
            a_result.beastRightHand.reset();
            if (a_equipment.has_beast_right_hand
                && !ReadHand(a_equipment.beast_right_hand, a_result.beastRightHand.emplace()))
            {
                return "beastRightHand";
            }
            a_result.beastLeftHand.reset();
            if (a_equipment.has_beast_left_hand
                && !ReadHand(a_equipment.beast_left_hand, a_result.beastLeftHand.emplace()))
            {
                return "beastLeftHand";
            }
            a_result.beastArmor.clear();
            for (pb_size_t i = 0; i < a_equipment.beast_armor_count; ++i)
            {
                if (!ReadArmor(a_equipment.beast_armor[i], a_result.beastArmor.emplace_back()))
                {
                    return "beastArmor";
                }
            }
            a_result.defaultOutfit = {};
            if (a_equipment.has_default_outfit)
            {
                const auto& outfit = a_equipment.default_outfit;
                for (pb_size_t i = 0; i < outfit.armor_count; ++i)
                {
                    if (!ReadArmor(outfit.armor[i], a_result.defaultOutfit.armor.emplace_back()))
                    {
                        return "defaultOutfit.armor";
                    }
                }
                for (pb_size_t i = 0; i < outfit.hands_count; ++i)
                {
                    if (!ReadHand(outfit.hands[i], a_result.defaultOutfit.hands.emplace_back()))
                    {
                        return "defaultOutfit.hands";
                    }
                }
                if (!ReadOptionalFormReference(outfit.has_ammo, outfit.ammo, a_result.defaultOutfit.ammo))
                {
                    return "defaultOutfit.ammo";
                }
            }
            return Multiplayer::IsValidEquipment(a_result) ? nullptr : "value ranges";
        }

        bool ReadActiveEffects(const playerhub_v1_ActiveEffect* a_effects, pb_size_t a_count,
            std::vector<Multiplayer::ActiveEffect>& a_result)
        {
            a_result.clear();
            a_result.reserve(a_count);
            for (pb_size_t i = 0; i < a_count; ++i)
            {
                const auto& entry = a_effects[i];
                auto& effect = a_result.emplace_back();
                if (!entry.has_effect || !ReadFormReference(entry.effect, effect.effect))
                {
                    return false;
                }
                effect.magnitude = entry.magnitude;
            }
            return true;
        }

        bool WriteActiveEffects(const std::vector<Multiplayer::ActiveEffect>& a_effects,
            playerhub_v1_ActiveEffect* a_result, pb_size_t& a_count)
        {
            a_count = static_cast<pb_size_t>(a_effects.size());
            for (std::size_t i = 0; i < a_effects.size(); ++i)
            {
                auto& result = a_result[i];
                result.has_effect = true;
                result.magnitude = a_effects[i].magnitude;
                if (!WriteFormReference(a_effects[i].effect, result.effect))
                {
                    return false;
                }
            }
            return true;
        }

        const char* ReadEffects(const playerhub_v1_Effects& a_effects, Multiplayer::PlayerEffects& a_result)
        {
            a_result.revision = a_effects.revision;
            if (!ReadActiveEffects(a_effects.effects, a_effects.effects_count, a_result.effects))
            {
                return "effects.effect";
            }
            return Multiplayer::IsValidEffects(a_result) ? nullptr : "value ranges";
        }

        bool ReadPlayerIdentity(const playerhub_v1_PlayerIdentity& a_identity, Multiplayer::PlayerIdentity& a_result)
        {
            a_result = Multiplayer::PlayerIdentity{ .playerID = a_identity.slot,
                .name = a_identity.name,
                .session = a_identity.session_id,
                .role = a_identity.role };
            return a_identity.slot != 0 && a_identity.session_id != 0 && !a_result.name.empty()
                && Multiplayer::IsValidAppearanceName(a_result.name);
        }

        // A member's identity, whose slot is 0 while it is disconnected.
        bool ReadPartyMember(const playerhub_v1_PartyMember& a_member, Multiplayer::PartyMember& a_result)
        {
            const auto& identity = a_member.player;
            a_result = Multiplayer::PartyMember{ .player = Multiplayer::PlayerIdentity{ .playerID = identity.slot,
                                                     .name = identity.name,
                                                     .session = identity.session_id,
                                                     .role = identity.role },
                .health = static_cast<std::uint16_t>(
                    (std::min)(a_member.health, static_cast<std::uint32_t>(Multiplayer::kMaximumPartyHealth))),
                .maximumHealth = a_member.maximum_health,
                .level = static_cast<std::uint16_t>(a_member.level) };
            return a_member.has_player && identity.session_id != 0 && !a_result.player.name.empty()
                && ReadOptionalFormReference(a_member.has_race, a_member.race, a_result.race)
                && !(a_member.has_interior_cell && a_member.has_worldspace)
                && ReadOptionalFormReference(
                    a_member.has_interior_cell, a_member.interior_cell, a_result.interiorCell)
                && ReadOptionalFormReference(a_member.has_worldspace, a_member.worldspace, a_result.worldspace)
                && ReadOptionalFormReference(a_member.has_location, a_member.location, a_result.location)
                && Multiplayer::IsValidAppearanceName(a_result.player.name)
                && a_member.health <= Multiplayer::kMaximumPartyHealth
                && a_member.maximum_health <= Multiplayer::kMaximumHealthPoints
                && a_member.level <= (std::numeric_limits<std::uint16_t>::max)();
        }

        std::expected<ServerMessage, std::string> ReadPartyState(const playerhub_v1_PartyState& a_state)
        {
            if (a_state.change > playerhub_v1_PartyChange_PARTY_CHANGE_DISBANDED
                || a_state.change < playerhub_v1_PartyChange_PARTY_CHANGE_NONE)
            {
                return std::unexpected("party state change");
            }
            if (a_state.friendly_fire < playerhub_v1_FriendlyFire_FRIENDLY_FIRE_UNAVAILABLE
                || a_state.friendly_fire > playerhub_v1_FriendlyFire_FRIENDLY_FIRE_ON)
            {
                return std::unexpected("party state friendly fire");
            }
            if (a_state.enemy_health > Multiplayer::kMaximumEnemyHealth)
            {
                return std::unexpected("party state enemy health");
            }
            Multiplayer::PartyState result{ .id = a_state.party_id,
                .leader = a_state.leader,
                .change = static_cast<Multiplayer::PartyChange>(a_state.change),
                .subject = a_state.subject,
                .friendlyFire = static_cast<Multiplayer::FriendlyFire>(a_state.friendly_fire),
                .sharedTime = a_state.shared_time,
                .sharedWeather = a_state.shared_weather,
                .sharedEnemies = a_state.shared_enemies,
                .enemyHealth = static_cast<std::uint8_t>(a_state.enemy_health),
                .sharedMechanisms = a_state.shared_mechanisms };
            if (result.id == 0)
            {
                if (a_state.members_count != 0 || a_state.leader != 0)
                {
                    return std::unexpected("party state without a party");
                }
                return Multiplayer::PartyEvent{ std::move(result) };
            }
            if (a_state.members_count < 2 || a_state.members_count > Multiplayer::kMaximumPartyMembers)
            {
                return std::unexpected("party state member count");
            }
            result.members.resize(a_state.members_count);
            for (pb_size_t i = 0; i < a_state.members_count; ++i)
            {
                if (!ReadPartyMember(a_state.members[i], result.members[i]))
                {
                    return std::unexpected("party state member");
                }
                for (pb_size_t j = 0; j < i; ++j)
                {
                    if (result.members[j].player.session == result.members[i].player.session)
                    {
                        return std::unexpected("party state repeated member");
                    }
                }
            }
            if (result.members.front().player.session != result.leader)
            {
                return std::unexpected("party state leader");
            }
            return Multiplayer::PartyEvent{ std::move(result) };
        }

        constexpr bool IsKnownRosterKind(playerhub_v1_RosterKind a_kind)
        {
            return static_cast<std::uint32_t>(a_kind) <= std::to_underlying(Multiplayer::kLastRosterKind);
        }

        std::expected<ServerMessage, std::string> ReadSharedActorInfo(const playerhub_v1_SharedActorInfo& a_info)
        {
            Multiplayer::SharedActorInfo result{ .epoch = a_info.epoch,
                .id = a_info.id,
                .female = a_info.female,
                .level = static_cast<std::uint16_t>((std::min)(a_info.level, 0xFFFFU)),
                .scale = a_info.scale,
                .flies = a_info.flies,
                .dragonScript = a_info.dragon_script,
                .summoned = a_info.summoned };
            if (!a_info.has_base || !a_info.has_race || !a_info.has_equipment
                || !ReadOptionalFormReference(a_info.has_reference, a_info.reference, result.reference)
                || !ReadFormReference(a_info.base, result.base) || !ReadFormReference(a_info.race, result.race)
                || !ReadActiveEffects(a_info.effects, a_info.effects_count, result.effects)
                || !ReadOptionalFormReference(a_info.has_furniture, a_info.furniture, result.furniture))
            {
                return std::unexpected("shared actor info");
            }
            if (const char* field = ReadEquipment(a_info.equipment, result.equipment))
            {
                return std::unexpected(std::string{ "shared actor info equipment " } + field);
            }
            if (a_info.level > 0xFFFF || !Multiplayer::IsValidSharedActorInfo(result))
            {
                return std::unexpected("shared actor info");
            }
            return Multiplayer::SharedActorEvent{ std::move(result) };
        }

        std::expected<ServerMessage, std::string> ReadSharedActorStates(const playerhub_v1_SharedActorStates& a_states)
        {
            if (a_states.epoch == 0 || a_states.time >= kSampleTimeModulus)
            {
                return std::unexpected("shared actor states");
            }
            Multiplayer::SharedActorStates result{ .epoch = a_states.epoch,
                .sampleTime = a_states.time,
                .paused = a_states.paused };
            result.actors.reserve(a_states.actors_count);
            for (pb_size_t i = 0; i < a_states.actors_count; ++i)
            {
                const auto& state = a_states.actors[i];
                const bool shouting = (state.flags & Multiplayer::SharedActorFlags::kShouting) != 0;
                const Multiplayer::PartyActor lookTarget{ .session = state.look_target,
                    .companion = state.look_companion_id };
                if (state.heading >= kHeadingSteps || state.health > Multiplayer::kMaximumSharedActorHealth
                    || !Multiplayer::SharedActorFlags::IsValid(state.flags) || state.has_shout != shouting
                    || !Detail::IsValidQuantizedPitch(state.pitch) || !Multiplayer::IsValidPartyActor(lookTarget)
                    || state.speed > kMaximumQuantizedSpeed || state.direction >= kDirectionSteps)
                {
                    return std::unexpected("shared actor state");
                }
                auto& actor = result.actors.emplace_back(Multiplayer::SharedActorState{ .id = state.id,
                    .x = DequantizePosition(state.x),
                    .y = DequantizePosition(state.y),
                    .z = DequantizePosition(state.z),
                    .heading = DequantizeHeading(state.heading),
                    .health = static_cast<std::uint16_t>(state.health),
                    .flags = state.flags,
                    .pitch = static_cast<float>(state.pitch) / kPitchScale,
                    .lookTarget = lookTarget,
                    .speed = static_cast<float>(state.speed),
                    .direction = DequantizeDirection(state.direction) });
                if (!ReadOptionalFormReference(state.has_shout, state.shout, actor.shout))
                {
                    return std::unexpected("shared actor state shout");
                }
            }
            if (!Multiplayer::HasUniqueActors(result.actors))
            {
                return std::unexpected("shared actor states repeated actor");
            }
            return Multiplayer::SharedActorEvent{ std::move(result) };
        }

        // A hit names at most one enemy, a companion only as the other side of one, and a hit on or by
        // an enemy is not a heal.
        bool AreValidHitParties(const playerhub_v1_Hit& a_hit)
        {
            if ((a_hit.target_companion_id != 0 && a_hit.attacker_enemy_id == 0)
                || (a_hit.attacker_companion_id != 0 && a_hit.target_enemy_id == 0))
            {
                return false;
            }
            if (a_hit.target_enemy_id == 0 && a_hit.attacker_enemy_id == 0)
            {
                return true;
            }
            return (a_hit.target_enemy_id == 0 || a_hit.attacker_enemy_id == 0)
                && a_hit.kind != playerhub_v1_HitKind_HIT_KIND_HEAL;
        }

        // A received hit: the sender's session and the server's age.
        std::expected<ServerMessage, std::string> ReadHit(const playerhub_v1_Hit& a_hit)
        {
            const auto maximumShare = Multiplayer::QuantizeHitShare(Multiplayer::kMaximumHitShare);
            if (a_hit.sequence == 0 || a_hit.session_id == 0 || !AreValidHitParties(a_hit)
                || a_hit.kind < playerhub_v1_HitKind_HIT_KIND_MELEE
                || a_hit.kind > playerhub_v1_HitKind_HIT_KIND_HEAL
                || (a_hit.flags & ~Multiplayer::HitFlags::kKnown) != 0 || a_hit.physical > maximumShare
                || a_hit.stagger > Multiplayer::QuantizeHitStagger(Multiplayer::kMaximumHitStagger)
                || a_hit.weapon_type > Multiplayer::kMaximumHitWeaponType)
            {
                return std::unexpected("hit");
            }
            Multiplayer::Hit result{ .sequence = a_hit.sequence,
                .session = a_hit.session_id,
                .targetEnemy = a_hit.target_enemy_id,
                .attackerEnemy = a_hit.attacker_enemy_id,
                .targetCompanion = a_hit.target_companion_id,
                .attackerCompanion = a_hit.attacker_companion_id,
                .kind = static_cast<Multiplayer::HitKind>(a_hit.kind),
                .flags = a_hit.flags,
                .physical = Multiplayer::DequantizeHitShare(a_hit.physical),
                .effectCount = static_cast<std::uint8_t>(a_hit.effects_count),
                .stagger = Multiplayer::DequantizeHitStagger(a_hit.stagger),
                .weaponType = static_cast<std::uint8_t>(a_hit.weapon_type),
                .ageSeconds = static_cast<float>(a_hit.age_ms) / 1000.0F };
            for (pb_size_t i = 0; i < a_hit.effects_count; ++i)
            {
                const auto& effect = a_hit.effects[i];
                if (effect.type < playerhub_v1_HitEffectType_HIT_EFFECT_TYPE_FIRE
                    || effect.type > playerhub_v1_HitEffectType_HIT_EFFECT_TYPE_HEALTH || effect.amount == 0
                    || effect.amount > maximumShare
                    || effect.duration_ms > static_cast<std::uint32_t>(Multiplayer::kMaximumHitEffectSeconds * 1000.0F)
                    || (a_hit.kind == playerhub_v1_HitKind_HIT_KIND_HEAL
                        && effect.type != playerhub_v1_HitEffectType_HIT_EFFECT_TYPE_HEALTH))
                {
                    return std::unexpected("hit effect");
                }
                result.effects[i] = Multiplayer::HitEffect{ .type = static_cast<Multiplayer::HitEffectType>(effect.type),
                    .share = Multiplayer::DequantizeHitShare(effect.amount),
                    .durationSeconds = static_cast<float>(effect.duration_ms) / 1000.0F };
            }
            if (a_hit.has_weapon)
            {
                Multiplayer::FormReference weapon;
                if (!ReadFormReference(a_hit.weapon, weapon))
                {
                    return std::unexpected("hit weapon");
                }
                result.weapon = std::move(weapon);
            }
            if (a_hit.items_count != 0
                && a_hit.kind != playerhub_v1_HitKind_HIT_KIND_MELEE && a_hit.kind != playerhub_v1_HitKind_HIT_KIND_ARROW)
            {
                return std::unexpected("hit items");
            }
            for (pb_size_t i = 0; i < a_hit.items_count; ++i)
            {
                const auto& item = a_hit.items[i];
                auto& read = result.items.emplace_back(Multiplayer::HitItem{ .poison = item.poison });
                if (!ReadOptionalFormReference(item.has_item, item.item, read.item))
                {
                    return std::unexpected("hit item");
                }
                if (!ReadItemEffects(item.effects, item.effects_count, read.effects))
                {
                    return std::unexpected("hit item effect");
                }
                if (!Multiplayer::IsValidHitItem(read))
                {
                    return std::unexpected("hit item");
                }
            }
            return result;
        }

        bool WriteEquipment(const Multiplayer::PlayerEquipment& a_equipment, playerhub_v1_Equipment& a_result)
        {
            using Multiplayer::DefaultOutfit;
            using Multiplayer::PlayerEquipment;
            const auto& outfit = a_equipment.defaultOutfit;
            if (a_equipment.armor.size() > PlayerEquipment::kMaximumArmor
                || a_equipment.beastArmor.size() > PlayerEquipment::kMaximumBeastArmor
                || outfit.armor.size() > DefaultOutfit::kMaximumArmor || outfit.hands.size() > DefaultOutfit::kMaximumHands)
            {
                return false;
            }
            a_result = playerhub_v1_Equipment_init_zero;
            a_result.revision = a_equipment.revision;
            bool written = true;
            a_result.armor_count = static_cast<pb_size_t>(a_equipment.armor.size());
            for (std::size_t i = 0; i < a_equipment.armor.size(); ++i)
            {
                written = written && WriteArmor(a_equipment.armor[i], a_result.armor[i]);
            }
            if (a_equipment.rightHand)
            {
                a_result.has_right_hand = true;
                written = written && WriteHand(*a_equipment.rightHand, a_result.right_hand);
            }
            if (a_equipment.leftHand)
            {
                a_result.has_left_hand = true;
                written = written && WriteHand(*a_equipment.leftHand, a_result.left_hand);
            }
            written = written && WriteOptionalFormReference(a_equipment.ammo, a_result.has_ammo, a_result.ammo);
            written = written && WriteOptionalFormReference(a_equipment.shout, a_result.has_shout, a_result.shout);
            if (a_equipment.beastRightHand)
            {
                a_result.has_beast_right_hand = true;
                written = written && WriteHand(*a_equipment.beastRightHand, a_result.beast_right_hand);
            }
            if (a_equipment.beastLeftHand)
            {
                a_result.has_beast_left_hand = true;
                written = written && WriteHand(*a_equipment.beastLeftHand, a_result.beast_left_hand);
            }
            a_result.beast_armor_count = static_cast<pb_size_t>(a_equipment.beastArmor.size());
            for (std::size_t i = 0; i < a_equipment.beastArmor.size(); ++i)
            {
                written = written && WriteArmor(a_equipment.beastArmor[i], a_result.beast_armor[i]);
            }
            if (!outfit.armor.empty() || !outfit.hands.empty() || !outfit.ammo.IsEmpty())
            {
                auto& result = a_result.default_outfit;
                a_result.has_default_outfit = true;
                result.armor_count = static_cast<pb_size_t>(outfit.armor.size());
                for (std::size_t i = 0; i < outfit.armor.size(); ++i)
                {
                    written = written && WriteArmor(outfit.armor[i], result.armor[i]);
                }
                result.hands_count = static_cast<pb_size_t>(outfit.hands.size());
                for (std::size_t i = 0; i < outfit.hands.size(); ++i)
                {
                    written = written && WriteHand(outfit.hands[i], result.hands[i]);
                }
                written = written && WriteOptionalFormReference(outfit.ammo, result.has_ammo, result.ammo);
            }
            return written;
        }

        bool WriteHitItem(const Multiplayer::HitItem& a_item, playerhub_v1_HitItem& a_result)
        {
            if (!Multiplayer::IsValidHitItem(a_item))
            {
                return false;
            }
            a_result = playerhub_v1_HitItem_init_zero;
            a_result.poison = a_item.poison;
            return WriteOptionalFormReference(a_item.item, a_result.has_item, a_result.item)
                && WriteItemEffects(a_item.effects, a_result.effects_count, a_result.effects);
        }

        std::optional<Multiplayer::ChatChannel> ReadChatChannel(playerhub_v1_ChatChannel a_channel)
        {
            switch (a_channel)
            {
                case playerhub_v1_ChatChannel_CHAT_CHANNEL_GLOBAL:
                    return Multiplayer::ChatChannel::kGlobal;
                case playerhub_v1_ChatChannel_CHAT_CHANNEL_NEARBY:
                    return Multiplayer::ChatChannel::kNearby;
                case playerhub_v1_ChatChannel_CHAT_CHANNEL_WHISPER:
                    return Multiplayer::ChatChannel::kWhisper;
                case playerhub_v1_ChatChannel_CHAT_CHANNEL_PARTY:
                    return Multiplayer::ChatChannel::kParty;
            }
            return std::nullopt;
        }

        playerhub_v1_PartySettings WritePartySettings(const Multiplayer::PartySettings& a_settings)
        {
            return playerhub_v1_PartySettings{ a_settings.friendlyFire, a_settings.sharedTime,
                a_settings.sharedWeather, a_settings.sharedEnemies, a_settings.enemyHealth,
                a_settings.sharedMechanisms };
        }

        playerhub_v1_ChatChannel WriteChatChannel(Multiplayer::ChatChannel a_channel)
        {
            switch (a_channel)
            {
                case Multiplayer::ChatChannel::kNearby:
                    return playerhub_v1_ChatChannel_CHAT_CHANNEL_NEARBY;
                case Multiplayer::ChatChannel::kWhisper:
                    return playerhub_v1_ChatChannel_CHAT_CHANNEL_WHISPER;
                case Multiplayer::ChatChannel::kParty:
                    return playerhub_v1_ChatChannel_CHAT_CHANNEL_PARTY;
                case Multiplayer::ChatChannel::kGlobal:
                    break;
            }
            return playerhub_v1_ChatChannel_CHAT_CHANNEL_GLOBAL;
        }

        bool WriteTradeItem(const Multiplayer::TradeItem& a_item, playerhub_v1_TradeItem& a_result)
        {
            if (!Multiplayer::IsValidTradeItem(a_item))
            {
                return false;
            }
            a_result = playerhub_v1_TradeItem_init_zero;
            a_result.has_item = true;
            a_result.count = a_item.count;
            a_result.maximum_charge = a_item.maximumCharge;
            a_result.charge = a_item.charge;
            a_result.health = a_item.health;
            a_result.soul = a_item.soul;
            bool written = WriteFormReference(a_item.item, a_result.item)
                && WriteOptionalFormReference(a_item.enchantment, a_result.has_enchantment, a_result.enchantment)
                && CopyString(a_result.name, a_item.name);
            a_result.effects_count = static_cast<pb_size_t>(a_item.effects.size());
            for (std::size_t i = 0; i < a_item.effects.size(); ++i)
            {
                const auto& effect = a_item.effects[i];
                auto& result = a_result.effects[i];
                result.has_effect = true;
                result.magnitude = effect.magnitude;
                result.area = effect.area;
                result.duration = effect.duration;
                result.cost = effect.cost;
                written = written && WriteFormReference(effect.effect, result.effect);
            }
            return written;
        }

        bool ReadTradeItem(const playerhub_v1_TradeItem& a_item, Multiplayer::TradeItem& a_result)
        {
            if (!a_item.has_item || !ReadFormReference(a_item.item, a_result.item)
                || !ReadOptionalFormReference(a_item.has_enchantment, a_item.enchantment, a_result.enchantment)
                || a_item.maximum_charge > Multiplayer::TradeItem::kMaximumCharge
                || a_item.soul > Multiplayer::TradeItem::kMaximumSoul)
            {
                return false;
            }
            a_result.count = a_item.count;
            a_result.maximumCharge = static_cast<std::uint16_t>(a_item.maximum_charge);
            a_result.charge = a_item.charge;
            a_result.health = a_item.health;
            a_result.name = a_item.name;
            a_result.soul = static_cast<std::uint8_t>(a_item.soul);
            a_result.effects.clear();
            for (pb_size_t i = 0; i < a_item.effects_count; ++i)
            {
                const auto& effect = a_item.effects[i];
                auto& result = a_result.effects.emplace_back();
                if (!effect.has_effect || !ReadFormReference(effect.effect, result.effect))
                {
                    return false;
                }
                result.magnitude = effect.magnitude;
                result.area = effect.area;
                result.duration = effect.duration;
                result.cost = effect.cost;
            }
            return Multiplayer::IsValidTradeItem(a_result);
        }

        std::optional<Multiplayer::TradeCloseReason> ReadTradeCloseReason(playerhub_v1_TradeCloseReason a_reason)
        {
            if (a_reason < playerhub_v1_TradeCloseReason_TRADE_CLOSE_REASON_DECLINED
                || a_reason > playerhub_v1_TradeCloseReason_TRADE_CLOSE_REASON_TRANSFORMED)
            {
                return std::nullopt;
            }
            static_assert(static_cast<int>(Multiplayer::TradeCloseReason::kTransformed)
                == playerhub_v1_TradeCloseReason_TRADE_CLOSE_REASON_TRANSFORMED);
            return static_cast<Multiplayer::TradeCloseReason>(a_reason);
        }

        std::expected<ServerMessage, std::string> DecodeTradeOffer(pb_istream_t& a_stream)
        {
            Multiplayer::TradeOffer offer;
            pb_istream_t message;
            if (!pb_make_string_substream(&a_stream, &message))
            {
                return std::unexpected("trade offer framing");
            }
            while (message.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&message, &wireType, &tag, &eof))
                {
                    return std::unexpected("trade offer field tag");
                }
                if (tag == playerhub_v1_TradeOffer_trade_id_tag && wireType == PB_WT_VARINT)
                {
                    if (!pb_decode_varint32(&message, &offer.id))
                    {
                        return std::unexpected("trade offer id");
                    }
                    continue;
                }
                if (tag == playerhub_v1_TradeOffer_revision_tag && wireType == PB_WT_VARINT)
                {
                    if (!pb_decode_varint(&message, &offer.revision))
                    {
                        return std::unexpected("trade offer revision");
                    }
                    continue;
                }
                if (tag != playerhub_v1_TradeOffer_items_tag || wireType != PB_WT_STRING)
                {
                    if (!pb_skip_field(&message, wireType))
                    {
                        return std::unexpected("trade offer field");
                    }
                    continue;
                }
                if (offer.items.size() >= Multiplayer::kMaximumTradeItems)
                {
                    return std::unexpected("trade offer item count");
                }
                // About 2 KB; kept off the stack of the transport thread.
                static thread_local playerhub_v1_TradeItem item;
                item = playerhub_v1_TradeItem_init_zero;
                if (!pb_decode_ex(&message, playerhub_v1_TradeItem_fields, &item, PB_DECODE_DELIMITED))
                {
                    return std::unexpected(std::string{ "trade offer item: " } + PB_GET_ERROR(&message));
                }
                if (!ReadTradeItem(item, offer.items.emplace_back()))
                {
                    return std::unexpected("trade offer item values");
                }
            }
            if (!pb_close_string_substream(&a_stream, &message))
            {
                return std::unexpected("trade offer framing");
            }
            if (offer.id == 0 || offer.revision == 0)
            {
                return std::unexpected("trade offer");
            }
            return Multiplayer::TradeEvent{ std::move(offer) };
        }

        std::expected<ServerMessage, std::string> DecodeTradePluginQuery(pb_istream_t& a_stream)
        {
            Multiplayer::TradePluginQuery query;
            pb_istream_t message;
            if (!pb_make_string_substream(&a_stream, &message))
            {
                return std::unexpected("trade plugin query framing");
            }
            while (message.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&message, &wireType, &tag, &eof))
                {
                    return std::unexpected("trade plugin query field tag");
                }
                if (tag == playerhub_v1_TradePluginQuery_trade_id_tag && wireType == PB_WT_VARINT)
                {
                    if (!pb_decode_varint32(&message, &query.id))
                    {
                        return std::unexpected("trade plugin query id");
                    }
                    continue;
                }
                if (tag != playerhub_v1_TradePluginQuery_plugins_tag || wireType != PB_WT_STRING)
                {
                    if (!pb_skip_field(&message, wireType))
                    {
                        return std::unexpected("trade plugin query field");
                    }
                    continue;
                }
                pb_istream_t plugin;
                if (query.plugins.size() >= Multiplayer::kMaximumTradePlugins
                    || !pb_make_string_substream(&message, &plugin)
                    || plugin.bytes_left > Multiplayer::FormReference::kMaximumPluginNameLength)
                {
                    return std::unexpected("trade plugin query plugin");
                }
                auto& name = query.plugins.emplace_back(plugin.bytes_left, '\0');
                if (!pb_read(&plugin, reinterpret_cast<pb_byte_t*>(name.data()), name.size())
                    || !pb_close_string_substream(&message, &plugin))
                {
                    return std::unexpected("trade plugin query plugin");
                }
            }
            if (!pb_close_string_substream(&a_stream, &message))
            {
                return std::unexpected("trade plugin query framing");
            }
            if (query.id == 0 || !Multiplayer::IsValidTradePlugins(query.plugins))
            {
                return std::unexpected("trade plugin query");
            }
            return Multiplayer::TradeEvent{ std::move(query) };
        }

        std::expected<ServerMessage, std::string> DecodePeerStates(pb_istream_t& a_stream)
        {
            PeerStates states;
            pb_istream_t batch;
            if (!pb_make_string_substream(&a_stream, &batch))
            {
                return std::unexpected("peer states framing");
            }
            while (batch.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&batch, &wireType, &tag, &eof))
                {
                    return std::unexpected("peer states entry tag");
                }
                if (tag != playerhub_v1_PeerStates_states_tag || wireType != PB_WT_STRING)
                {
                    if (!pb_skip_field(&batch, wireType))
                    {
                        return std::unexpected("peer states field");
                    }
                    continue;
                }
                if (states.entries.size() >= kMaximumPeerStatesEntries)
                {
                    return std::unexpected("peer states entry count");
                }
                playerhub_v1_Checkpoint entry = playerhub_v1_Checkpoint_init_zero;
                if (!pb_decode_ex(&batch, playerhub_v1_Checkpoint_fields, &entry, PB_DECODE_DELIMITED))
                {
                    return std::unexpected(std::string{ "peer states entry: " } + PB_GET_ERROR(&batch));
                }
                const auto checkpoint = ReadCheckpoint(entry);
                if (entry.player == 0 || !IsValidQuantizedCheckpoint(checkpoint))
                {
                    return std::unexpected("peer states entry values");
                }
                states.entries.push_back(PeerEntry{ .slot = entry.player, .checkpoint = checkpoint });
            }
            if (!pb_close_string_substream(&a_stream, &batch))
            {
                return std::unexpected("peer states framing");
            }
            return states;
        }

        std::expected<ServerMessage, std::string> DecodeRoster(pb_istream_t& a_stream)
        {
            RosterChange change;
            pb_istream_t roster;
            if (!pb_make_string_substream(&a_stream, &roster))
            {
                return std::unexpected("roster framing");
            }
            while (roster.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&roster, &wireType, &tag, &eof))
                {
                    return std::unexpected("roster field tag");
                }
                if (tag == playerhub_v1_Roster_left_tag && wireType == PB_WT_VARINT)
                {
                    if (!pb_decode_varint32(&roster, &change.left))
                    {
                        return std::unexpected("roster left");
                    }
                    continue;
                }
                if (tag != playerhub_v1_Roster_joined_tag || wireType != PB_WT_STRING)
                {
                    if (!pb_skip_field(&roster, wireType))
                    {
                        return std::unexpected("roster field");
                    }
                    continue;
                }
                if (change.joined.size() >= kMaximumRosterEntries)
                {
                    return std::unexpected("roster entry count");
                }
                playerhub_v1_PlayerIdentity entry = playerhub_v1_PlayerIdentity_init_zero;
                if (!pb_decode_ex(&roster, playerhub_v1_PlayerIdentity_fields, &entry, PB_DECODE_DELIMITED))
                {
                    return std::unexpected(std::string{ "roster entry: " } + PB_GET_ERROR(&roster));
                }
                if (!ReadPlayerIdentity(entry, change.joined.emplace_back()))
                {
                    return std::unexpected("roster entry values");
                }
            }
            if (!pb_close_string_substream(&a_stream, &roster))
            {
                return std::unexpected("roster framing");
            }
            return change;
        }

        std::expected<ServerMessage, std::string> DecodeRoles(pb_istream_t& a_stream)
        {
            RoleList list;
            pb_istream_t roles;
            if (!pb_make_string_substream(&a_stream, &roles))
            {
                return std::unexpected("roles framing");
            }
            while (roles.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&roles, &wireType, &tag, &eof))
                {
                    return std::unexpected("roles field tag");
                }
                if (tag != playerhub_v1_Roles_roles_tag || wireType != PB_WT_STRING)
                {
                    if (!pb_skip_field(&roles, wireType))
                    {
                        return std::unexpected("roles field");
                    }
                    continue;
                }
                if (list.roles.size() >= Multiplayer::kMaximumRoles)
                {
                    return std::unexpected("role count");
                }
                playerhub_v1_Role entry = playerhub_v1_Role_init_zero;
                if (!pb_decode_ex(&roles, playerhub_v1_Role_fields, &entry, PB_DECODE_DELIMITED))
                {
                    return std::unexpected(std::string{ "role: " } + PB_GET_ERROR(&roles));
                }
                Multiplayer::Role role{ .id = entry.id, .name = entry.name, .color = entry.color };
                if (!Multiplayer::IsValidRole(role)
                    || std::ranges::find(list.roles, role.id, &Multiplayer::Role::id) != list.roles.end())
                {
                    return std::unexpected("role values");
                }
                list.roles.push_back(std::move(role));
            }
            if (!pb_close_string_substream(&a_stream, &roles))
            {
                return std::unexpected("roles framing");
            }
            return list;
        }

        std::expected<ServerMessage, std::string> DecodeNearbyPlayers(pb_istream_t& a_stream)
        {
            NearbyPlayersChange change;
            pb_istream_t nearby;
            if (!pb_make_string_substream(&a_stream, &nearby))
            {
                return std::unexpected("nearby players framing");
            }
            const auto read = [](pb_istream_t& a_values, std::vector<Multiplayer::PeerSlot>& a_slots) {
                Multiplayer::PeerSlot slot = 0;
                if (a_slots.size() >= kMaximumRosterEntries || !pb_decode_varint32(&a_values, &slot) || slot == 0)
                {
                    return false;
                }
                a_slots.push_back(slot);
                return true;
            };
            while (nearby.bytes_left > 0)
            {
                pb_wire_type_t wireType;
                std::uint32_t tag = 0;
                bool eof = false;
                if (!pb_decode_tag(&nearby, &wireType, &tag, &eof))
                {
                    return std::unexpected("nearby players field tag");
                }
                auto* slots = tag == playerhub_v1_NearbyPlayers_joined_tag ? &change.joined
                    : tag == playerhub_v1_NearbyPlayers_left_tag           ? &change.left
                                                                          : nullptr;
                if (!slots)
                {
                    if (!pb_skip_field(&nearby, wireType))
                    {
                        return std::unexpected("nearby players field");
                    }
                    continue;
                }
                if (wireType == PB_WT_VARINT)
                {
                    if (!read(nearby, *slots))
                    {
                        return std::unexpected("nearby players slot");
                    }
                    continue;
                }
                pb_istream_t packed;
                if (wireType != PB_WT_STRING || !pb_make_string_substream(&nearby, &packed))
                {
                    return std::unexpected("nearby players framing");
                }
                while (packed.bytes_left > 0)
                {
                    if (!read(packed, *slots))
                    {
                        return std::unexpected("nearby players slot");
                    }
                }
                if (!pb_close_string_substream(&nearby, &packed))
                {
                    return std::unexpected("nearby players framing");
                }
            }
            if (!pb_close_string_substream(&a_stream, &nearby))
            {
                return std::unexpected("nearby players framing");
            }
            return change;
        }
    }

    std::uint32_t GetProtocolVersion()
    {
        return playerhub_v1_Protocol_PROTOCOL_VERSION;
    }

    std::string EncodeHello(std::uint32_t a_viewRadius, std::string_view a_displayName,
        const std::optional<Multiplayer::SessionToken>& a_token, std::span<const Multiplayer::SessionID> a_vanished)
    {
        playerhub_v1_Hello hello = playerhub_v1_Hello_init_zero;
        hello.protocol_version = playerhub_v1_Protocol_PROTOCOL_VERSION;
        hello.view_radius = a_viewRadius;
        static_assert(sizeof(hello.session_token.bytes) == Multiplayer::kSessionTokenBytes);
        if (a_token)
        {
            hello.session_token.size = static_cast<pb_size_t>(a_token->size());
            std::ranges::copy(*a_token, hello.session_token.bytes);
        }
        if (!CopyString(hello.display_name, a_displayName) || a_vanished.size() > Multiplayer::kMaximumVanishedSessions)
        {
            return {};
        }
        hello.vanished.arg = &a_vanished;
        hello.vanished.funcs.encode = [](pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg) {
            for (const auto session : *static_cast<const std::span<const Multiplayer::SessionID>*>(*a_arg))
            {
                if (!pb_encode_tag_for_field(a_stream, a_field) || !pb_encode_varint(a_stream, session))
                {
                    return false;
                }
            }
            return true;
        };
        return EncodeClientMessage(playerhub_v1_ClientMessage_hello_tag, playerhub_v1_Hello_fields, &hello);
    }

    std::string EncodeEnter()
    {
        playerhub_v1_Enter enter = playerhub_v1_Enter_init_zero;
        return EncodeClientMessage(playerhub_v1_ClientMessage_enter_tag, playerhub_v1_Enter_fields, &enter);
    }

    std::string EncodeExit()
    {
        playerhub_v1_Exit exit = playerhub_v1_Exit_init_zero;
        return EncodeClientMessage(playerhub_v1_ClientMessage_exit_tag, playerhub_v1_Exit_fields, &exit);
    }

    std::string EncodeContext(const CheckpointContext& a_context)
    {
        playerhub_v1_Context context = playerhub_v1_Context_init_zero;
        context.graph_epoch = a_context.graphEpoch;
        context.shapeshift = static_cast<playerhub_v1_Shapeshift>(a_context.shapeshift);
        if (!WriteOptionalFormReference(a_context.interiorCell, context.has_interior_cell, context.interior_cell)
            || !WriteOptionalFormReference(a_context.worldspace, context.has_worldspace, context.worldspace)
            || !WriteOptionalFormReference(a_context.location, context.has_location, context.location)
            || !WriteOptionalFormReference(a_context.furniture, context.has_furniture, context.furniture)
            || !CopyString(context.idle, Multiplayer::GetIdleEventName(a_context.idle)))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_context_tag, playerhub_v1_Context_fields, &context);
    }

    std::string EncodeCheckpoint(const QuantizedCheckpoint& a_checkpoint)
    {
        playerhub_v1_Checkpoint checkpoint{ .player = 0,
            .sequence = a_checkpoint.sequence,
            .x = a_checkpoint.x,
            .y = a_checkpoint.y,
            .z = a_checkpoint.z,
            .heading = a_checkpoint.heading,
            .pitch = a_checkpoint.pitch,
            .speed = a_checkpoint.speed,
            .direction = a_checkpoint.direction,
            .flags = a_checkpoint.flags,
            .time = a_checkpoint.time,
            .look_pitch = a_checkpoint.lookPitch,
            .cast_target = a_checkpoint.castTarget,
            .aim_x = a_checkpoint.aim.x,
            .aim_y = a_checkpoint.aim.y,
            .aim_z = a_checkpoint.aim.z };
        checkpoint.skeleton.size = a_checkpoint.skeleton.size;
        std::copy_n(a_checkpoint.skeleton.bytes.begin(), a_checkpoint.skeleton.size, checkpoint.skeleton.bytes);
        checkpoint.face.size = a_checkpoint.face.size;
        std::copy_n(a_checkpoint.face.bytes.begin(), a_checkpoint.face.size, checkpoint.face.bytes);
        return EncodeClientMessage(playerhub_v1_ClientMessage_checkpoint_tag, playerhub_v1_Checkpoint_fields, &checkpoint);
    }

    std::string EncodeAction(
        std::uint64_t a_actionSequence, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence, const Attack& a_attack)
    {
        playerhub_v1_Action action = playerhub_v1_Action_init_zero;
        action.action_sequence = a_actionSequence;
        action.graph_epoch = a_graphEpoch;
        action.checkpoint_sequence = a_checkpointSequence;
        action.which_kind = playerhub_v1_Action_attack_tag;
        auto& attack = action.kind.attack;
        switch (a_attack.action)
        {
            case AttackAction::kLeft:
                attack.action = playerhub_v1_AttackAction_ATTACK_ACTION_LEFT;
                break;
            case AttackAction::kDual:
                attack.action = playerhub_v1_AttackAction_ATTACK_ACTION_DUAL;
                break;
            case AttackAction::kBash:
                attack.action = playerhub_v1_AttackAction_ATTACK_ACTION_BASH;
                break;
            default:
                attack.action = playerhub_v1_AttackAction_ATTACK_ACTION_NORMAL;
                break;
        }
        attack.direction = a_attack.power
            ? static_cast<playerhub_v1_PowerDirection>(
                  playerhub_v1_PowerDirection_POWER_DIRECTION_STANDING + static_cast<int>(a_attack.direction))
            : playerhub_v1_PowerDirection_POWER_DIRECTION_NONE;
        return EncodeClientMessage(playerhub_v1_ClientMessage_action_tag, playerhub_v1_Action_fields, &action);
    }

    std::string EncodeBeastAction(std::uint64_t a_actionSequence, std::uint64_t a_graphEpoch,
        std::uint64_t a_checkpointSequence, Multiplayer::BeastAction a_action)
    {
        playerhub_v1_Action action = playerhub_v1_Action_init_zero;
        action.action_sequence = a_actionSequence;
        action.graph_epoch = a_graphEpoch;
        action.checkpoint_sequence = a_checkpointSequence;
        action.which_kind = playerhub_v1_Action_beast_tag;
        action.kind.beast = static_cast<playerhub_v1_BeastAction>(a_action);
        return EncodeClientMessage(playerhub_v1_ClientMessage_action_tag, playerhub_v1_Action_fields, &action);
    }

    std::string EncodeIdleAction(std::uint64_t a_actionSequence, std::uint64_t a_graphEpoch,
        std::uint64_t a_checkpointSequence, std::string_view a_event)
    {
        playerhub_v1_Action action = playerhub_v1_Action_init_zero;
        action.action_sequence = a_actionSequence;
        action.graph_epoch = a_graphEpoch;
        action.checkpoint_sequence = a_checkpointSequence;
        action.which_kind = playerhub_v1_Action_idle_tag;
        if (!Multiplayer::IsValidIdleActionEvent(a_event) || !CopyString(action.kind.idle, a_event))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_action_tag, playerhub_v1_Action_fields, &action);
    }

    std::string EncodePowerAction(std::uint64_t a_actionSequence, std::uint64_t a_graphEpoch,
        std::uint64_t a_checkpointSequence, const Multiplayer::FormReference& a_power)
    {
        playerhub_v1_Action action = playerhub_v1_Action_init_zero;
        action.action_sequence = a_actionSequence;
        action.graph_epoch = a_graphEpoch;
        action.checkpoint_sequence = a_checkpointSequence;
        action.which_kind = playerhub_v1_Action_power_tag;
        if (a_power.IsEmpty() || !Multiplayer::IsValidFormReference(a_power, false)
            || !WriteFormReference(a_power, action.kind.power))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_action_tag, playerhub_v1_Action_fields, &action);
    }

    std::string EncodeShotAction(std::uint64_t a_actionSequence, std::uint64_t a_graphEpoch,
        std::uint64_t a_checkpointSequence, const Multiplayer::Shot& a_shot)
    {
        playerhub_v1_Action action = playerhub_v1_Action_init_zero;
        action.action_sequence = a_actionSequence;
        action.graph_epoch = a_graphEpoch;
        action.checkpoint_sequence = a_checkpointSequence;
        action.which_kind = playerhub_v1_Action_shot_tag;
        action.kind.shot = WriteShot(a_shot);
        return EncodeClientMessage(playerhub_v1_ClientMessage_action_tag, playerhub_v1_Action_fields, &action);
    }

    std::string EncodeAppearance(const Multiplayer::PlayerAppearance& a_appearance)
    {
        using Multiplayer::PlayerAppearance;
        if (a_appearance.headParts.size() > PlayerAppearance::kMaximumHeadParts
            || a_appearance.tints.size() > PlayerAppearance::kMaximumTints
            || a_appearance.overlays.size() > PlayerAppearance::kMaximumOverlays
            || a_appearance.bodyMorphs.size() > PlayerAppearance::kMaximumBodyMorphs
            || a_appearance.faceSliders.size() > PlayerAppearance::kMaximumFaceSliders)
        {
            return {};
        }
        // About 44 KB; kept off the stack.
        auto appearance = std::make_unique<playerhub_v1_Appearance>();
        *appearance = playerhub_v1_Appearance_init_zero;
        appearance->revision = a_appearance.revision;
        appearance->level = a_appearance.level;
        appearance->has_race = true;
        appearance->female = a_appearance.female;
        appearance->weight = a_appearance.weight;
        appearance->height = a_appearance.height;
        bool written = CopyString(appearance->name, a_appearance.name)
            && WriteFormReference(a_appearance.race, appearance->race)
            && WriteOptionalFormReference(a_appearance.faceDetails, appearance->has_face_details, appearance->face_details);
        static_assert(std::extent_v<decltype(playerhub_v1_Appearance::head_parts)> >= PlayerAppearance::kMaximumHeadParts);
        for (const auto& headPart : a_appearance.headParts)
        {
            auto& part = appearance->head_parts[appearance->head_parts_count++];
            part.has_form = true;
            part.type = headPart.type;
            written = written && WriteFormReference(headPart.form, part.form);
        }
        if (a_appearance.hairColor)
        {
            appearance->has_hair_color = true;
            appearance->hair_color = WriteColor(*a_appearance.hairColor);
        }
        appearance->has_body_tint = true;
        appearance->body_tint = WriteColor(a_appearance.bodyTint);
        appearance->face_morphs_count = PlayerAppearance::kFaceMorphCount;
        std::ranges::copy(a_appearance.faceMorphs, appearance->face_morphs);
        appearance->face_parts_count = PlayerAppearance::kFacePartCount;
        std::ranges::copy(a_appearance.faceParts, appearance->face_parts);
        static_assert(std::extent_v<decltype(playerhub_v1_Appearance::tints)> >= PlayerAppearance::kMaximumTints);
        static_assert(std::extent_v<decltype(playerhub_v1_Appearance::overlays)> >= PlayerAppearance::kMaximumOverlays);
        static_assert(std::extent_v<decltype(playerhub_v1_Tint::texture)> > PlayerAppearance::kMaximumTexturePathLength);
        static_assert(std::extent_v<decltype(playerhub_v1_Overlay::texture)> > PlayerAppearance::kMaximumTexturePathLength);
        appearance->tints_count = static_cast<pb_size_t>(a_appearance.tints.size());
        for (std::size_t i = 0; i < a_appearance.tints.size(); ++i)
        {
            const auto& tint = a_appearance.tints[i];
            auto& result = appearance->tints[i];
            result.index = tint.index;
            result.type = tint.type;
            result.has_color = true;
            result.color = WriteColor(tint.color);
            result.alpha = tint.alpha;
            written = written && CopyString(result.texture, tint.texture);
        }
        appearance->overlays_count = static_cast<pb_size_t>(a_appearance.overlays.size());
        for (std::size_t i = 0; i < a_appearance.overlays.size(); ++i)
        {
            const auto& overlay = a_appearance.overlays[i];
            auto& result = appearance->overlays[i];
            result.area = static_cast<playerhub_v1_OverlayArea>(overlay.area);
            result.has_color = true;
            result.color = WriteColor(overlay.color);
            result.alpha = overlay.alpha;
            result.has_glow_color = true;
            result.glow_color = WriteColor(overlay.glowColor);
            result.glow_strength = overlay.glowStrength;
            written = written && CopyString(result.texture, overlay.texture);
        }
        if (a_appearance.defaultRace)
        {
            appearance->has_default_race = true;
            written = written && WriteFormReference(*a_appearance.defaultRace, appearance->default_race);
        }
        std::unique_ptr<playerhub_v1_DefaultFace> defaultFace;
        if (a_appearance.defaultFace)
        {
            defaultFace = std::make_unique<playerhub_v1_DefaultFace>();
            written = written && WriteDefaultFace(*a_appearance.defaultFace, *defaultFace);
            appearance->default_face.arg = defaultFace.get();
            appearance->default_face.funcs.encode = [](pb_ostream_t* a_stream, const pb_field_t* a_field,
                                                        void* const* a_arg) {
                return pb_encode_tag_for_field(a_stream, a_field)
                    && pb_encode_submessage(a_stream, playerhub_v1_DefaultFace_fields, *a_arg);
            };
        }
        if (!written)
        {
            return {};
        }

        if (!a_appearance.bodyMorphs.empty())
        {
            appearance->body_morphs.arg
                = const_cast<std::vector<Multiplayer::AppearanceBodyMorph>*>(std::addressof(a_appearance.bodyMorphs));
            appearance->body_morphs.funcs.encode = EncodeBodyMorphs;
        }
        if (!a_appearance.faceSliders.empty())
        {
            appearance->face_sliders.arg = const_cast<std::vector<Multiplayer::AppearanceFaceSlider>*>(
                std::addressof(a_appearance.faceSliders));
            appearance->face_sliders.funcs.encode = EncodeFaceSliders;
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_appearance_tag, playerhub_v1_Appearance_fields, appearance.get());
    }

    std::string EncodeEquipment(const Multiplayer::PlayerEquipment& a_equipment)
    {
        // About 13 KB; kept off the stack.
        auto equipment = std::make_unique<playerhub_v1_Equipment>();
        if (!WriteEquipment(a_equipment, *equipment))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_equipment_tag, playerhub_v1_Equipment_fields, equipment.get());
    }

    std::string EncodeEffects(const Multiplayer::PlayerEffects& a_effects)
    {
        if (!Multiplayer::IsValidEffects(a_effects))
        {
            return {};
        }
        auto effects = std::make_unique<playerhub_v1_Effects>();
        *effects = playerhub_v1_Effects_init_zero;
        effects->revision = a_effects.revision;
        if (!WriteActiveEffects(a_effects.effects, effects->effects, effects->effects_count))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_effects_tag, playerhub_v1_Effects_fields, effects.get());
    }

    std::string EncodeChat(std::uint32_t a_requestID, Multiplayer::ChatChannel a_channel,
        Multiplayer::PeerSlot a_recipient, std::string_view a_text)
    {
        playerhub_v1_ChatSend chat = playerhub_v1_ChatSend_init_zero;
        chat.request_id = a_requestID;
        chat.channel = WriteChatChannel(a_channel);
        chat.recipient = a_recipient;
        if (!CopyString(chat.text, a_text))
        {
            return {};
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_chat_tag, playerhub_v1_ChatSend_fields, &chat);
    }

    std::string EncodePing(std::uint32_t a_requestID)
    {
        playerhub_v1_Ping ping{ a_requestID };
        return EncodeClientMessage(playerhub_v1_ClientMessage_ping_tag, playerhub_v1_Ping_fields, &ping);
    }

    std::string EncodeVanish(Multiplayer::SessionID a_session, bool a_vanished)
    {
        playerhub_v1_Vanish vanish{ a_session, a_vanished };
        return EncodeClientMessage(playerhub_v1_ClientMessage_vanish_tag, playerhub_v1_Vanish_fields, &vanish);
    }

    std::string EncodeInspect(Multiplayer::PeerSlot a_slot)
    {
        playerhub_v1_Inspect inspect{ a_slot };
        return EncodeClientMessage(playerhub_v1_ClientMessage_inspect_tag, playerhub_v1_Inspect_fields, &inspect);
    }

    std::string EncodePartyRequest(Multiplayer::PeerSlot a_slot, const Multiplayer::PartySettings& a_settings)
    {
        const playerhub_v1_PartyRequest request{ a_slot, true, WritePartySettings(a_settings) };
        return EncodeClientMessage(playerhub_v1_ClientMessage_party_request_tag, playerhub_v1_PartyRequest_fields, &request);
    }

    std::string EncodePartyAnswer(Multiplayer::PartyInviteID a_invite, bool a_accept)
    {
        playerhub_v1_PartyAnswer answer{ a_invite, a_accept };
        return EncodeClientMessage(playerhub_v1_ClientMessage_party_answer_tag, playerhub_v1_PartyAnswer_fields, &answer);
    }

    std::string EncodePartyLeave()
    {
        playerhub_v1_PartyLeave leave = playerhub_v1_PartyLeave_init_zero;
        return EncodeClientMessage(playerhub_v1_ClientMessage_party_leave_tag, playerhub_v1_PartyLeave_fields, &leave);
    }

    std::string EncodePartyKick(Multiplayer::SessionID a_session)
    {
        playerhub_v1_PartyKick kick{ a_session };
        return EncodeClientMessage(playerhub_v1_ClientMessage_party_kick_tag, playerhub_v1_PartyKick_fields, &kick);
    }

    std::string EncodePartyVitals(std::uint16_t a_health, std::uint32_t a_maximumHealth)
    {
        playerhub_v1_PartyVitals vitals = playerhub_v1_PartyVitals_init_zero;
        vitals.health = (std::min)(a_health, Multiplayer::kMaximumPartyHealth);
        vitals.maximum_health = (std::min)(a_maximumHealth, Multiplayer::kMaximumHealthPoints);
        return EncodeClientMessage(playerhub_v1_ClientMessage_party_vitals_tag, playerhub_v1_PartyVitals_fields, &vitals);
    }

    std::string EncodePartySettings(const Multiplayer::PartySettings& a_settings)
    {
        const auto settings = WritePartySettings(a_settings);
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_party_settings_tag, playerhub_v1_PartySettings_fields, &settings);
    }

    std::string EncodePartyEnvironment(const Multiplayer::PartyEnvironment& a_environment)
    {
        if (!Multiplayer::IsValidPartyEnvironment(a_environment))
        {
            return {};
        }
        playerhub_v1_PartyEnvironment environment = playerhub_v1_PartyEnvironment_init_zero;
        environment.hour = a_environment.hour;
        environment.weather_class = static_cast<playerhub_v1_WeatherClass>(a_environment.weatherClass);
        if (!WriteOptionalFormReference(a_environment.worldspace, environment.has_worldspace, environment.worldspace)
            || !WriteOptionalFormReference(a_environment.weather, environment.has_weather, environment.weather))
        {
            return {};
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_party_environment_tag, playerhub_v1_PartyEnvironment_fields, &environment);
    }

    std::string EncodePartyTeleport(Multiplayer::SessionID a_session)
    {
        playerhub_v1_PartyTeleport teleport{ a_session };
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_party_teleport_tag, playerhub_v1_PartyTeleport_fields, &teleport);
    }

    std::string EncodeHit(const Multiplayer::Hit& a_hit)
    {
        playerhub_v1_Hit hit = playerhub_v1_Hit_init_zero;
        hit.sequence = a_hit.sequence;
        hit.session_id = a_hit.session;
        hit.target_enemy_id = a_hit.targetEnemy;
        hit.attacker_enemy_id = a_hit.attackerEnemy;
        hit.target_companion_id = a_hit.targetCompanion;
        hit.attacker_companion_id = a_hit.attackerCompanion;
        hit.kind = static_cast<playerhub_v1_HitKind>(a_hit.kind);
        hit.flags = a_hit.flags & Multiplayer::HitFlags::kKnown;
        hit.physical = Multiplayer::QuantizeHitShare(a_hit.physical);
        for (std::size_t i = 0; i < (std::min)(static_cast<std::size_t>(a_hit.effectCount), Multiplayer::kMaximumHitEffects);
             ++i)
        {
            const auto& effect = a_hit.effects[i];
            const auto amount = Multiplayer::QuantizeHitShare(effect.share);
            if (amount == 0)
            {
                continue;
            }
            auto& written = hit.effects[hit.effects_count++];
            written.type = static_cast<playerhub_v1_HitEffectType>(effect.type);
            written.amount = amount;
            written.duration_ms = static_cast<std::uint32_t>(std::lround(
                std::clamp(std::isfinite(effect.durationSeconds) ? effect.durationSeconds : 0.0F, 0.0F,
                    Multiplayer::kMaximumHitEffectSeconds)
                * 1000.0F));
        }
        hit.stagger = Multiplayer::QuantizeHitStagger(a_hit.stagger);
        if (a_hit.weapon && !a_hit.weapon->IsEmpty())
        {
            hit.has_weapon = WriteFormReference(*a_hit.weapon, hit.weapon);
        }
        hit.weapon_type = (std::min)(a_hit.weaponType, Multiplayer::kMaximumHitWeaponType);
        for (const auto& item : a_hit.items)
        {
            if (hit.items_count < Multiplayer::kMaximumHitItems && WriteHitItem(item, hit.items[hit.items_count]))
            {
                ++hit.items_count;
            }
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_hit_tag, playerhub_v1_Hit_fields, &hit);
    }

    std::string EncodeSharedActorInfo(const Multiplayer::SharedActorInfo& a_info)
    {
        if (!Multiplayer::IsValidSharedActorInfo(a_info))
        {
            return {};
        }
        // About 31 KB with its equipment and effects; kept off the stack.
        auto info = std::make_unique<playerhub_v1_SharedActorInfo>();
        *info = playerhub_v1_SharedActorInfo_init_zero;
        info->epoch = a_info.epoch;
        info->id = a_info.id;
        info->female = a_info.female;
        info->level = a_info.level;
        info->scale = a_info.scale;
        info->flies = a_info.flies;
        info->dragon_script = a_info.dragonScript;
        info->summoned = a_info.summoned;
        info->has_base = true;
        info->has_race = true;
        info->has_equipment = true;
        if (!WriteOptionalFormReference(a_info.reference, info->has_reference, info->reference)
            || !WriteFormReference(a_info.base, info->base) || !WriteFormReference(a_info.race, info->race)
            || !WriteEquipment(a_info.equipment, info->equipment)
            || !WriteActiveEffects(a_info.effects, info->effects, info->effects_count)
            || !WriteOptionalFormReference(a_info.furniture, info->has_furniture, info->furniture))
        {
            return {};
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_shared_actor_info_tag, playerhub_v1_SharedActorInfo_fields, info.get());
    }

    std::string EncodeSharedActorRemove(const Multiplayer::SharedActorRemove& a_remove)
    {
        if (a_remove.epoch == 0 || a_remove.id == 0)
        {
            return {};
        }
        playerhub_v1_SharedActorRemove remove{ a_remove.epoch, a_remove.id };
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_shared_actor_remove_tag, playerhub_v1_SharedActorRemove_fields, &remove);
    }

    std::string EncodeSharedActorStates(const Multiplayer::SharedActorStates& a_states)
    {
        if (a_states.epoch == 0 || a_states.actors.size() > Multiplayer::kMaximumSharedActors
            || !Multiplayer::HasUniqueActors(a_states.actors))
        {
            return {};
        }
        auto states = std::make_unique<playerhub_v1_SharedActorStates>();
        *states = playerhub_v1_SharedActorStates_init_zero;
        states->epoch = a_states.epoch;
        states->time = a_states.sampleTime % kSampleTimeModulus;
        states->paused = a_states.paused;
        states->actors_count = static_cast<pb_size_t>(a_states.actors.size());
        for (std::size_t i = 0; i < a_states.actors.size(); ++i)
        {
            const auto& state = a_states.actors[i];
            states->actors[i] = playerhub_v1_SharedActorState{ .id = state.id,
                .x = QuantizePosition(state.x),
                .y = QuantizePosition(state.y),
                .z = QuantizePosition(state.z),
                .heading = QuantizeHeading(state.heading),
                .health = (std::min)(state.health, Multiplayer::kMaximumSharedActorHealth),
                .flags = state.flags & Multiplayer::SharedActorFlags::kKnown,
                .pitch = Detail::QuantizePitch(state.pitch),
                .look_target = state.lookTarget.session,
                .look_companion_id = state.lookTarget.companion,
                .speed = QuantizeSpeed(state.speed),
                .direction = QuantizeDirection(state.direction) };
            if (!WriteOptionalFormReference(state.shout, states->actors[i].has_shout, states->actors[i].shout))
            {
                return {};
            }
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_shared_actor_states_tag, playerhub_v1_SharedActorStates_fields, states.get());
    }

    std::string EncodeSharedActorActions(const Multiplayer::SharedActorActions& a_actions)
    {
        if (a_actions.epoch == 0 || a_actions.actors.empty()
            || a_actions.actors.size() > Multiplayer::kMaximumSharedActors)
        {
            return {};
        }
        for (std::size_t i = 0; i < a_actions.actors.size(); ++i)
        {
            const auto& actor = a_actions.actors[i];
            if (actor.id == 0 || (actor.events.empty() && actor.shots.empty())
                || actor.events.size() > Multiplayer::kMaximumSharedActorGraphEvents
                || actor.shots.size() > Multiplayer::kMaximumSharedActorShots
                || !std::ranges::all_of(actor.events, Multiplayer::IsValidSharedActorGraphEvent)
                || std::ranges::any_of(a_actions.actors.begin(), a_actions.actors.begin() + i,
                    [&](const Multiplayer::SharedActorGraphEvents& a_other) { return a_other.id == actor.id; }))
            {
                return {};
            }
        }
        playerhub_v1_SharedActorActions actions = playerhub_v1_SharedActorActions_init_zero;
        actions.epoch = a_actions.epoch;
        actions.time = a_actions.sampleTime % kSampleTimeModulus;
        actions.actors.arg = const_cast<std::vector<Multiplayer::SharedActorGraphEvents>*>(&a_actions.actors);
        actions.actors.funcs.encode = [](pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg) {
            playerhub_v1_SharedActorGraphEvents written = playerhub_v1_SharedActorGraphEvents_init_zero;
            for (const auto& actor : *static_cast<const std::vector<Multiplayer::SharedActorGraphEvents>*>(*a_arg))
            {
                written.id = actor.id;
                written.events_count = static_cast<pb_size_t>(actor.events.size());
                for (std::size_t i = 0; i < actor.events.size(); ++i)
                {
                    if (!CopyString(written.events[i], actor.events[i]))
                    {
                        return false;
                    }
                }
                written.shots_count = static_cast<pb_size_t>(actor.shots.size());
                std::ranges::transform(actor.shots, written.shots, WriteShot);
                if (!pb_encode_tag_for_field(a_stream, a_field)
                    || !pb_encode_submessage(a_stream, playerhub_v1_SharedActorGraphEvents_fields, &written))
                {
                    return false;
                }
            }
            return true;
        };
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_shared_actor_actions_tag, playerhub_v1_SharedActorActions_fields, &actions);
    }

    std::string EncodeObjectDestruction(const Multiplayer::ObjectDestruction& a_destruction)
    {
        if (a_destruction.session != 0 || !Multiplayer::IsValidObjectDestruction(a_destruction))
        {
            return {};
        }
        playerhub_v1_ObjectDestruction destruction = playerhub_v1_ObjectDestruction_init_zero;
        destruction.has_object = true;
        destruction.health = a_destruction.health;
        if (!WriteFormReference(a_destruction.object, destruction.object))
        {
            return {};
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_object_destruction_tag, playerhub_v1_ObjectDestruction_fields, &destruction);
    }

    std::string EncodeMechanismState(const Multiplayer::MechanismState& a_state)
    {
        if (a_state.session != 0 || !Multiplayer::IsValidMechanismState(a_state))
        {
            return {};
        }
        playerhub_v1_MechanismState state = playerhub_v1_MechanismState_init_zero;
        state.recipient = a_state.recipient;
        state.has_object = true;
        state.activated = a_state.activated;
        state.door = static_cast<playerhub_v1_DoorState>(a_state.door);
        state.unlocked = a_state.unlocked;
        if (!WriteFormReference(a_state.object, state.object))
        {
            return {};
        }
        for (const auto& script : a_state.scripts)
        {
            auto& written = state.scripts[state.scripts_count++];
            if (!CopyString(written.name, script.name) || !CopyString(written.state, script.state))
            {
                return {};
            }
        }
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_mechanism_state_tag, playerhub_v1_MechanismState_fields, &state);
    }

    std::string EncodeTradeRequest(Multiplayer::PeerSlot a_slot)
    {
        playerhub_v1_TradeRequest request{ a_slot };
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_request_tag, playerhub_v1_TradeRequest_fields, &request);
    }

    std::string EncodeTradeAnswer(Multiplayer::TradeID a_trade, bool a_accept)
    {
        playerhub_v1_TradeAnswer answer{ a_trade, a_accept };
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_answer_tag, playerhub_v1_TradeAnswer_fields, &answer);
    }

    std::string EncodeTradeOffer(const Multiplayer::TradeOffer& a_offer)
    {
        if (a_offer.items.size() > Multiplayer::kMaximumTradeItems
            || !std::ranges::all_of(a_offer.items, Multiplayer::IsValidTradeItem))
        {
            return {};
        }
        playerhub_v1_TradeOffer offer = playerhub_v1_TradeOffer_init_zero;
        offer.trade_id = a_offer.id;
        offer.revision = a_offer.revision;
        offer.items.arg = const_cast<std::vector<Multiplayer::TradeItem>*>(&a_offer.items);
        offer.items.funcs.encode = [](pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg) {
            auto item = std::make_unique<playerhub_v1_TradeItem>();
            for (const auto& entry : *static_cast<const std::vector<Multiplayer::TradeItem>*>(*a_arg))
            {
                if (!WriteTradeItem(entry, *item) || !pb_encode_tag_for_field(a_stream, a_field)
                    || !pb_encode_submessage(a_stream, playerhub_v1_TradeItem_fields, item.get()))
                {
                    return false;
                }
            }
            return true;
        };
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_offer_tag, playerhub_v1_TradeOffer_fields, &offer);
    }

    std::string EncodeTradeReport(const Multiplayer::TradeReport& a_report)
    {
        if (!Multiplayer::IsValidTradeSkips(a_report.skipped))
        {
            return {};
        }
        // About 9 KB; kept off the stack.
        auto report = std::make_unique<playerhub_v1_TradeReport>();
        *report = playerhub_v1_TradeReport_init_zero;
        report->trade_id = a_report.id;
        report->revision = a_report.revision;
        report->skipped_count = static_cast<pb_size_t>(a_report.skipped.size());
        for (std::size_t i = 0; i < a_report.skipped.size(); ++i)
        {
            const auto& skip = a_report.skipped[i];
            auto& result = report->skipped[i];
            result.index = skip.index;
            result.reason = static_cast<playerhub_v1_TradeSkipReason>(skip.reason);
            if (!CopyString(result.plugin, skip.plugin))
            {
                return {};
            }
        }
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_report_tag, playerhub_v1_TradeReport_fields, report.get());
    }

    std::string EncodeTradePluginQuery(const Multiplayer::TradePluginQuery& a_query)
    {
        const auto bytes = std::accumulate(a_query.plugins.begin(), a_query.plugins.end(), std::size_t{ 0 },
            [](std::size_t a_sum, const std::string& a_plugin) {
                return a_sum + Multiplayer::EstimateTradePluginBytes(a_plugin);
            });
        if (!Multiplayer::IsValidTradePlugins(a_query.plugins) || bytes > Multiplayer::kMaximumTradePluginQueryBytes)
        {
            return {};
        }
        playerhub_v1_TradePluginQuery query = playerhub_v1_TradePluginQuery_init_zero;
        query.trade_id = a_query.id;
        query.plugins.arg = const_cast<std::vector<std::string>*>(&a_query.plugins);
        query.plugins.funcs.encode = [](pb_ostream_t* a_stream, const pb_field_t* a_field, void* const* a_arg) {
            for (const auto& plugin : *static_cast<const std::vector<std::string>*>(*a_arg))
            {
                if (!pb_encode_tag_for_field(a_stream, a_field)
                    || !pb_encode_string(a_stream, reinterpret_cast<const pb_byte_t*>(plugin.data()), plugin.size()))
                {
                    return false;
                }
            }
            return true;
        };
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_trade_plugin_query_tag, playerhub_v1_TradePluginQuery_fields, &query);
    }

    std::string EncodeTradePluginReply(const Multiplayer::TradePluginReply& a_reply)
    {
        if (a_reply.missing.size() > Multiplayer::kMaximumTradePlugins
            || !Multiplayer::IsValidTradePluginIndices(a_reply.missing))
        {
            return {};
        }
        // About 1 KB; kept off the stack.
        auto reply = std::make_unique<playerhub_v1_TradePluginReply>();
        *reply = playerhub_v1_TradePluginReply_init_zero;
        reply->trade_id = a_reply.id;
        reply->missing_count = static_cast<pb_size_t>(a_reply.missing.size());
        std::ranges::copy(a_reply.missing, reply->missing);
        return EncodeClientMessage(
            playerhub_v1_ClientMessage_trade_plugin_reply_tag, playerhub_v1_TradePluginReply_fields, reply.get());
    }

    std::string EncodeTradeAccept(const Multiplayer::TradeAcceptance& a_acceptance)
    {
        playerhub_v1_TradeAccept accept{ a_acceptance.id, a_acceptance.ownRevision, a_acceptance.peerRevision };
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_accept_tag, playerhub_v1_TradeAccept_fields, &accept);
    }

    std::string EncodeTradeCancel(Multiplayer::TradeID a_trade, Multiplayer::TradeCloseReason a_reason)
    {
        playerhub_v1_TradeCancel cancel{ a_trade, static_cast<playerhub_v1_TradeCloseReason>(a_reason) };
        return EncodeClientMessage(playerhub_v1_ClientMessage_trade_cancel_tag, playerhub_v1_TradeCancel_fields, &cancel);
    }

    struct Decoder::Buffer
    {
        playerhub_v1_ServerMessage message;
        playerhub_v1_DefaultFace defaultFace;
        bool hasDefaultFace{ false };
        std::vector<Multiplayer::AppearanceBodyMorph> bodyMorphs;
        bool bodyMorphsOverflow{ false };
        std::vector<Multiplayer::AppearanceFaceSlider> faceSliders;
        bool faceSlidersOverflow{ false };
        std::vector<Multiplayer::SharedActorGraphEvents> actorGraphEvents;
        // A SharedActorActions entry past kMaximumSharedActors or with an invalid event or shot.
        bool actorGraphEventsInvalid{ false };

        Buffer()
        {
            bodyMorphs.reserve(Multiplayer::PlayerAppearance::kMaximumBodyMorphs);
            faceSliders.reserve(Multiplayer::PlayerAppearance::kMaximumFaceSliders);
        }

        void ResetCallbackFields()
        {
            hasDefaultFace = false;
            bodyMorphs.clear();
            bodyMorphsOverflow = false;
            faceSliders.clear();
            faceSlidersOverflow = false;
            actorGraphEvents.clear();
            actorGraphEventsInvalid = false;
        }

        [[nodiscard]] AppearanceCallbackFields GetCallbackFields() const
        {
            return AppearanceCallbackFields{ .defaultFace = hasDefaultFace ? &defaultFace : nullptr,
                .bodyMorphs = bodyMorphs,
                .bodyMorphsOverflow = bodyMorphsOverflow,
                .faceSliders = faceSliders,
                .faceSlidersOverflow = faceSlidersOverflow };
        }

        // Called once per element; the list stays bounded, and an overflow is
        // reported when the appearance is read.
        template <class Message, class Value>
        static bool DecodeNamedValue(pb_istream_t* a_stream, const pb_msgdesc_t* a_fields, std::vector<Value>& a_values,
            std::size_t a_maximumCount, bool& a_overflow)
        {
            Message entry{};
            if (!pb_decode(a_stream, a_fields, &entry))
            {
                return false;
            }
            if (a_values.size() >= a_maximumCount)
            {
                a_overflow = true;
                return true;
            }
            a_values.push_back(Value{ .name = entry.name, .value = entry.value });
            return true;
        }

        static bool DecodeBodyMorph(pb_istream_t* a_stream, const pb_field_t*, void** a_arg)
        {
            auto* buffer = static_cast<Buffer*>(*a_arg);
            return DecodeNamedValue<playerhub_v1_BodyMorph>(a_stream, playerhub_v1_BodyMorph_fields, buffer->bodyMorphs,
                Multiplayer::PlayerAppearance::kMaximumBodyMorphs, buffer->bodyMorphsOverflow);
        }

        static bool DecodeFaceSlider(pb_istream_t* a_stream, const pb_field_t*, void** a_arg)
        {
            auto* buffer = static_cast<Buffer*>(*a_arg);
            return DecodeNamedValue<playerhub_v1_FaceSlider>(a_stream, playerhub_v1_FaceSlider_fields,
                buffer->faceSliders, Multiplayer::PlayerAppearance::kMaximumFaceSliders, buffer->faceSlidersOverflow);
        }

        static bool DecodeDefaultFace(pb_istream_t* a_stream, const pb_field_t*, void** a_arg)
        {
            auto* buffer = static_cast<Buffer*>(*a_arg);
            buffer->defaultFace = playerhub_v1_DefaultFace_init_zero;
            buffer->hasDefaultFace = pb_decode(a_stream, playerhub_v1_DefaultFace_fields, &buffer->defaultFace);
            return buffer->hasDefaultFace;
        }

        static bool DecodeSharedActorGraphEvents(pb_istream_t* a_stream, const pb_field_t*, void** a_arg)
        {
            auto* buffer = static_cast<Buffer*>(*a_arg);
            playerhub_v1_SharedActorGraphEvents entry = playerhub_v1_SharedActorGraphEvents_init_zero;
            if (!pb_decode(a_stream, playerhub_v1_SharedActorGraphEvents_fields, &entry))
            {
                return false;
            }
            if (buffer->actorGraphEvents.size() >= Multiplayer::kMaximumSharedActors || entry.id == 0
                || (entry.events_count == 0 && entry.shots_count == 0))
            {
                buffer->actorGraphEventsInvalid = true;
                return true;
            }
            auto& result = buffer->actorGraphEvents.emplace_back(Multiplayer::SharedActorGraphEvents{ .id = entry.id });
            for (pb_size_t i = 0; i < entry.events_count; ++i)
            {
                const std::string_view event{ entry.events[i] };
                if (!Multiplayer::IsValidSharedActorGraphEvent(event))
                {
                    buffer->actorGraphEventsInvalid = true;
                    return true;
                }
                result.events.emplace_back(event);
            }
            for (pb_size_t i = 0; i < entry.shots_count; ++i)
            {
                const auto shot = ReadShot(entry.shots[i]);
                if (!shot)
                {
                    buffer->actorGraphEventsInvalid = true;
                    return true;
                }
                result.shots.push_back(*shot);
            }
            return true;
        }

        // nanopb calls this once a oneof member is cleared and before it is decoded,
        // so the callback fields inside it can be set.
        static bool SetMemberCallbacks(pb_istream_t*, const pb_field_t* a_field, void** a_arg)
        {
            playerhub_v1_Appearance* appearance = nullptr;
            if (a_field->tag == playerhub_v1_ServerMessage_peer_enter_tag)
            {
                appearance = &static_cast<playerhub_v1_PeerEnter*>(a_field->pData)->appearance;
            }
            else if (a_field->tag == playerhub_v1_ServerMessage_peer_appearance_tag)
            {
                appearance = &static_cast<playerhub_v1_PeerAppearance*>(a_field->pData)->appearance;
            }
            if (a_field->tag == playerhub_v1_ServerMessage_shared_actor_actions_tag)
            {
                auto* actions = static_cast<playerhub_v1_SharedActorActions*>(a_field->pData);
                actions->actors.funcs.decode = DecodeSharedActorGraphEvents;
                actions->actors.arg = *a_arg;
            }
            if (appearance)
            {
                appearance->default_face.funcs.decode = DecodeDefaultFace;
                appearance->default_face.arg = *a_arg;
                appearance->body_morphs.funcs.decode = DecodeBodyMorph;
                appearance->body_morphs.arg = *a_arg;
                appearance->face_sliders.funcs.decode = DecodeFaceSlider;
                appearance->face_sliders.arg = *a_arg;
            }
            return true;
        }
    };

    Decoder::Decoder() :
        buffer(std::make_unique<Buffer>())
    {}

    Decoder::~Decoder() = default;

    std::expected<ServerMessage, std::string> Decoder::Decode(std::span<const std::byte> a_data)
    {
        const auto* bytes = reinterpret_cast<const pb_byte_t*>(a_data.data());

        // The generated decoder would need a callback set per oneof member.
        {
            pb_istream_t stream = pb_istream_from_buffer(bytes, a_data.size());
            pb_wire_type_t wireType;
            std::uint32_t tag = 0;
            bool eof = false;
            if (!pb_decode_tag(&stream, &wireType, &tag, &eof))
            {
                return std::unexpected("envelope");
            }
            if (tag == playerhub_v1_ServerMessage_peer_states_tag && wireType == PB_WT_STRING)
            {
                auto states = DecodePeerStates(stream);
                if (states && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return states;
            }
            if (tag == playerhub_v1_ServerMessage_roster_tag && wireType == PB_WT_STRING)
            {
                auto roster = DecodeRoster(stream);
                if (roster && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return roster;
            }
            if (tag == playerhub_v1_ServerMessage_roles_tag && wireType == PB_WT_STRING)
            {
                auto roles = DecodeRoles(stream);
                if (roles && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return roles;
            }
            if (tag == playerhub_v1_ServerMessage_nearby_players_tag && wireType == PB_WT_STRING)
            {
                auto nearby = DecodeNearbyPlayers(stream);
                if (nearby && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return nearby;
            }
            if (tag == playerhub_v1_ServerMessage_trade_offer_tag && wireType == PB_WT_STRING)
            {
                auto offer = DecodeTradeOffer(stream);
                if (offer && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return offer;
            }
            if (tag == playerhub_v1_ServerMessage_trade_plugin_query_tag && wireType == PB_WT_STRING)
            {
                auto query = DecodeTradePluginQuery(stream);
                if (query && stream.bytes_left != 0)
                {
                    return std::unexpected("trailing envelope fields");
                }
                return query;
            }
        }

        auto& message = buffer->message;
        buffer->ResetCallbackFields();
        message.cb_message.funcs.decode = Buffer::SetMemberCallbacks;
        message.cb_message.arg = buffer.get();
        pb_istream_t stream = pb_istream_from_buffer(bytes, a_data.size());
        if (!pb_decode(&stream, playerhub_v1_ServerMessage_fields, &message))
        {
            return std::unexpected(std::string{ "decode: " } + PB_GET_ERROR(&stream));
        }

        switch (message.which_message)
        {
            case playerhub_v1_ServerMessage_welcome_tag:
            {
                const auto& welcome = message.message.welcome;
                Welcome result{
                    .slot = welcome.slot, .sessionID = welcome.session_id, .displayName = welcome.display_name
                };
                if (result.slot == 0)
                {
                    return std::unexpected("welcome slot");
                }
                if (result.sessionID == 0)
                {
                    return std::unexpected("welcome session");
                }
                if (!Multiplayer::IsValidDisplayName(result.displayName))
                {
                    return std::unexpected("welcome display name");
                }
                if (welcome.session_token.size == Multiplayer::kSessionTokenBytes)
                {
                    std::copy_n(welcome.session_token.bytes, Multiplayer::kSessionTokenBytes,
                        result.issuedToken.emplace().begin());
                }
                else if (welcome.session_token.size != 0)
                {
                    return std::unexpected("welcome session token");
                }
                if (welcome.has_voice)
                {
                    const auto& voice = welcome.voice;
                    // Voice is optional, so a server's malformed access costs voice rather than the connection.
                    if (voice.id == 0 || voice.port == 0 || voice.port > 0xFFFF
                        || voice.key.size != Multiplayer::kVoiceKeyBytes
                        || voice.radius < Multiplayer::kMinimumVoiceRadius
                        || voice.radius > Multiplayer::kMaximumVoiceRadius
                        || !Multiplayer::IsValidVoiceHost(voice.host))
                    {
                        logs::warn("Ignored the welcome's malformed voice access: id={} port={} key={} bytes radius={}",
                            voice.id, voice.port, static_cast<unsigned>(voice.key.size), voice.radius);
                    }
                    else
                    {
                        auto& access = result.voice.emplace();
                        access.host = voice.host;
                        access.port = static_cast<std::uint16_t>(voice.port);
                        access.id = voice.id;
                        std::copy_n(voice.key.bytes, Multiplayer::kVoiceKeyBytes, access.key.begin());
                        access.radius = voice.radius;
                    }
                }
                return result;
            }
            case playerhub_v1_ServerMessage_chat_result_tag:
            {
                const auto& result = message.message.chat_result;
                if (result.rejection < playerhub_v1_ChatRejection_CHAT_REJECTION_NONE
                    || result.rejection > playerhub_v1_ChatRejection_CHAT_REJECTION_NOT_IN_PARTY)
                {
                    return std::unexpected("chat result rejection");
                }
                return ChatResult{ .requestID = result.request_id,
                    .rejection = static_cast<Multiplayer::ChatRejection>(result.rejection) };
            }
            case playerhub_v1_ServerMessage_pong_tag:
                return Pong{ .requestID = message.message.pong.request_id };
            case playerhub_v1_ServerMessage_peer_enter_tag:
            {
                const auto& enter = message.message.peer_enter;
                PeerEnter result;
                result.slot = enter.slot;
                if (enter.slot == 0 || !enter.has_context || !enter.has_state)
                {
                    return std::unexpected("peer enter");
                }
                if (!ReadContext(enter.context, result.context))
                {
                    return std::unexpected("peer enter context");
                }
                result.state = ReadCheckpoint(enter.state);
                if (!IsValidQuantizedCheckpoint(result.state))
                {
                    return std::unexpected("peer enter state");
                }
                if (enter.has_appearance)
                {
                    if (const auto* field
                        = ReadAppearance(enter.appearance, buffer->GetCallbackFields(), result.appearance.emplace()))
                    {
                        return std::unexpected(std::string{ "peer enter appearance " } + field);
                    }
                }
                if (enter.has_equipment)
                {
                    if (const auto* field = ReadEquipment(enter.equipment, result.equipment.emplace()))
                    {
                        return std::unexpected(std::string{ "peer enter equipment " } + field);
                    }
                }
                return result;
            }
            case playerhub_v1_ServerMessage_peer_context_tag:
            {
                const auto& context = message.message.peer_context;
                PeerContext result;
                result.slot = context.slot;
                if (context.slot == 0 || !context.has_context || !ReadContext(context.context, result.context))
                {
                    return std::unexpected("peer context");
                }
                return result;
            }
            case playerhub_v1_ServerMessage_peer_leave_tag:
            {
                const auto& leave = message.message.peer_leave;
                PeerLeave result{ .slot = leave.slot };
                switch (leave.reason)
                {
                    case playerhub_v1_LeaveReason_LEAVE_REASON_OUT_OF_RANGE:
                        result.reason = LeaveReason::kOutOfRange;
                        break;
                    case playerhub_v1_LeaveReason_LEAVE_REASON_EXCLUDED:
                        result.reason = LeaveReason::kExcluded;
                        break;
                    case playerhub_v1_LeaveReason_LEAVE_REASON_EXITED:
                        result.reason = LeaveReason::kExited;
                        break;
                    case playerhub_v1_LeaveReason_LEAVE_REASON_DISCONNECTED:
                        result.reason = LeaveReason::kDisconnected;
                        break;
                    case playerhub_v1_LeaveReason_LEAVE_REASON_VIEWER_UNPLACED:
                        result.reason = LeaveReason::kViewerUnplaced;
                        break;
                    default:
                        return std::unexpected("peer leave reason");
                }
                if (leave.slot == 0)
                {
                    return std::unexpected("peer leave slot");
                }
                return result;
            }
            case playerhub_v1_ServerMessage_peer_action_tag:
            {
                const auto& action = message.message.peer_action;
                if (action.slot == 0 || !action.has_action)
                {
                    return std::unexpected("peer action");
                }
                auto result = ReadAction(action.slot, action.action);
                if (!result)
                {
                    return std::unexpected(std::format("peer action {}", result.error()));
                }
                return *result;
            }
            case playerhub_v1_ServerMessage_peer_appearance_tag:
            {
                const auto& appearance = message.message.peer_appearance;
                PeerAppearance result;
                result.slot = appearance.slot;
                if (appearance.slot == 0 || !appearance.has_appearance)
                {
                    return std::unexpected("peer appearance");
                }
                if (const auto* field
                    = ReadAppearance(appearance.appearance, buffer->GetCallbackFields(), result.appearance))
                {
                    return std::unexpected(std::string{ "peer appearance " } + field);
                }
                return result;
            }
            case playerhub_v1_ServerMessage_peer_equipment_tag:
            {
                const auto& equipment = message.message.peer_equipment;
                PeerEquipment result;
                result.slot = equipment.slot;
                if (equipment.slot == 0 || !equipment.has_equipment)
                {
                    return std::unexpected("peer equipment");
                }
                if (const auto* field = ReadEquipment(equipment.equipment, result.equipment))
                {
                    return std::unexpected(std::string{ "peer equipment " } + field);
                }
                return result;
            }
            case playerhub_v1_ServerMessage_peer_effects_tag:
            {
                const auto& effects = message.message.peer_effects;
                PeerEffects result;
                result.slot = effects.slot;
                if (effects.slot == 0 || !effects.has_effects)
                {
                    return std::unexpected("peer effects");
                }
                if (const auto* field = ReadEffects(effects.effects, result.effects))
                {
                    return std::unexpected(std::string{ "peer effects " } + field);
                }
                return result;
            }
            case playerhub_v1_ServerMessage_chat_message_tag:
            {
                const auto& chat = message.message.chat_message;
                Multiplayer::ChatMessage result{ .text = chat.text };
                const auto channel = ReadChatChannel(chat.channel);
                const bool whisper = channel == Multiplayer::ChatChannel::kWhisper;
                if (!channel || !chat.has_sender || !ReadPlayerIdentity(chat.sender, result.sender)
                    || chat.has_recipient != whisper
                    || (whisper && !ReadPlayerIdentity(chat.recipient, result.recipient))
                    || !Multiplayer::IsValidChatText(result.text))
                {
                    return std::unexpected("chat message");
                }
                result.channel = *channel;
                return result;
            }
            case playerhub_v1_ServerMessage_inspection_tag:
            {
                const auto& inspection = message.message.inspection;
                if (inspection.slot == 0 || inspection.level > (std::numeric_limits<std::uint16_t>::max)())
                {
                    return std::unexpected("inspection");
                }
                Multiplayer::PlayerInspection result{ .playerID = inspection.slot,
                    .level = static_cast<std::uint16_t>(inspection.level) };
                if ((inspection.has_interior_cell && inspection.has_worldspace)
                    || !ReadOptionalFormReference(
                        inspection.has_interior_cell, inspection.interior_cell, result.interiorCell)
                    || !ReadOptionalFormReference(inspection.has_worldspace, inspection.worldspace, result.worldspace)
                    || !ReadOptionalFormReference(inspection.has_location, inspection.location, result.location))
                {
                    return std::unexpected("inspection location");
                }
                return result;
            }
            case playerhub_v1_ServerMessage_trade_invite_tag:
            {
                const auto& invite = message.message.trade_invite;
                Multiplayer::TradeInvite result{ .id = invite.trade_id };
                if (invite.trade_id == 0 || !invite.has_sender || !ReadPlayerIdentity(invite.sender, result.sender)
                    || !invite.has_recipient || !ReadPlayerIdentity(invite.recipient, result.recipient))
                {
                    return std::unexpected("trade invite");
                }
                return Multiplayer::TradeEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_trade_open_tag:
            {
                const auto& open = message.message.trade_open;
                if (open.trade_id == 0)
                {
                    return std::unexpected("trade open");
                }
                return Multiplayer::TradeEvent{ Multiplayer::TradeOpen{ .id = open.trade_id } };
            }
            case playerhub_v1_ServerMessage_trade_report_tag:
            {
                const auto& report = message.message.trade_report;
                Multiplayer::TradeReport result{ .id = report.trade_id, .revision = report.revision };
                for (pb_size_t i = 0; i < report.skipped_count; ++i)
                {
                    const auto& skip = report.skipped[i];
                    if (skip.index >= Multiplayer::kMaximumTradeItems)
                    {
                        return std::unexpected("trade report index");
                    }
                    result.skipped.push_back(Multiplayer::TradeSkip{ .index = static_cast<std::uint8_t>(skip.index),
                        .reason = static_cast<Multiplayer::TradeSkipReason>(skip.reason),
                        .plugin = skip.plugin });
                }
                if (result.id == 0 || result.revision == 0 || !Multiplayer::IsValidTradeSkips(result.skipped))
                {
                    return std::unexpected("trade report");
                }
                return Multiplayer::TradeEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_trade_plugin_reply_tag:
            {
                const auto& reply = message.message.trade_plugin_reply;
                Multiplayer::TradePluginReply result{ .id = reply.trade_id };
                for (pb_size_t i = 0; i < reply.missing_count; ++i)
                {
                    if (reply.missing[i] >= Multiplayer::kMaximumTradePlugins)
                    {
                        return std::unexpected("trade plugin reply index");
                    }
                    result.missing.push_back(static_cast<std::uint16_t>(reply.missing[i]));
                }
                if (result.id == 0 || !Multiplayer::IsValidTradePluginIndices(result.missing))
                {
                    return std::unexpected("trade plugin reply");
                }
                return Multiplayer::TradeEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_trade_accept_tag:
            {
                const auto& accept = message.message.trade_accept;
                if (accept.trade_id == 0)
                {
                    return std::unexpected("trade accept");
                }
                return Multiplayer::TradeEvent{ Multiplayer::TradeAcceptance{ .id = accept.trade_id,
                    .ownRevision = accept.own_revision,
                    .peerRevision = accept.peer_revision } };
            }
            case playerhub_v1_ServerMessage_trade_commit_tag:
            {
                const auto& commit = message.message.trade_commit;
                if (commit.trade_id == 0)
                {
                    return std::unexpected("trade commit");
                }
                return Multiplayer::TradeEvent{ Multiplayer::TradeCommit{ .id = commit.trade_id,
                    .ownRevision = commit.own_revision,
                    .peerRevision = commit.peer_revision } };
            }
            case playerhub_v1_ServerMessage_trade_close_tag:
            {
                const auto& close = message.message.trade_close;
                const auto reason = ReadTradeCloseReason(close.reason);
                if (!reason)
                {
                    return std::unexpected("trade close reason");
                }
                return Multiplayer::TradeEvent{ Multiplayer::TradeClose{ .id = close.trade_id, .reason = *reason } };
            }
            case playerhub_v1_ServerMessage_party_invite_tag:
            {
                const auto& invite = message.message.party_invite;
                Multiplayer::PartyInvite result{ .id = invite.invite_id };
                if (invite.invite_id == 0 || !invite.has_sender || !ReadPlayerIdentity(invite.sender, result.sender)
                    || !invite.has_recipient || !ReadPlayerIdentity(invite.recipient, result.recipient))
                {
                    return std::unexpected("party invite");
                }
                return Multiplayer::PartyEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_party_invite_close_tag:
            {
                const auto& close = message.message.party_invite_close;
                if (close.reason < playerhub_v1_PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_ACCEPTED
                    || close.reason > playerhub_v1_PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DISCONNECTED)
                {
                    return std::unexpected("party invite close reason");
                }
                return Multiplayer::PartyEvent{ Multiplayer::PartyInviteClose{
                    .id = close.invite_id, .reason = static_cast<Multiplayer::PartyInviteCloseReason>(close.reason) } };
            }
            case playerhub_v1_ServerMessage_party_state_tag:
                return ReadPartyState(message.message.party_state);
            case playerhub_v1_ServerMessage_party_vitals_tag:
            {
                const auto& vitals = message.message.party_vitals;
                if (vitals.session_id == 0 || vitals.health > Multiplayer::kMaximumPartyHealth
                    || vitals.maximum_health > Multiplayer::kMaximumHealthPoints)
                {
                    return std::unexpected("party vitals");
                }
                return Multiplayer::PartyEvent{ Multiplayer::PartyVitals{ .session = vitals.session_id,
                    .health = static_cast<std::uint16_t>(vitals.health),
                    .maximumHealth = vitals.maximum_health } };
            }
            case playerhub_v1_ServerMessage_party_environment_tag:
            {
                const auto& environment = message.message.party_environment;
                Multiplayer::PartyEnvironment result{ .hour = environment.hour };
                if (environment.weather_class < playerhub_v1_WeatherClass_WEATHER_CLASS_NONE
                    || environment.weather_class > playerhub_v1_WeatherClass_WEATHER_CLASS_SNOW
                    || !ReadOptionalFormReference(environment.has_worldspace, environment.worldspace, result.worldspace)
                    || !ReadOptionalFormReference(environment.has_weather, environment.weather, result.weather))
                {
                    return std::unexpected("party environment");
                }
                result.weatherClass = static_cast<Multiplayer::WeatherClass>(environment.weather_class);
                if (!Multiplayer::IsValidPartyEnvironment(result))
                {
                    return std::unexpected("party environment");
                }
                return Multiplayer::PartyEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_party_destination_tag:
            {
                const auto& destination = message.message.party_destination;
                Multiplayer::PartyDestination result{ .session = destination.session_id,
                    .x = DequantizePosition(destination.x),
                    .y = DequantizePosition(destination.y),
                    .z = DequantizePosition(destination.z) };
                if (destination.session_id == 0 || (destination.has_interior_cell && destination.has_worldspace)
                    || !ReadOptionalFormReference(
                        destination.has_interior_cell, destination.interior_cell, result.interiorCell)
                    || !ReadOptionalFormReference(destination.has_worldspace, destination.worldspace, result.worldspace)
                    || destination.heading >= kHeadingSteps)
                {
                    return std::unexpected("party destination");
                }
                result.heading = DequantizeHeading(destination.heading);
                return Multiplayer::PartyEvent{ std::move(result) };
            }
            case playerhub_v1_ServerMessage_hit_tag:
                return ReadHit(message.message.hit);
            case playerhub_v1_ServerMessage_object_destruction_tag:
            {
                const auto& destruction = message.message.object_destruction;
                Multiplayer::ObjectDestruction result{ .session = destruction.session_id };
                if (destruction.session_id == 0 || !destruction.has_object
                    || !ReadFormReference(destruction.object, result.object)
                    || destruction.health > Multiplayer::kMaximumObjectHealth)
                {
                    return std::unexpected("object destruction");
                }
                result.health = static_cast<std::uint16_t>(destruction.health);
                return result;
            }
            case playerhub_v1_ServerMessage_mechanism_state_tag:
            {
                const auto& state = message.message.mechanism_state;
                Multiplayer::MechanismState result{ .session = state.session_id };
                if (state.session_id == 0 || state.recipient != 0 || !state.has_object
                    || !ReadFormReference(state.object, result.object)
                    || state.door < playerhub_v1_DoorState_DOOR_STATE_NONE
                    || state.door > playerhub_v1_DoorState_DOOR_STATE_OPEN)
                {
                    return std::unexpected("mechanism state");
                }
                result.activated = state.activated;
                result.door = static_cast<Multiplayer::DoorState>(state.door);
                result.unlocked = state.unlocked;
                for (pb_size_t i = 0; i < state.scripts_count; ++i)
                {
                    result.scripts.push_back(
                        Multiplayer::MechanismScript{ state.scripts[i].name, state.scripts[i].state });
                }
                if (!Multiplayer::IsValidMechanismState(result))
                {
                    return std::unexpected("mechanism state content");
                }
                return result;
            }
            case playerhub_v1_ServerMessage_shared_actor_audience_tag:
            {
                const auto& audience = message.message.shared_actor_audience;
                if (!IsKnownRosterKind(audience.kind))
                {
                    return std::unexpected("shared actor audience");
                }
                return Multiplayer::SharedActorEvent{ Multiplayer::SharedActorAudience{
                    .epoch = audience.epoch, .kind = static_cast<Multiplayer::RosterKind>(audience.kind) } };
            }
            case playerhub_v1_ServerMessage_shared_actor_scope_tag:
            {
                const auto& scope = message.message.shared_actor_scope;
                if (scope.owner == 0 || !IsKnownRosterKind(scope.kind))
                {
                    return std::unexpected("shared actor scope");
                }
                return Multiplayer::SharedActorEvent{ Multiplayer::SharedActorScope{ .owner = scope.owner,
                    .epoch = scope.epoch,
                    .kind = static_cast<Multiplayer::RosterKind>(scope.kind) } };
            }
            case playerhub_v1_ServerMessage_shared_actor_info_tag:
                return ReadSharedActorInfo(message.message.shared_actor_info);
            case playerhub_v1_ServerMessage_shared_actor_remove_tag:
            {
                const auto& remove = message.message.shared_actor_remove;
                if (remove.epoch == 0 || remove.id == 0)
                {
                    return std::unexpected("shared actor remove");
                }
                return Multiplayer::SharedActorEvent{ Multiplayer::SharedActorRemove{
                    .epoch = remove.epoch, .id = remove.id } };
            }
            case playerhub_v1_ServerMessage_shared_actor_states_tag:
                return ReadSharedActorStates(message.message.shared_actor_states);
            case playerhub_v1_ServerMessage_shared_actor_actions_tag:
            {
                const auto& actions = message.message.shared_actor_actions;
                auto& actors = buffer->actorGraphEvents;
                if (actions.epoch == 0 || actions.time >= kSampleTimeModulus || actors.empty()
                    || buffer->actorGraphEventsInvalid)
                {
                    return std::unexpected("shared actor actions");
                }
                for (std::size_t i = 0; i < actors.size(); ++i)
                {
                    for (std::size_t j = 0; j < i; ++j)
                    {
                        if (actors[j].id == actors[i].id)
                        {
                            return std::unexpected("shared actor actions repeated actor");
                        }
                    }
                }
                return Multiplayer::SharedActorEvent{ Multiplayer::SharedActorActions{
                    .epoch = actions.epoch, .sampleTime = actions.time, .actors = std::move(actors) } };
            }
            default:
                return std::unexpected("unknown message");
        }
    }
}
