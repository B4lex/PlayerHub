#include "actor/HitApplication.h"
#include "actor/DamageScale.h"
#include "actor/PlayerDown.h"
#include "actor/SkillUse.h"
#include "forms/DynamicForm.h"
#include "forms/FormLookup.h"
#include "forms/RuntimeMagicItem.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <tuple>
#include <utility>
#include <vector>

namespace HitApplication
{
    namespace
    {
        using Flag = RE::HitData::Flag;
        using Seconds = std::chrono::duration<float>;

        constexpr Seconds kBlockGrace{ 0.15F };
        constexpr Seconds kBlockHistory{ 3.0F };

        // Candlelight: a fire-and-forget self spell with one effect and no conditions.
        const Multiplayer::FormReference kTemplateSpell{ .plugin = "Skyrim.esm", .localFormID = 0x043324 };
        // Contact damage effects whose resistance matches the type.
        constexpr std::array<RE::FormID, 5> kEffects{
            0x0004605A, // EnchFireDamageFFContact, ResistFire
            0x0004605B, // EnchFrostDamageFFContact, ResistFrost
            0x0004605C, // EnchShockDamageFFContact, ResistShock
            0x0003EB42, // AlchDamageHealth, PoisonResist
            0x000EA075, // UnspecifiedDamageFFAimed, no resistance
        };
        // AlchRestoreHealth: a beneficial value modifier on health.
        constexpr RE::FormID kHealEffect = 0x0003EB15;

        struct Context
        {
            RE::Actor* standIn{ nullptr };
            RE::Actor* victim{ nullptr };
            // Set when the victim is the local player, whose block the hit's time picks.
            RE::PlayerCharacter* player{ nullptr };
            const Multiplayer::Hit* hit{ nullptr };
            float damage{ 0.0F };
            bool blocked{ false };
        };

        // Set on the game thread for the length of Apply's actor hit, so the hooks see it
        // only there.
        thread_local Context* t_context = nullptr;

        struct BlockChange
        {
            Clock::time_point at;
            bool blocking{ false };
        };

        // Game thread only.
        std::deque<BlockChange> s_blockChanges;
        // Damage spells by effect type, whole seconds, and silence; never deleted.
        std::map<std::tuple<Multiplayer::HitEffectType, std::uint32_t, bool>, RE::SpellItem*> s_spells;
        // Silent copies of kEffects by type; never deleted.
        std::map<Multiplayer::HitEffectType, RE::EffectSetting*> s_silentEffects;
        // Heal spells by whole seconds, and the silent copy of kHealEffect they share; never deleted.
        std::map<std::uint32_t, RE::SpellItem*> s_healSpells;
        RE::EffectSetting* s_silentHealEffect = nullptr;
        bool s_silentHealEffectMade = false;
        // The same spells for the isolation hooks on any thread. By pointer: loading a save gives a
        // runtime form whose ID the save uses a new one (ID 35588).
        std::mutex s_castSpellsLock;
        std::vector<const RE::MagicItem*> s_castSpells;

        // The item Apply casts, for the isolation hooks while its targets are added on this thread.
        thread_local const RE::MagicItem* t_castItem = nullptr;

        bool IsLocalVictim(const RE::TESObjectREFR* a_target)
        {
            return t_context && a_target == t_context->victim;
        }

        // Whether the player blocked at any moment within the grace window around a_time.
        // Each change holds until the next; before the oldest kept one, its opposite held.
        bool WasBlocking(RE::PlayerCharacter& a_player, Clock::time_point a_time)
        {
            if (s_blockChanges.empty())
            {
                return a_player.IsBlocking();
            }
            const auto from = a_time - std::chrono::duration_cast<Clock::duration>(kBlockGrace);
            const auto to = a_time + std::chrono::duration_cast<Clock::duration>(kBlockGrace);
            auto end = (Clock::time_point::max)();
            for (auto change = s_blockChanges.rbegin(); change != s_blockChanges.rend(); ++change)
            {
                if (change->blocking && change->at <= to && end > from)
                {
                    return true;
                }
                end = change->at;
                if (end <= from)
                {
                    return false;
                }
            }
            return !s_blockChanges.front().blocking;
        }

        // A spell hit's damage lands beside the member's native spell, which shows its own
        // shader, art, and sounds, raises the hit event, and drains frost's stamina and shock's
        // magicka: the copy changes health alone and shows and sounds nothing. EffectSetting::Copy
        // (ID 11059) copies no keywords or sounds; the keywords stay for incoming perk
        // conditions, such as Elemental Protection's.
        RE::EffectSetting* MakeSilentEffect(RE::EffectSetting& a_source)
        {
            auto* effect = DynamicForm::Create<RE::EffectSetting>();
            if (!effect)
            {
                return nullptr;
            }
            effect->Copy(std::addressof(a_source));
            if (const auto keywords = a_source.GetKeywords(); !keywords.empty())
            {
                effect->AddKeywords(std::vector<RE::BGSKeyword*>{ keywords.begin(), keywords.end() });
            }
            using EffectFlag = RE::EffectSetting::EffectSettingData::Flag;
            auto& data = effect->data;
            data.archetype = RE::EffectSetting::Archetype::kValueModifier;
            data.primaryAV = RE::ActorValue::kHealth;
            data.secondaryAV = RE::ActorValue::kNone;
            data.secondAVWeight = 0.0F;
            data.flags.set(EffectFlag::kNoHitEvent, EffectFlag::kNoHitEffect, EffectFlag::kPainless);
            data.light = nullptr;
            data.effectShader = nullptr;
            data.enchantShader = nullptr;
            data.castingArt = nullptr;
            data.hitEffectArt = nullptr;
            data.impactDataSet = nullptr;
            data.enchantEffectArt = nullptr;
            data.hitVisuals = nullptr;
            data.enchantVisuals = nullptr;
            data.imageSpaceMod = nullptr;
            effect->effectSounds.clear();
            return effect;
        }

        RE::EffectSetting* GetSilentEffect(Multiplayer::HitEffectType a_type, RE::EffectSetting& a_source)
        {
            if (const auto found = s_silentEffects.find(a_type); found != s_silentEffects.end())
            {
                return found->second;
            }
            auto* effect = MakeSilentEffect(a_source);
            s_silentEffects.emplace(a_type, effect);
            if (!effect)
            {
                logs::error("Party hit silent damage effect could not be created: type={}",
                    Multiplayer::GetHitEffectTypeName(a_type));
            }
            return effect;
        }

        // A heal lands beside the member's native spell, which presents it. kNoDuration would
        // make the copy restore its magnitude at once instead of per second over the duration.
        RE::EffectSetting* GetSilentHealEffect()
        {
            if (std::exchange(s_silentHealEffectMade, true))
            {
                return s_silentHealEffect;
            }
            auto* source = RE::TESForm::LookupByID<RE::EffectSetting>(kHealEffect);
            s_silentHealEffect = source ? MakeSilentEffect(*source) : nullptr;
            if (!s_silentHealEffect)
            {
                logs::error("Party heal effect could not be created: source={}", source != nullptr);
                return nullptr;
            }
            using EffectFlag = RE::EffectSetting::EffectSettingData::Flag;
            s_silentHealEffect->data.flags.reset(
                EffectFlag::kHostile, EffectFlag::kDetrimental, EffectFlag::kRecover, EffectFlag::kNoDuration);
            return s_silentHealEffect;
        }

        // A runtime fire-and-forget target-actor spell copied from Candlelight onto a_effect, whose
        // magnitude the cast overrides.
        RE::SpellItem* MakeSpell(RE::EffectSetting& a_effect, std::uint32_t a_seconds, bool a_hostile)
        {
            auto* spellTemplate = FormLookup::ResolveForm<RE::SpellItem>(kTemplateSpell);
            auto* spell = spellTemplate ? DynamicForm::Create<RE::SpellItem>() : nullptr;
            if (!spell)
            {
                return nullptr;
            }
            spell->Copy(spellTemplate);
            spell->fullName = a_effect.GetFullName();
            auto* entry = spell->effects.empty() ? nullptr : spell->effects.front();
            if (!entry)
            {
                return nullptr;
            }
            entry->baseEffect = std::addressof(a_effect);
            entry->effectItem.magnitude = 0.0F;
            entry->effectItem.area = 0;
            entry->effectItem.duration = a_seconds;
            entry->cost = 0.0F;
            spell->data.spellType = RE::MagicSystem::SpellType::kSpell;
            spell->data.castingType = RE::MagicSystem::CastingType::kFireAndForget;
            spell->data.delivery = RE::MagicSystem::Delivery::kTargetActor;
            spell->data.chargeTime = 0.0F;
            spell->avEffectSetting = nullptr;
            // Actor::CheckResistance (ID 38737) returns 1 for a spell without hostile effects,
            // and the template has none.
            spell->hostileCount = a_hostile ? 1 : 0;
            {
                const std::scoped_lock lock{ s_castSpellsLock };
                s_castSpells.push_back(spell);
            }
            logs::debug("Party hit spell created: spell={:08X} effect={:08X} hostile={} seconds={}", spell->GetFormID(),
                a_effect.GetFormID(), a_hostile, a_seconds);
            return spell;
        }

        RE::SpellItem* GetSpell(Multiplayer::HitEffectType a_type, std::uint32_t a_seconds, bool a_silent)
        {
            const auto key = std::tuple{ a_type, a_seconds, a_silent };
            if (const auto found = s_spells.find(key); found != s_spells.end())
            {
                return found->second;
            }
            auto* effect = RE::TESForm::LookupByID<RE::EffectSetting>(
                kEffects[static_cast<std::size_t>(a_type) - static_cast<std::size_t>(Multiplayer::HitEffectType::kFire)]);
            if (effect && a_silent)
            {
                effect = GetSilentEffect(a_type, *effect);
            }
            auto* spell = effect ? MakeSpell(*effect, a_seconds, true) : nullptr;
            if (!spell)
            {
                logs::error("Party hit damage spell could not be created: type={} silent={} effect={}",
                    Multiplayer::GetHitEffectTypeName(a_type), a_silent, effect != nullptr);
            }
            s_spells.emplace(key, spell);
            return spell;
        }

        RE::SpellItem* GetHealSpell(std::uint32_t a_seconds)
        {
            if (const auto found = s_healSpells.find(a_seconds); found != s_healSpells.end())
            {
                return found->second;
            }
            auto* effect = GetSilentHealEffect();
            auto* spell = effect ? MakeSpell(*effect, a_seconds, false) : nullptr;
            if (!spell)
            {
                logs::error("Party heal spell could not be created: seconds={} effect={}", a_seconds, effect != nullptr);
            }
            s_healSpells.emplace(a_seconds, spell);
            return spell;
        }

        // A plugin's enchantment or poison, or a player-made one rebuilt from the effects this game
        // has.
        RE::MagicItem* ResolveItem(const Multiplayer::HitItem& a_item)
        {
            if (!a_item.item.IsEmpty())
            {
                auto* form = FormLookup::ResolveForm(a_item.item);
                if (a_item.poison)
                {
                    auto* poison = form ? form->As<RE::AlchemyItem>() : nullptr;
                    return poison && poison->IsPoison() ? poison : nullptr;
                }
                return form ? form->As<RE::EnchantmentItem>() : nullptr;
            }
            return RuntimeMagicItem::Get(
                a_item.poison ? RuntimeMagicItem::Kind::kPoison : RuntimeMagicItem::Kind::kEnchantment, a_item.effects);
        }

        // The magic caster's cast without an animation (ID 34409, SE 33631), as the weapon effects
        // call (ID 38748, SE 37799) applies a hit's weapon items: the enchantment through the
        // hand's caster and the poison through the instant caster, with the weapon as the source.
        // A contact item adds its target at once (FindTargets, ID 34410) without spell fire.
        bool CastItem(RE::Actor& a_standIn, RE::Actor& a_victim, RE::MagicItem& a_item, bool a_poison, bool a_leftHand,
            RE::TESBoundObject* a_weapon)
        {
            using Source = RE::MagicSystem::CastingSource;
            auto* caster = a_standIn.GetMagicCaster(
                a_poison ? Source::kInstant : (a_leftHand ? Source::kLeftHand : Source::kRightHand));
            if (!caster)
            {
                return false;
            }
            using func_t = bool(RE::MagicCaster*, RE::MagicItem*, RE::TESObjectREFR*, RE::TESBoundObject*, bool);
            static REL::Relocation<func_t> func{ RELOCATION_ID(33631, 34409) };
            // As VoicePresentation::CastPower: a stand-in holds kCastingDisabled while it does
            // not own its cast animation.
            auto& flags = a_standIn.GetActorRuntimeData().boolFlags;
            const bool castingDisabled = flags.all(RE::Actor::BOOL_FLAGS::kCastingDisabled);
            flags.reset(RE::Actor::BOOL_FLAGS::kCastingDisabled);
            t_castItem = std::addressof(a_item);
            const bool cast = func(caster, std::addressof(a_item), std::addressof(a_victim), a_weapon, false);
            t_castItem = nullptr;
            if (castingDisabled)
            {
                flags.set(RE::Actor::BOOL_FLAGS::kCastingDisabled);
            }
            return cast;
        }

        struct CastItems
        {
            bool enchantment{ false };
            bool poison{ false };
        };

        // A melee hit's or arrow's enchantment and poison act natively on the victim: their
        // shaders, sounds, stamina and magicka damage, paralysis, and any other effect, with the
        // victim's resistances. PartySpellHealth cuts their health damage, which the hit's
        // effects carry.
        CastItems ApplyItems(RE::Actor& a_victim, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit)
        {
            CastItems cast;
            if (a_hit.items.empty())
            {
                return cast;
            }
            auto* weapon = a_hit.weapon ? FormLookup::ResolveForm<RE::TESObjectWEAP>(*a_hit.weapon) : nullptr;
            const bool leftHand = (a_hit.flags & Multiplayer::HitFlags::kLeftHand) != 0;
            for (const auto& entry : a_hit.items)
            {
                auto* item = ResolveItem(entry);
                const bool landed = item && CastItem(a_standIn, a_victim, *item, entry.poison, leftHand, weapon);
                (entry.poison ? cast.poison : cast.enchantment) |= landed;
                logs::debug("Party hit item: poison={} item={:08X} cast={}", entry.poison,
                    item ? item->GetFormID() : 0, landed);
            }
            return cast;
        }

        // The magnitude override is per second over the spell's duration, as the effects'
        // own magnitudes are. The stand-in casts them, so ActiveEffect::AdjustForPerks (ID 34053)
        // runs the player's incoming entry points but none of its own caster ones, which a
        // self cast would add to the damage it takes. They are silent where the native spell or
        // weapon item presents the hit: a spell hit's, a poison's beside its cast poison, and the
        // enchantment types beside its cast enchantment.
        void ApplyEffects(RE::Actor& a_victim, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit, float a_yardstick,
            CastItems a_cast)
        {
            const bool spellHit = a_hit.kind == Multiplayer::HitKind::kSpell;
            const bool heal = a_hit.kind == Multiplayer::HitKind::kHeal;
            auto* caster = a_standIn.GetMagicCaster(RE::MagicSystem::CastingSource::kInstant);
            if (!caster)
            {
                return;
            }
            for (std::uint8_t i = 0; i < a_hit.effectCount; ++i)
            {
                const auto& effect = a_hit.effects[i];
                const auto seconds = static_cast<std::uint32_t>(std::lround(effect.durationSeconds));
                const bool silent = spellHit || heal
                    || (effect.type == Multiplayer::HitEffectType::kPoison ? a_cast.poison : a_cast.enchantment);
                auto* spell = heal ? GetHealSpell(seconds) : GetSpell(effect.type, seconds, silent);
                if (!spell)
                {
                    continue;
                }
                const auto total = effect.share * a_yardstick;
                caster->CastSpellImmediate(spell, silent, &a_victim, 1.0F, false,
                    total / static_cast<float>((std::max)(seconds, 1U)), nullptr);
            }
        }

        // HitData::Populate (ID 44001 + 0x358, SE 42832 + 0x37C) calls the armor and block
        // step (ID 44014, SE 42842), which copies totalDamage into physicalDamage first. The
        // stand-in's own weapon damage, critical, and sneak bonus are replaced by the hit's
        // converted damage; the victim's defensive perks run again on it.
        struct ArmorAndBlockHook
        {
            static void Thunk(RE::HitData* a_hitData, std::uint32_t a_arg2)
            {
                if (a_hitData && IsLocalVictim(a_hitData->target.get().get()))
                {
                    auto& context = *t_context;
                    auto damage = context.damage;
                    RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingDamage,
                        context.victim, context.standIn, a_hitData->weapon, &damage);
                    a_hitData->totalDamage = (std::max)(0.0F, damage);
                    a_hitData->stagger = context.hit->stagger;
                    a_hitData->criticalEffect = nullptr;
                    a_hitData->bonusHealthDamageMult = 1.0F;
                    a_hitData->flags.reset(Flag::kCritical, Flag::kSneakAttack, Flag::kPowerAttack, Flag::kTimedBash,
                        Flag::kBash, Flag::kLeftHand);
                    const auto flags = context.hit->flags;
                    if (flags & Multiplayer::HitFlags::kPowerAttack)
                    {
                        a_hitData->flags.set(Flag::kPowerAttack);
                    }
                    if (flags & Multiplayer::HitFlags::kTimedBash)
                    {
                        a_hitData->flags.set(Flag::kTimedBash);
                    }
                    if (flags & Multiplayer::HitFlags::kLeftHand)
                    {
                        a_hitData->flags.set(Flag::kLeftHand);
                    }
                    if (context.hit->kind == Multiplayer::HitKind::kBash)
                    {
                        a_hitData->flags.set(Flag::kBash);
                    }
                }
                _original(a_hitData, a_arg2);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::IsBlocking (ID 37952, SE 36927) in the armor and block step (ID 44014 +
        // 0x21C, SE 42842 + 0x231): the player's block at the hit's estimated time.
        struct BlockDecisionHook
        {
            static bool Thunk(RE::Actor* a_actor)
            {
                if (IsLocalVictim(a_actor) && t_context->player)
                {
                    return t_context->blocked;
                }
                return _original(a_actor);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::DoDamage (ID 37335, SE 36345) in hit processing (ID 38586 + 0x4A7, SE 37633
        // + 0x397). The share was measured without the attacker's difficulty; the victim's
        // is left out too.
        struct DoDamageHook
        {
            static bool Thunk(RE::Actor* a_actor, float a_damage, RE::Actor* a_source, bool a_dontAdjustDifficulty)
            {
                return _original(a_actor, a_damage, a_source, a_dontAdjustDifficulty || IsLocalVictim(a_actor));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::UseSkill (vfunc 0xF7) for the target's block or armor XP in the actor hit
        // (ID 38627 + 0x460; SE 37673 + 0x349 and + 0x376).
        struct VictimSkillHook
        {
            static void Thunk(
                RE::Actor* a_actor, RE::ActorValue a_skill, float a_points, RE::TESForm* a_advance, std::uint32_t a_arg5)
            {
                if (IsLocalVictim(a_actor))
                {
                    return;
                }
                SkillUse::CallOriginal(a_actor, a_skill, a_points, a_advance, a_arg5);
            }
        };

        constexpr std::array<std::uint8_t, 7> kSEUseSkillCallR8{
            0x41, 0xFF, 0x90, 0xB8, 0x07, 0x00, 0x00 // call [r8+7B8h]
        };

        void CallActorHit(RE::Actor* a_aggressor, RE::TESObjectREFR* a_target, RE::Projectile* a_projectile,
            bool a_leftHand)
        {
            using func_t = void(RE::Actor*, RE::TESObjectREFR*, RE::Projectile*, bool);
            static REL::Relocation<func_t> func{ RELOCATION_ID(37673, 38627) };
            func(a_aggressor, a_target, a_projectile, a_leftHand);
        }
    }

    void InstallHooks()
    {
        ArmorAndBlockHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(42832, 44001)),
            REL::Relocate(0x37C, 0x358), reinterpret_cast<std::uintptr_t>(&ArmorAndBlockHook::Thunk),
            "party hit armor and block");
        BlockDecisionHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(42842, 44014)),
            REL::Relocate(0x231, 0x21C), reinterpret_cast<std::uintptr_t>(&BlockDecisionHook::Thunk),
            "party hit block decision");
        DoDamageHook::_original = CodeDetour::WriteCallDetour(REL::ID(RELOCATION_ID(37633, 38586)),
            REL::Relocate(0x397, 0x4A7), reinterpret_cast<std::uintptr_t>(&DoDamageHook::Thunk),
            "party hit damage");
        const REL::ID actorHit{ RELOCATION_ID(37673, 38627) };
        const auto thunk = reinterpret_cast<std::uintptr_t>(&VictimSkillHook::Thunk);
        bool skill = false;
        if (REL::Module::IsAE())
        {
            skill = CodeDetour::WriteIndirectCallDetour(
                actorHit, 0x460, SkillUse::kCall, thunk, "party hit victim skill");
        }
        else
        {
            skill = CodeDetour::WriteIndirectCallDetour(
                        actorHit, 0x349, SkillUse::kCall, thunk, "party hit block skill")
                && CodeDetour::WriteIndirectCallDetour(
                    actorHit, 0x376, kSEUseSkillCallR8, thunk, "party hit armor skill");
        }
        logs::debug("Party hit application hooks: armorAndBlock={} blockDecision={} damage={} skill={}",
            ArmorAndBlockHook::_original.address() != 0, BlockDecisionHook::_original.address() != 0,
            DoDamageHook::_original.address() != 0, skill);
    }

    void Update(RE::PlayerCharacter& a_player)
    {
        const auto now = Clock::now();
        const bool blocking = a_player.IsBlocking();
        if (s_blockChanges.empty() ? blocking : s_blockChanges.back().blocking != blocking)
        {
            s_blockChanges.push_back(BlockChange{ .at = now, .blocking = blocking });
        }
        // The oldest change past the history still gives the state before the next one.
        while (s_blockChanges.size() > 1
            && s_blockChanges[1].at < now - std::chrono::duration_cast<Clock::duration>(kBlockHistory))
        {
            s_blockChanges.pop_front();
        }
    }

    void Apply(RE::PlayerCharacter& a_player, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit,
        Clock::time_point a_hitTime, std::uint16_t a_level)
    {
        if (!GameThread::Require("HitApplication::Apply"))
        {
            return;
        }
        auto* ui = RE::UI::GetSingleton();
        const bool down = PlayerDown::IsDown(a_player);
        if (a_player.IsDead() || down || (ui && ui->GameIsPaused()))
        {
            logs::debug("Dropped party hit {}: dead={} down={} paused={}", a_hit.sequence, a_player.IsDead(), down,
                ui && ui->GameIsPaused());
            return;
        }
        const auto yardstick = DamageScale::GetReferenceHealth(a_level);
        const bool effectsOnly = a_hit.kind == Multiplayer::HitKind::kSpell || a_hit.kind == Multiplayer::HitKind::kHeal;
        Context context{ .standIn = &a_standIn,
            .victim = &a_player,
            .player = &a_player,
            .hit = &a_hit,
            .damage = a_hit.physical * yardstick,
            .blocked = !effectsOnly && WasBlocking(a_player, a_hitTime) };

        const auto healthBefore = a_player.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
        if (!effectsOnly)
        {
            t_context = &context;
            CallActorHit(&a_standIn, &a_player, nullptr, (a_hit.flags & Multiplayer::HitFlags::kLeftHand) != 0);
            t_context = nullptr;
        }
        const auto cast = ApplyItems(a_player, a_standIn, a_hit);
        ApplyEffects(a_player, a_standIn, a_hit, yardstick, cast);

        // A lethal hit leaves its kill queued; PlayerDown catches it and puts the player down.
        const auto healthAfter = a_player.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
        logs::debug("Applied party hit {} from {}: kind={} share={:.4f} damage={:.2f} yardstick={:.1f} blocked={} "
                    "health={:.1f}->{:.1f} effects={} items={} lethal={}",
            a_hit.sequence, static_cast<unsigned long long>(a_hit.session), Multiplayer::GetHitKindName(a_hit.kind),
            a_hit.physical, context.damage, yardstick, context.blocked, healthBefore, healthAfter,
            Multiplayer::DescribeHitEffects(a_hit), Multiplayer::DescribeHitItems(a_hit), healthAfter <= 0.0F);
    }

    void ApplyToActor(
        RE::Actor& a_actor, std::uint16_t a_level, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit)
    {
        if (!GameThread::Require("HitApplication::ApplyToActor"))
        {
            return;
        }
        if (a_actor.IsDead() || a_hit.kind == Multiplayer::HitKind::kHeal)
        {
            logs::debug("Dropped hit {} on a shared actor: dead={} kind={}", a_hit.sequence, a_actor.IsDead(),
                Multiplayer::GetHitKindName(a_hit.kind));
            return;
        }
        const auto yardstick = DamageScale::GetReferenceHealth(a_level);
        const bool effectsOnly = a_hit.kind == Multiplayer::HitKind::kSpell;
        Context context{
            .standIn = &a_standIn, .victim = &a_actor, .hit = &a_hit, .damage = a_hit.physical * yardstick
        };
        const auto healthBefore = a_actor.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
        if (!effectsOnly)
        {
            t_context = &context;
            CallActorHit(&a_standIn, &a_actor, nullptr, (a_hit.flags & Multiplayer::HitFlags::kLeftHand) != 0);
            t_context = nullptr;
        }
        const auto cast = ApplyItems(a_actor, a_standIn, a_hit);
        ApplyEffects(a_actor, a_standIn, a_hit, yardstick, cast);
        const auto healthAfter = a_actor.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
        logs::debug(
            "Applied hit {} from {} on shared actor {:08X}: attackerEnemy={:08X} attackerCompanion={:08X} kind={} "
            "share={:.4f} damage={:.2f} "
            "yardstick={:.1f} health={:.1f}->{:.1f} effects={} items={}",
            a_hit.sequence, static_cast<unsigned long long>(a_hit.session), a_actor.GetFormID(), a_hit.attackerEnemy,
            a_hit.attackerCompanion, Multiplayer::GetHitKindName(a_hit.kind), a_hit.physical, context.damage, yardstick,
            healthBefore, healthAfter, Multiplayer::DescribeHitEffects(a_hit), Multiplayer::DescribeHitItems(a_hit));
    }

    bool IsNetworkHit(const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target)
    {
        return t_context && a_aggressor == t_context->standIn && IsLocalVictim(a_target);
    }

    bool IsCastItem(const RE::MagicItem* a_item)
    {
        return a_item && a_item == t_castItem;
    }

    bool IsHitSpell(const RE::MagicItem* a_item)
    {
        if (!a_item || !a_item->IsDynamicForm())
        {
            return false;
        }
        const std::scoped_lock lock{ s_castSpellsLock };
        return std::ranges::contains(s_castSpells, a_item);
    }
}
