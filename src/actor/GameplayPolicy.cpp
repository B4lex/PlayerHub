#include "actor/GameplayPolicy.h"
#include "actor/ActorRegistry.h"
#include "actor/HitCapture.h"
#include "config/PluginConfig.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace GameplayPolicy
{
    namespace
    {
        constexpr Config::GameplaySettings kDefaults{};

        // Written by Update on the main loop and read by hooks on job and AI threads.
        // Each flag stands alone, so relaxed order is enough.
        std::atomic_bool s_showSpellEffects{ kDefaults.showSpellEffects };
        std::atomic_bool s_showShoutEffects{ kDefaults.showShoutEffects };
        std::atomic_bool s_questingMode{ kDefaults.questingMode };

        std::optional<std::uint64_t> s_configRevision;
        std::optional<Config::GameplaySettings> s_applied;

        // The latest explosions of remote projectiles: the reference handle above kSourceBits, the
        // Source below; 0 for none. An overwritten one was processed long before, as explosions take
        // their targets within a moment.
        constexpr std::uint32_t kSourceBits = 8;
        std::array<std::atomic_uint64_t, 64> s_explosionSources{};
        std::atomic<std::size_t> s_nextExplosionSource{ 0 };

        std::optional<Source> FindRememberedSource(RE::Explosion& a_explosion)
        {
            const std::uint64_t handle = a_explosion.GetHandle().native_handle();
            if (handle == 0)
            {
                return std::nullopt;
            }
            for (const auto& entry : s_explosionSources)
            {
                const auto value = entry.load(std::memory_order_relaxed);
                if (value >> kSourceBits == handle)
                {
                    return static_cast<Source>(value & ((1U << kSourceBits) - 1U));
                }
            }
            return std::nullopt;
        }

        bool Load(const std::atomic_bool& a_flag)
        {
            return a_flag.load(std::memory_order_relaxed);
        }

        void Store(std::atomic_bool& a_flag, bool a_value)
        {
            a_flag.store(a_value, std::memory_order_relaxed);
        }
    }

    void Update()
    {
        const auto revision = Config::GetRevision();
        if (s_configRevision == revision)
        {
            return;
        }
        s_configRevision = revision;
        const auto settings = Config::Get()->gameplay;
        if (s_applied == settings)
        {
            return;
        }
        s_applied = settings;
        Store(s_showSpellEffects, settings.showSpellEffects);
        Store(s_showShoutEffects, settings.showShoutEffects);
        Store(s_questingMode, settings.questingMode);
        logs::debug("Gameplay policy: showSpellEffects={} showShoutEffects={} questingMode={}",
            settings.showSpellEffects, settings.showShoutEffects, settings.questingMode);
    }

    bool ShowsSpellEffects(bool a_partyMember)
    {
        return a_partyMember || Load(s_showSpellEffects);
    }

    bool ShowsSpellEffects(const RE::Actor* a_actor)
    {
        return ShowsSpellEffects(ActorRegistry::IsPartyMember(a_actor) || ActorRegistry::IsCompanion(a_actor));
    }

    bool ShowsShoutEffects(const RE::Actor* a_actor)
    {
        return Load(s_showShoutEffects) || ActorRegistry::IsPartyMember(a_actor)
            || ActorRegistry::IsSharedActor(a_actor);
    }

    bool IsQuestingMode()
    {
        return Load(s_questingMode);
    }

    RE::Actor* GetCountedKiller(RE::Actor* a_killer)
    {
        if (!IsQuestingMode() || !ActorRegistry::IsRegistered(a_killer) || ActorRegistry::IsEnemy(a_killer))
        {
            return a_killer;
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        return player ? player : a_killer;
    }

    bool IsHealEffect(const RE::EffectSetting& a_effect)
    {
        using Archetype = RE::EffectSetting::Archetype;
        const auto archetype = a_effect.GetArchetype();
        return (archetype == Archetype::kValueModifier || archetype == Archetype::kDualValueModifier)
            && a_effect.data.primaryAV == RE::ActorValue::kHealth && !a_effect.IsDetrimental() && !a_effect.IsHostile();
    }

    bool IsHeal(const RE::MagicItem* a_item)
    {
        using SpellType = RE::MagicSystem::SpellType;
        if (!a_item)
        {
            return false;
        }
        switch (a_item->GetSpellType())
        {
        case SpellType::kSpell:
        case SpellType::kStaffEnchantment:
        case SpellType::kScroll:
            break;
        default:
            return false;
        }
        bool heals = false;
        for (const auto* effect : a_item->effects)
        {
            const auto* base = effect ? effect->baseEffect : nullptr;
            if (!base)
            {
                continue;
            }
            if (base->IsDetrimental() || base->IsHostile())
            {
                return false;
            }
            heals = heals || IsHealEffect(*base);
        }
        return heals;
    }

    bool IsShoutSpell(const RE::MagicItem* a_item)
    {
        return a_item && a_item->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower;
    }

    Source Classify(const RE::MagicItem* a_item)
    {
        if (!a_item)
        {
            return Source::kSpell;
        }
        if (IsHeal(a_item))
        {
            return Source::kHeal;
        }
        using SpellType = RE::MagicSystem::SpellType;
        switch (a_item->GetSpellType())
        {
        case SpellType::kVoicePower:
        case SpellType::kPower:
        case SpellType::kLesserPower:
            return Source::kShout;
        // A weapon's or an ammunition's enchantment, an explosion's from exploding
        // ammunition, and a poison reach targets through a hit.
        case SpellType::kEnchantment:
        case SpellType::kPoison:
            return Source::kAttack;
        default:
            return Source::kSpell;
        }
    }

    Source Classify(const RE::Projectile& a_projectile)
    {
        if (a_projectile.GetFormType() == RE::FormType::ProjectileArrow)
        {
            return Source::kAttack;
        }
        return Classify(a_projectile.GetProjectileRuntimeData().spell);
    }

    Source Classify(RE::Explosion& a_explosion)
    {
        const auto& data = a_explosion.GetExplosionRuntimeData();
        if (data.weaponSource)
        {
            return Source::kAttack;
        }
        // A projectile's explosion gets a magic caster of its own (constructor, ID 43827, SE 42655), which
        // holds no spell but the explosion's enchantment.
        if (const auto source = FindRememberedSource(a_explosion))
        {
            return *source;
        }
        return Classify(data.magicCaster ? data.magicCaster->currentSpell : nullptr);
    }

    void RememberSource(RE::Explosion& a_explosion, Source a_source)
    {
        const std::uint64_t handle = a_explosion.GetHandle().native_handle();
        const auto index = s_nextExplosionSource.fetch_add(1, std::memory_order_relaxed);
        s_explosionSources[index % s_explosionSources.size()].store(
            handle << kSourceBits | static_cast<std::uint64_t>(a_source), std::memory_order_relaxed);
    }

    Source Classify(RE::TESObjectREFR& a_source)
    {
        switch (a_source.GetFormType())
        {
        case RE::FormType::ActorCharacter:
            return Source::kAttack;
        case RE::FormType::ProjectileMissile:
        case RE::FormType::ProjectileArrow:
        case RE::FormType::ProjectileGrenade:
        case RE::FormType::ProjectileBeam:
        case RE::FormType::ProjectileFlame:
        case RE::FormType::ProjectileCone:
        case RE::FormType::ProjectileBarrier:
            return Classify(static_cast<const RE::Projectile&>(a_source));
        case RE::FormType::Explosion:
            return Classify(static_cast<RE::Explosion&>(a_source));
        default:
            return Source::kSpell;
        }
    }

    // HitCapture's damage targets are the party members' stand-ins while friendly fire is on.
    // A weapon's enchantment or poison reaches the player through the member's hit. Friendly
    // fire governs harm alone, so a member's heal acts whatever it says.
    bool MayAffectWorld(Source a_source, const RE::Actor* a_actor)
    {
        if (!a_actor || a_source == Source::kAttack)
        {
            return false;
        }
        if (ActorRegistry::IsPartyMember(a_actor))
        {
            return a_source == Source::kHeal || HitCapture::IsTarget(*a_actor);
        }
        return a_source == Source::kShout && ActorRegistry::IsEnemy(a_actor);
    }

    bool MayDamageObjects(const RE::Actor* a_actor)
    {
        return ActorRegistry::IsPartyMember(a_actor);
    }

    bool MayReach(Source a_source, const RE::Actor* a_caster, RE::TESObjectREFR* a_target)
    {
        auto* actor = a_target ? a_target->As<RE::Actor>() : nullptr;
        // A shared enemy's allies and the party's stand-ins take its shout in their own worlds,
        // and the member's own hostile actors are held; the player, its companions, and the world
        // around them take its impacts.
        if (ActorRegistry::IsEnemy(a_caster))
        {
            return !actor || actor->IsPlayerRef() || HitCapture::IsOwnCompanion(*actor);
        }
        // A heal lands on the players alone: on the local player, and on remote actors for show.
        if (a_source == Source::kHeal)
        {
            return actor && (actor->IsPlayerRef() || ActorRegistry::IsRegistered(actor));
        }
        if (!actor || actor->IsPlayerRef() || ActorRegistry::IsRegistered(actor))
        {
            return true;
        }
        // A leader's shared enemy takes a member's harm from the member's own hit on its stand-in.
        auto* player = RE::PlayerCharacter::GetSingleton();
        // Actor::IsHostileToActor (ID 37537) is also true for an actor whose combat group targets
        // the player (ID 38571), such as a neutral one the player attacked.
        return player && !HitCapture::IsSharedEnemy(*actor) && actor->IsHostileToActor(player);
    }

    bool ShowsNativeFire(const RE::MagicItem* a_spell, const RE::Actor* a_actor)
    {
        return Classify(a_spell) == Source::kShout ? ShowsShoutEffects(a_actor) : ShowsSpellEffects(a_actor);
    }
}
