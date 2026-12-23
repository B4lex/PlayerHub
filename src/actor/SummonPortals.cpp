#include "actor/SummonPortals.h"
#include "forms/FormLookup.h"
#include "protocol/FormReference.h"
#include "runtime/GameThread.h"

#include <string_view>

namespace SummonPortals
{
    namespace
    {
        // SummonTargetFXActivator and BanishTargetFXActivator of Skyrim.esm, whose script
        // (SummonTargetFXActivatorScript) disables the reference 5 s after it loads and deletes it.
        const Multiplayer::FormReference kArrival{ "Skyrim.esm", 0x0007CD55 };
        const Multiplayer::FormReference kDeparture{ "Skyrim.esm", 0x000C9ED4 };

        void Place(RE::Actor& a_actor, const Multiplayer::FormReference& a_portal, std::string_view a_name)
        {
            if (!GameThread::Require("SummonPortals::Place"))
            {
                return;
            }
            auto* portal = FormLookup::ResolveForm<RE::TESBoundObject>(a_portal);
            const auto placed = portal ? a_actor.PlaceObjectAtMe(portal, false) : nullptr;
            logs::debug("Summon portal: kind={} actor={:08X} placed={:08X}", a_name, a_actor.GetFormID(),
                placed ? placed->GetFormID() : 0);
        }
    }

    void PlayArrival(RE::Actor& a_actor)
    {
        Place(a_actor, kArrival, "arrival");
    }

    void PlayDeparture(RE::Actor& a_actor)
    {
        Place(a_actor, kDeparture, "departure");
    }
}
