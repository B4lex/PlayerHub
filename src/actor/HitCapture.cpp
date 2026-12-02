#include "actor/HitCapture.h"
#include "actor/ActorRegistry.h"
#include "actor/DamageScale.h"
#include "forms/FormLookup.h"
#include "runtime/Profiling.h"

#include <algorithm>
#include <array>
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

        struct Capture
        {
            Target target;
            // Only effects and effectCount: the melee weapon's, read before the engine spends them.
            Multiplayer::Hit weaponEffects;
            bool measured{ false };
        };

        std::mutex s_lock;
        std::vector<Target> s_targets;
        std::vector<Multiplayer::Hit> s_queue;

        // The party hit running on this thread, between Begin and End.
        thread_local Capture* t_capture = nullptr;
        thread_local Capture t_storage;

        PROFILE_HOOK_COUNTER(s_captureProfile, "party hit capture");

        std::optional<Multiplayer::HitEffectType> ClassifyEffect(const RE::EffectSetting& a_effect)
        {
            using Archetype = RE::EffectSetting::Archetype;
            const auto archetype = a_effect.GetArchetype();
            if ((archetype != Archetype::kValueModifier && archetype != Archetype::kDualValueModifier
                    && archetype != Archetype::kPeakValueModifier)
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

        // An item's health damage, as the total over each effect's duration. a_poison counts
        // every effect as poison, since the engine resists a poison as a whole.
        void AddEffects(const RE::MagicItem* a_item, bool a_poison, float a_yardstick, Multiplayer::Hit& a_hit)
        {
            if (!a_item)
            {
                return;
            }
            for (const auto* effect : a_item->effects)
            {
                const auto* base = effect ? effect->baseEffect : nullptr;
                const auto type = base ? ClassifyEffect(*base) : std::nullopt;
                if (!type || effect->effectItem.magnitude <= 0.0F)
                {
                    continue;
                }
                const auto finalType = a_poison ? Multiplayer::HitEffectType::kPoison : *type;
                const auto seconds = static_cast<float>(effect->effectItem.duration);
                const auto share = effect->effectItem.magnitude * (std::max)(1.0F, seconds) / a_yardstick;
                const auto effects = std::span{ a_hit.effects.data(), a_hit.effectCount };
                if (auto found = std::ranges::find(effects, finalType, &Multiplayer::HitEffect::type);
                    found != effects.end())
                {
                    found->share += share;
                    found->durationSeconds = (std::max)(found->durationSeconds, seconds);
                }
                else if (a_hit.effectCount < Multiplayer::kMaximumHitEffects)
                {
                    a_hit.effects[a_hit.effectCount++]
                        = Multiplayer::HitEffect{ .type = finalType, .share = share, .durationSeconds = seconds };
                }
            }
        }

        void CaptureWeaponEffects(const RE::InventoryEntryData& a_weapon, float a_yardstick, Multiplayer::Hit& a_hit)
        {
            const auto charge = a_weapon.GetEnchantmentCharge();
            if (!charge || *charge > 0.0)
            {
                AddEffects(a_weapon.GetEnchantment(), false, a_yardstick, a_hit);
            }
            if (a_weapon.extraLists)
            {
                for (auto* list : *a_weapon.extraLists)
                {
                    const auto* poison = list ? list->GetByType<RE::ExtraPoison>() : nullptr;
                    if (poison && poison->count > 0)
                    {
                        AddEffects(poison->poison, true, a_yardstick, a_hit);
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
            const auto yardstick = DamageScale::GetReferenceHealth(capture->target.level);
            Multiplayer::Hit hit{ .session = capture->target.session,
                .kind = a_projectile                                   ? Multiplayer::HitKind::kArrow
                    : a_hitData.flags.any(Flag::kBash) ? Multiplayer::HitKind::kBash
                                                                       : Multiplayer::HitKind::kMelee,
                .flags = ReadFlags(a_hitData),
                .basis = Multiplayer::HitBasis::kReferenceHealth,
                .physical = (std::max)(0.0F, physical) / yardstick,
                .stagger = a_hitData.stagger };
            if (const auto* weapon = a_hitData.weapon)
            {
                hit.weapon = FormLookup::MakeFormReference(weapon);
                hit.weaponType = static_cast<std::uint8_t>(weapon->GetWeaponType());
            }
            if (auto* arrow = a_projectile ? a_projectile->As<RE::ArrowProjectile>() : nullptr)
            {
                const auto& data = arrow->GetArrowRuntimeData();
                AddEffects(data.enchantItem, false, yardstick, hit);
                AddEffects(data.poison, true, yardstick, hit);
            }
            else
            {
                hit.effects = capture->weaponEffects.effects;
                hit.effectCount = capture->weaponEffects.effectCount;
            }
            Neutralize(a_hitData);
            if (auto* target = a_hitData.target.get().get())
            {
                ActorRegistry::MarkPartyHit(target);
            }
            logs::debug("Captured party hit: target={} kind={} share={:.4f} damage={:.2f} yardstick={:.1f} level={} "
                        "flags={:#x} effects={} stagger={:.2f}",
                static_cast<unsigned long long>(hit.session), Multiplayer::GetHitKindName(hit.kind), hit.physical,
                physical, yardstick, capture->target.level, hit.flags, Multiplayer::DescribeHitEffects(hit),
                hit.stagger);
            const std::scoped_lock lock{ s_lock };
            if (s_queue.size() < kMaximumQueuedHits)
            {
                s_queue.push_back(std::move(hit));
            }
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
                    CaptureWeaponEffects(*a_weapon, DamageScale::GetReferenceHealth(capture->target.level),
                        capture->weaponEffects);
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
        // let two members level each other without end.
        struct AttackerSkillHook
        {
            static void Thunk(
                RE::Actor* a_actor, RE::ActorValue a_skill, float a_points, RE::TESForm* a_advance, std::uint32_t a_arg5)
            {
                if (t_capture)
                {
                    return;
                }
                using func_t = void(RE::Actor*, RE::ActorValue, float, RE::TESForm*, std::uint32_t);
                constexpr std::size_t kUseSkill = 0xF7;
                const auto* vtable = *reinterpret_cast<func_t* const* const*>(a_actor);
                vtable[kUseSkill](a_actor, a_skill, a_points, a_advance, a_arg5);
            }
        };

        constexpr std::array<std::uint8_t, 6> kUseSkillCall{ 0xFF, 0x90, 0xB8, 0x07, 0x00, 0x00 }; // call [rax+7B8h]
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
        RecoilRequestHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(37633, 38586)),
            REL::Relocate(0xEAD, 0x10D5), reinterpret_cast<std::uintptr_t>(&RecoilRequestHook::Thunk),
            "remote actor recoil request");
        const bool skill = CodeDetour::WriteIndirectCallDetour(actorHit, REL::Relocate(0x2C8, 0x2D2), kUseSkillCall,
            reinterpret_cast<std::uintptr_t>(&AttackerSkillHook::Thunk), "party hit attacker skill");
        logs::debug("Party hit capture hooks: weaponEffects={} populate={} projectilePopulate={} recoil={} skill={}",
            WeaponEffectsHook::_original.address() != 0, PopulateHook::_original.address() != 0,
            ProjectilePopulateHook::_original.address() != 0, RecoilRequestHook::_original.address() != 0, skill);
    }

    void SetTargets(std::vector<Target> a_targets)
    {
        const std::scoped_lock lock{ s_lock };
        s_targets = std::move(a_targets);
    }

    void DrainHits(std::vector<Multiplayer::Hit>& a_hits)
    {
        const std::scoped_lock lock{ s_lock };
        a_hits.swap(s_queue);
        s_queue.clear();
    }

    bool IsTarget(const RE::Actor& a_target)
    {
        const auto handle = const_cast<RE::Actor&>(a_target).GetHandle().native_handle();
        const std::scoped_lock lock{ s_lock };
        return std::ranges::contains(s_targets, handle, &Target::actorHandle);
    }

    bool Begin(const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target, const RE::Projectile* a_projectile)
    {
        if (!a_aggressor || !a_target || !a_aggressor->IsPlayerRef() || t_capture
            || (a_projectile && !a_projectile->As<RE::ArrowProjectile>()))
        {
            return false;
        }
        const auto handle = const_cast<RE::TESObjectREFR*>(a_target)->GetHandle().native_handle();
        {
            const std::scoped_lock lock{ s_lock };
            const auto found = std::ranges::find(s_targets, handle, &Target::actorHandle);
            if (found == s_targets.end())
            {
                return false;
            }
            t_storage = Capture{ .target = *found };
        }
        t_capture = &t_storage;
        return true;
    }

    void End()
    {
        t_capture = nullptr;
    }
}
