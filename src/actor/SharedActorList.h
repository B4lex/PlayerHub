#pragma once

namespace RE
{
    class Actor;
}

// Actor bases a party leader shares, and a member holds, without the hostility check, read from
// the files in PlayerHub/shared-actors/.
namespace SharedActorList
{
    // Game thread, once after kDataLoaded.
    void Initialize();

    // Game thread, after Initialize: the actor's base, or its leveled template base, is listed.
    [[nodiscard]] bool Contains(RE::Actor& a_actor);
}
