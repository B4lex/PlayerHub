#include "sync/companions/CompanionPublisher.h"
#include "actor/CompanionRules.h"
#include "actor/HeldActors.h"
#include "actor/HitCapture.h"
#include "runtime/PluginTime.h"
#include "sync/companions/CompanionCombat.h"

#include <utility>
#include <vector>

namespace CompanionPublisher
{
    namespace
    {
        // One a party member holds, such as a copy of one of its leader's enemies, is out of play.
        bool IsInPlay(RE::Actor& a_actor)
        {
            return CompanionRules::IsCompanion(a_actor) && !HeldActors::IsHeldHandle(a_actor.GetHandle());
        }

        class CompanionRoster final : public SharedActorPublisher::Roster
        {
        public:
            CompanionRoster()
                : Roster(Multiplayer::RosterKind::kCompanions, Multiplayer::kMaximumCompanions)
            {
            }

            void StartCombat(float a_delta) { CompanionCombat::Update(GetTracked(), a_delta); }

        protected:
            // A dead one stays until its body unloads; its death ended its command (ID 38800), so it no
            // longer names whose summon it was.
            bool Keeps(RE::Actor& a_actor) override
            {
                return a_actor.IsDead() || IsInPlay(a_actor);
            }

            void Collect(RE::PlayerCharacter& a_player) override
            {
                auto* lists = RE::ProcessLists::GetSingleton();
                if (!lists)
                {
                    return;
                }
                for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles })
                {
                    for (const auto& handle : *handles)
                    {
                        const auto actor = handle.get();
                        if (actor && !actor->IsDead() && IsNew(*actor, a_player) && IsInPlay(*actor))
                        {
                            Consider(*actor, actor->IsCommandedActor() ? "summon" : "follower");
                        }
                    }
                }
            }

            // Their hits on the leader's enemies' stand-ins are captured.
            void OnRosterChanged() override
            {
                std::vector<HitCapture::Attacker> attackers;
                attackers.reserve(GetTracked().size());
                for (const auto& tracked : GetTracked())
                {
                    attackers.push_back({ .actorHandle = tracked.handle.native_handle(),
                        .companion = tracked.info.id,
                        .level = tracked.info.level });
                }
                HitCapture::SetAttackers(Multiplayer::RosterKind::kCompanions, std::move(attackers));
            }
        };

        CompanionRoster& GetRoster()
        {
            static CompanionRoster roster;
            return roster;
        }
    }

    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes)
    {
        GetRoster().QueueNetworkChanges(a_changes);
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PLUGIN_TIME_STAGE("Companions");
        auto& roster = GetRoster();
        roster.Sync(a_player, a_inWorld, a_delta);
        if (a_player && a_inWorld)
        {
            roster.StartCombat(a_delta);
        }
    }

    void SyncPaused()
    {
        GetRoster().SyncPaused();
    }

    std::optional<SharedActorPublisher::SharedActor> FindCompanion(Multiplayer::SharedActorID a_id)
    {
        return GetRoster().Find(a_id);
    }
}
