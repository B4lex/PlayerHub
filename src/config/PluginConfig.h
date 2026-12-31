#pragma once

#include "protocol/EquipmentState.h"
#include "protocol/FormReference.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Config
{
    struct ConnectionSettings
    {
        std::string displayName;
        bool autoConnect{ true };
        bool customServer{ false };
        std::string serverAddress;
        bool serverTLS{ false };

        bool operator==(const ConnectionSettings&) const = default;
    };

    struct ServerAddress
    {
        std::string host;
        std::uint16_t port{ 0 };
        bool tls{ false };

        bool operator==(const ServerAddress&) const = default;
    };

    struct DefaultLookSettings
    {
        // Biped slot bits, bit 0 being slot 30. Anniversary Edition's backpacks and
        // most mods' use slot 47.
        static constexpr std::array<std::uint32_t, 8> kArmorSlotMasks{ (1U << 0) | (1U << 1), 1U << 2, 1U << 3, 1U << 5,
            1U << 7, 1U << 9, 1U << 12, 1U << 17 };
        static constexpr std::size_t kArmorSlotCount = kArmorSlotMasks.size();
        static constexpr std::array<std::size_t, kArmorSlotCount> kArmorSlotPrecedence{ 1, 0, 2, 4, 5, 3, 6, 7 };
        static_assert(kArmorSlotCount <= Multiplayer::DefaultOutfit::kMaximumArmor);

        static constexpr std::size_t kMaximumPresetNameBytes = 200;

        // A RaceMenu preset's file stem in UTF-8 that a Windows file name and an INI value
        // can hold: SimpleIni would read a ';' as a trailing comment.
        [[nodiscard]] static constexpr bool IsValidPresetName(std::string_view a_name) noexcept
        {
            if (a_name.empty() || a_name.size() > kMaximumPresetNameBytes || a_name.front() == ' '
                || a_name.back() == ' ' || a_name.back() == '.')
            {
                return false;
            }
            constexpr std::string_view kReserved = "\\/:*?\"<>|;";
            for (const auto character : a_name)
            {
                const auto byte = static_cast<unsigned char>(character);
                if (byte < 0x20 || byte == 0x7F || kReserved.contains(character))
                {
                    return false;
                }
            }
            return true;
        }

        bool alwaysUse{ false };
        Multiplayer::FormReference race;
        // A RaceMenu preset's file stem, or empty for the race's default face.
        std::string preset;
        std::array<Multiplayer::FormReference, kArmorSlotCount> armor;
        // Indexed by RE::WEAPON_TYPE.
        std::array<Multiplayer::FormReference, Multiplayer::PlayerEquipment::kMaximumWeaponType + 1> weapons;
        Multiplayer::FormReference arrow;
        Multiplayer::FormReference bolt;

        bool operator==(const DefaultLookSettings&) const = default;
    };

    struct AdvancedSettings
    {
        static constexpr std::uint32_t kMaximumViewRadius = 15000;
        static constexpr std::uint32_t kViewRadiusStep = 100;
        static constexpr std::uint32_t kMaximumSpawnsPerSecond = 100;
        static constexpr std::uint32_t kMaximumRemoteLights = 8;
        static constexpr std::uint32_t kPrimaryGateway = 0;
        static constexpr std::uint32_t kSecondaryGateway = 1;
        static constexpr std::uint32_t kCloudflareGateway = 2;
        static constexpr std::array<std::string_view, 3> kGatewayNames{ "Primary", "Secondary", "Cloudflare" };

        std::uint32_t gateway{ kPrimaryGateway };
        std::uint32_t viewRadius{ 0 };
        std::uint32_t spawnsPerSecond{ 20 };
        std::uint32_t remoteLights{ 0 };
        bool statusPanel{ false };

        bool operator==(const AdvancedSettings&) const = default;
    };

    struct UISettings
    {
        static constexpr std::uint32_t kVanillaFrame = 0;
        static constexpr std::uint32_t kAccentFrame = 1;
        static constexpr std::array<std::string_view, 2> kFrameColorNames{ "Vanilla", "Accent" };
        static constexpr std::array<std::uint32_t, 8> kAccentSwatches{ 0xFF9000, 0x909090, 0xF2C14E, 0xE5484D, 0xE0559C, 0x9B6CF0,
            0x4F8EF7, 0x2EC4B6 };
        static constexpr std::uint32_t kMinimumScale = 80;
        static constexpr std::uint32_t kMaximumScale = 130;
        static constexpr std::uint32_t kScaleStep = 5;
        static constexpr std::uint32_t kMinimumFrameThickness = 30;
        static constexpr std::uint32_t kMaximumFrameThickness = 100;
        static constexpr std::uint32_t kMinimumBackgroundOpacity = 25;
        static constexpr std::uint32_t kMaximumBackgroundOpacity = 100;
        static constexpr std::uint32_t kBackgroundOpacityStep = 5;
        static constexpr std::uint32_t kMinimumChatWidth = 30;
        static constexpr std::uint32_t kMaximumChatWidth = 100;
        static constexpr std::uint32_t kMinimumChatLines = 15;
        static constexpr std::uint32_t kMaximumChatLines = 40;
        static constexpr float kMaximumChatPosition = 100.0F;
        static constexpr float kMaximumPartyPosition = 100.0F;
        static constexpr std::uint32_t kMaximumNameplateDistance = 4000;

        // Empty follows the game's language.
        std::string language;
        std::uint32_t scale{ 100 };
        std::uint32_t accentColor{ kAccentSwatches[0] };
        std::uint32_t frameColor{ kVanillaFrame };
        std::uint32_t frameThickness{ 50 };
        std::uint32_t backgroundOpacity{ 75 };
        bool itemPreview{ true };
        bool nameplates{ true };
        std::uint32_t nameplateDistance{ 2000 };
        bool closeChatOnSend{ true };
        std::uint32_t chatWidth{ 30 };
        std::uint32_t chatLines{ 15 };
        // Close to the left edge and above the vanilla magicka bar.
        float chatPositionHorizontal{ 1.0F };
        float chatPositionVertical{ 8.0F };
        // The panel's upper left corner, in line with the chat's left edge.
        float partyPositionHorizontal{ 1.0F };
        float partyPositionVertical{ 70.0F };

        bool operator==(const UISettings&) const = default;
    };

    struct ControlsSettings
    {
        // KeyState key codes.
        std::uint32_t settingsKey{ 0 };
        std::uint32_t chatKey{ 0 };
        std::uint32_t playersKey{ 0 };
        std::uint32_t acceptInvitationKey{ 0 };
        std::uint32_t declineInvitationKey{ 0 };
        // Held to talk with push-to-talk, pressed to turn the microphone off and on with voice activation.
        std::uint32_t microphoneKey{ 0 };

        bool operator==(const ControlsSettings&) const = default;
    };

    struct GameplaySettings
    {
        bool showSpellEffects{ true };
        bool showShoutEffects{ true };
        bool questingMode{ true };

        bool operator==(const GameplaySettings&) const = default;
    };

    // What a party the local player forms starts with.
    struct PartyPreferences
    {
        static constexpr std::uint32_t kEnemyHealthStep = 10;

        bool friendlyFire{ true };
        bool sharedTime{ true };
        bool sharedWeather{ false };
        bool sharedEnemies{ true };
        // In percent for each other connected member.
        std::uint32_t enemyHealth{ 50 };
        bool sharedMechanisms{ true };

        bool operator==(const PartyPreferences&) const = default;
    };

    struct VoiceSettings
    {
        static constexpr std::uint32_t kPushToTalk = 0;
        static constexpr std::uint32_t kVoiceActivation = 1;
        static constexpr std::array<std::string_view, 2> kModeNames{ "PushToTalk", "VoiceActivation" };
        static constexpr std::uint32_t kMinimumInputVolume = 50;
        static constexpr std::uint32_t kMaximumInputVolume = 150;
        static constexpr std::uint32_t kMaximumVolume = 150;
        static constexpr std::uint32_t kVolumeStep = 5;
        static constexpr std::uint32_t kMaximumActivationLevel = 100;
        static constexpr std::size_t kMaximumDeviceNameBytes = 255;
        static constexpr std::string_view kNoInputDevice = "None";
        static constexpr float kMaximumIndicatorPosition = 100.0F;

        std::uint32_t mode{ kPushToTalk };
        std::uint32_t activationLevel{ 25 };
        bool noiseSuppression{ true };
        std::string inputDevice;
        std::string outputDevice;
        std::uint32_t inputVolume{ 100 };
        std::uint32_t outputVolume{ 100 };
        bool indicator{ true };
        float indicatorPositionHorizontal{ 1.0F };
        float indicatorPositionVertical{ 2.0F };

        bool operator==(const VoiceSettings&) const = default;
    };

    struct PluginConfig
    {
        ConnectionSettings connection;
        DefaultLookSettings defaultLook;
        UISettings ui;
        ControlsSettings controls;
        GameplaySettings gameplay;
        PartyPreferences partyPreferences;
        VoiceSettings voice;
        AdvancedSettings advanced;

        bool operator==(const PluginConfig&) const = default;
    };

    void Load();

    [[nodiscard]] std::filesystem::path GetDirectory();

    [[nodiscard]] std::shared_ptr<const PluginConfig> Get();

    [[nodiscard]] std::uint64_t GetRevision();

    [[nodiscard]] bool Apply(PluginConfig a_config);

    [[nodiscard]] const ServerAddress& GetOfficialServerAddress(std::uint32_t a_gateway);

    [[nodiscard]] bool IsOfficialServerAddress(const ServerAddress& a_address);

    [[nodiscard]] std::optional<ServerAddress> GetServerAddress(const PluginConfig& a_config);

    [[nodiscard]] bool HasServerAddress(const ConnectionSettings& a_settings);
}
