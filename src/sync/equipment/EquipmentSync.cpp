#include "sync/equipment/EquipmentSync.h"
#include "actor/ActorConstants.h"
#include "actor/AttackDispatch.h"
#include "actor/GameplayPolicy.h"
#include "actor/HandPresentation.h"
#include "actor/RemoteActor.h"
#include "actor/StaffSpell.h"
#include "actor/WeaponTransition.h"
#include "forms/BeastForms.h"
#include "forms/FormLookup.h"
#include "forms/RaceForms.h"
#include "network/ServerClient.h"
#include "runtime/FrameTime.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/equipment/FakeLight.h"
#include "sync/equipment/SpellStandIn.h"
#include "sync/look/DefaultLook.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <span>
#include <string_view>
#include <utility>

namespace EquipmentSync
{
    namespace
    {
        constexpr float kCaptureQuietIntervalSeconds = 0.1F;
        constexpr float kCapturePollIntervalSeconds = 1.0F;
        constexpr float kMinimumPublishIntervalSeconds = 0.25F;
        constexpr float kReconcileCheckIntervalSeconds = 0.25F;
        constexpr float kMatchedInventoryCheckIntervalSeconds = 5.0F;
        constexpr float kMaximumHandDeferralSeconds = 2.0F;
        constexpr float kMaximumWeaponDrawWaitSeconds = 1.0F;
        constexpr std::uint32_t kMaximumReconcileAttempts = 4;
        constexpr std::uint32_t kMaximumTemplateDepth = 8;
        constexpr RE::FormID kPlayerReferenceFormID = 0x00000014;
        constexpr RE::FormID kRightHandEquipSlotFormID = 0x00013F42;
        constexpr RE::FormID kLeftHandEquipSlotFormID = 0x00013F43;
        constexpr std::int32_t kSynchronizedAmmoCount = 20;

        using Multiplayer::EquipmentArmor;
        using Multiplayer::EquipmentHand;
        using Multiplayer::EquipmentHandKind;
        using EquipmentData = Multiplayer::PlayerEquipment;

        std::atomic_bool localEquipmentDirty{ true };

        PROFILE_HOOK_COUNTER(s_equipEventProfile, "equip events");

        class EquipEventSink final : public RE::BSTEventSink<RE::TESEquipEvent>
        {
        public:
            static EquipEventSink* GetSingleton()
            {
                static EquipEventSink singleton;
                return std::addressof(singleton);
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
            {
                PROFILE_HOOK(s_equipEventProfile);
                // The event may fire off the main-loop thread and before the change is complete.
                if (a_event && a_event->actor && a_event->actor->GetFormID() == kPlayerReferenceFormID)
                {
                    localEquipmentDirty.store(true, std::memory_order_release);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        // Enchanted variants point at their unenchanted item through a template.
        template <class T>
        T* GetTemplateRoot(T* a_form, T* T::* a_template)
        {
            for (std::uint32_t depth = 0; a_form && a_form->*a_template && depth < kMaximumTemplateDepth; ++depth)
            {
                a_form = a_form->*a_template;
            }
            return a_form;
        }

        constexpr bool IsSynchronizedWeaponType(RE::WEAPON_TYPE a_type)
        {
            return a_type >= RE::WEAPON_TYPE::kOneHandSword && a_type <= RE::WEAPON_TYPE::kCrossbow;
        }

        std::optional<EquipmentHand> CaptureHand(RE::Actor& a_actor, bool a_leftHand, std::uint32_t& a_skipped)
        {
            auto* form = a_actor.GetEquippedObject(a_leftHand);
            if (!form)
            {
                return std::nullopt;
            }

            if (auto* weapon = form->As<RE::TESObjectWEAP>())
            {
                const auto type = weapon->GetWeaponType();
                // The engine may also return a two-handed weapon for the left hand.
                if (!IsSynchronizedWeaponType(type)
                    || (a_leftHand && Multiplayer::IsTwoHandedWeaponType(static_cast<std::uint8_t>(type))))
                {
                    return std::nullopt;
                }
                weapon = GetTemplateRoot(weapon, &RE::TESObjectWEAP::templateWeapon);
                const auto reference = FormLookup::MakeFormReference(weapon);
                if (!reference)
                {
                    ++a_skipped;
                    return std::nullopt;
                }
                EquipmentHand hand{ .form = *reference,
                    .kind = EquipmentHandKind::kWeapon,
                    .weaponType = static_cast<std::uint8_t>(type) };
                // The template root drops the staff's enchantment, which is what it casts.
                if (auto* spell = StaffSpell::GetSpell(a_actor, a_leftHand))
                {
                    SpellStandIn::CaptureStaff(*spell, hand, a_skipped);
                }
                return hand;
            }

            if (form->Is(RE::FormType::Spell) || form->Is(RE::FormType::Scroll))
            {
                return SpellStandIn::Capture(*form->As<RE::MagicItem>(), a_skipped);
            }

            auto* light = form->As<RE::TESObjectLIGH>();
            if (!light || !a_leftHand || !light->CanBeCarried())
            {
                return std::nullopt;
            }
            const auto reference = FormLookup::MakeFormReference(light);
            if (!reference)
            {
                ++a_skipped;
                return std::nullopt;
            }
            return EquipmentHand{ .form = *reference, .kind = EquipmentHandKind::kTorch };
        }

        std::optional<EquipmentHand> CaptureBeastHand(RE::TESForm* a_form, std::uint32_t& a_skipped)
        {
            if (!a_form || !a_form->Is(RE::FormType::Spell))
            {
                return std::nullopt;
            }
            return SpellStandIn::Capture(*a_form->As<RE::MagicItem>(), a_skipped);
        }

        // Equipped arrows or bolts are a worn inventory entry. Actor::GetCurrentAmmo
        // reads MiddleHighProcessData::bothHands, which is absent below the
        // middle-high process level.
        RE::TESAmmo* GetWornAmmo(RE::Actor& a_actor)
        {
            const auto inventory = a_actor.GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsAmmo(); });
            for (const auto& [object, data] : inventory)
            {
                const auto& [count, entry] = data;
                if (count > 0 && entry && entry->IsWorn())
                {
                    return object->As<RE::TESAmmo>();
                }
            }
            return nullptr;
        }

        // The actor update (ID 41381, on a job thread) drains MiddleHighProcessData's queued equips
        // (ID 39814) into ActorEquipManager::EquipObject (ID 38894) with each entry's inventory
        // extra list.
        RE::QueuedItem* GetQueuedEquips(const RE::Actor& a_actor)
        {
            const auto* process = a_actor.GetActorRuntimeData().currentProcess;
            const auto* middleHigh = process ? process->middleHigh : nullptr;
            return middleHigh ? middleHigh->itemstoEquipUnequip : nullptr;
        }

        bool HasQueuedEquips(const RE::Actor& a_actor)
        {
            return GetQueuedEquips(a_actor) != nullptr;
        }

        // RemoveItem frees the extra lists of what it removes, and a queued equip that still points
        // to one crashes the drain (in ID 11696). Waiting for an empty queue before a pass is not
        // enough: removing a weapon from a living actor out of combat makes RemoveItem itself
        // (IDs 19689 and 37797, SE 19263 and 36781) queue the best remaining weapon, which the
        // pass may remove next. RemoveItem purges the queue (ID 39822, SE 38792) only of entries
        // with the extra list it was given, here none, so the entries must drop theirs first.
        void RemoveItems(RE::Actor& a_actor, RE::TESBoundObject* a_object, std::int32_t a_count)
        {
            for (auto* item = GetQueuedEquips(a_actor); item; item = item->next)
            {
                if (item->object != a_object || !item->equipParams.extraDataList)
                {
                    continue;
                }
                item->equipParams.extraDataList = nullptr;
                static std::uint32_t released = 0;
                if (const auto count = ++released; ActorConstants::ShouldLogOccurrence(count))
                {
                    logs::debug("Equipment sync released a queued equip of a removed item: actor={:08X} "
                                "object={:08X} count={}",
                        a_actor.GetHandle().native_handle(), a_object->GetFormID(), count);
                }
            }
            a_actor.RemoveItem(a_object, a_count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
        }

        bool IsNonPlayable(const RE::TESObjectARMO& a_armor)
        {
            return (a_armor.GetFormFlags() & RE::TESObjectARMO::RecordFlags::kNonPlayable) != 0;
        }

        // Dragon Aspect's script (DLC2DragonbornAspectArtSCRIPT) equips the non-playable
        // DLC2DragonbornAspectArmor01-03, which use slot 61 only, while its effect lasts; the
        // receiver's copy of the effect equips them on the remote actor itself.
        bool IsEffectArmor(const RE::TESObjectARMO& a_armor)
        {
            return IsNonPlayable(a_armor)
                && a_armor.GetSlotMask().underlying()
                       == static_cast<std::uint32_t>(RE::BGSBipedObjectForm::BipedObjectSlot::kFX01);
        }

        void CaptureWornArmor(RE::Actor& a_actor, bool a_skipEffectArmor, std::size_t a_maximum,
            std::vector<EquipmentArmor>& a_armor, std::uint32_t& a_skipped)
        {
            const auto inventory = a_actor.GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); });
            for (const auto& [object, data] : inventory)
            {
                const auto& [count, entry] = data;
                auto* armor = object ? object->As<RE::TESObjectARMO>() : nullptr;
                if (!armor || count <= 0 || !entry || !entry->IsWorn() || (a_skipEffectArmor && IsEffectArmor(*armor)))
                {
                    continue;
                }

                armor = GetTemplateRoot(armor, &RE::TESObjectARMO::templateArmor);
                const auto reference = FormLookup::MakeFormReference(armor);
                const auto slotMask = armor->GetSlotMask().underlying();
                if (!reference || slotMask == 0)
                {
                    ++a_skipped;
                    continue;
                }
                const bool duplicate = std::ranges::any_of(
                    a_armor, [&reference](const EquipmentArmor& a_entry) { return a_entry.form == *reference; });
                if (duplicate)
                {
                    continue;
                }
                if (a_armor.size() >= a_maximum)
                {
                    ++a_skipped;
                    continue;
                }
                a_armor.push_back(EquipmentArmor{ .form = *reference, .slotMask = slotMask });
            }
        }

        void LogSkippedRace(const RE::TESRace* a_race)
        {
            static RE::FormID loggedRace = 0;
            const auto formID = a_race ? a_race->GetFormID() : 0;
            if (formID == loggedRace)
            {
                return;
            }
            loggedRace = formID;
            if (Forms::GetShapeshift(a_race) == Multiplayer::Shapeshift::kNone)
            {
                logs::warn("Equipment sync not capturing in a non-playable race, keeping the last published "
                           "items: race={:08X} editorID={}",
                    formID, a_race ? a_race->GetFormEditorID() : "<none>");
            }
        }

        void CaptureWornAmmo(RE::Actor& a_actor, EquipmentData& a_equipment, std::uint32_t& a_skipped)
        {
            if (auto* ammo = GetWornAmmo(a_actor))
            {
                if (auto reference = FormLookup::MakeFormReference(ammo))
                {
                    a_equipment.ammo = std::move(*reference);
                }
                else
                {
                    ++a_skipped;
                }
            }
        }

        EquipmentData CaptureItems(RE::Actor& a_actor, std::uint32_t& a_skipped)
        {
            EquipmentData equipment;
            CaptureWornArmor(a_actor, true, EquipmentData::kMaximumArmor, equipment.armor, a_skipped);
            equipment.rightHand = CaptureHand(a_actor, false, a_skipped);
            equipment.leftHand = CaptureHand(a_actor, true, a_skipped);
            if (equipment.rightHand && Multiplayer::IsTwoHandedWeaponType(equipment.rightHand->weaponType))
            {
                equipment.leftHand.reset();
            }
            CaptureWornAmmo(a_actor, equipment, a_skipped);
            return equipment;
        }

        std::optional<EquipmentData> CaptureLocalEquipment(
            RE::PlayerCharacter& a_player, const std::optional<EquipmentData>& a_published, std::uint32_t& a_skipped)
        {
            // Transformations unequip everything, so the last published items stand. The
            // vampire lord's transformation equips its spells and its armor, which may be
            // non-playable.
            if (auto* race = a_player.GetRace(); !Forms::GetPlayableRace(race))
            {
                if (Forms::GetShapeshift(race) != Multiplayer::Shapeshift::kVampireLord)
                {
                    LogSkippedRace(race);
                    return std::nullopt;
                }
                auto equipment = a_published.value_or(EquipmentData{});
                equipment.beastRightHand = CaptureBeastHand(a_player.GetEquippedObject(false), a_skipped);
                equipment.beastLeftHand = CaptureBeastHand(a_player.GetEquippedObject(true), a_skipped);
                equipment.beastArmor.clear();
                CaptureWornArmor(a_player, false, EquipmentData::kMaximumBeastArmor, equipment.beastArmor, a_skipped);
                return equipment;
            }

            auto equipment = CaptureItems(a_player, a_skipped);
            // The voice slot holds a shout or a power; powers travel as actions when cast.
            if (auto* voice = a_player.GetActorRuntimeData().selectedPower; voice && voice->Is(RE::FormType::Shout))
            {
                if (auto reference = FormLookup::MakeFormReference(voice))
                {
                    equipment.shout = std::move(*reference);
                }
                else
                {
                    ++a_skipped;
                }
            }
            DefaultLook::Select(equipment);
            return equipment;
        }

        template <class T>
        struct Resolution
        {
            T* form{ nullptr };
            std::string_view dropReason;
        };

        Resolution<RE::TESObjectARMO> ResolveArmor(const EquipmentArmor& a_entry)
        {
            auto* form = FormLookup::ResolveForm(a_entry.form);
            if (!form)
            {
                return { .dropReason = "missing" };
            }
            auto* armor = form->As<RE::TESObjectARMO>();
            if (!armor)
            {
                return { .dropReason = "wrong-type" };
            }
            return { .form = armor };
        }

        Resolution<RE::TESAmmo> ResolveAmmo(const Multiplayer::FormReference& a_reference)
        {
            auto* form = FormLookup::ResolveForm(a_reference);
            if (!form)
            {
                return { .dropReason = "missing" };
            }
            auto* ammo = form->As<RE::TESAmmo>();
            if (!ammo)
            {
                return { .dropReason = "wrong-type" };
            }
            return { .form = ammo };
        }

        bool HasShoutSpell(const RE::TESShout& a_shout)
        {
            return std::ranges::any_of(
                a_shout.variations, [](const RE::TESShout::Variation& a_variation) { return a_variation.spell; });
        }

        Resolution<RE::TESShout> ResolveShout(const Multiplayer::FormReference& a_reference)
        {
            auto* form = FormLookup::ResolveForm(a_reference);
            if (!form)
            {
                return { .dropReason = "missing" };
            }
            auto* shout = form->As<RE::TESShout>();
            if (!shout)
            {
                return { .dropReason = "wrong-type" };
            }
            if (!HasShoutSpell(*shout))
            {
                return { .dropReason = "no-spell" };
            }
            return { .form = shout };
        }

        // A peer without the source's shout casts this vanilla one in its place.
        RE::TESShout* GetStandInShout()
        {
            constexpr RE::FormID kUnrelentingForceShoutFormID = 0x013E07;
            static RE::TESShout* standIn = [] {
                auto* dataHandler = RE::TESDataHandler::GetSingleton();
                auto* shout = dataHandler
                    ? dataHandler->LookupForm<RE::TESShout>(kUnrelentingForceShoutFormID, "Skyrim.esm")
                    : nullptr;
                return shout && HasShoutSpell(*shout) ? shout : nullptr;
            }();
            return standIn;
        }

        Resolution<RE::TESBoundObject> ResolveHand(const EquipmentHand& a_entry)
        {
            auto* form = FormLookup::ResolveForm(a_entry.form);
            if (!form)
            {
                return { .dropReason = "missing" };
            }
            if (a_entry.kind == EquipmentHandKind::kTorch)
            {
                auto* light = form->As<RE::TESObjectLIGH>();
                if (!light || !light->CanBeCarried())
                {
                    return { .dropReason = "wrong-type" };
                }
                return { .form = light };
            }
            auto* weapon = form->As<RE::TESObjectWEAP>();
            if (!weapon || !IsSynchronizedWeaponType(weapon->GetWeaponType()))
            {
                return { .dropReason = "wrong-type" };
            }
            return { .form = weapon };
        }

        std::string FormatStandIn(std::span<RE::TESObjectARMO* const> a_forms)
        {
            std::string text;
            for (const auto* form : a_forms)
            {
                text += std::format("{}{:08X}", text.empty() ? "" : ",", form->GetFormID());
            }
            return text.empty() ? "none" : text;
        }

        std::string FormatStandIn(const RE::TESForm* a_form)
        {
            return a_form ? std::format("{:08X}", a_form->GetFormID()) : "none";
        }

        void LogUnresolvedEntry(Multiplayer::PeerSlot a_playerID, std::uint64_t a_revision, std::string_view a_slot,
            const Multiplayer::FormReference& a_form, std::string_view a_reason, std::string_view a_standIn)
        {
            logs::warn(
                "Equipment sync could not resolve remote item: player={} revision={} slot={} item={}|{:06X} "
                "reason={} standIn={}",
                a_playerID, static_cast<unsigned long long>(a_revision), a_slot, a_form.plugin, a_form.localFormID,
                a_reason, a_standIn);
        }

        ResolvedHand ResolveHandEntry(Multiplayer::PeerSlot a_playerID, std::uint64_t a_revision, std::string_view a_slot,
            const std::optional<EquipmentHand>& a_entry, const Multiplayer::DefaultOutfit& a_outfit,
            bool a_nativeSpell = true)
        {
            if (!a_entry)
            {
                return {};
            }
            const auto logCastDrop = [&](const Multiplayer::FormReference& a_form, std::string_view a_castSlot,
                                         const SpellStandIn::Resolution& a_resolution) {
                if (!a_resolution.dropReason.empty())
                {
                    LogUnresolvedEntry(a_playerID, a_revision, a_castSlot, a_form, a_resolution.dropReason,
                        std::format("{}:{}", a_resolution.spell ? a_resolution.source : "none",
                            FormatStandIn(a_resolution.spell)));
                }
            };
            if (a_entry->kind == EquipmentHandKind::kSpell)
            {
                const auto resolution = SpellStandIn::Resolve(*a_entry, a_nativeSpell);
                logCastDrop(a_entry->form, a_slot, resolution);
                return resolution.spell ? ResolvedHand{ .object = resolution.spell, .spell = true } : ResolvedHand{};
            }
            const auto resolution = ResolveHand(*a_entry);
            auto* object = resolution.form;
            if (!object)
            {
                object = DefaultLook::FindHand(a_outfit, *a_entry);
                LogUnresolvedEntry(
                    a_playerID, a_revision, a_slot, a_entry->form, resolution.dropReason, FormatStandIn(object));
                if (!object)
                {
                    return {};
                }
            }
            if (auto* light = object->As<RE::TESObjectLIGH>())
            {
                object = std::addressof(FakeLight::Get(*light));
            }
            const auto* weapon = object->As<RE::TESObjectWEAP>();
            ResolvedHand hand{ .object = object,
                .twoHanded
                = weapon && Multiplayer::IsTwoHandedWeaponType(static_cast<std::uint8_t>(weapon->GetWeaponType())) };
            // A staff sent without its enchantment or look casts nothing on the source.
            const bool castingStaff
                = !a_entry->enchantment.IsEmpty() || !a_entry->castingArt.IsEmpty() || !a_entry->castingLight.IsEmpty();
            if (weapon && weapon->IsStaff() && castingStaff)
            {
                const auto staffResolution = SpellStandIn::ResolveStaff(*a_entry, a_nativeSpell);
                logCastDrop(a_entry->enchantment, std::format("{}Staff", a_slot), staffResolution);
                hand.staffSpell = staffResolution.spell;
            }
            return hand;
        }

        void ResetReconciliation(RemoteState& a_remote)
        {
            a_remote.checkElapsed = kReconcileCheckIntervalSeconds;
            a_remote.inventoryCheckElapsed = 0.0F;
            a_remote.handDeferralElapsed = 0.0F;
            a_remote.handsUnsettledElapsed = 0.0F;
            a_remote.attempts = 0;
            a_remote.exhausted = false;
            a_remote.armorMatches = false;
            a_remote.handsMatch = false;
            a_remote.handsDeferred = false;
        }

        void EnsureResolved(RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, bool a_partyMember)
        {
            const auto revision = a_remote.latest ? a_remote.latest->revision : 0;
            const bool nativeSpells = GameplayPolicy::ShowsSpellEffects(a_partyMember);
            if (a_remote.resolved && a_remote.resolvedRevision == revision
                && a_remote.resolvedNativeSpells == nativeSpells)
            {
                return;
            }

            a_remote.resolved = true;
            a_remote.resolvedRevision = revision;
            a_remote.resolvedNativeSpells = nativeSpells;
            a_remote.armor.clear();
            a_remote.rightHand = {};
            a_remote.leftHand = {};
            a_remote.ammo = nullptr;
            a_remote.shout = nullptr;
            a_remote.beastRightHand = {};
            a_remote.beastLeftHand = {};
            a_remote.beastArmor.clear();
            const float handDeferralElapsed = a_remote.handDeferralElapsed;
            ResetReconciliation(a_remote);
            a_remote.handDeferralElapsed = handDeferralElapsed;
            if (!a_remote.latest)
            {
                return;
            }

            const auto& equipment = *a_remote.latest;
            std::vector<RE::TESObjectARMO*> resolvedArmor;
            std::uint32_t missingSlots = 0;
            std::vector<std::pair<const EquipmentArmor*, std::string_view>> unresolved;
            for (const auto& entry : equipment.armor)
            {
                const auto resolution = ResolveArmor(entry);
                if (!resolution.form)
                {
                    unresolved.emplace_back(&entry, resolution.dropReason);
                    missingSlots |= entry.slotMask;
                    continue;
                }
                if (std::ranges::find(resolvedArmor, resolution.form) == resolvedArmor.end())
                {
                    resolvedArmor.push_back(resolution.form);
                }
            }
            const auto standIns
                = DefaultLook::SelectArmor(equipment.defaultOutfit, resolvedArmor, missingSlots, a_remote.armor);
            for (const auto& [entry, reason] : unresolved)
            {
                std::array<RE::TESObjectARMO*, Multiplayer::DefaultOutfit::kMaximumArmor> entryStandIns{};
                std::size_t entryStandInCount = 0;
                for (std::size_t piece = 0; piece < standIns.size(); ++piece)
                {
                    if (standIns[piece] && (equipment.defaultOutfit.armor[piece].slotMask & entry->slotMask) != 0)
                    {
                        entryStandIns[entryStandInCount++] = standIns[piece];
                    }
                }
                LogUnresolvedEntry(a_playerID, revision, "armor", entry->form, reason,
                    FormatStandIn(std::span{ entryStandIns }.first(entryStandInCount)));
            }
            for (const auto* armor : resolvedArmor)
            {
                if (std::ranges::find(a_remote.armor, armor) == a_remote.armor.end())
                {
                    logs::warn("Equipment sync left out resolved armor overlapping a higher slot: player={} "
                               "revision={} armor={:08X}",
                        a_playerID, static_cast<unsigned long long>(revision), armor->GetFormID());
                }
            }
            for (auto* armor : a_remote.armor)
            {
                if (IsNonPlayable(*armor)
                    && std::ranges::find(a_remote.sentNonPlayableArmor, armor) == a_remote.sentNonPlayableArmor.end())
                {
                    a_remote.sentNonPlayableArmor.push_back(armor);
                }
            }
            a_remote.rightHand = ResolveHandEntry(
                a_playerID, revision, "rightHand", equipment.rightHand, equipment.defaultOutfit, nativeSpells);
            a_remote.leftHand = ResolveHandEntry(
                a_playerID, revision, "leftHand", equipment.leftHand, equipment.defaultOutfit, nativeSpells);
            if (a_remote.rightHand.twoHanded && a_remote.leftHand.object)
            {
                logs::warn(
                    "Equipment sync dropped left hand under a local two-handed weapon: player={} revision={} "
                    "rightHand={:08X} leftHand={:08X}",
                    a_playerID, static_cast<unsigned long long>(revision), a_remote.rightHand.object->GetFormID(),
                    a_remote.leftHand.object->GetFormID());
                a_remote.leftHand = {};
            }
            if (!equipment.ammo.IsEmpty())
            {
                const auto resolution = ResolveAmmo(equipment.ammo);
                a_remote.ammo = resolution.form;
                if (!a_remote.ammo)
                {
                    a_remote.ammo = DefaultLook::FindAmmo(equipment.defaultOutfit);
                    LogUnresolvedEntry(a_playerID, revision, "ammo", equipment.ammo, resolution.dropReason,
                        FormatStandIn(a_remote.ammo));
                }
            }

            if (!equipment.shout.IsEmpty())
            {
                const auto resolution = ResolveShout(equipment.shout);
                a_remote.shout = resolution.form;
                if (!a_remote.shout)
                {
                    a_remote.shout = GetStandInShout();
                    LogUnresolvedEntry(a_playerID, revision, "shout", equipment.shout, resolution.dropReason,
                        FormatStandIn(a_remote.shout));
                }
            }

            // A vampire lord's casts are relayed graph events rather than caster requests,
            // so its hands keep stand-ins, whose fire stays suppressed.
            a_remote.beastRightHand = ResolveHandEntry(
                a_playerID, revision, "beastRightHand", equipment.beastRightHand, equipment.defaultOutfit, false);
            a_remote.beastLeftHand = ResolveHandEntry(
                a_playerID, revision, "beastLeftHand", equipment.beastLeftHand, equipment.defaultOutfit, false);
            for (const auto& entry : equipment.beastArmor)
            {
                const auto resolution = ResolveArmor(entry);
                auto* armor = resolution.form ? resolution.form : Forms::GetVampireLordArmor();
                if (!resolution.form)
                {
                    LogUnresolvedEntry(
                        a_playerID, revision, "beastArmor", entry.form, resolution.dropReason, FormatStandIn(armor));
                }
                if (armor && std::ranges::find(a_remote.beastArmor, armor) == a_remote.beastArmor.end())
                {
                    a_remote.beastArmor.push_back(armor);
                }
            }

            logs::debug(
                "Equipment sync resolved remote equipment: player={} revision={} armor={}/{} rightHand={:08X} "
                "leftHand={:08X} staffSpells={:08X}/{:08X} ammo={:08X} shout={:08X} beastRightHand={:08X} "
                "beastLeftHand={:08X} beastArmor={}/{}",
                a_playerID, static_cast<unsigned long long>(revision), a_remote.armor.size(), equipment.armor.size(),
                a_remote.rightHand.object ? a_remote.rightHand.object->GetFormID() : 0,
                a_remote.leftHand.object ? a_remote.leftHand.object->GetFormID() : 0,
                a_remote.rightHand.staffSpell ? a_remote.rightHand.staffSpell->GetFormID() : 0,
                a_remote.leftHand.staffSpell ? a_remote.leftHand.staffSpell->GetFormID() : 0,
                a_remote.ammo ? a_remote.ammo->GetFormID() : 0, a_remote.shout ? a_remote.shout->GetFormID() : 0,
                a_remote.beastRightHand.object ? a_remote.beastRightHand.object->GetFormID() : 0,
                a_remote.beastLeftHand.object ? a_remote.beastLeftHand.object->GetFormID() : 0,
                a_remote.beastArmor.size(), equipment.beastArmor.size());
        }

        const RE::BGSEquipSlot* GetHandSlot(bool a_leftHand)
        {
            // Vanilla LeftHand/RightHand equip slots. BGSDefaultObjectManager::GetObject
            // is unusable here because windows.h defines GetObject as a macro.
            return RE::TESForm::LookupByID<RE::BGSEquipSlot>(
                a_leftHand ? kLeftHandEquipSlotFormID : kRightHandEquipSlotFormID);
        }

        // Unarmed is reported as nothing or as a hand-to-hand weapon. A worn
        // shield is reported as the left hand's object, but it is compared with the armor set.
        RE::TESBoundObject* GetEquippedHandObject(const RE::Actor& a_actor, bool a_leftHand)
        {
            auto* form = a_actor.GetEquippedObject(a_leftHand);
            if (!form || form->Is(RE::FormType::Armor))
            {
                return nullptr;
            }
            if (const auto* weapon = form->As<RE::TESObjectWEAP>();
                weapon && weapon->GetWeaponType() == RE::WEAPON_TYPE::kHandToHandMelee)
            {
                return nullptr;
            }
            return form->As<RE::TESBoundObject>();
        }

        bool IsLeftHandMatched(const RemoteState& a_remote, const RE::TESBoundObject* a_equippedLeft)
        {
            if (a_remote.rightHand.twoHanded)
            {
                // The engine may report the two-handed weapon for both hands.
                return !a_equippedLeft || a_equippedLeft == a_remote.rightHand.object;
            }
            return a_equippedLeft == a_remote.leftHand.object;
        }

        // A staff casts its hand's selection, which equipping a staff without the
        // source's enchantment does not set. A weapon, torch, or empty hand keeps no
        // selection that casts.
        bool IsStaffSpellMatched(RE::Actor& a_actor, const ResolvedHand& a_hand, bool a_leftHand)
        {
            if (a_hand.spell)
            {
                return true;
            }
            auto* selected = StaffSpell::GetSelected(a_actor, a_leftHand);
            return a_hand.staffSpell ? selected == a_hand.staffSpell : StaffSpell::IsCastless(selected);
        }

        bool AreStaffSpellsMatched(RE::Actor& a_actor, const RemoteState& a_remote)
        {
            return IsStaffSpellMatched(a_actor, a_remote.rightHand, false)
                && IsStaffSpellMatched(a_actor, a_remote.leftHand, true);
        }

        // A worn non-playable piece no peer sent comes from the actor's own magic, such as
        // Dragon Aspect's armor, whose script unequips it when the effect ends; the unworn piece
        // is then removed as any leftover.
        bool IsWornEffectArmor(
            const RE::TESBoundObject* a_object, const RE::InventoryEntryData* a_entry, const RemoteState& a_remote)
        {
            auto* armor = a_object ? a_object->As<RE::TESObjectARMO>() : nullptr;
            return armor && a_entry && a_entry->IsWorn() && IsNonPlayable(*armor)
                && std::ranges::find(a_remote.sentNonPlayableArmor, armor) == a_remote.sentNonPlayableArmor.end();
        }

        bool IsPresentationMatched(RE::Actor& a_actor, const RemoteState& a_remote)
        {
            if (GetEquippedHandObject(a_actor, false) != a_remote.rightHand.object
                || !IsLeftHandMatched(a_remote, GetEquippedHandObject(a_actor, true))
                || !AreStaffSpellsMatched(a_actor, a_remote))
            {
                return false;
            }

            auto* changes = a_actor.GetInventoryChanges();
            if (!changes || !changes->entryList)
            {
                return false;
            }
            std::size_t wornArmor = 0;
            RE::TESBoundObject* wornAmmo = nullptr;
            for (const auto* entry : *changes->entryList)
            {
                if (!entry || !entry->object || !entry->IsWorn() || IsWornEffectArmor(entry->object, entry, a_remote))
                {
                    continue;
                }
                if (auto* armor = entry->object->As<RE::TESObjectARMO>())
                {
                    if (std::ranges::find(a_remote.armor, armor) == a_remote.armor.end())
                    {
                        return false;
                    }
                    ++wornArmor;
                }
                else if (entry->object->IsAmmo() && !wornAmmo)
                {
                    wornAmmo = entry->object;
                }
            }
            return wornArmor == a_remote.armor.size() && wornAmmo == a_remote.ammo;
        }

        // A beast actor's runtime base has no container, so each entry's delta is its count.
        bool IsBeastArmorMatched(RE::Actor& a_actor, const RemoteState& a_remote)
        {
            auto* changes = a_actor.GetInventoryChanges();
            if (!changes || !changes->entryList)
            {
                return a_remote.beastArmor.empty();
            }
            std::size_t wornArmor = 0;
            for (const auto* entry : *changes->entryList)
            {
                if (!entry || !entry->object || entry->countDelta <= 0)
                {
                    continue;
                }
                const auto* armor = entry->object->As<RE::TESObjectARMO>();
                if (!armor || entry->countDelta != 1 || !entry->IsWorn()
                    || std::ranges::find(a_remote.beastArmor, armor) == a_remote.beastArmor.end())
                {
                    return false;
                }
                ++wornArmor;
            }
            return wornArmor == a_remote.beastArmor.size();
        }

        void ReconcileBeastArmor(RE::ActorEquipManager& a_equipManager, RE::Actor& a_actor, const RemoteState& a_remote,
            std::uint32_t& a_removed, std::uint32_t& a_added, std::uint32_t& a_equipped)
        {
            for (const auto& [object, data] : a_actor.GetInventory())
            {
                const auto requiredCount
                    = std::ranges::find(a_remote.beastArmor, object) != a_remote.beastArmor.end() ? 1 : 0;
                if (data.first > requiredCount)
                {
                    RemoveItems(a_actor, object, data.first - requiredCount);
                    ++a_removed;
                }
            }
            auto inventory = a_actor.GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); });
            for (auto* armor : a_remote.beastArmor)
            {
                const auto entry = inventory.find(armor);
                if (entry == inventory.end() || entry->second.first <= 0)
                {
                    a_actor.AddObjectToContainer(armor, nullptr, 1, nullptr);
                    ++a_added;
                }
            }
            if (a_added != 0)
            {
                inventory = a_actor.GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); });
            }
            for (auto* armor : a_remote.beastArmor)
            {
                const auto entry = inventory.find(armor);
                if (entry != inventory.end() && entry->second.second && entry->second.second->IsWorn())
                {
                    continue;
                }
                a_equipManager.EquipObject(std::addressof(a_actor), armor, nullptr, 1, nullptr, false, true, false);
                ++a_equipped;
            }
        }

        bool IsHandSwapDeferred(const RE::Actor& a_actor, const RemoteActor& a_remoteActor)
        {
            if (AttackDispatch::IsPlaying(a_remoteActor)
                || HandPresentation::IsPlaying(a_remoteActor)
                || WeaponTransition::IsPlaying(a_remoteActor))
            {
                return true;
            }
            const auto* actorState = a_actor.AsActorState();
            if (!actorState)
            {
                return false;
            }
            switch (actorState->GetWeaponState())
            {
                case RE::WEAPON_STATE::kWantToDraw:
                case RE::WEAPON_STATE::kDrawing:
                case RE::WEAPON_STATE::kWantToSheathe:
                case RE::WEAPON_STATE::kSheathing:
                    return true;
                default:
                    return false;
            }
        }

        bool CanUnequipHandObject(const RE::TESBoundObject* a_object)
        {
            // Spells are not inventory items; UnequipSpell removes them instead.
            return a_object && (a_object->IsWeapon() || a_object->Is(RE::FormType::Light));
        }

        RE::SpellItem* AsSpell(RE::TESBoundObject* a_object)
        {
            return a_object ? a_object->As<RE::SpellItem>() : nullptr;
        }

        // ActorEquipManager::UnequipSpell, the target of Papyrus Actor.UnequipSpell,
        // which CommonLibSSE-NG does not expose. Like EquipSpell it runs the equip
        // pipeline, whose ActionForceEquip moves a drawn hand out of its spell pose;
        // Actor::DeselectSpell only clears the selection and leaves the pose.
        // ID 38902 on 1.7.104; SE 37946 was matched against the 1.5.97 disassembly
        // by its code and its callers.
        void UnequipSpell(RE::ActorEquipManager& a_equipManager, RE::Actor& a_actor, RE::SpellItem* a_spell,
            const RE::BGSEquipSlot* a_slot)
        {
            using func_t = void(RE::ActorEquipManager*, RE::Actor*, RE::SpellItem*, const RE::BGSEquipSlot*);
            static REL::Relocation<func_t> func{ RELOCATION_ID(37946, 38902) };
            func(std::addressof(a_equipManager), std::addressof(a_actor), a_spell, a_slot);
        }
    }

    void RegisterEventSinks()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }

        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Equipment sync could not register the equip event sink");
            return;
        }
        eventSources->AddEventSink<RE::TESEquipEvent>(EquipEventSink::GetSingleton());
        registered = true;
        logs::debug("Registered local equipment event sink");
    }

    Multiplayer::PlayerEquipment CaptureActorEquipment(RE::Actor& a_actor, std::uint32_t& a_skipped)
    {
        return CaptureItems(a_actor, a_skipped);
    }

    void SyncEquipment(const LocalFrame& a_local, float a_delta, bool a_flush)
    {
        PROFILE_FUNCTION();
        static float quietElapsed = 0.0F;
        static float pollElapsed = kCapturePollIntervalSeconds;
        static float publishElapsed = kMinimumPublishIntervalSeconds;
        static std::optional<EquipmentData> published;
        static std::optional<EquipmentData> pending;
        static std::uint64_t revision = 0;
        static bool dirty = false;
        static std::uint64_t publishedConnectionGeneration = 0;

        const float delta = FrameTime::Clamp(a_delta);
        if (localEquipmentDirty.exchange(false, std::memory_order_acq_rel))
        {
            // Coalesce multi-event changes such as a favorites swap or outfit change.
            dirty = true;
            quietElapsed = 0.0F;
        }
        else
        {
            quietElapsed += delta;
        }
        pollElapsed += delta;
        publishElapsed += delta;

        if (!Network::IsConnected())
        {
            return;
        }
        if (const auto generation = Network::GetConnectionGeneration(); generation != publishedConnectionGeneration)
        {
            publishedConnectionGeneration = generation;
            if (published)
            {
                logs::debug("Equipment sync republishing after connect: revision={} connectionGeneration={}",
                    static_cast<unsigned long long>(published->revision), static_cast<unsigned long long>(generation));
                Network::PublishLocalEquipment(*published);
                publishElapsed = 0.0F;
            }
        }

        const bool captureDue = a_flush || (dirty && quietElapsed >= kCaptureQuietIntervalSeconds)
            || pollElapsed >= kCapturePollIntervalSeconds;
        std::uint32_t skipped = 0;
        if (captureDue)
        {
            pollElapsed = 0.0F;
            if (auto captured = CaptureLocalEquipment(a_local.player, published, skipped))
            {
                dirty = false;
                if (published && published->HasSameItems(*captured))
                {
                    pending.reset();
                }
                else
                {
                    pending = std::move(captured);
                }
            }
        }

        if (!pending || (!a_flush && publishElapsed < kMinimumPublishIntervalSeconds))
        {
            return;
        }
        if (revision >= static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()))
        {
            logs::critical("Equipment sync cannot advance revision beyond the protocol limit");
            return;
        }
        pending->revision = ++revision;
        if (!Multiplayer::IsValidEquipment(*pending))
        {
            logs::warn("Equipment sync skipped invalid local equipment: revision={}",
                static_cast<unsigned long long>(revision));
            pending.reset();
            return;
        }

        logs::debug(
            "Equipment sync publishing local equipment: revision={} armor={} rightHand={}:{}|{:06X} "
            "leftHand={}:{}|{:06X} ammo={}|{:06X} shout={}|{:06X} outfit={}/{}/{} beastHands={}/{} beastArmor={} "
            "skipped={} flush={}",
            static_cast<unsigned long long>(pending->revision), pending->armor.size(),
            pending->rightHand ? Multiplayer::GetEquipmentHandKindName(pending->rightHand->kind) : "none",
            pending->rightHand ? pending->rightHand->form.plugin : "",
            pending->rightHand ? pending->rightHand->form.localFormID : 0,
            pending->leftHand ? Multiplayer::GetEquipmentHandKindName(pending->leftHand->kind) : "none",
            pending->leftHand ? pending->leftHand->form.plugin : "",
            pending->leftHand ? pending->leftHand->form.localFormID : 0,
            pending->ammo.IsEmpty() ? "<none>" : pending->ammo.plugin, pending->ammo.localFormID,
            pending->shout.IsEmpty() ? "<none>" : pending->shout.plugin, pending->shout.localFormID,
            pending->defaultOutfit.armor.size(), pending->defaultOutfit.hands.size(),
            !pending->defaultOutfit.ammo.IsEmpty(), pending->beastRightHand.has_value(),
            pending->beastLeftHand.has_value(), pending->beastArmor.size(), skipped, a_flush);
        Network::PublishLocalEquipment(*pending);
        published = std::move(pending);
        pending.reset();
        publishElapsed = 0.0F;
    }

    void AcceptRemoteEquipment(
        RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, Multiplayer::PlayerEquipment&& a_equipment)
    {
        if (a_remote.latest && a_equipment.revision <= a_remote.latest->revision)
        {
            return;
        }

        logs::debug("Equipment sync accepted remote equipment: player={} revision={} armor={} rightHand={} leftHand={}",
            a_playerID, static_cast<unsigned long long>(a_equipment.revision), a_equipment.armor.size(),
            a_equipment.rightHand.has_value(), a_equipment.leftHand.has_value());
        a_remote.latest = std::move(a_equipment);
    }

    bool EquipHandSpells(RE::Actor& a_actor, const Multiplayer::PlayerEquipment& a_equipment)
    {
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        bool equipped = true;
        for (const bool leftHand : { false, true })
        {
            const auto& hand = leftHand ? a_equipment.leftHand : a_equipment.rightHand;
            if (!hand || hand->kind != Multiplayer::EquipmentHandKind::kSpell)
            {
                continue;
            }
            auto* spell = FormLookup::ResolveForm<RE::SpellItem>(hand->form);
            if (!spell || a_actor.GetEquippedObject(leftHand) == spell)
            {
                continue;
            }
            if (equipManager)
            {
                equipManager->EquipSpell(&a_actor, spell, GetHandSlot(leftHand));
            }
            equipped = equipped && a_actor.GetEquippedObject(leftHand) == spell;
        }
        return equipped;
    }

    void OnActorSpawned(RemoteState& a_remote)
    {
        ResetReconciliation(a_remote);
    }

    void SyncEquipment(RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, RemoteActor& a_remoteActor, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Equipment");
        PROFILE_ALLOCATIONS("remote equipment");
        const float delta = FrameTime::Clamp(a_delta);
        EnsureResolved(a_remote, a_playerID, a_remoteActor.partyMember || a_remoteActor.companion);
        if (a_remote.handsMatch || a_remote.exhausted)
        {
            a_remote.handsUnsettledElapsed = 0.0F;
        }
        else if (!a_remote.handsDeferred)
        {
            a_remote.handsUnsettledElapsed += delta;
        }

        auto actorPtr = a_remoteActor.handle.get();
        auto* actor = actorPtr.get();
        if (!actor || !a_remoteActor.ready || !actor->Is3DLoaded())
        {
            return;
        }

        const bool deferralReleased = a_remote.handsDeferred && !IsHandSwapDeferred(*actor, a_remoteActor);
        const bool immediate = deferralReleased
            || (!(a_remote.armorMatches && a_remote.handsMatch) && !a_remote.exhausted && a_remote.attempts == 0);
        a_remote.checkElapsed += delta;
        if (!immediate && a_remote.checkElapsed < kReconcileCheckIntervalSeconds)
        {
            return;
        }
        const float sinceLastCheck = a_remote.checkElapsed;
        a_remote.checkElapsed = 0.0F;
        a_remote.inventoryCheckElapsed += sinceLastCheck;
        // An exhausted actor stays as it is until a new revision or respawn, so the inventory
        // is read again only to notice a state that came to match by itself.
        if (a_remote.exhausted && a_remote.inventoryCheckElapsed < kMatchedInventoryCheckIntervalSeconds
            && !IsPresentationMatched(*actor, a_remote))
        {
            return;
        }
        if (a_remote.armorMatches && a_remote.handsMatch
            && a_remote.inventoryCheckElapsed < kMatchedInventoryCheckIntervalSeconds
            && IsPresentationMatched(*actor, a_remote))
        {
            return;
        }
        a_remote.inventoryCheckElapsed = 0.0F;

        auto inventory = actor->GetInventory();
        auto* equippedRight = GetEquippedHandObject(*actor, false);
        auto* equippedLeft = GetEquippedHandObject(*actor, true);
        auto* equippedAmmo = GetWornAmmo(*actor);
        const bool handsMatch = equippedRight == a_remote.rightHand.object && IsLeftHandMatched(a_remote, equippedLeft)
            && equippedAmmo == a_remote.ammo && AreStaffSpellsMatched(*actor, a_remote);
        const bool handsDeferred = !handsMatch && IsHandSwapDeferred(*actor, a_remoteActor)
            && a_remote.handDeferralElapsed < kMaximumHandDeferralSeconds;

        std::map<RE::TESBoundObject*, std::int32_t> required;
        for (auto* armor : a_remote.armor)
        {
            required[armor] = 1;
        }
        for (const auto* hand : { &a_remote.rightHand, &a_remote.leftHand })
        {
            if (hand->object && !hand->spell)
            {
                ++required[hand->object];
            }
        }
        if (a_remote.ammo)
        {
            required[a_remote.ammo] = kSynchronizedAmmoCount;
        }
        if (handsDeferred)
        {
            // Removing an equipped hand object forces an unequip, so stale hand objects stay until a deferred
            // swap replaces them.
            for (RE::TESBoundObject* equipped :
                { equippedRight, equippedLeft, static_cast<RE::TESBoundObject*>(equippedAmmo) })
            {
                const auto entry = inventory.find(equipped);
                if ((CanUnequipHandObject(equipped) || (equipped && equipped == equippedAmmo))
                    && entry != inventory.end())
                {
                    auto& count = required[equipped];
                    count = (std::max)(count, entry->second.first);
                }
            }
        }
        for (const auto& [object, data] : inventory)
        {
            if (IsWornEffectArmor(object, data.second.get(), a_remote))
            {
                auto& count = required[object];
                count = (std::max)(count, data.first);
            }
        }

        bool inventoryMatches = true;
        for (const auto& [object, data] : inventory)
        {
            const auto requiredCount = required.contains(object) ? required[object] : 0;
            if ((std::max)(data.first, 0) != requiredCount)
            {
                inventoryMatches = false;
                break;
            }
        }
        for (const auto& [object, count] : required)
        {
            if (!inventory.contains(object) && count != 0)
            {
                inventoryMatches = false;
                break;
            }
        }
        const auto isWorn = [&inventory](RE::TESObjectARMO* a_armor) {
            const auto entry = inventory.find(a_armor);
            return entry != inventory.end() && entry->second.first > 0 && entry->second.second
                && entry->second.second->IsWorn();
        };
        const bool armorWorn = std::ranges::all_of(a_remote.armor, isWorn);

        // Hands only gate draws and attacks, so an unrelated inventory leftover must not hold them.
        a_remote.armorMatches = inventoryMatches && armorWorn;
        a_remote.handsMatch = handsMatch;
        a_remote.handsDeferred = handsDeferred;
        if (a_remote.armorMatches && a_remote.handsMatch)
        {
            if (a_remote.attempts != 0 || a_remote.exhausted)
            {
                logs::debug("Equipment sync reconciled actor: player={} actor={:08X} revision={} attempts={}",
                    a_playerID, a_remoteActor.handle.native_handle(),
                    static_cast<unsigned long long>(a_remote.resolvedRevision), a_remote.attempts);
            }
            a_remote.attempts = 0;
            a_remote.exhausted = false;
            a_remote.handDeferralElapsed = 0.0F;
            return;
        }
        if (a_remote.exhausted)
        {
            return;
        }

        if (handsDeferred)
        {
            a_remote.handDeferralElapsed += sinceLastCheck;
            if (inventoryMatches && armorWorn)
            {
                return;
            }
        }

        // Waits without spending an attempt: the queue drains in the actor's next updates.
        if (HasQueuedEquips(*actor))
        {
            static std::uint32_t waits = 0;
            if (const auto count = ++waits; ActorConstants::ShouldLogOccurrence(count))
            {
                logs::debug("Equipment sync waiting for queued equips: player={} actor={:08X} count={}", a_playerID,
                    a_remoteActor.handle.native_handle(), count);
            }
            return;
        }

        if (a_remote.attempts >= kMaximumReconcileAttempts)
        {
            a_remote.exhausted = true;
            logs::warn(
                "Equipment sync gave up reconciling actor: player={} actor={:08X} revision={} inventoryMatches={} "
                "armorWorn={} rightHand={:08X}/{:08X} leftHand={:08X}/{:08X}",
                a_playerID, a_remoteActor.handle.native_handle(),
                static_cast<unsigned long long>(a_remote.resolvedRevision), inventoryMatches, armorWorn,
                equippedRight ? equippedRight->GetFormID() : 0,
                a_remote.rightHand.object ? a_remote.rightHand.object->GetFormID() : 0,
                equippedLeft ? equippedLeft->GetFormID() : 0,
                a_remote.leftHand.object ? a_remote.leftHand.object->GetFormID() : 0);
            return;
        }
        ++a_remote.attempts;

        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        if (!equipManager)
        {
            return;
        }

        std::uint32_t removed = 0;
        std::uint32_t added = 0;
        for (const auto& [object, data] : inventory)
        {
            const auto requiredCount = required.contains(object) ? required[object] : 0;
            if (data.first > requiredCount)
            {
                RemoveItems(*actor, object, data.first - requiredCount);
                ++removed;
            }
        }
        for (const auto& [object, count] : required)
        {
            const auto entry = inventory.find(object);
            const auto current = entry != inventory.end() ? (std::max)(entry->second.first, 0) : 0;
            if (current < count)
            {
                actor->AddObjectToContainer(object, nullptr, count - current, nullptr);
                ++added;
            }
        }

        std::uint32_t equippedArmor = 0;
        const auto wornInventory = actor->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); });
        for (auto* armor : a_remote.armor)
        {
            const auto entry = wornInventory.find(armor);
            if (entry != wornInventory.end() && entry->second.second && entry->second.second->IsWorn())
            {
                continue;
            }
            equipManager->EquipObject(actor, armor, nullptr, 1, nullptr, false, true, false);
            ++equippedArmor;
        }

        bool swappedHands = false;
        if (!handsDeferred)
        {
            a_remote.handDeferralElapsed = 0.0F;
            const auto* rightSlot = GetHandSlot(false);
            const auto* leftSlot = GetHandSlot(true);
            // Removal above may already have unequipped stale hand objects.
            equippedRight = GetEquippedHandObject(*actor, false);
            equippedLeft = GetEquippedHandObject(*actor, true);
            if (equippedRight != a_remote.rightHand.object && CanUnequipHandObject(equippedRight))
            {
                equipManager->UnequipObject(actor, equippedRight, nullptr, 1, rightSlot, false, true, false);
                swappedHands = true;
            }
            if (!IsLeftHandMatched(a_remote, equippedLeft) && CanUnequipHandObject(equippedLeft))
            {
                equipManager->UnequipObject(actor, equippedLeft, nullptr, 1, leftSlot, false, true, false);
                swappedHands = true;
            }
            if (auto* spell = AsSpell(equippedRight); spell && !a_remote.rightHand.object)
            {
                UnequipSpell(*equipManager, *actor, spell, rightSlot);
                swappedHands = true;
            }
            if (auto* spell = AsSpell(equippedLeft); spell && !a_remote.leftHand.object)
            {
                UnequipSpell(*equipManager, *actor, spell, leftSlot);
                swappedHands = true;
            }
            equippedRight = GetEquippedHandObject(*actor, false);
            equippedLeft = GetEquippedHandObject(*actor, true);

            const auto equipHand = [&](const ResolvedHand& a_hand, const RE::BGSEquipSlot* a_slot) {
                if (a_hand.spell)
                {
                    equipManager->EquipSpell(actor, AsSpell(a_hand.object), a_slot);
                    return;
                }
                // Two-handed weapons use their own both-hands slot.
                equipManager->EquipObject(
                    actor, a_hand.object, nullptr, 1, a_hand.twoHanded ? nullptr : a_slot, false, true, false);
            };
            if (a_remote.rightHand.object && equippedRight != a_remote.rightHand.object)
            {
                equipHand(a_remote.rightHand, rightSlot);
                swappedHands = true;
            }
            if (a_remote.leftHand.object && equippedLeft != a_remote.leftHand.object)
            {
                equipHand(a_remote.leftHand, leftSlot);
                swappedHands = true;
            }
            if (a_remote.ammo && GetWornAmmo(*actor) != a_remote.ammo)
            {
                equipManager->EquipObject(
                    actor, a_remote.ammo, nullptr, kSynchronizedAmmoCount, nullptr, false, true, false);
                swappedHands = true;
            }
            // A spell hand's selection is EquipSpell's.
            for (const bool leftHand : { false, true })
            {
                const auto& hand = leftHand ? a_remote.leftHand : a_remote.rightHand;
                if (!AsSpell(GetEquippedHandObject(*actor, leftHand)) && !IsStaffSpellMatched(*actor, hand, leftHand))
                {
                    const auto id = [](const RE::TESForm* a_form) { return a_form ? a_form->GetFormID() : 0; };
                    const auto previous = id(StaffSpell::GetSelected(*actor, leftHand));
                    StaffSpell::Select(*actor, leftHand, hand.staffSpell);
                    swappedHands = true;
                    logs::debug("Equipment sync selected staff spell: player={} actor={:08X} hand={} spell={:08X} "
                                "previous={:08X} selected={:08X}",
                        a_playerID, a_remoteActor.handle.native_handle(), leftHand ? "left" : "right",
                        id(hand.staffSpell), previous, id(StaffSpell::GetSelected(*actor, leftHand)));
                }
            }
        }

        logs::debug(
            "Equipment sync reconciling actor: player={} actor={:08X} revision={} attempt={} removed={} added={} "
            "equippedArmor={} swappedHands={} handsDeferred={} rightHand={:08X} leftHand={:08X} ammo={:08X}",
            a_playerID, a_remoteActor.handle.native_handle(),
            static_cast<unsigned long long>(a_remote.resolvedRevision), a_remote.attempts, removed, added,
            equippedArmor, swappedHands, handsDeferred,
            a_remote.rightHand.object ? a_remote.rightHand.object->GetFormID() : 0,
            a_remote.leftHand.object ? a_remote.leftHand.object->GetFormID() : 0,
            a_remote.ammo ? a_remote.ammo->GetFormID() : 0);
    }

    void SyncBeastEquipment(
        RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, RemoteActor& a_remoteActor, float a_delta)
    {
        PROFILE_FUNCTION();
        // Only the vampire lord's transformation equips items.
        if (a_remoteActor.form != Multiplayer::Shapeshift::kVampireLord)
        {
            return;
        }
        EnsureResolved(a_remote, a_playerID, a_remoteActor.partyMember || a_remoteActor.companion);
        auto actorPtr = a_remoteActor.handle.get();
        auto* actor = actorPtr.get();
        if (!actor || !a_remoteActor.ready || !actor->Is3DLoaded())
        {
            return;
        }
        a_remote.checkElapsed += FrameTime::Clamp(a_delta);
        const bool immediate
            = !(a_remote.armorMatches && a_remote.handsMatch) && !a_remote.exhausted && a_remote.attempts == 0;
        if (!immediate && a_remote.checkElapsed < kReconcileCheckIntervalSeconds)
        {
            return;
        }
        const float sinceLastCheck = a_remote.checkElapsed;
        a_remote.checkElapsed = 0.0F;
        a_remote.inventoryCheckElapsed += sinceLastCheck;

        // Only spells are compared and swapped, so the race's own hand objects stay.
        auto* equippedRight = AsSpell(GetEquippedHandObject(*actor, false));
        auto* equippedLeft = AsSpell(GetEquippedHandObject(*actor, true));
        auto* targetRight = AsSpell(a_remote.beastRightHand.object);
        auto* targetLeft = AsSpell(a_remote.beastLeftHand.object);
        a_remote.handsMatch = equippedRight == targetRight && equippedLeft == targetLeft;
        if (!a_remote.armorMatches || a_remote.inventoryCheckElapsed >= kMatchedInventoryCheckIntervalSeconds)
        {
            a_remote.inventoryCheckElapsed = 0.0F;
            a_remote.armorMatches = IsBeastArmorMatched(*actor, a_remote);
        }
        if (a_remote.armorMatches && a_remote.handsMatch)
        {
            if (a_remote.attempts != 0 || a_remote.exhausted)
            {
                logs::debug("Equipment sync reconciled beast equipment: player={} actor={:08X} revision={} attempts={}",
                    a_playerID, a_remoteActor.handle.native_handle(),
                    static_cast<unsigned long long>(a_remote.resolvedRevision), a_remote.attempts);
            }
            a_remote.attempts = 0;
            a_remote.exhausted = false;
            a_remote.handDeferralElapsed = 0.0F;
            a_remote.handsDeferred = false;
            return;
        }
        if (a_remote.exhausted)
        {
            return;
        }
        // A swap during a cast would end it. Armor does not touch the graph, so it never waits.
        a_remote.handsDeferred = !a_remote.handsMatch
            && (IsHandSwapDeferred(*actor, a_remoteActor) || a_remoteActor.shapeshift.castRequested)
            && a_remote.handDeferralElapsed < kMaximumHandDeferralSeconds;
        if (a_remote.handsDeferred)
        {
            a_remote.handDeferralElapsed += sinceLastCheck;
            if (a_remote.armorMatches)
            {
                return;
            }
        }
        if (HasQueuedEquips(*actor))
        {
            return;
        }
        if (a_remote.attempts >= kMaximumReconcileAttempts)
        {
            a_remote.exhausted = true;
            logs::warn(
                "Equipment sync gave up reconciling beast equipment: player={} actor={:08X} revision={} "
                "armorMatches={} rightHand={:08X}/{:08X} leftHand={:08X}/{:08X}",
                a_playerID, a_remoteActor.handle.native_handle(),
                static_cast<unsigned long long>(a_remote.resolvedRevision), a_remote.armorMatches,
                equippedRight ? equippedRight->GetFormID() : 0, targetRight ? targetRight->GetFormID() : 0,
                equippedLeft ? equippedLeft->GetFormID() : 0, targetLeft ? targetLeft->GetFormID() : 0);
            return;
        }
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        if (!equipManager)
        {
            return;
        }
        ++a_remote.attempts;

        std::uint32_t removed = 0;
        std::uint32_t added = 0;
        std::uint32_t equippedArmor = 0;
        if (!a_remote.armorMatches)
        {
            ReconcileBeastArmor(*equipManager, *actor, a_remote, removed, added, equippedArmor);
        }
        if (!a_remote.handsMatch && !a_remote.handsDeferred)
        {
            a_remote.handDeferralElapsed = 0.0F;
            const auto reconcileHand = [&](RE::SpellItem* a_equipped, RE::SpellItem* a_target, bool a_leftHand) {
                if (a_equipped == a_target)
                {
                    return;
                }
                if (a_target)
                {
                    equipManager->EquipSpell(actor, a_target, GetHandSlot(a_leftHand));
                }
                else
                {
                    UnequipSpell(*equipManager, *actor, a_equipped, GetHandSlot(a_leftHand));
                }
            };
            reconcileHand(equippedRight, targetRight, false);
            reconcileHand(equippedLeft, targetLeft, true);
        }
        logs::debug(
            "Equipment sync reconciling beast equipment: player={} actor={:08X} revision={} attempt={} removed={} "
            "added={} equippedArmor={} handsDeferred={} rightHand={:08X} leftHand={:08X}",
            a_playerID, a_remoteActor.handle.native_handle(),
            static_cast<unsigned long long>(a_remote.resolvedRevision), a_remote.attempts, removed, added,
            equippedArmor, a_remote.handsDeferred, targetRight ? targetRight->GetFormID() : 0,
            targetLeft ? targetLeft->GetFormID() : 0);
    }

    RE::TESShout* GetShout(const RemoteState& a_remote)
    {
        const auto latestRevision = a_remote.latest ? a_remote.latest->revision : 0;
        return a_remote.resolved && a_remote.resolvedRevision == latestRevision ? a_remote.shout : nullptr;
    }

    RE::TESShout* ResolveShoutOrStandIn(const Multiplayer::FormReference& a_reference)
    {
        if (a_reference.IsEmpty())
        {
            return nullptr;
        }
        const auto resolution = ResolveShout(a_reference);
        if (resolution.form)
        {
            return resolution.form;
        }
        auto* standIn = GetStandInShout();
        logs::debug("Equipment sync resolved a shout to its stand-in: shout={}|{:06X} reason={} standIn={:08X}",
            a_reference.plugin, a_reference.localFormID, resolution.dropReason,
            standIn ? standIn->GetFormID() : 0);
        return standIn;
    }

    bool AreHandsSettled(const RemoteState& a_remote)
    {
        const auto latestRevision = a_remote.latest ? a_remote.latest->revision : 0;
        return a_remote.resolved && a_remote.resolvedRevision == latestRevision
            && (a_remote.handsMatch || a_remote.exhausted);
    }

    bool IsSettled(const RemoteState& a_remote)
    {
        return AreHandsSettled(a_remote) && (a_remote.armorMatches || a_remote.exhausted);
    }

    bool IsReadyForWeaponDraw(const RemoteState& a_remote)
    {
        return AreHandsSettled(a_remote) || a_remote.handsUnsettledElapsed >= kMaximumWeaponDrawWaitSeconds;
    }
}
