#pragma once

#include <RE/Skyrim.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

struct RemoteActor;

// Burns the corpse of a dragon's stand-in, whose own death script is detached, as Skyrim's
// MQKillDragonScript burns a dragon the player killed.
namespace DragonCorpse
{
    enum class Phase : std::uint8_t
    {
        kWaiting,
        kBurning,
        kDone
    };

    struct Burn
    {
        Phase phase{ Phase::kWaiting };
        std::size_t nextStep{ 0 };
        float elapsed{ 0.0F };
        float checkElapsed{ 0.0F };
        // Papyrus sound instances, which arrive from the script engine's thread; 0 for none.
        std::shared_ptr<std::atomic_int32_t> fireSound;
        std::shared_ptr<std::atomic_int32_t> smolderSound;
    };

    // Its base's dragonActorScript, which burns it once dead, is bound; asked before
    // ActorSpawner::DetachScripts.
    [[nodiscard]] bool HasDeathScript(const RemoteActor& a_remote);

    // Game thread, every pass of the dead stand-in: starts once the local player is as near as the
    // script asks. With a_absorbs the script's own sequence runs and gives the player the soul;
    // otherwise the corpse only burns.
    void Advance(Burn& a_burn, RE::Actor& a_corpse, bool a_absorbs, float a_deltaTime);

    // Stops the sounds of a burn whose corpse goes away.
    void Stop(Burn& a_burn);
}
