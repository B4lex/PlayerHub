#include "sync/party/PartyActors.h"
#include "actor/HitCapture.h"
#include "sync/chat/ChatRoster.h"
#include "sync/companions/CompanionMirror.h"
#include "sync/companions/CompanionPublisher.h"

namespace PartyActors
{
    Multiplayer::PartyActor Identify(const RE::Actor& a_actor)
    {
        if (a_actor.IsPlayerRef())
        {
            return { .session = ChatRoster::GetLocalSession() };
        }
        if (HitCapture::IsOwnCompanion(a_actor))
        {
            const auto local = ChatRoster::GetLocalSession();
            return local != 0 ? Multiplayer::PartyActor{ .session = local, .companion = a_actor.GetFormID() }
                              : Multiplayer::PartyActor{};
        }
        return HitCapture::FindPartyActor(a_actor);
    }

    RE::NiPointer<RE::TESObjectREFR> Resolve(const Multiplayer::PartyActor& a_actor)
    {
        if (a_actor.IsEmpty())
        {
            return nullptr;
        }
        if (a_actor.session != ChatRoster::GetLocalSession())
        {
            return a_actor.companion == 0 ? HitCapture::FindStandIn(a_actor.session).get()
                                          : CompanionMirror::FindStandIn(a_actor.session, a_actor.companion);
        }
        if (a_actor.companion == 0)
        {
            return RE::NiPointer<RE::TESObjectREFR>{ RE::PlayerCharacter::GetSingleton() };
        }
        const auto companion = CompanionPublisher::FindCompanion(a_actor.companion);
        return companion ? companion->actor : nullptr;
    }
}
