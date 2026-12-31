#include "actor/Mechanisms.h"
#include "runtime/GameThread.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace Mechanisms
{
    namespace
    {
        using Multiplayer::DoorState;
        using Multiplayer::MechanismScript;
        using VirtualMachine = RE::BSScript::Internal::VirtualMachine;

        // Vanilla scripts by name, each also standing for the scripts that extend it. Replaying one
        // of these for every member only moves something. NorLever01SCRIPT and the like sit beside
        // TrapLever, which extends TrapTriggerBase, but not on every placed lever.
        constexpr std::array<std::string_view, 16> kTriggerScripts{ "TrapTriggerBase", "NorLever01SCRIPT",
            "NorPullBar01SCRIPT", "DwePipeValve01Script", "defaultButtonScript", "defaultDweButtonScript",
            "defaultPillarPuzzleLever", "defaultPillarPuzzleLeverNoFurn", "defaultPillarPuzzlePullBarNoFurn",
            "dunKilkreathCrystalNodeSCRIPT", "dunKilkreathCrystalPedastalSCRIPT", "dunRaldbtharPuzzleGearBlockerScript",
            "dunSkuldafnPuzzleControlScript", "dunSolitudeJailOpenCellDoor", "dunVolskyggePuzzleButton",
            "norSarcophagusTopAnim01SCRIPT" };

        // On a trigger, but they take or give items or work for the one player: the Atronach Forge,
        // the pedestals and swords of three crypts, the Eldergleam's roots, the Dwarven spider
        // workbench, a plant trap to harvest, and a pull chain that only tells the player it is
        // Karliah's to pull.
        constexpr std::array<std::string_view, 8> kPersonalScripts{ "atronachForgeScript",
            "dunReachwaterRockPedestalManager", "dunRebelsCairnSwordInStoneManager",
            "dunFrostmereCryptSwordHolderManager", "T03TreeActivatorScript", "DLC2ExpSpiderCraftingScript",
            "DLC1TrapPoisonBloom", "TG08ACustomPullBarScript" };

        // FurntiureNoPlayerAnim [sic] in Skyrim.esm, on levers and pull chains that are furniture for
        // NPCs and that the player uses without taking a place at them.
        constexpr RE::FormID kPlacelessFurnitureKeyword = 0x0B7DB3;
        // What a player's use plays on such furniture, by the idles PlayerLeverActivate and
        // PlayerPullChainActivate1. Partway through, its graph emits ObjectActivated, on which the
        // engine activates the linked objects (ID 20102).
        constexpr std::array<const char*, 2> kFurnitureUseEvents{ "Lever_PlayerPush", "Pull" };
        // Puzzle levers and the pillars linked to them activate their gate in this object's name.
        constexpr const char* kProxyActivatorProperty = "puzzleDoorActivator";

        // Gates that toggle, besides the scripts with numbered positions.
        constexpr std::array<std::string_view, 2> kToggleScripts{ "NorPortcullisSCRIPT", "doorBar" };
        // Keeps whether it is open in a property, and one state for both.
        constexpr std::string_view kTwoStateScript = "default2StateActivator";
        constexpr const char* kTwoStateProperty = "isOpen";
        constexpr std::string_view kTwoStateOpen = "open";
        constexpr std::string_view kTwoStateClosed = "closed";

        // The states of puzzle rings and pillars: position01, position02, ...
        constexpr std::string_view kPositionPrefix = "position";
        // busy, busystate: what the vanilla scripts hold while their object moves.
        constexpr std::string_view kBusyState = "busy";

        constexpr std::string_view kKeyholeScript = "HallofStoriesKeyholeScript";
        constexpr const char* kKeyholeOpenFunction = "openDoor";
        constexpr std::string_view kKeyholeOpenState = "done";
        // The claw going in and turning, which the script plays for the player who has it.
        constexpr const char* kKeyholeClawEvent = "Trigger01";

        thread_local int t_moving = 0;

        class MovingScope
        {
        public:
            MovingScope() { ++t_moving; }
            ~MovingScope() { --t_moving; }
            MovingScope(const MovingScope&) = delete;
            MovingScope& operator=(const MovingScope&) = delete;
        };

        std::string_view GetText(const char* a_text)
        {
            return a_text ? std::string_view{ a_text } : std::string_view{};
        }

        // The script's own name or one it extends.
        template <class Predicate>
        bool AnyType(const RE::BSScript::Object& a_script, Predicate a_predicate)
        {
            for (const auto* type = a_script.GetTypeInfo(); type; type = type->GetParent())
            {
                if (a_predicate(*type))
                {
                    return true;
                }
            }
            return false;
        }

        bool IsNamed(const RE::BSScript::ObjectTypeInfo& a_type, std::string_view a_name)
        {
            return ASCIICase::Equals(GetText(a_type.GetName()), a_name);
        }

        template <std::size_t N>
        bool IsOneOf(const RE::BSScript::Object& a_script, const std::array<std::string_view, N>& a_names)
        {
            return AnyType(a_script, [&](const RE::BSScript::ObjectTypeInfo& a_type) {
                return std::ranges::any_of(a_names, [&](std::string_view a_name) { return IsNamed(a_type, a_name); });
            });
        }

        bool IsNumberedPosition(std::string_view a_state)
        {
            return a_state.size() > kPositionPrefix.size() && ASCIICase::StartsWith(a_state, kPositionPrefix)
                && a_state[kPositionPrefix.size()] >= '0' && a_state[kPositionPrefix.size()] <= '9';
        }

        // Asks the type, since a moving ring is in its busy state.
        bool HasNumberedPositions(const RE::BSScript::Object& a_script)
        {
            return AnyType(a_script, [](const RE::BSScript::ObjectTypeInfo& a_type) {
                const auto* states = a_type.GetNamedStateIter();
                for (std::uint32_t i = 0; states && i < a_type.GetNumNamedStates(); ++i)
                {
                    if (IsNumberedPosition(GetText(states[i].name.c_str())))
                    {
                        return true;
                    }
                }
                return false;
            });
        }

        bool IsTwoState(const RE::BSScript::Object& a_script)
        {
            return AnyType(
                a_script, [](const RE::BSScript::ObjectTypeInfo& a_type) { return IsNamed(a_type, kTwoStateScript); });
        }

        bool IsKeyholeScript(const RE::BSScript::Object& a_script)
        {
            return AnyType(
                a_script, [](const RE::BSScript::ObjectTypeInfo& a_type) { return IsNamed(a_type, kKeyholeScript); });
        }

        bool IsPositionedScript(const RE::BSScript::Object& a_script)
        {
            return IsTwoState(a_script) || IsOneOf(a_script, kToggleScripts) || HasNumberedPositions(a_script);
        }

        RE::VMHandle GetHandle(VirtualMachine& a_vm, const RE::TESObjectREFR& a_object)
        {
            const auto* policy = a_vm.GetObjectHandlePolicy();
            return policy ? policy->GetHandleForObject(static_cast<RE::VMTypeID>(a_object.GetFormType()), &a_object)
                          : RE::VMHandle{ 0 };
        }

        // Calls a_function with each script attached to the object until it returns false.
        template <class Function>
        void ForEachScript(const RE::TESObjectREFR& a_object, Function a_function)
        {
            auto* vm = VirtualMachine::GetSingleton();
            if (!vm)
            {
                return;
            }
            const auto handle = GetHandle(*vm, a_object);
            const RE::BSSpinLockGuard lock{ vm->attachedScriptsLock };
            const auto found = vm->attachedScripts.find(handle);
            if (found == vm->attachedScripts.end())
            {
                return;
            }
            for (const auto& script : found->second)
            {
                if (script && script->GetTypeInfo() && !a_function(*script))
                {
                    return;
                }
            }
        }

        void ReadScripts(const RE::TESObjectREFR& a_object, Kind a_kind, State& a_result)
        {
            static const RE::BSFixedString twoStateProperty{ kTwoStateProperty };
            ForEachScript(a_object, [&](const RE::BSScript::Object& a_script) {
                if (a_kind == Kind::kKeyhole ? !IsKeyholeScript(a_script) : !IsPositionedScript(a_script))
                {
                    return true;
                }
                // The names stay interned while the type holds them, so another thread changing the
                // state cannot free the text read here.
                const auto state = GetText(a_script.currentState.c_str());
                if (ASCIICase::StartsWith(state, kBusyState))
                {
                    a_result.settled = false;
                }
                auto value = state;
                if (a_kind == Kind::kPositioned && IsTwoState(a_script))
                {
                    const auto* open = a_script.GetProperty(twoStateProperty);
                    value = open && open->IsBool() && open->GetBool() ? kTwoStateOpen : kTwoStateClosed;
                }
                const auto name = GetText(a_script.GetTypeInfo()->GetName());
                if (!Multiplayer::IsValidScriptText(name, Multiplayer::kMaximumScriptNameLength)
                    || !Multiplayer::IsValidScriptText(value, Multiplayer::kMaximumScriptStateLength))
                {
                    // Not initialized by its first load yet, or a name the wire cannot carry.
                    a_result.settled = false;
                    return true;
                }
                a_result.scripts.push_back(
                    MechanismScript{ .name = std::string{ name }, .state = std::string{ value } });
                return a_result.scripts.size() < Multiplayer::kMaximumMechanismScripts;
            });
        }

        // Other furniture seats its user. The only such lever in the vanilla world runs a sawmill, a
        // work site rather than a way through.
        bool IsPlacelessFurniture(const RE::TESBoundObject& a_base)
        {
            const auto* furniture = a_base.As<RE::TESFurniture>();
            const auto* keyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kPlacelessFurnitureKeyword);
            return furniture && keyword && furniture->HasKeyword(keyword);
        }

        // An object only its linked parents can activate, such as a gate its lever opens, refuses
        // everyone else, also an activation by nobody. The object is not const because CommonLib's
        // BSSimpleList::begin() const does not compile.
        RE::NiPointer<RE::TESObjectREFR> GetRequiredParent(RE::TESObjectREFR& a_object)
        {
            auto* link = a_object.extraList.GetByType<RE::ExtraActivateRef>();
            if (!link || (link->activateFlags & 1) == 0)
            {
                return nullptr;
            }
            for (const auto* parent : link->parents)
            {
                if (auto reference = parent ? parent->activateRef.get() : RE::NiPointer<RE::TESObjectREFR>{})
                {
                    return reference;
                }
            }
            return nullptr;
        }

        // What ActivateRef sends before it tests a block, and the only thing an object with blocked
        // activation gets from the player's hand.
        void SendActivation(RE::TESObjectREFR& a_object)
        {
            auto* events = RE::ScriptEventSourceHolder::GetSingleton();
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (events && player)
            {
                events->SendActivateEvent(
                    RE::NiPointer<RE::TESObjectREFR>{ &a_object }, RE::NiPointer<RE::TESObjectREFR>{ player });
            }
        }
    }

    const char* GetKindName(Kind a_kind)
    {
        switch (a_kind)
        {
            case Kind::kOther:
                return "other";
            case Kind::kDoor:
                return "door";
            case Kind::kLoadDoor:
                return "load door";
            case Kind::kTrigger:
                return "trigger";
            case Kind::kPositioned:
                return "positioned";
            case Kind::kKeyhole:
                return "keyhole";
        }
        return "unknown";
    }

    Kind Classify(const RE::TESObjectREFR& a_object)
    {
        const auto* base = a_object.GetBaseObject();
        if (!base)
        {
            return Kind::kOther;
        }
        if (base->Is(RE::FormType::Door))
        {
            return a_object.extraList.HasType(RE::ExtraDataType::kTeleport) ? Kind::kLoadDoor : Kind::kDoor;
        }
        if (!base->Is(RE::FormType::Activator) && !IsPlacelessFurniture(*base))
        {
            return Kind::kOther;
        }
        auto kind = Kind::kOther;
        ForEachScript(a_object, [&](const RE::BSScript::Object& a_script) {
            if (IsOneOf(a_script, kPersonalScripts))
            {
                kind = Kind::kOther;
                return false;
            }
            if (IsKeyholeScript(a_script))
            {
                kind = Kind::kKeyhole;
            }
            else if (kind != Kind::kKeyhole && IsPositionedScript(a_script))
            {
                kind = Kind::kPositioned;
            }
            else if (kind == Kind::kOther && IsOneOf(a_script, kTriggerScripts))
            {
                kind = Kind::kTrigger;
            }
            return true;
        });
        return kind;
    }

    State Read(const RE::TESObjectREFR& a_object, Kind a_kind)
    {
        State result;
        switch (a_kind)
        {
            case Kind::kDoor:
            {
                using enum RE::BGSOpenCloseForm::OPEN_STATE;
                const auto open = RE::BGSOpenCloseForm::GetOpenState(&a_object);
                result.door = open == kOpen || open == kOpening ? DoorState::kOpen : DoorState::kClosed;
                result.settled = open != kOpening && open != kClosing;
                [[fallthrough]];
            }
            case Kind::kLoadDoor:
            {
                const auto* lock = a_object.GetLock();
                result.unlocked = lock && !lock->IsLocked();
                break;
            }
            case Kind::kPositioned:
            case Kind::kKeyhole:
                ReadScripts(a_object, a_kind, result);
                result.settled = result.settled && !result.scripts.empty();
                break;
            case Kind::kTrigger:
            case Kind::kOther:
                break;
        }
        return result;
    }

    bool HaveSameStates(const std::vector<MechanismScript>& a_left, const std::vector<MechanismScript>& a_right)
    {
        bool shared = false;
        for (const auto& script : a_left)
        {
            const auto other = std::ranges::find_if(a_right,
                [&](const MechanismScript& a_script) { return ASCIICase::Equals(a_script.name, script.name); });
            if (other == a_right.end())
            {
                continue;
            }
            if (!ASCIICase::Equals(other->state, script.state))
            {
                return false;
            }
            shared = true;
        }
        return shared;
    }

    bool IsKeyholeOpen(const State& a_state)
    {
        return std::ranges::any_of(a_state.scripts,
            [](const MechanismScript& a_script) { return ASCIICase::Equals(a_script.state, kKeyholeOpenState); });
    }

    RE::FormID GetProxyActivator(RE::TESObjectREFR& a_object)
    {
        static const RE::BSFixedString property{ kProxyActivatorProperty };
        // Resolved after the scripts are unlocked.
        RE::BSScript::Variable proxy;
        const auto find = [&](const RE::TESObjectREFR& a_holder) {
            ForEachScript(a_holder, [&](const RE::BSScript::Object& a_script) {
                if (const auto* value = a_script.GetProperty(property); value && value->IsObject())
                {
                    proxy = *value;
                }
                return !proxy.IsObject();
            });
        };
        find(a_object);
        if (const auto* lever = proxy.IsObject() ? nullptr : a_object.GetLinkedRef(nullptr))
        {
            find(*lever);
        }
        const auto* reference = proxy.IsObject() ? proxy.Unpack<RE::TESObjectREFR*>() : nullptr;
        return reference ? reference->GetFormID() : 0;
    }

    bool IsLoaded(const RE::TESObjectREFR& a_object)
    {
        const auto* cell = a_object.GetParentCell();
        return cell && cell->IsAttached() && !a_object.IsDisabled() && !a_object.IsDeleted() && a_object.Is3DLoaded();
    }

    bool Unlock(RE::TESObjectREFR& a_object)
    {
        if (!GameThread::Require("Mechanisms::Unlock"))
        {
            return false;
        }
        auto* lock = a_object.GetLock();
        if (!lock || !lock->IsLocked())
        {
            return false;
        }
        lock->SetLocked(false);
        a_object.AddLockChange();
        return true;
    }

    void Activate(RE::TESObjectREFR& a_object, bool a_asPlayer)
    {
        if (!GameThread::Require("Mechanisms::Activate"))
        {
            return;
        }
        const MovingScope moving;
        if (const auto parent = GetRequiredParent(a_object))
        {
            a_object.ActivateRef(parent.get(), 0, nullptr, 1, false);
            return;
        }
        const auto* base = a_object.GetBaseObject();
        if (a_asPlayer)
        {
            SendActivation(a_object);
            // The object's script does the rest, as TrapTriggerBase does.
            if (a_object.IsActivationBlocked() && base && !base->Is(RE::FormType::Door))
            {
                return;
            }
        }
        // Furniture takes no activator but the player. Its graph activates what is linked to it, so
        // ActivateRef, which does too, would move that twice.
        if (base && base->Is(RE::FormType::Furniture))
        {
            if (std::ranges::none_of(
                    kFurnitureUseEvents, [&](const char* a_event) { return a_object.NotifyAnimationGraph(a_event); }))
            {
                logs::debug("Mechanism {:08X} did not play its use", a_object.GetFormID());
            }
            return;
        }
        // By nobody, as Papyrus' SetOpen: ActivateRef then sends no event, and tests neither a block
        // nor the player's state, and a door neither opens the lockpicking menu nor teleports.
        a_object.ActivateRef(nullptr, 0, nullptr, 1, false);
    }

    void AdvanceScripts(RE::TESObjectREFR& a_object)
    {
        if (!GameThread::Require("Mechanisms::AdvanceScripts"))
        {
            return;
        }
        const MovingScope moving;
        SendActivation(a_object);
    }

    void TurnClaw(RE::TESObjectREFR& a_object)
    {
        if (GameThread::Require("Mechanisms::TurnClaw"))
        {
            a_object.NotifyAnimationGraph(kKeyholeClawEvent);
        }
    }

    void OpenKeyhole(const RE::TESObjectREFR& a_object)
    {
        auto* vm = VirtualMachine::GetSingleton();
        if (!vm || !GameThread::Require("Mechanisms::OpenKeyhole"))
        {
            return;
        }
        RE::BSTSmartPointer<RE::BSScript::Object> script;
        if (!vm->FindBoundObject(GetHandle(*vm, a_object), kKeyholeScript.data(), script) || !script)
        {
            return;
        }
        RE::BSScript::ZeroFunctionArguments arguments;
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
        vm->DispatchMethodCall1(script, RE::BSFixedString{ kKeyholeOpenFunction }, &arguments, callback);
    }

    bool IsMoving()
    {
        return t_moving > 0;
    }
}
