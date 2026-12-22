#include "actor/DragonEffects.h"
#include "actor/ActorRegistry.h"
#include "actor/RemoteActor.h"
#include "forms/FormLookup.h"
#include "protocol/FormReference.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"
#include "text/ASCIICase.h"

#include <RE/Skyrim.h>

#include <array>
#include <cstddef>

namespace DragonEffects
{
    namespace
    {
        // The script's properties on every vanilla dragon (Skyrim.esm): FXDragonTakeoffImpactSet,
        // FXDragonLandingImpactSet, FXDragonTailstompImpactSet, and NPCDragonFlyby.
        constexpr const char* kPlugin = "Skyrim.esm";
        constexpr std::uint32_t kTakeOffImpacts = 0x00019A01;
        constexpr std::uint32_t kLandingImpacts = 0x0002BD39;
        constexpr std::uint32_t kTailStompImpacts = 0x0003F819;
        constexpr std::uint32_t kFlybySound = 0x00018B58;

        struct ImpactEffect
        {
            std::string_view event;
            std::uint32_t impacts;
            const char* node;
            float pickLength;
        };

        // dragonActorScript.OnAnimationEvent's PlayImpactEffect calls, without its camera and
        // controller shakes, screen effect, and KnockAreaEffect. A landing uses the takeoff's set.
        constexpr std::array kImpactEffects{
            ImpactEffect{ "DragonTakeoffEffect", kTakeOffImpacts, "NPC Tail8", 2048.0F },
            ImpactEffect{ "DragonLandEffect", kTakeOffImpacts, "NPC Pelvis", 512.0F },
            ImpactEffect{ "DragonForcefulLandEffect", kLandingImpacts, "NPC Pelvis", 512.0F },
            ImpactEffect{ "DragonTailAttackEffect", kTailStompImpacts, "NPC Tail8", 512.0F },
            ImpactEffect{ "DragonLeftWingAttackEffect", kTailStompImpacts, "NPC LHand", 512.0F },
            ImpactEffect{ "DragonRightWingAttackEffect", kTailStompImpacts, "NPC RHand", 512.0F },
        };

        // Sent by dragonbehavior.hkx's BSPassByTargetTriggerModifier (update ID 63300) as the dragon
        // passes the local camera within 4000 units (target ID 43662), so a stand-in's graph sends
        // it for the local player whoever its enemy fights.
        constexpr std::string_view kFlybyEvent = "DragonPassByEffect";
        constexpr std::uint32_t kFlybyBit = 1U << kImpactEffects.size();

        bool PlayImpact(RE::Actor& a_actor, const ImpactEffect& a_effect)
        {
            auto* manager = RE::BGSImpactManager::GetSingleton();
            auto* impacts = FormLookup::ResolveForm<RE::BGSImpactDataSet>(
                Multiplayer::FormReference{ kPlugin, a_effect.impacts });
            if (!manager || !impacts)
            {
                return false;
            }
            RE::NiPoint3 down{ 0.0F, 0.0F, -1.0F };
            return manager->PlayImpactEffect(&a_actor, impacts, a_effect.node, down, a_effect.pickLength, false, false);
        }

        bool PlayFlyby(RE::Actor& a_actor)
        {
            auto* audio = RE::BSAudioManager::GetSingleton();
            const auto* form
                = FormLookup::ResolveForm<RE::TESSound>(Multiplayer::FormReference{ kPlugin, kFlybySound });
            auto* sound = form ? form->descriptor : nullptr;
            RE::BSSoundHandle handle;
            if (!audio || !sound || !audio->GetSoundHandle(handle, sound))
            {
                return false;
            }
            handle.SetPosition(a_actor.GetPosition());
            handle.SetObjectToFollow(a_actor.Get3D());
            return handle.Play();
        }
    }

    std::uint32_t GetEventBit(std::string_view a_eventName) noexcept
    {
        // Every remote actor's graph output passes here.
        if (!ASCIICase::StartsWith(a_eventName, "Dragon"))
        {
            return 0;
        }
        for (std::size_t index = 0; index < kImpactEffects.size(); ++index)
        {
            if (ASCIICase::Equals(a_eventName, kImpactEffects[index].event))
            {
                return 1U << index;
            }
        }
        return ASCIICase::Equals(a_eventName, kFlybyEvent) ? kFlybyBit : 0;
    }

    void Play(const RemoteActor& a_remote, bool a_plays)
    {
        if (!GameThread::Require("DragonEffects::Play"))
        {
            return;
        }
        const auto events = ActorRegistry::ConsumeDragonEffects(a_remote);
        const auto actor = events != 0 && a_plays ? a_remote.handle.get() : nullptr;
        if (!actor || !actor->Is3DLoaded())
        {
            return;
        }
        PROFILE_FUNCTION();
        const auto log = [&a_remote](std::string_view a_event, bool a_played) {
            logs::debug("Dragon stand-in effect: actor={:08X} event={} played={}", a_remote.handle.native_handle(),
                a_event, a_played);
        };
        for (std::size_t index = 0; index < kImpactEffects.size(); ++index)
        {
            if ((events & (1U << index)) != 0)
            {
                log(kImpactEffects[index].event, PlayImpact(*actor, kImpactEffects[index]));
            }
        }
        if ((events & kFlybyBit) != 0)
        {
            log(kFlybyEvent, PlayFlyby(*actor));
        }
    }
}
