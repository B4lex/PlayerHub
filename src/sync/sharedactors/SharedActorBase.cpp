#include "sync/sharedactors/SharedActorBase.h"
#include "forms/FormLookup.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace SharedActorBase
{
    namespace
    {
        // EncAtronachStorm of Skyrim.esm. Its race's death effects place no explosion, unlike the
        // flame atronach's.
        const Multiplayer::FormReference kSubstituteBase{ "Skyrim.esm", 0x00023AA8 };
        // EncDragon01FireNoScript of Skyrim.esm.
        const Multiplayer::FormReference kDragonBase{ "Skyrim.esm", 0x000F8115 };

        struct RaceBase
        {
            RE::FormID base{ 0 };
            std::uint16_t level{ 0 };
            bool female{ false };
            // A quest's or a named actor rather than one of many.
            bool special{ false };
            bool aggressive{ false };
            bool respawns{ false };
        };

        using RaceBases = std::unordered_map<RE::FormID, std::vector<RaceBase>>;

        RaceBases IndexRaceBases()
        {
            using Flag = RE::ACTOR_BASE_DATA::Flag;
            RaceBases bases;
            auto* dataHandler = RE::TESDataHandler::GetSingleton();
            if (!dataHandler)
            {
                return bases;
            }
            std::uint32_t count = 0;
            for (auto* base : dataHandler->GetFormArray<RE::TESNPC>())
            {
                const auto* race = base ? base->GetRace() : nullptr;
                // A leveled base's race is a placeholder, FoxRace in Skyrim.esm: its template's traits
                // replace it.
                if (!race || base->IsDynamicForm() || base->IsPlayer()
                    || base->actorData.templateUseFlags.any(RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG::kTraits)
                    || base->actorData.actorBaseFlags.any(
                        Flag::kIsChargenFacePreset, Flag::kIsGhost, Flag::kInvulnerable))
                {
                    continue;
                }
                bases[race->GetFormID()].push_back(RaceBase{ .base = base->GetFormID(),
                    .level = base->actorData.level,
                    .female = base->IsFemale(),
                    .special = base->IsUnique() || base->IsEssential() || base->IsProtected(),
                    .aggressive = base->GetAggressionLevel() != RE::ACTOR_AGGRESSION::kUnaggressive,
                    .respawns = base->Respawns() });
                ++count;
            }
            logs::debug(
                "Indexed actor bases by race for shared actor stand-ins: races={} bases={}", bases.size(), count);
            return bases;
        }

        // An ordinary actor of the race near its source's level, so that its name and look are
        // likely too; by the source's ID among equals, so that several actors differ and each keeps its
        // look over respawns.
        RE::TESNPC* FindRaceBase(const Multiplayer::SharedActorInfo& a_info)
        {
            const auto raceID = FormLookup::ResolveFormID(a_info.race);
            if (raceID == 0)
            {
                return nullptr;
            }
            // Plugin forms stay for the process.
            static const RaceBases s_bases = IndexRaceBases();
            const auto found = s_bases.find(raceID);
            if (found == s_bases.end())
            {
                return nullptr;
            }
            const auto rank = [&a_info](const RaceBase& a_base) {
                // A level that multiplies the player's is stored in thousandths, so it ranks as far.
                const auto levelDistance = std::abs(static_cast<int>(a_base.level) - static_cast<int>(a_info.level));
                return std::tuple{ a_base.special, a_base.female != a_info.female, !a_base.aggressive, !a_base.respawns,
                    levelDistance };
            };
            const auto& bases = found->second;
            const auto best = rank((std::ranges::min)(bases, {}, rank));
            const auto isBest = [&](const RaceBase& a_base) { return rank(a_base) == best; };
            auto skip = a_info.id % static_cast<std::uint32_t>(std::ranges::count_if(bases, isBest));
            const auto chosen
                = std::ranges::find_if(bases, [&](const RaceBase& a_base) { return isBest(a_base) && skip-- == 0; });
            return RE::TESForm::LookupByID<RE::TESNPC>(chosen->base);
        }

        // Races name their attacks attackStart… or attackPowerStart… (every one of the vanilla
        // masters'), players' graphs add bowAttackStart, and bashes are bashStart or bashPowerStart.
        // AtronachStormBehavior.hkx picks one of four swings for its swipe, and takes a recoil only
        // during one.
        constexpr std::string_view SelectSubstituteEvent(std::string_view a_event)
        {
            using ASCIICase::Contains;
            if (ASCIICase::Equals(a_event, "staggerStart"))
            {
                return "staggerStart";
            }
            if (ASCIICase::StartsWith(a_event, "recoil") && ASCIICase::EndsWith(a_event, "Start"))
            {
                return "recoilStart";
            }
            if (!Contains(a_event, "attackStart") && !Contains(a_event, "attackPowerStart")
                && !Contains(a_event, "bashStart") && !Contains(a_event, "bashPowerStart"))
            {
                return {};
            }
            return Contains(a_event, "power") ? "attackPowerStart_ForwardAttack" : "attackStart_Attack_Swipe";
        }

        static_assert(SelectSubstituteEvent("AttackStart_LeftStab") == "attackStart_Attack_Swipe");
        static_assert(SelectSubstituteEvent("bowAttackStart") == "attackStart_Attack_Swipe");
        static_assert(SelectSubstituteEvent("attackPowerStart_Stomp") == "attackPowerStart_ForwardAttack");
        static_assert(SelectSubstituteEvent("attackStartForwardPower") == "attackPowerStart_ForwardAttack");
        static_assert(SelectSubstituteEvent("recoilLargeStart") == "recoilStart");
        static_assert(SelectSubstituteEvent("staggerStart") == "staggerStart");
        static_assert(SelectSubstituteEvent("attackStop").empty() && SelectSubstituteEvent("blockStart").empty());
    }

    Choice Choose(const Multiplayer::SharedActorInfo& a_info, RE::TESNPC* a_copyBase)
    {
        if (a_copyBase)
        {
            return { .base = a_copyBase };
        }
        if (auto* base = FormLookup::ResolveForm<RE::TESNPC>(a_info.base); base && !base->IsPlayer())
        {
            return { .base = base };
        }
        if (auto* base = FindRaceBase(a_info))
        {
            return { .base = base };
        }
        // Any dragon's graph is its source's, so it flies and takes its events.
        return { .base = FormLookup::ResolveForm<RE::TESNPC>(a_info.flies ? kDragonBase : kSubstituteBase),
            .substitute = !a_info.flies };
    }

    std::string_view GetSubstituteEvent(std::string_view a_event)
    {
        return SelectSubstituteEvent(a_event);
    }
}
