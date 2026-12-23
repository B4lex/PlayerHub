#include "sync/environment/EnvironmentSync.h"
#include "forms/FormLookup.h"
#include "network/ServerClient.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/environment/SkyControl.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace EnvironmentSync
{
    namespace
    {
        using Multiplayer::kHoursPerDay;

        constexpr float kHeartbeatSeconds = 5.0F;
        constexpr float kMinimumIntervalSeconds = 1.0F;
        // The leader's clock moving this far from its last message, by a wait, a sleep, or a
        // load, sends at once.
        constexpr float kJumpHours = 0.25F;
        // A member's clock this close to the leader's is left alone.
        constexpr float kDeadbandHours = 2.0F / 60.0F;
        // A member ahead of the leader by at most this is set back; one further ahead moves on
        // to the leader's hour of the next day.
        constexpr float kBackwardLimitHours = 2.0F;
        // A leader not heard from for this long gives the member its own weather back.
        constexpr float kStaleSeconds = 3.0F * kHeartbeatSeconds;

        enum class Role : std::uint8_t
        {
            kNone,
            kLeader,
            kMember
        };

        struct Sent
        {
            const RE::TESWorldSpace* worldspace{ nullptr };
            const RE::TESWeather* weather{ nullptr };
            float hour{ 0.0F };
        };

        struct Target
        {
            // Null while the leader is indoors, its party does not share weather, or its worldspace is
            // missing in this game.
            const RE::TESWorldSpace* worldspace{ nullptr };
            // Null when the leader's weather is missing here; the class picks a local one.
            RE::TESWeather* weather{ nullptr };
            Multiplayer::WeatherClass weatherClass{ Multiplayer::WeatherClass::kNone };
            float age{ 0.0F };
        };

        Role s_role = Role::kNone;
        // Leader.
        std::optional<Sent> s_sent;
        float s_sinceSent = kHeartbeatSeconds;
        std::size_t s_onlineMembers = 0;
        // A member joined or came back since the last message.
        bool s_sendSoon = false;
        // Member.
        std::optional<Target> s_target;
        const RE::TESClimate* s_fallbackClimate = nullptr;
        RE::TESWeather* s_fallback = nullptr;

        // Hours from a_from forward to a_to, both within a day.
        float HoursForward(float a_from, float a_to)
        {
            return std::fmod(a_to - a_from + kHoursPerDay, kHoursPerDay);
        }

        // The worldspace of a player standing outdoors; null indoors or before it is placed.
        const RE::TESWorldSpace* GetOutdoorWorldspace(const RE::PlayerCharacter& a_player)
        {
            const auto* cell = a_player.GetParentCell();
            return cell && !cell->IsInteriorCell() ? a_player.GetWorldspace() : nullptr;
        }

        Role ReadRole(const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_local)
        {
            if (a_party.id == 0 || !(a_party.sharedTime || a_party.sharedWeather) || a_local == 0)
            {
                return Role::kNone;
            }
            return a_party.leader == a_local ? Role::kLeader : Role::kMember;
        }

        std::size_t CountOnlineMembers(const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_local)
        {
            std::size_t count = 0;
            for (const auto& member : a_party.members)
            {
                count += member.player.playerID != 0 && member.player.session != a_local ? 1 : 0;
            }
            return count;
        }

        void PublishLeader(RE::PlayerCharacter& a_player, bool a_weather, float a_seconds)
        {
            s_sinceSent += a_seconds;
            const auto hour = SkyControl::ReadHour();
            if (!hour || !a_player.GetParentCell() || !Network::IsConnected())
            {
                return;
            }
            const auto* worldspace = a_weather ? GetOutdoorWorldspace(a_player) : nullptr;
            const auto* weather = worldspace ? SkyControl::GetCurrentWeather() : nullptr;
            const bool moved = !s_sent || s_sent->worldspace != worldspace || s_sent->weather != weather;
            const bool jumped = s_sent
                && (std::min)(HoursForward(s_sent->hour, *hour), HoursForward(*hour, s_sent->hour)) >= kJumpHours;
            const bool early = moved || jumped || s_sendSoon;
            if (s_sinceSent < kHeartbeatSeconds && !(early && s_sinceSent >= kMinimumIntervalSeconds))
            {
                return;
            }

            Multiplayer::PartyEnvironment environment{ .hour = *hour };
            if (const auto reference = FormLookup::MakeFormReference(worldspace))
            {
                environment.worldspace = *reference;
                if (const auto weatherReference = FormLookup::MakeFormReference(weather))
                {
                    environment.weather = *weatherReference;
                }
                environment.weatherClass = SkyControl::Classify(weather);
            }
            Network::PublishPartyEnvironment(environment);
            if (moved)
            {
                logs::debug("Party environment sent: hour {:.2f}, worldspace {:08X}, weather {:08X}", *hour,
                    worldspace ? worldspace->GetFormID() : 0, weather ? weather->GetFormID() : 0);
            }
            s_sent = Sent{ .worldspace = worldspace, .weather = weather, .hour = *hour };
            s_sinceSent = 0.0F;
            s_sendSoon = false;
        }

        bool IsWaiting()
        {
            auto* ui = RE::UI::GetSingleton();
            return ui && ui->IsMenuOpen(RE::SleepWaitMenu::MENU_NAME);
        }

        // Called once per message, when the leader's hour is fresh.
        void FollowClock(float a_leaderHour)
        {
            const auto local = SkyControl::ReadHour();
            if (!local || IsWaiting())
            {
                return;
            }
            const auto forward = HoursForward(*local, a_leaderHour);
            const auto ahead = kHoursPerDay - forward;
            if (forward <= kDeadbandHours || ahead <= kDeadbandHours)
            {
                return;
            }
            if (ahead <= kBackwardLimitHours)
            {
                // Setting the clock back past midnight would need the date rolled back too; the
                // next message after midnight sets it back within the day.
                if (*local - ahead < 0.0F)
                {
                    return;
                }
                SkyControl::MoveClock(-ahead);
                logs::debug("Party clock set back {:.2f} h to the leader's {:.2f}", ahead, a_leaderHour);
                return;
            }
            SkyControl::MoveClock(forward);
            logs::debug("Party clock moved forward {:.2f} h to the leader's {:.2f}", forward, a_leaderHour);
        }

        void TakeTarget(const Multiplayer::PartyEnvironment& a_environment)
        {
            Target target{ .weatherClass = a_environment.weatherClass };
            if (!a_environment.worldspace.IsEmpty())
            {
                target.worldspace = FormLookup::ResolveForm<RE::TESWorldSpace>(a_environment.worldspace);
            }
            if (target.worldspace && !a_environment.weather.IsEmpty())
            {
                target.weather = FormLookup::ResolveForm<RE::TESWeather>(a_environment.weather);
            }
            if (!s_target || s_target->worldspace != target.worldspace || s_target->weather != target.weather
                || s_target->weatherClass != target.weatherClass)
            {
                s_fallbackClimate = nullptr;
                s_fallback = nullptr;
            }
            s_target = target;
        }

        // The leader's weather, or a weather of its class from the local climate.
        RE::TESWeather* GetTargetWeather()
        {
            if (s_target->weather)
            {
                return s_target->weather;
            }
            auto* sky = RE::Sky::GetSingleton();
            const auto* climate = sky ? sky->currentClimate : nullptr;
            if (climate != s_fallbackClimate)
            {
                s_fallbackClimate = climate;
                s_fallback = SkyControl::FindClimateWeather(s_target->weatherClass);
            }
            return s_fallback;
        }

        void FollowWeather(const RE::PlayerCharacter& a_player, bool a_shared)
        {
            if (!a_shared)
            {
                SkyControl::ReleaseWeather();
                return;
            }
            const auto* cell = a_player.GetParentCell();
            if (!cell || cell->IsInteriorCell())
            {
                // Indoors the sky does not show; the held weather waits for the way out.
                return;
            }
            auto* weather = s_target && s_target->worldspace && s_target->worldspace == a_player.GetWorldspace()
                ? GetTargetWeather()
                : nullptr;
            if (!weather || !SkyControl::HoldWeather(weather))
            {
                SkyControl::ReleaseWeather();
            }
        }

        void Stop()
        {
            SkyControl::ReleaseWeather();
            s_sent.reset();
            s_sinceSent = kHeartbeatSeconds;
            s_onlineMembers = 0;
            s_sendSoon = false;
            s_target.reset();
            s_fallbackClimate = nullptr;
            s_fallback = nullptr;
        }
    }

    void Sync(RE::PlayerCharacter* a_player, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Party environment");
        if (!GameThread::Require("EnvironmentSync::Sync"))
        {
            return;
        }
        const auto seconds = FrameTime::Clamp(a_delta);
        const auto& party = PartySync::GetParty();
        const auto local = ChatRoster::GetLocalSession();
        const auto role = ReadRole(party, local);
        auto environment = PartySync::TakeLeaderEnvironment();
        if (role != s_role)
        {
            Stop();
            if (role == Role::kMember)
            {
                logs::info("Following party {} leader's time of day or weather", party.id);
            }
            else if (s_role == Role::kMember)
            {
                logs::info("Stopped following the party leader's time of day and weather");
            }
            s_role = role;
        }

        switch (role)
        {
            case Role::kNone:
                // A loaded save can hold the weather it was saved with (SkyControl::OnGameLoaded).
                SkyControl::ReleaseWeather();
                break;
            case Role::kLeader:
            {
                SkyControl::ReleaseWeather();
                const auto online = CountOnlineMembers(party, local);
                s_sendSoon = s_sendSoon || online > s_onlineMembers;
                s_onlineMembers = online;
                if (a_player && online != 0)
                {
                    PublishLeader(*a_player, party.sharedWeather, seconds);
                }
                break;
            }
            case Role::kMember:
                if (environment)
                {
                    TakeTarget(*environment);
                    if (a_player && party.sharedTime)
                    {
                        FollowClock(environment->hour);
                    }
                }
                else if (s_target)
                {
                    s_target->age += seconds;
                    if (s_target->age >= kStaleSeconds)
                    {
                        logs::debug("Party leader's environment is stale; own weather returns");
                        s_target.reset();
                    }
                }
                if (a_player)
                {
                    FollowWeather(*a_player, party.sharedWeather);
                }
                break;
        }
    }
}
