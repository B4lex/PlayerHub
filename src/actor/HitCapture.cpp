#include "actor/HitCapture.h"
#include "actor/ActorConstants.h"
#include "actor/ActorRegistry.h"
#include "actor/DamageScale.h"
#include "actor/GameplayPolicy.h"
#include "actor/SkillUse.h"
#include "actor/SpellIsolation.h"
#include "forms/FormLookup.h"
#include "forms/RuntimeMagicItem.h"
#include "runtime/Profiling.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <span>
#include <utility>

namespace HitCapture
{
    namespace
    {
        using Flag = RE::HitData::Flag;

        // Hits waiting for DamageSync; far above what the server's rate limits relay.
        constexpr std::size_t kMaximumQueuedHits = 32;
        // A concentration spell fires again every fMagicCasterTargetUpdateInterval (0.25 s,
        // read by ID 34430 from the spell fire, ID 34407) and a cloak every
        // fCloakEffectUpdateInterval (0.5 s, ID 34243); each fire adds the effect to the target
        // again, which refreshes it there. A contact not renewed within this has ended.
        constexpr double kContactGapSeconds = 1.0;
        // How much concentration damage one spell hit carries.
        constexpr double kSpellBatchSeconds = 0.5;
        constexpr float kDefaultRefreshSeconds = 0.25F;

        struct Capture
        {
            Target target;
            // Empty for the local player's hit.
            Attacker attacker;
            // Only effects, effectCount, and items: the melee weapon's, read before the engine spends them.
            Multiplayer::Hit weaponEffects;
            bool measured{ false };
        };

        // A spell effect still reaching a stand-in, as concentration and cloaks do. The pointers
        // only identify it.
        struct Contact
        {
            std::uint32_t actorHandle{ 0 };
            // Both 0 for the local player's.
            Multiplayer::SharedActorID attackerEnemy{ 0 };
            Multiplayer::SharedActorID attackerCompanion{ 0 };
            const RE::MagicItem* spell{ nullptr };
            const RE::Effect* effect{ nullptr };
            double at{ 0.0 };
        };

        // A stand-in's spell damage or heal waiting to be sent: at once for a spell that hits once,
        // after kSpellBatchSeconds for concentration.
        struct OpenSpellHit
        {
            std::uint32_t actorHandle{ 0 };
            Multiplayer::Hit hit;
            double openedAt{ 0.0 };
            bool due{ false };
        };

        std::mutex s_lock;
        std::vector<Target> s_targets;
        // Of both kinds, sorted by actorHandle.
        std::vector<Attacker> s_attackers;
        std::atomic<std::size_t> s_attackerCount{ 0 };
        std::vector<Multiplayer::Hit> s_queue;
        std::vector<Contact> s_contacts;
        std::vector<OpenSpellHit> s_spellHits;
        // Clamped frame time in seconds, advanced on the game thread.
        double s_clock = 0.0;
        // The credit of a contact's first fire.
        float s_refreshSeconds = kDefaultRefreshSeconds;

        // The party hit running on this thread, between Begin and End.
        thread_local Capture* t_capture = nullptr;
        thread_local Capture t_storage;

        PROFILE_HOOK_COUNTER(s_captureProfile, "party hit capture");

        // Absorb effects, such as Vampiric Drain and Absorb Health enchantments, damage health like
        // value modifiers; their native health loss on the victim is cut like any other.
        std::optional<Multiplayer::HitEffectType> ClassifyEffect(const RE::EffectSetting& a_effect)
        {
            using Archetype = RE::EffectSetting::Archetype;
            const auto archetype = a_effect.GetArchetype();
            if ((archetype != Archetype::kValueModifier && archetype != Archetype::kDualValueModifier
                    && archetype != Archetype::kPeakValueModifier && archetype != Archetype::kAbsorb)
                || a_effect.data.primaryAV != RE::ActorValue::kHealth
                || (!a_effect.IsDetrimental() && !a_effect.IsHostile()))
            {
                return std::nullopt;
            }
            switch (a_effect.data.resistVariable)
            {
                case RE::ActorValue::kResistFire:
                    return Multiplayer::HitEffectType::kFire;
                case RE::ActorValue::kResistFrost:
                    return Multiplayer::HitEffectType::kFrost;
                case RE::ActorValue::kResistShock:
                    return Multiplayer::HitEffectType::kShock;
                case RE::ActorValue::kPoisonResist:
                    return Multiplayer::HitEffectType::kPoison;
                default:
                    return Multiplayer::HitEffectType::kHealth;
            }
        }

        // Effects of one type merge, at most kMaximumHitEffects types.
        void MergeEffect(Multiplayer::Hit& a_hit, Multiplayer::HitEffectType a_type, float a_share, float a_seconds)
        {
            const auto effects = std::span{ a_hit.effects.data(), a_hit.effectCount };
            if (auto found = std::ranges::find(effects, a_type, &Multiplayer::HitEffect::type); found != effects.end())
            {
                found->share += a_share;
                found->durationSeconds = (std::max)(found->durationSeconds, a_seconds);
            }
            else if (a_hit.effectCount < Multiplayer::kMaximumHitEffects)
            {
                a_hit.effects[a_hit.effectCount++]
                    = Multiplayer::HitEffect{ .type = a_type, .share = a_share, .durationSeconds = a_seconds };
            }
        }

        // As ActiveEffect's condition check (ID 34062) runs them: the effect's target is the
        // subject and its caster the target. An effect whose conditions fail stays inactive,
        // such as Sparks' Disintegrate without the perk.
        bool ConditionsPass(const RE::Effect& a_effect, RE::TESObjectREFR* a_subject, RE::TESObjectREFR* a_caster)
        {
            const auto passes = [&](const RE::TESCondition& a_conditions) {
                return !a_conditions || a_conditions.IsTrue(a_subject, a_caster);
            };
            return passes(a_effect.conditions) && (!a_effect.baseEffect || passes(a_effect.baseEffect->conditions));
        }

        // An item's health damage, as the total over each effect's duration. a_poison counts
        // every effect as poison, since the engine resists a poison as a whole.
        void AddEffects(const RE::MagicItem* a_item, bool a_poison, float a_yardstick, RE::TESObjectREFR* a_target,
            RE::TESObjectREFR* a_caster, Multiplayer::Hit& a_hit)
        {
            if (!a_item)
            {
                return;
            }
            for (const auto* effect : a_item->effects)
            {
                const auto* base = effect ? effect->baseEffect : nullptr;
                const auto type = base ? ClassifyEffect(*base) : std::nullopt;
                if (!type || effect->effectItem.magnitude <= 0.0F || !ConditionsPass(*effect, a_target, a_caster))
                {
                    continue;
                }
                const auto seconds = static_cast<float>(effect->effectItem.duration);
                MergeEffect(a_hit, a_poison ? Multiplayer::HitEffectType::kPoison : *type,
                    effect->effectItem.magnitude * (std::max)(1.0F, seconds) / a_yardstick, seconds);
            }
        }

        // The item the victim casts natively: a plugin's by reference, a player-made one by its
        // effects, which the victim rebuilds.
        void AddItem(const RE::MagicItem* a_item, bool a_poison, Multiplayer::Hit& a_hit)
        {
            if (!a_item || a_hit.items.size() >= Multiplayer::kMaximumHitItems)
            {
                return;
            }
            Multiplayer::HitItem item{ .poison = a_poison };
            if (!a_item->IsDynamicForm())
            {
                if (auto reference = FormLookup::MakeFormReference(a_item))
                {
                    item.item = std::move(*reference);
                    a_hit.items.push_back(std::move(item));
                }
                return;
            }
            item.effects = RuntimeMagicItem::ReadEffects(*a_item);
            if (!item.effects.empty())
            {
                a_hit.items.push_back(std::move(item));
            }
        }

        void CaptureItem(const RE::MagicItem* a_item, bool a_poison, float a_yardstick, RE::TESObjectREFR* a_target,
            RE::TESObjectREFR* a_caster, Multiplayer::Hit& a_hit)
        {
            AddEffects(a_item, a_poison, a_yardstick, a_target, a_caster, a_hit);
            AddItem(a_item, a_poison, a_hit);
        }

        void CaptureWeaponEffects(const RE::InventoryEntryData& a_weapon, float a_yardstick,
            RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_caster, Multiplayer::Hit& a_hit)
        {
            const auto charge = a_weapon.GetEnchantmentCharge();
            if (!charge || *charge > 0.0)
            {
                CaptureItem(a_weapon.GetEnchantment(), false, a_yardstick, a_target, a_caster, a_hit);
            }
            if (a_weapon.extraLists)
            {
                for (auto* list : *a_weapon.extraLists)
                {
                    const auto* poison = list ? list->GetByType<RE::ExtraPoison>() : nullptr;
                    if (poison && poison->count > 0)
                    {
                        CaptureItem(poison->poison, true, a_yardstick, a_target, a_caster, a_hit);
                        break;
                    }
                }
            }
        }

        std::uint32_t ReadFlags(const RE::HitData& a_hitData)
        {
            std::uint32_t flags = 0;
            const auto set = [&](Flag a_flag, std::uint32_t a_bit) {
                if (a_hitData.flags.any(a_flag))
                {
                    flags |= a_bit;
                }
            };
            set(Flag::kPowerAttack, Multiplayer::HitFlags::kPowerAttack);
            set(Flag::kLeftHand, Multiplayer::HitFlags::kLeftHand);
            set(Flag::kTimedBash, Multiplayer::HitFlags::kTimedBash);
            set(Flag::kCritical, Multiplayer::HitFlags::kCritical);
            set(Flag::kSneakAttack, Multiplayer::HitFlags::kSneak);
            return flags;
        }

        // The hit's effects on the stand-in that hit processing decides from the HitData:
        // stagger (37710), block hit reaction (37707), reflected damage (38627), timed bash
        // recoil (37708), and the sneak attack's XP and message (38586).
        void Neutralize(RE::HitData& a_hitData)
        {
            a_hitData.stagger = 0.0F;
            a_hitData.percentBlocked = 0.0F;
            a_hitData.reflectedDamage = 0.0F;
            a_hitData.bonusHealthDamageMult = 1.0F;
            a_hitData.flags.reset(Flag::kTimedBash, Flag::kFatal, Flag::kCriticalOnDeath, Flag::kDismemberLimb,
                Flag::kExplodeLimb, Flag::kCrippleLimb, Flag::kDisarm, Flag::kDisableWeapon, Flag::kSneakAttack);
        }

        // The shared enemy's level for a hit on or by one, otherwise the target player's.
        std::uint16_t GetHitLevel(const Target& a_target, const Attacker& a_attacker)
        {
            return a_attacker.enemy != 0 ? a_attacker.level : a_target.level;
        }

        float GetYardstick(const Target& a_target, const Attacker& a_attacker)
        {
            return DamageScale::GetReferenceHealth(GetHitLevel(a_target, a_attacker));
        }

        Multiplayer::Hit MakeHit(const Target& a_target, const Attacker& a_attacker, Multiplayer::HitKind a_kind)
        {
            return Multiplayer::Hit{ .session = a_target.session,
                .targetEnemy = a_target.enemy,
                .attackerEnemy = a_attacker.enemy,
                .targetCompanion = a_target.companion,
                .attackerCompanion = a_attacker.companion,
                .kind = a_kind };
        }

        // Under s_lock.
        const Attacker* FindAttacker(std::uint32_t a_actorHandle)
        {
            const auto found = std::ranges::lower_bound(s_attackers, a_actorHandle, {}, &Attacker::actorHandle);
            return found != s_attackers.end() && found->actorHandle == a_actorHandle ? std::addressof(*found) : nullptr;
        }

        // Under s_lock: a stand-in a_attacker's hit lands on, whatever friendly fire says. A shared
        // enemy's lands on members and their companions, and a companion's on shared enemies.
        const Target* FindAttackerTarget(const Attacker& a_attacker, std::uint32_t a_actorHandle)
        {
            const auto found = std::ranges::find(s_targets, a_actorHandle, &Target::actorHandle);
            if (found == s_targets.end())
            {
                return nullptr;
            }
            const bool lands = a_attacker.enemy != 0 ? found->session != 0 : found->enemy != 0;
            return lands ? std::addressof(*found) : nullptr;
        }

        struct Engagement
        {
            Attacker attacker;
            Target target;
        };

        std::optional<Engagement> FindEngagement(const RE::Actor* a_attacker, const RE::Actor* a_standIn)
        {
            if (!a_attacker || !a_standIn || s_attackerCount.load(std::memory_order_relaxed) == 0)
            {
                return std::nullopt;
            }
            const auto attackerHandle = const_cast<RE::Actor*>(a_attacker)->GetHandle().native_handle();
            const auto standInHandle = const_cast<RE::Actor*>(a_standIn)->GetHandle().native_handle();
            const std::scoped_lock lock{ s_lock };
            const auto* attacker = FindAttacker(attackerHandle);
            const auto* target = attacker ? FindAttackerTarget(*attacker, standInHandle) : nullptr;
            return target ? std::optional{ Engagement{ .attacker = *attacker, .target = *target } } : std::nullopt;
        }

        std::optional<Attacker> FindAttacker(const RE::Actor& a_actor)
        {
            if (s_attackerCount.load(std::memory_order_relaxed) == 0)
            {
                return std::nullopt;
            }
            const auto handle = const_cast<RE::Actor&>(a_actor).GetHandle().native_handle();
            const std::scoped_lock lock{ s_lock };
            const auto* attacker = FindAttacker(handle);
            return attacker ? std::optional{ *attacker } : std::nullopt;
        }

        // After HitData::Populate: physicalDamage is the attacker's damage with its perks,
        // skill, power attack, critical, and sneak multiplier (+0x70), before the target's
        // armor and block, and without difficulty.
        void Measure(RE::HitData& a_hitData, RE::Projectile* a_projectile)
        {
            PROFILE_HOOK(s_captureProfile);
            auto* capture = t_capture;
            if (!capture || std::exchange(capture->measured, true))
            {
                return;
            }
            auto physical = a_hitData.physicalDamage;
            if (a_hitData.flags.any(Flag::kSneakAttack) && a_hitData.bonusHealthDamageMult > 0.0F)
            {
                physical /= a_hitData.bonusHealthDamageMult;
            }
            const auto yardstick = GetYardstick(capture->target, capture->attacker);
            auto hit = MakeHit(capture->target, capture->attacker,
                a_projectile                           ? Multiplayer::HitKind::kArrow
                    : a_hitData.flags.any(Flag::kBash) ? Multiplayer::HitKind::kBash
                                                       : Multiplayer::HitKind::kMelee);
            hit.flags = ReadFlags(a_hitData);
            hit.physical = (std::max)(0.0F, physical) / yardstick;
            hit.stagger = a_hitData.stagger;
            if (const auto* weapon = a_hitData.weapon)
            {
                hit.weapon = FormLookup::MakeFormReference(weapon);
                hit.weaponType = static_cast<std::uint8_t>(weapon->GetWeaponType());
            }
            if (auto* arrow = a_projectile ? a_projectile->As<RE::ArrowProjectile>() : nullptr)
            {
                const auto& data = arrow->GetArrowRuntimeData();
                const auto target = a_hitData.target.get();
                const auto aggressor = a_hitData.aggressor.get();
                CaptureItem(data.enchantItem, false, yardstick, target.get(), aggressor.get(), hit);
                CaptureItem(data.poison, true, yardstick, target.get(), aggressor.get(), hit);
            }
            else
            {
                hit.effects = capture->weaponEffects.effects;
                hit.effectCount = capture->weaponEffects.effectCount;
                hit.items = std::move(capture->weaponEffects.items);
            }
            Neutralize(a_hitData);
            if (auto* target = a_hitData.target.get().get())
            {
                ActorRegistry::MarkPartyHit(target);
            }
            logs::debug(
                "Captured party hit: target={} targetEnemy={:08X} attackerEnemy={:08X} targetCompanion={:08X} "
                "attackerCompanion={:08X} kind={} share={:.4f} "
                "damage={:.2f} yardstick={:.1f} level={} flags={:#x} effects={} items={} stagger={:.2f}",
                static_cast<unsigned long long>(hit.session), hit.targetEnemy, hit.attackerEnemy, hit.targetCompanion,
                hit.attackerCompanion, Multiplayer::GetHitKindName(hit.kind), hit.physical, physical, yardstick,
                GetHitLevel(capture->target, capture->attacker), hit.flags, Multiplayer::DescribeHitEffects(hit),
                Multiplayer::DescribeHitItems(hit), hit.stagger);
            const std::scoped_lock lock{ s_lock };
            if (s_queue.size() < kMaximumQueuedHits)
            {
                s_queue.push_back(std::move(hit));
            }
        }

        // Spells, powers, shouts, staves, and scrolls. A weapon's enchantment and poison count in
        // its melee hit or arrow instead.
        bool IsCapturedSpellType(RE::MagicSystem::SpellType a_type)
        {
            using SpellType = RE::MagicSystem::SpellType;
            switch (a_type)
            {
                case SpellType::kSpell:
                case SpellType::kPower:
                case SpellType::kLesserPower:
                case SpellType::kVoicePower:
                case SpellType::kStaffEnchantment:
                case SpellType::kScroll:
                    return true;
                default:
                    return false;
            }
        }

        struct SpellEffectStrength
        {
            float magnitude{ 0.0F };
            float seconds{ 0.0F };
        };

        // What the target's ActiveEffect would start with before its resistance. The ActiveEffect
        // takes the effect item's magnitude and duration, scales them by the target data's power
        // (ID 34052, after ID 34547 multiplies power by the resistance): the duration, and the
        // magnitude only with kPowerAffectsMagnitude, for a dual cast of a kPowerAffectsDuration
        // effect, otherwise the magnitude to at least 1. Then AdjustForPerks (ActiveEffect vfunc 0,
        // ID 34053) runs the caster's kModSpellDuration and kModSpellMagnitude with (spell,
        // target), followed by the target's incoming entry points, which the victim runs.
        SpellEffectStrength MeasureSpellEffect(
            const RE::MagicTarget::AddTargetData& a_data, RE::Actor& a_caster, RE::Actor& a_target)
        {
            using EffectFlag = RE::EffectSetting::EffectSettingData::Flag;
            const auto& item = a_data.effect->effectItem;
            SpellEffectStrength strength{ .magnitude = item.magnitude, .seconds = static_cast<float>(item.duration) };
            const auto flags = a_data.effect->baseEffect->data.flags;
            if (const auto power = a_data.power; power >= 0.0F && power != 1.0F)
            {
                const bool scalesDuration = a_data.dualCasted && flags.any(EffectFlag::kPowerAffectsDuration);
                if (scalesDuration)
                {
                    strength.seconds *= power;
                }
                if (!scalesDuration || flags.any(EffectFlag::kPowerAffectsMagnitude))
                {
                    strength.magnitude = (std::max)(strength.magnitude * power, 1.0F);
                }
            }
            using EntryPoint = RE::BGSEntryPoint::ENTRY_POINT;
            RE::BGSEntryPoint::HandleEntryPoint(
                EntryPoint::kModSpellDuration, &a_caster, a_data.magicItem, &a_target, &strength.seconds);
            RE::BGSEntryPoint::HandleEntryPoint(
                EntryPoint::kModSpellMagnitude, &a_caster, a_data.magicItem, &a_target, &strength.magnitude);
            return strength;
        }

        struct ContactCredit
        {
            double seconds{ 0.0 };
            bool started{ false };
        };

        // Under s_lock: the seconds a concentration or cloak contact adds, the time since its last
        // fire, or one refresh interval for a new contact.
        ContactCredit CreditContact(std::uint32_t a_actorHandle, const Attacker& a_attacker,
            const RE::MagicItem* a_spell, const RE::Effect* a_effect)
        {
            const auto found = std::ranges::find_if(s_contacts, [&](const Contact& a_contact) {
                return a_contact.actorHandle == a_actorHandle && a_contact.attackerEnemy == a_attacker.enemy
                    && a_contact.attackerCompanion == a_attacker.companion && a_contact.spell == a_spell && a_contact.effect == a_effect;
            });
            if (found == s_contacts.end())
            {
                s_contacts.push_back(Contact{ .actorHandle = a_actorHandle,
                    .attackerEnemy = a_attacker.enemy,
                    .attackerCompanion = a_attacker.companion,
                    .spell = a_spell,
                    .effect = a_effect,
                    .at = s_clock });
                return { .seconds = s_refreshSeconds, .started = true };
            }
            return { .seconds = std::clamp(s_clock - std::exchange(found->at, s_clock), 0.0, kContactGapSeconds) };
        }

        // Under s_lock: the stand-in's open spell hit or heal from the local player or a_attacker.
        OpenSpellHit& OpenSpellHitFor(const Target& a_target, const Attacker& a_attacker, Multiplayer::HitKind a_kind)
        {
            if (auto found = std::ranges::find_if(s_spellHits,
                    [&](const OpenSpellHit& a_open) {
                        return a_open.actorHandle == a_target.actorHandle && a_open.hit.kind == a_kind
                            && a_open.hit.attackerEnemy == a_attacker.enemy
                            && a_open.hit.attackerCompanion == a_attacker.companion;
                    });
                found != s_spellHits.end())
            {
                return *found;
            }
            return s_spellHits.emplace_back(OpenSpellHit{ .actorHandle = a_target.actorHandle,
                .hit = MakeHit(a_target, a_attacker, a_kind),
                .openedAt = s_clock });
        }

        // Under s_lock: a stand-in the local player's hit of a_kind may land on.
        const Target* FindTarget(std::uint32_t a_actorHandle, Multiplayer::HitKind a_kind)
        {
            const auto found = std::ranges::find(s_targets, a_actorHandle, &Target::actorHandle);
            if (found == s_targets.end() || found->companion != 0
                || (a_kind != Multiplayer::HitKind::kHeal && !found->damage))
            {
                return nullptr;
            }
            return std::addressof(*found);
        }

        // Under s_lock: the target a hit of a_kind from a_caster may land on: the local player's, or
        // another attacker's harm, which sets a_attacker.
        const Target* FindCasterTarget(
            std::uint32_t a_actorHandle, const RE::Actor& a_caster, Multiplayer::HitKind a_kind, Attacker& a_attacker)
        {
            if (a_caster.IsPlayerRef())
            {
                a_attacker = {};
                return FindTarget(a_actorHandle, a_kind);
            }
            const auto* attacker = a_kind != Multiplayer::HitKind::kHeal
                ? FindAttacker(const_cast<RE::Actor&>(a_caster).GetHandle().native_handle())
                : nullptr;
            const auto* target = attacker ? FindAttackerTarget(*attacker, a_actorHandle) : nullptr;
            if (target)
            {
                a_attacker = *attacker;
            }
            return target;
        }

        // An effect of the local player's or another attacker's spell, staff, or shout on one of the
        // stand-ins, measured into the stand-in's open hit of a_kind.
        void CaptureEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data, RE::Actor& a_caster,
            Multiplayer::HitKind a_kind, Multiplayer::HitEffectType a_type)
        {
            const auto* item = a_data.magicItem;
            const auto* base = a_data.effect->baseEffect;
            auto* targetRef = a_target.GetTargetStatsObject();
            auto* standIn = targetRef ? targetRef->As<RE::Actor>() : nullptr;
            if (!standIn)
            {
                return;
            }
            const auto handle = standIn->GetHandle().native_handle();
            Attacker attacker;
            {
                const std::scoped_lock lock{ s_lock };
                if (!FindCasterTarget(handle, a_caster, a_kind, attacker))
                {
                    return;
                }
            }
            PROFILE_HOOK(s_captureProfile);
            if (!ConditionsPass(*a_data.effect, standIn, &a_caster))
            {
                static std::atomic_uint32_t skippedCount{ 0 };
                if (const auto count = ++skippedCount; ActorConstants::ShouldLogOccurrence(count))
                {
                    logs::debug("Skipped party spell effect whose conditions fail: spell={:08X} effect={:08X} count={}",
                        item->GetFormID(), base->GetFormID(), count);
                }
                return;
            }
            const auto strength = MeasureSpellEffect(a_data, a_caster, *standIn);
            const bool concentration = item->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;

            const std::scoped_lock lock{ s_lock };
            const auto* target = FindCasterTarget(handle, a_caster, a_kind, attacker);
            if (!target || !(strength.magnitude > 0.0F))
            {
                return;
            }
            const auto yardstick = GetYardstick(*target, attacker);
            auto& open = OpenSpellHitFor(*target, attacker, a_kind);
            if (concentration)
            {
                const auto credit = CreditContact(handle, attacker, item, a_data.effect);
                if (credit.started)
                {
                    logs::debug(
                        "Started party concentration contact: target={} targetEnemy={:08X} attackerEnemy={:08X} "
                        "targetCompanion={:08X} attackerCompanion={:08X} kind={} spell={:08X} effect={:08X} "
                        "magnitude={:.2f}",
                        static_cast<unsigned long long>(target->session), target->enemy, attacker.enemy,
                        target->companion, attacker.companion, Multiplayer::GetHitKindName(a_kind), item->GetFormID(), base->GetFormID(), strength.magnitude);
                }
                if (const auto seconds = static_cast<float>(credit.seconds); seconds > 0.0F)
                {
                    MergeEffect(open.hit, a_type, strength.magnitude * seconds / yardstick, 0.0F);
                }
            }
            else
            {
                const auto seconds = (std::max)(strength.seconds, 0.0F);
                MergeEffect(open.hit, a_type, strength.magnitude * (std::max)(1.0F, seconds) / yardstick, seconds);
                open.due = true;
            }
        }

        bool IsLocalOrAttacker(const RE::Actor& a_actor)
        {
            return a_actor.IsPlayerRef() || IsAttacker(a_actor);
        }

        // The local player or other attacker that cast a captured effect.
        RE::NiPointer<RE::Actor> FindCapturedCaster(const RE::MagicTarget::AddTargetData& a_data)
        {
            using EffectFlag = RE::EffectSetting::EffectSettingData::Flag;
            const auto* item = a_data.magicItem;
            const auto* base = a_data.effect ? a_data.effect->baseEffect : nullptr;
            if (!item || !base || !IsCapturedSpellType(item->GetSpellType())
                || base->data.flags.any(EffectFlag::kNoMagnitude))
            {
                return {};
            }
            return SpellIsolation::FindSourceActor(a_data.caster, IsLocalOrAttacker);
        }

        // The melee weapon's enchantment and poison cast at the actor hit (ID 38627 + 0x194, SE
        // 37673 + 0x185, to ID 38748, SE 37799), before HitData::Populate: it spends the charge
        // through ID 40578 for the player and the poison dose through ID 16000 (SE 15762),
        // which removes ExtraPoison at the last dose.
        struct WeaponEffectsHook
        {
            static void Thunk(
                RE::Actor* a_aggressor, RE::InventoryEntryData* a_weapon, bool a_leftHand, RE::TESObjectREFR* a_target)
            {
                if (auto* capture = t_capture; capture && a_weapon)
                {
                    capture->weaponEffects = {};
                    CaptureWeaponEffects(*a_weapon, GetYardstick(capture->target, capture->attacker), a_target,
                        a_aggressor, capture->weaponEffects);
                }
                _original(a_aggressor, a_weapon, a_leftHand, a_target);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // HitData::Populate (ID 44001) at the actor hit's melee call.
        struct PopulateHook
        {
            static void Thunk(RE::HitData* a_hitData, RE::Actor* a_aggressor, RE::Actor* a_target,
                RE::InventoryEntryData* a_weapon, bool a_leftHand)
            {
                _original(a_hitData, a_aggressor, a_target, a_weapon, a_leftHand);
                if (t_capture && a_hitData)
                {
                    Measure(*a_hitData, nullptr);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The projectile variant (ID 44002) at the actor hit's projectile call.
        struct ProjectilePopulateHook
        {
            static void Thunk(RE::HitData* a_hitData, RE::Actor* a_aggressor, RE::TESObjectREFR* a_target,
                RE::Projectile* a_projectile)
            {
                _original(a_hitData, a_aggressor, a_target, a_projectile);
                if (t_capture && a_hitData)
                {
                    Measure(*a_hitData, a_projectile);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The target's kModIncomingDamage perks at the attack damage step (ID 44016 + 0xB4, SE 42844 +
        // 0xC3) of both populates, before physicalDamage is set. The real target's run in its own
        // world. An enemy's stand-in keeps the perks of this game's NPC, unlike a player's.
        struct IncomingDamageHook
        {
            static void Thunk(RE::BGSEntryPoint::ENTRY_POINT a_entryPoint, RE::Actor* a_target,
                RE::Actor* a_aggressor, RE::TESObjectWEAP* a_weapon, float* a_damage)
            {
                if (t_capture && !t_capture->measured)
                {
                    return;
                }
                _original(a_entryPoint, a_target, a_aggressor, a_weapon, a_damage);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The recoil request in hit processing (ID 38586 + 0x10D5, SE 37633 + 0xEAD): a
        // recoil (kind 0x1D) flagged from the damage-to-health ratio or by chance, through
        // ID 44673 (SE 43467) with the hit actor second. Hit processing reaches a remote
        // actor only for a party hit, whose reaction comes from the victim.
        struct RecoilRequestHook
        {
            static std::uint64_t Thunk(void* a_manager, RE::Actor* a_actor, RE::Actor* a_other, std::uint32_t a_arg4,
                std::uint32_t a_kind, bool a_arg6, void* a_arg7)
            {
                if (ActorRegistry::IsRegistered(a_actor))
                {
                    return 0;
                }
                return _original(a_manager, a_actor, a_other, a_arg4, a_kind, a_arg6, a_arg7);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::UseSkill (vfunc 0xF7), the attacker's weapon skill XP at the actor hit
        // (ID 38627 + 0x2D2, SE 37673 + 0x2C8). A party hit never kills, so its XP would
        // let two members level each other without end; a hit on a shared enemy's stand-in
        // keeps it, as a hit on the enemy would.
        struct AttackerSkillHook
        {
            static void Thunk(
                RE::Actor* a_actor, RE::ActorValue a_skill, float a_points, RE::TESForm* a_advance, std::uint32_t a_arg5)
            {
                if (t_capture && t_capture->target.enemy == 0)
                {
                    return;
                }
                SkillUse::CallOriginal(a_actor, a_skill, a_points, a_advance, a_arg5);
            }
        };
    }

    void InstallHooks()
    {
        const REL::ID actorHit{ RELOCATION_ID(37673, 38627) };
        WeaponEffectsHook::_original = CodeDetour::WriteCallDetour(actorHit, REL::Relocate(0x185, 0x194),
            reinterpret_cast<std::uintptr_t>(&WeaponEffectsHook::Thunk), "party hit weapon effects");
        PopulateHook::_original = CodeDetour::WriteCallDetour(actorHit, REL::Relocate(0x1B7, 0x1C6),
            reinterpret_cast<std::uintptr_t>(&PopulateHook::Thunk), "party hit populate");
        ProjectilePopulateHook::_original = CodeDetour::WriteCallDetour(actorHit, REL::Relocate(0x1A8, 0x1B7),
            reinterpret_cast<std::uintptr_t>(&ProjectilePopulateHook::Thunk), "party hit projectile populate");
        IncomingDamageHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(42844, 44016)),
            REL::Relocate(0xC3, 0xB4), reinterpret_cast<std::uintptr_t>(&IncomingDamageHook::Thunk),
            "party hit incoming damage");
        RecoilRequestHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(37633, 38586)),
            REL::Relocate(0xEAD, 0x10D5), reinterpret_cast<std::uintptr_t>(&RecoilRequestHook::Thunk),
            "remote actor recoil request");
        const bool skill = CodeDetour::WriteIndirectCallDetour(actorHit, REL::Relocate(0x2C8, 0x2D2), SkillUse::kCall,
            reinterpret_cast<std::uintptr_t>(&AttackerSkillHook::Thunk), "party hit attacker skill");
        logs::debug("Party hit capture hooks: weaponEffects={} populate={} projectilePopulate={} incomingDamage={} "
                    "recoil={} skill={}",
            WeaponEffectsHook::_original.address() != 0, PopulateHook::_original.address() != 0,
            ProjectilePopulateHook::_original.address() != 0, IncomingDamageHook::_original.address() != 0,
            RecoilRequestHook::_original.address() != 0, skill);
    }

    void SetTargets(std::vector<Target> a_targets)
    {
        const std::scoped_lock lock{ s_lock };
        s_targets = std::move(a_targets);
    }

    void SetAttackers(Multiplayer::RosterKind a_kind, std::vector<Attacker> a_attackers)
    {
        const bool enemies = a_kind == Multiplayer::RosterKind::kEnemies;
        const std::scoped_lock lock{ s_lock };
        std::erase_if(s_attackers, [&](const Attacker& a_attacker) { return (a_attacker.enemy != 0) == enemies; });
        s_attackers.insert(s_attackers.end(), a_attackers.begin(), a_attackers.end());
        std::ranges::sort(s_attackers, {}, &Attacker::actorHandle);
        s_attackerCount.store(s_attackers.size(), std::memory_order_relaxed);
    }

    bool IsAttacker(const RE::Actor& a_actor)
    {
        return FindAttacker(a_actor).has_value();
    }

    bool IsSharedEnemy(const RE::Actor& a_actor)
    {
        const auto attacker = FindAttacker(a_actor);
        return attacker && attacker->enemy != 0;
    }

    bool IsOwnCompanion(const RE::Actor& a_actor)
    {
        const auto attacker = FindAttacker(a_actor);
        return attacker && attacker->companion != 0;
    }

    bool MayLand(const RE::Actor* a_attacker, const RE::Actor* a_standIn)
    {
        return FindEngagement(a_attacker, a_standIn).has_value();
    }

    bool IsEnemyEngagement(const RE::Actor* a_enemy, const RE::Actor* a_standIn)
    {
        const auto engagement = FindEngagement(a_enemy, a_standIn);
        return engagement && engagement->attacker.enemy != 0;
    }

    bool IsCompanionEngagement(const RE::Actor* a_companion, const RE::Actor* a_standIn)
    {
        const auto engagement = FindEngagement(a_companion, a_standIn);
        return engagement && engagement->attacker.companion != 0 && engagement->target.engaged;
    }

    void Advance(float a_seconds)
    {
        // Game settings live as long as the game; a plugin may change the value at data load.
        static const auto* setting = [] {
            auto* settings = RE::GameSettingCollection::GetSingleton();
            return settings ? settings->GetSetting("fMagicCasterTargetUpdateInterval") : nullptr;
        }();
        const auto refreshSeconds = setting ? setting->GetFloat() : 0.0F;
        const std::scoped_lock lock{ s_lock };
        s_refreshSeconds = refreshSeconds > 0.0F ? (std::min)(refreshSeconds, static_cast<float>(kContactGapSeconds))
                                                 : kDefaultRefreshSeconds;
        s_clock += a_seconds;
        std::erase_if(s_contacts, [](const Contact& a_contact) { return s_clock - a_contact.at > kContactGapSeconds; });
    }

    void DrainHits(std::vector<Multiplayer::Hit>& a_hits)
    {
        const std::scoped_lock lock{ s_lock };
        a_hits.swap(s_queue);
        s_queue.clear();
        std::erase_if(s_spellHits, [&](OpenSpellHit& a_open) {
            if (!a_open.due && s_clock - a_open.openedAt < kSpellBatchSeconds)
            {
                return false;
            }
            // The server refuses a spell hit or heal without an effect.
            const auto effects = std::span{ a_open.hit.effects.data(), a_open.hit.effectCount };
            if (std::ranges::none_of(effects, [](const Multiplayer::HitEffect& a_effect) {
                    return Multiplayer::QuantizeHitShare(a_effect.share) != 0;
                }))
            {
                return true;
            }
            logs::debug("Captured party spell hit: target={} kind={} effects={}",
                static_cast<unsigned long long>(a_open.hit.session), Multiplayer::GetHitKindName(a_open.hit.kind),
                Multiplayer::DescribeHitEffects(a_open.hit));
            a_hits.push_back(std::move(a_open.hit));
            return true;
        });
    }

    void CaptureSpellEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data)
    {
        const auto caster = FindCapturedCaster(a_data);
        // A shared enemy's shout harms the member and its companions where the member's own world has it.
        if (!caster || (GameplayPolicy::IsShoutSpell(a_data.magicItem) && IsSharedEnemy(*caster)))
        {
            return;
        }
        if (const auto type = ClassifyEffect(*a_data.effect->baseEffect))
        {
            CaptureEffect(a_target, a_data, *caster, Multiplayer::HitKind::kSpell, *type);
        }
    }

    bool IsCapturedHarm(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data)
    {
        auto* standIn = a_target.GetTargetAsActor();
        const auto caster
            = standIn ? SpellIsolation::FindSourceActor(a_data.caster, IsLocalOrAttacker) : RE::NiPointer<RE::Actor>{};
        if (!caster)
        {
            return false;
        }
        const auto handle = standIn->GetHandle().native_handle();
        Attacker attacker;
        const std::scoped_lock lock{ s_lock };
        return FindCasterTarget(handle, *caster, Multiplayer::HitKind::kSpell, attacker) != nullptr;
    }

    void CaptureHealEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data)
    {
        // Every effect on every actor passes here, so the cheap test comes first.
        const auto* base = a_data.effect ? a_data.effect->baseEffect : nullptr;
        if (base && GameplayPolicy::IsHealEffect(*base))
        {
            if (const auto caster = FindCapturedCaster(a_data); caster && caster->IsPlayerRef())
            {
                CaptureEffect(
                    a_target, a_data, *caster, Multiplayer::HitKind::kHeal, Multiplayer::HitEffectType::kHealth);
            }
        }
    }

    void NeutralizeSpellHit(RE::Actor& a_target, RE::HitData& a_hitData)
    {
        // A melee hit or arrow is neutralized at its populate, possibly before its hit
        // processing runs later from the task queue (ID 36905) on a copy.
        if (t_capture)
        {
            return;
        }
        const auto source = a_hitData.sourceRef.get();
        switch (source ? source->GetFormType() : RE::FormType::None)
        {
            case RE::FormType::ProjectileMissile:
            case RE::FormType::ProjectileGrenade:
            case RE::FormType::ProjectileBeam:
            case RE::FormType::ProjectileFlame:
            case RE::FormType::ProjectileCone:
            case RE::FormType::ProjectileBarrier:
            case RE::FormType::Explosion:
                break;
            default:
                return;
        }
        const auto aggressor = a_hitData.aggressor.get();
        const bool captured = aggressor
            && (aggressor->IsPlayerRef() ? IsTarget(a_target) : MayLand(aggressor.get(), &a_target));
        if (!captured)
        {
            return;
        }
        Neutralize(a_hitData);
        ActorRegistry::MarkPartyHit(&a_target);
    }

    bool IsTarget(const RE::Actor& a_target)
    {
        const auto handle = const_cast<RE::Actor&>(a_target).GetHandle().native_handle();
        const std::scoped_lock lock{ s_lock };
        return FindTarget(handle, Multiplayer::HitKind::kMelee) != nullptr;
    }

    Multiplayer::SessionID FindSession(const RE::Actor& a_standIn)
    {
        const auto found = FindPartyActor(a_standIn);
        return found.companion == 0 ? found.session : 0;
    }

    Multiplayer::PartyActor FindPartyActor(const RE::Actor& a_standIn)
    {
        const auto handle = const_cast<RE::Actor&>(a_standIn).GetHandle().native_handle();
        const std::scoped_lock lock{ s_lock };
        const auto found = std::ranges::find(s_targets, handle, &Target::actorHandle);
        return found != s_targets.end()
            ? Multiplayer::PartyActor{ .session = found->session, .companion = found->companion }
            : Multiplayer::PartyActor{};
    }

    RE::ObjectRefHandle FindStandIn(Multiplayer::SessionID a_session)
    {
        std::uint32_t handle = 0;
        {
            const std::scoped_lock lock{ s_lock };
            const auto found = std::ranges::find_if(s_targets, [a_session](const Target& a_target) {
                return a_target.session == a_session && a_target.companion == 0;
            });
            if (found == s_targets.end())
            {
                return {};
            }
            handle = found->actorHandle;
        }
        const auto standIn = RE::TESObjectREFR::LookupByHandle(handle);
        return standIn ? standIn->GetHandle() : RE::ObjectRefHandle{};
    }

    bool Begin(const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target, const RE::Projectile* a_projectile)
    {
        const bool local = a_aggressor && a_aggressor->IsPlayerRef();
        if (!a_aggressor || !a_target || t_capture || (!local && s_attackerCount.load(std::memory_order_relaxed) == 0)
            || (a_projectile && !a_projectile->As<RE::ArrowProjectile>()))
        {
            return false;
        }
        const auto handle = const_cast<RE::TESObjectREFR*>(a_target)->GetHandle().native_handle();
        {
            const std::scoped_lock lock{ s_lock };
            if (local)
            {
                const auto* found = FindTarget(handle, Multiplayer::HitKind::kMelee);
                if (!found)
                {
                    return false;
                }
                t_storage = Capture{ .target = *found };
            }
            else
            {
                const auto* attacker = FindAttacker(const_cast<RE::Actor*>(a_aggressor)->GetHandle().native_handle());
                const auto* found = attacker ? FindAttackerTarget(*attacker, handle) : nullptr;
                if (!found)
                {
                    return false;
                }
                t_storage = Capture{ .target = *found, .attacker = *attacker };
            }
        }
        t_capture = &t_storage;
        return true;
    }

    void End()
    {
        t_capture = nullptr;
    }
}
