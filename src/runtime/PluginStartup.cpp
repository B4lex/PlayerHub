#include "runtime/PluginStartup.h"
#include "actor/ActorMount.h"
#include "actor/ActorFace.h"
#include "actor/ActorSkeleton.h"
#include "actor/AimPresentation.h"
#include "actor/AnimationFirewall.h"
#include "actor/ArrowPresentation.h"
#include "actor/DamageScale.h"
#include "actor/DestructionStages.h"
#include "actor/DetectionPresentation.h"
#include "actor/EnemyHUD.h"
#include "actor/EnemyHealthScale.h"
#include "actor/HarmPresentation.h"
#include "actor/HitApplication.h"
#include "actor/HitCapture.h"
#include "actor/CombatIsolation.h"
#include "actor/JumpSound.h"
#include "actor/MechanismCapture.h"
#include "actor/PartySpellHealth.h"
#include "actor/PlayerDown.h"
#include "actor/PrecisionIsolation.h"
#include "actor/ProjectileAim.h"
#include "actor/ReactionSuppression.h"
#include "actor/RemoteCollision.h"
#include "actor/ScenePackageSuppression.h"
#include "actor/SharedActorList.h"
#include "actor/ShotCapture.h"
#include "actor/SKEEInterfaces.h"
#include "actor/SpellIsolation.h"
#include "actor/SurvivalPolicy.h"
#include "actor/VoicePresentation.h"
#include "config/PluginConfig.h"
#include "forms/BeastForms.h"
#include "forms/ItemForms.h"
#include "network/ServerClient.h"
#include "runtime/FurnitureActivationHook.h"
#include "runtime/GameReverbHook.h"
#include "runtime/MainLoopHook.h"
#include "runtime/PlayerGraphEventHook.h"
#include "runtime/RemoteActorActivation.h"
#include "runtime/VanillaIntro.h"
#include "sync/SyncCoordinator.h"
#include "sync/companions/CompanionMirror.h"
#include "sync/enemies/EnemyMirror.h"
#include "sync/enemies/EnemyPublisher.h"
#include "sync/environment/SkyControl.h"
#include "sync/equipment/EquipmentSync.h"
#include "sync/look/DefaultLook.h"
#include "sync/party/PartySync.h"
#include "sync/presence/PresenceSync.h"
#include "sync/sharedactors/SharedActorPublisher.h"
#include "sync/skeleton/PoseWindow.h"
#include "sync/trade/TradeSync.h"
#include "sync/voice/VoiceSync.h"
#include "sync/voicechat/VoiceChatSync.h"
#include "text/Text.h"
#include "ui/Overlay.h"

namespace PluginStartup
{
    namespace
    {
        void InstallRemoteActorHooks()
        {
            AnimationFirewall::InstallHooks();
            AimPresentation::InstallHooks();
            SurvivalPolicy::InstallHooks();
            CombatIsolation::InstallHooks();
            EnemyHUD::InstallHooks();
            HitCapture::InstallHooks();
            ShotCapture::InstallHooks();
            ArrowPresentation::InstallHooks();
            HitApplication::InstallHooks();
            PartySpellHealth::InstallHooks();
            HarmPresentation::InstallHooks();
            EnemyHealthScale::InstallHooks();
            PlayerDown::InstallHooks();
            SpellIsolation::InstallHooks();
            ProjectileAim::InstallHooks();
            ReactionSuppression::InstallHooks();
            DetectionPresentation::InstallHooks();
            RemoteCollision::InstallHooks();
            ScenePackageSuppression::InstallHooks();
            JumpSound::InstallHooks();
            ActorSkeleton::InstallHooks();
            ActorFace::InstallHooks();
            ActorMount::InstallHooks();
            VoicePresentation::InstallHooks();

            logs::info(
                "Installed remote-replica actor policy, damage/kill firewall, party hits, shot capture, remote "
                "arrows, party spell health, enemy health scale, party bleedout, magic firewall, spell world "
                "isolation, animation firewall, aim targets, alias and scene package suppression, reaction "
                "suppression, detection movement, pass-through collision, jump sound attenuation, skeleton pose and "
                "face replacement, and dragon seating");
        }

        void OnDataLoaded()
        {
            // Usually done already by the overlay's first frame.
            Text::Initialize();
            SurvivalPolicy::RegisterEventSinks();
            PrecisionIsolation::Initialize();
            DamageScale::Initialize();
            SharedActorList::Initialize();
            Forms::BuildItemCatalog();
            Forms::ResolveBeastForms();
            DefaultLook::Initialize();
            EquipmentSync::RegisterEventSinks();
            SharedActorPublisher::RegisterEventSinks();
            EnemyPublisher::RegisterEventSinks();
            EnemyMirror::RegisterEventSinks();
            DestructionStages::RegisterEventSinks();
            MechanismCapture::RegisterEventSink();
            PresenceSync::RegisterEventSinks();
            RemoteActorActivation::RegisterEventSink();
            TradeSync::RegisterEventSinks();
            VoiceSync::RegisterEventSinks();
            VanillaIntro::Initialize();
            Network::Initialize();
            VoiceChatSync::Initialize();
        }
    }

    std::size_t TrampolineSize()
    {
        return 14 + CombatIsolation::kTrampolineSize + EnemyHUD::kTrampolineSize + HitCapture::kTrampolineSize
            + HitApplication::kTrampolineSize + PartySpellHealth::kTrampolineSize + HarmPresentation::kTrampolineSize
            + PlayerDown::kTrampolineSize + SpellIsolation::kTrampolineSize + SurvivalPolicy::kTrampolineSize
            + ProjectileAim::kTrampolineSize + ReactionSuppression::kTrampolineSize
            + DetectionPresentation::kTrampolineSize + RemoteCollision::kTrampolineSize
            + ScenePackageSuppression::kTrampolineSize + JumpSound::kTrampolineSize
            + ActorSkeleton::kTrampolineSize + ActorFace::kTrampolineSize
            + EnemyHealthScale::kTrampolineSize + ShotCapture::kTrampolineSize + UI::Overlay::kTrampolineSize;
    }

    void Install()
    {
        logs::info("Skyrim runtime {}", REL::Module::get().version());
        Config::Load();
        InstallRemoteActorHooks();
        MainLoopHook::Install();
        FurnitureActivationHook::Install();
        RemoteActorActivation::InstallHooks();
        PlayerGraphEventHook::Install();
        GameReverbHook::Install();
        UI::Overlay::Install();
        SkyControl::RegisterSerialization();

        SKSE::GetMessagingInterface()->RegisterListener([](SKSE::MessagingInterface::Message* a_message) {
            switch (a_message->type)
            {
                case SKSE::MessagingInterface::kPostPostLoad:
                    SKEEInterfaces::Initialize();
                    break;
                case SKSE::MessagingInterface::kDataLoaded:
                    OnDataLoaded();
                    break;
                case SKSE::MessagingInterface::kNewGame:
                    // SKSE passes the quest the new game starts.
                    VanillaIntro::OnNewGame(a_message->data);
                    PoseWindow::ReleaseHolds("new-game");
                    PlayerDown::ForgetProtection();
                    SkyControl::ForgetHeldWeather();
                    break;
                case SKSE::MessagingInterface::kPreLoadGame:
                    PoseWindow::ReleaseHolds("game-load");
                    PresenceSync::OnGameLoadStarted();
                    EnemyMirror::OnGameLoadStarted();
                    CompanionMirror::OnGameLoadStarted();
                    VanillaIntro::OnGameLoadStarted();
                    PlayerDown::ForgetProtection();
                    SkyControl::ForgetHeldWeather();
                    break;
                case SKSE::MessagingInterface::kPostLoadGame:
                    VanillaIntro::OnGameLoaded();
                    PartySync::OnGameLoaded();
                    SkyControl::OnGameLoaded();
                    break;
                case SKSE::MessagingInterface::kSaveGame:
                    // Dispatched before the engine writes the save.
                    SyncCoordinator::OnGameSave();
                    break;
                default:
                    break;
            }
        });
    }
}
