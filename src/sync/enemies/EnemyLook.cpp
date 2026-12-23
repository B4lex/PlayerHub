#include "sync/enemies/EnemyLook.h"
#include "actor/ActorRegistry.h"
#include "forms/FormLookup.h"
#include "sync/equipment/EquipmentSync.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace EnemyLook
{
    namespace
    {
        constexpr std::uint32_t kShieldSlot
            = static_cast<std::uint32_t>(RE::BGSBipedObjectForm::BipedObjectSlot::kShield);

        bool IsShield(const Multiplayer::EquipmentArmor& a_armor)
        {
            return (a_armor.slotMask & kShieldSlot) != 0;
        }

        // The exact form, enchanted variants included, since the stand-in shows the copy's own
        // items. Staves stay the leader's: the staff casts what the leader's does.
        void AddWeapon(Look& a_look, RE::TESForm* a_form)
        {
            auto* weapon = a_form ? a_form->As<RE::TESObjectWEAP>() : nullptr;
            if (!weapon || !weapon->GetPlayable())
            {
                return;
            }
            const auto type = weapon->GetWeaponType();
            if (type < RE::WEAPON_TYPE::kOneHandSword || type > RE::WEAPON_TYPE::kCrossbow
                || type == RE::WEAPON_TYPE::kStaff)
            {
                return;
            }
            auto reference = FormLookup::MakeFormReference(weapon);
            if (!reference
                || std::ranges::any_of(a_look.weapons, [&](const Weapon& a_weapon) { return a_weapon.form == *reference; }))
            {
                return;
            }
            a_look.weapons.push_back(Weapon{ .form = std::move(*reference), .weaponType = static_cast<std::uint8_t>(type) });
        }

        // A dual-wielded hand takes another item of the type than the right hand when the copy has one.
        void TakeWeapon(std::optional<Multiplayer::EquipmentHand>& a_hand, const Look& a_look,
            const Multiplayer::FormReference* a_avoid)
        {
            if (!a_hand || a_hand->kind != Multiplayer::EquipmentHandKind::kWeapon
                || a_hand->weaponType == Multiplayer::PlayerEquipment::kStaffWeaponType)
            {
                return;
            }
            const Weapon* found = nullptr;
            for (const auto& weapon : a_look.weapons)
            {
                if (weapon.weaponType != a_hand->weaponType)
                {
                    continue;
                }
                if (!found)
                {
                    found = &weapon;
                }
                if (!a_avoid || weapon.form != *a_avoid)
                {
                    found = &weapon;
                    break;
                }
            }
            if (found)
            {
                a_hand->form = found->form;
            }
        }

        // A leveled actor's own base is a temporary form the engine deletes when it levels the actor
        // again (ID 36460 from 37292 and 37323), so the stand-in is made from the leveled list's
        // pick instead, which may roll other traits when it takes them from a leveled list.
        RE::TESNPC* GetSpawnBase(RE::Actor& a_copy)
        {
            auto* base = a_copy.GetActorBase();
            if (base && base->IsDynamicForm())
            {
                base = a_copy.GetTemplateBase();
            }
            return base && !base->IsDynamicForm() ? base : nullptr;
        }

        std::string_view GetBehaviorGraph(const RE::TESRace* a_race, bool a_female)
        {
            const char* model
                = a_race ? a_race->behaviorGraphs[a_female ? RE::SEXES::kFemale : RE::SEXES::kMale].GetModel() : nullptr;
            return model ? model : "";
        }

        // Arrows for a bow, bolts for a crossbow, else the kind the leader's enemy wears.
        bool AmmoFits(const Multiplayer::PlayerEquipment& a_leader, const Look& a_look)
        {
            std::optional<bool> bolt;
            if (const auto& right = a_leader.rightHand; right && right->kind == Multiplayer::EquipmentHandKind::kWeapon)
            {
                if (right->weaponType == static_cast<std::uint8_t>(RE::WEAPON_TYPE::kCrossbow))
                {
                    bolt = true;
                }
                else if (right->weaponType == static_cast<std::uint8_t>(RE::WEAPON_TYPE::kBow))
                {
                    bolt = false;
                }
            }
            if (!bolt)
            {
                if (auto* ammo = FormLookup::ResolveForm<RE::TESAmmo>(a_leader.ammo))
                {
                    bolt = ammo->IsBolt();
                }
            }
            return !bolt || *bolt == a_look.ammoIsBolt;
        }
    }

    std::optional<Source> FindSource(const Multiplayer::SharedActorInfo& a_info)
    {
        if (a_info.reference.IsEmpty())
        {
            return std::nullopt;
        }
        auto* copy = FormLookup::ResolveForm<RE::Actor>(a_info.reference);
        if (!copy || copy->IsDisabled() || copy->IsDeleted() || ActorRegistry::IsRegistered(copy) || !copy->Is3DLoaded())
        {
            return std::nullopt;
        }
        const auto* race = copy->GetRace();
        const auto* leaderRace = FormLookup::ResolveForm<RE::TESRace>(a_info.race);
        const auto* copyBase = copy->GetActorBase();
        const auto graph = GetBehaviorGraph(race, copyBase && copyBase->IsFemale());
        const auto leaderGraph = GetBehaviorGraph(leaderRace, a_info.female);
        auto* base = GetSpawnBase(*copy);
        const char* refused = nullptr;
        if (copy->IsDead())
        {
            refused = "dead";
        }
        // The leader's graph events are replayed on the stand-in, whose graph is its race's. A
        // modpack's race of its own for the reference (a stronger draugr) usually keeps the graph.
        else if (!race || (race != leaderRace && (graph.empty() || !ASCIICase::Equals(graph, leaderGraph))))
        {
            refused = "graph";
        }
        else if (!base || base->IsPlayer())
        {
            refused = "base";
        }
        if (refused)
        {
            logs::debug("Enemy stand-in keeps its leader's look: enemy={:08X} copy={:08X} reason={} copyRace={:08X} "
                        "leaderRace={}|{:06X} graph={} leaderGraph={}",
                a_info.id, copy->GetFormID(), refused, race ? race->GetFormID() : 0, a_info.race.plugin,
                a_info.race.localFormID, graph, leaderGraph);
            return std::nullopt;
        }

        Source source{ .base = base,
            .scale = std::clamp(static_cast<float>(copy->GetReferenceRuntimeData().refScale) / 100.0F,
                Multiplayer::kMinimumSharedActorScale, Multiplayer::kMaximumSharedActorScale) };
        auto& look = source.look;
        std::uint32_t skipped = 0;
        auto worn = EquipmentSync::CaptureActorEquipment(*copy, skipped);
        look.armor = std::move(worn.armor);
        if (auto* ammo = FormLookup::ResolveForm<RE::TESAmmo>(worn.ammo))
        {
            look.ammo = std::move(worn.ammo);
            look.ammoIsBolt = ammo->IsBolt();
        }
        AddWeapon(look, copy->GetEquippedObject(false));
        AddWeapon(look, copy->GetEquippedObject(true));
        const auto carried = copy->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsWeapon(); });
        for (const auto& [object, data] : carried)
        {
            if (data.first > 0)
            {
                AddWeapon(look, object);
            }
        }
        logs::debug("Enemy stand-in takes its copy's look: enemy={:08X} copy={:08X} base={:08X} leveled={} "
                    "otherRace={} scale={:.2f} armor={} weapons={} ammo={} skipped={}",
            a_info.id, copy->GetFormID(), base->GetFormID(), copyBase != base, race != leaderRace, source.scale,
            look.armor.size(), look.weapons.size(), !look.ammo.IsEmpty(), skipped);
        return source;
    }

    Multiplayer::PlayerEquipment Merge(const Multiplayer::PlayerEquipment& a_leader, const Look& a_look)
    {
        auto merged = a_leader;
        merged.armor.clear();
        std::ranges::copy_if(a_look.armor, std::back_inserter(merged.armor),
            [](const Multiplayer::EquipmentArmor& a_armor) { return !IsShield(a_armor); });
        // A shield follows the leader's left hand, which a torch, a spell, or a second weapon may hold.
        if (const auto leaderShield = std::ranges::find_if(a_leader.armor, IsShield); leaderShield != a_leader.armor.end())
        {
            const auto ownShield = std::ranges::find_if(a_look.armor, IsShield);
            merged.armor.push_back(ownShield != a_look.armor.end() ? *ownShield : *leaderShield);
        }
        TakeWeapon(merged.rightHand, a_look, nullptr);
        TakeWeapon(merged.leftHand, a_look, merged.rightHand ? &merged.rightHand->form : nullptr);
        if (!a_leader.ammo.IsEmpty() && !a_look.ammo.IsEmpty() && AmmoFits(a_leader, a_look))
        {
            merged.ammo = a_look.ammo;
        }
        return merged;
    }
}
