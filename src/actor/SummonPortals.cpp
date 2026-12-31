#include "actor/SummonPortals.h"
#include "forms/FormLookup.h"
#include "protocol/FormReference.h"
#include "runtime/GameThread.h"

namespace SummonPortals
{
    namespace
    {
        // SummonTargetFXActivator and BanishTargetFXActivator of Skyrim.esm, whose script
        // (SummonTargetFXActivatorScript) disables the reference 5 s after it loads and deletes it.
        const Multiplayer::FormReference kArrival{ "Skyrim.esm", 0x0007CD55 };
        const Multiplayer::FormReference kDeparture{ "Skyrim.esm", 0x000C9ED4 };

        void Place(RE::Actor& a_actor, const Multiplayer::FormReference& a_portal)
        {
            if (!GameThread::Require("SummonPortals::Place"))
            {
                return;
            }
            if (auto* portal = FormLookup::ResolveForm<RE::TESBoundObject>(a_portal))
            {
                (void)a_actor.PlaceObjectAtMe(portal, false);
            }
        }
    }

    void PlayArrival(RE::Actor& a_actor)
    {
        Place(a_actor, kArrival);
    }

    void PlayDeparture(RE::Actor& a_actor)
    {
        Place(a_actor, kDeparture);
    }
}
