#include "actor/ReactionSuppression.h"
#include "actor/ActorConstants.h"
#include "actor/ActorRegistry.h"
#include "runtime/CodeDetour.h"
#include "runtime/Profiling.h"

#include <array>
#include <atomic>
#include <utility>

namespace ReactionSuppression
{
    namespace
    {
        using ActorConstants::ShouldLogOccurrence;
        using CodeDetour::EntryDetourTrampolineSize;
        using CodeDetour::WriteEntryDetour;

        std::uint32_t CountSuppression(std::atomic_uint32_t& a_count)
        {
            const auto count = ++a_count;
            return ShouldLogOccurrence(count) ? count : 0;
        }

        constexpr std::array<std::uint8_t, 7> kProcessResponsePrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x48, 0x89, 0x50, 0x10 // mov [rax+10h], rdx
        };
        constexpr std::array<std::uint8_t, 6> kIsFleeingPrologue{
            0x40, 0x53, // push rbx
            0x48, 0x83, 0xEC, 0x20 // sub rsp, 20h
        };
        constexpr std::array<std::uint8_t, 6> kSetDetectionStatePrologue{
            0x40, 0x53, // push rbx
            0x48, 0x83, 0xEC, 0x20 // sub rsp, 20h
        };

        static_assert(EntryDetourTrampolineSize(kProcessResponsePrologue.size())
                + EntryDetourTrampolineSize(kIsFleeingPrologue.size())
                + EntryDetourTrampolineSize(kSetDetectionStatePrologue.size()) + CodeDetour::kCallDetourTrampolineSize
            == kTrampolineSize);

        // The comments below name 1.7.104 IDs. Each SE ID was matched against the
        // 1.5.97 disassembly by its code and the functions it calls; the entry bytes
        // are the same on both runtimes.

        // Drops the reference the caller passed by value, as ID 39643 does before it
        // returns: the engine's DialogueItem destructor (ID 35221) frees the
        // responses that CommonLib's defaulted destructor would leak.
        void ReleaseDialogueItem(RE::DialogueItem* a_item)
        {
            if (!a_item || a_item->DecRef() != 0)
            {
                return;
            }

            using Destructor = void(RE::DialogueItem*);
            using SizedDelete = void(void*, std::size_t);
            static REL::Relocation<Destructor> destructor{ RELOCATION_ID(34414, 35221) };
            static REL::Relocation<SizedDelete> sizedDelete{ RELOCATION_ID(102158, 109588) };
            destructor(a_item);
            sizedDelete(a_item, sizeof(RE::DialogueItem));
        }

        // The shouted words: the voice state update (ID 38805) says one of these topic
        // subtypes as it releases each word (ID 39337).
        bool IsShoutTopic(const RE::DialogueItem* a_item)
        {
            using Subtype = RE::DIALOGUE_DATA::Subtype;
            const auto* topic = a_item ? a_item->topic : nullptr;
            if (!topic)
            {
                return false;
            }
            const auto subtype = topic->data.subtype.get();
            return subtype == Subtype::kVoicePowerStartShort || subtype == Subtype::kVoicePowerStartLong
                || subtype == Subtype::kVoicePowerEndShort || subtype == Subtype::kVoicePowerEndLong;
        }

        PROFILE_HOOK_COUNTER(s_dialogueProfile, "dialogue responses");
        PROFILE_HOOK_COUNTER(s_fleeingProfile, "IsFleeing");
        PROFILE_HOOK_COUNTER(s_detectionProfile, "detection state");
        PROFILE_HOOK_COUNTER(s_hitStandUpProfile, "hit stand-up");

        // The AI process starting a dialogue item (ID 39643), reached only from
        // ID 39642 once it has chosen a topic response for the speaker. Skyrim's own
        // barks, such as hit and combat lines, start here. a_item points at a by-value
        // smart pointer that the callee releases.
        struct ProcessResponseHook
        {
            static void Thunk(RE::AIProcess* a_process, RE::DialogueItem** a_item, RE::Actor* a_speaker,
                RE::TESObjectREFR* a_listener, bool a_flag)
            {
                PROFILE_HOOK(s_dialogueProfile);
                if (ActorRegistry::IsRegistered(a_speaker) && !IsShoutTopic(a_item ? *a_item : nullptr))
                {
                    static std::atomic_uint32_t suppressedCount{ 0 };
                    if (const auto count = CountSuppression(suppressedCount))
                    {
                        const auto* item = a_item ? *a_item : nullptr;
                        const auto* info = item ? item->info : nullptr;
                        const auto* topic = item ? item->topic : nullptr;
                        logs::debug(
                            "Suppressed remote actor dialogue response: speaker={:08X} listener={:08X} "
                            "topic={:08X} info={:08X} count={}",
                            a_speaker->GetFormID(), a_listener ? a_listener->GetFormID() : 0,
                            topic ? topic->GetFormID() : 0, info ? info->GetFormID() : 0, count);
                    }
                    ReleaseDialogueItem(a_item ? std::exchange(*a_item, nullptr) : nullptr);
                    return;
                }
                PROFILE_HOOK_ORIGINAL(_original(a_process, a_item, a_speaker, a_listener, a_flag));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::IsFleeing (ID 37577), queried from 22 call sites across combat and AI evaluation.
        struct IsFleeingHook
        {
            static bool Thunk(RE::Actor* a_actor)
            {
                PROFILE_HOOK(s_fleeingProfile);
                const bool fleeing = PROFILE_HOOK_ORIGINAL(_original(a_actor));
                if (fleeing && ActorRegistry::IsRegistered(a_actor))
                {
                    static std::atomic_uint32_t suppressedCount{ 0 };
                    if (const auto count = CountSuppression(suppressedCount))
                    {
                        logs::debug(
                            "Suppressed remote actor fleeing: actor={:08X} count={}", a_actor->GetFormID(), count);
                    }
                    return false;
                }
                return fleeing;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // ActorKnowledge::SetDetectionState (ID 42704): stores the owner's new
        // detection of its target and notifies the knowledge's listeners, which
        // drive detection dialogue, alarms, and combat searches. It takes its own
        // reference, so skipping it leaves the caller's reference intact.
        struct SetDetectionStateHook
        {
            static void Thunk(RE::ActorKnowledge* a_knowledge, RE::DetectionState* a_state)
            {
                PROFILE_HOOK(s_detectionProfile);
                if (a_knowledge && ActorRegistry::IsRegistered(a_knowledge->owner))
                {
                    static std::atomic_uint32_t suppressedCount{ 0 };
                    if (const auto count = CountSuppression(suppressedCount))
                    {
                        logs::debug("Suppressed remote actor detection: owner={:08X} target={:08X} count={}",
                            a_knowledge->owner.native_handle(), a_knowledge->target.native_handle(), count);
                    }
                    return;
                }
                PROFILE_HOOK_ORIGINAL(_original(a_knowledge, a_state));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::StopInteractingQuick (ID 38697), called without its instant flag by the hit reaction
        // (ID 38626) for any actor that sits or lies. It sets WantToStand or WantToWake before trying
        // an exit idle and keeps that state when none passes its conditions, so the actor stays in its
        // seated pose while no longer counting as seated.
        struct HitStandUpHook
        {
            static void Thunk(RE::Actor* a_actor, bool a_instant)
            {
                PROFILE_HOOK(s_hitStandUpProfile);
                if (ActorRegistry::IsRegistered(a_actor))
                {
                    static std::atomic_uint32_t suppressedCount{ 0 };
                    if (const auto count = CountSuppression(suppressedCount))
                    {
                        logs::debug("Suppressed remote actor stand-up on a hit: actor={:08X} count={}",
                            a_actor->GetFormID(), count);
                    }
                    return;
                }
                PROFILE_HOOK_ORIGINAL(_original(a_actor, a_instant));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        ProcessResponseHook::_original
            = WriteEntryDetour(REL::ID(RELOCATION_ID(38612, 39643)), kProcessResponsePrologue,
                reinterpret_cast<std::uintptr_t>(&ProcessResponseHook::Thunk), "dialogue response");
        IsFleeingHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(36575, 37577)), kIsFleeingPrologue,
            reinterpret_cast<std::uintptr_t>(&IsFleeingHook::Thunk), "IsFleeing");
        SetDetectionStateHook::_original
            = WriteEntryDetour(REL::ID(RELOCATION_ID(41626, 42704)), kSetDetectionStatePrologue,
                reinterpret_cast<std::uintptr_t>(&SetDetectionStateHook::Thunk), "detection state");
        HitStandUpHook::_original = CodeDetour::WriteCalleeDetour(REL::ID(RELOCATION_ID(37672, 38626)),
            REL::ID(RELOCATION_ID(37752, 38697)), reinterpret_cast<std::uintptr_t>(&HitStandUpHook::Thunk),
            "hit stand-up");
        logs::debug("Remote actor reaction suppression hooks: dialogueResponse={} isFleeing={} detectionState={} "
                    "hitStandUp={}",
            ProcessResponseHook::_original.address() != 0, IsFleeingHook::_original.address() != 0,
            SetDetectionStateHook::_original.address() != 0, HitStandUpHook::_original.address() != 0);
    }
}
