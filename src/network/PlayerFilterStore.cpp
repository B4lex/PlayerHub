#include "network/PlayerFilterStore.h"
#include "config/PluginConfig.h"
#include "config/PluginFiles.h"
#include "network/ServerKey.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace Network::PlayerFilterStore
{
    namespace
    {
        using PluginFiles::ToUTF8;

        constexpr std::string_view kFileName = "PlayerHub.players";
        constexpr std::string_view kFileHeader
            = "; Pl: your friends (f), the players you muted (m) or vanished (v), and the voice volumes you set,\n"
              "; per server. Each line: any of f, m, and v, the player's session, the server, its name when last\n"
              "; seen, and its voice volume in percent unless 100, separated by tabs.\n";
        constexpr char kSeparator = '\t';

        struct StoredEntry
        {
            std::string server;
            Entry entry;
        };

        std::mutex s_lock;
        // Read once; the file changes only through Save afterwards.
        bool s_loaded = false;
        std::vector<StoredEntry> s_entries;

        std::filesystem::path GetPath()
        {
            const auto directory = Config::GetDirectory();
            return directory.empty() ? directory : directory / kFileName;
        }

        template <class T>
        bool ParseNumber(std::string_view a_text, T& a_value)
        {
            const auto parsed = std::from_chars(a_text.data(), a_text.data() + a_text.size(), a_value);
            return parsed.ec == std::errc{} && parsed.ptr == a_text.data() + a_text.size();
        }

        std::optional<StoredEntry> ParseLine(std::string_view a_line)
        {
            std::array<std::string_view, 5> fields;
            std::size_t count = 0;
            for (auto end = std::string_view::size_type{ 0 }; end != std::string_view::npos;)
            {
                if (count == fields.size())
                {
                    return std::nullopt;
                }
                end = a_line.find(kSeparator);
                fields[count++] = a_line.substr(0, end);
                a_line.remove_prefix(end == std::string_view::npos ? a_line.size() : end + 1);
            }
            // The volume is left out at the default.
            if (count < fields.size() - 1)
            {
                return std::nullopt;
            }
            const auto& [flags, session, server, name, volume] = fields;

            StoredEntry result{ .server = std::string{ server }, .entry = { .name = std::string{ name } } };
            if (!ParseNumber(session, result.entry.session) || result.entry.session == 0 || server.empty()
                || name.empty())
            {
                return std::nullopt;
            }
            if (count == fields.size()
                && (!ParseNumber(volume, result.entry.volume) || result.entry.volume > kMaximumVolume))
            {
                return std::nullopt;
            }
            result.entry.friended = flags.find('f') != std::string_view::npos;
            result.entry.muted = flags.find('m') != std::string_view::npos;
            result.entry.vanished = flags.find('v') != std::string_view::npos;
            if (flags.find_first_not_of("fmv") != std::string_view::npos || !IsKept(result.entry))
            {
                return std::nullopt;
            }
            return result;
        }

        bool WriteLocked();

        // A player found under both the key and a legacy URL, or under several URLs from development
        // builds, keeps one line with every flag, the latest line's name, and the latest volume set.
        void MigrateOfficialLocked()
        {
            std::size_t moved = 0;
            for (auto stored = s_entries.begin(); stored != s_entries.end();)
            {
                if (!IsLegacyOfficialServerKey(stored->server))
                {
                    ++stored;
                    continue;
                }
                ++moved;
                const auto kept = std::ranges::find_if(s_entries, [&](const StoredEntry& a_other) {
                    return a_other.server == kOfficialServerKey && a_other.entry.session == stored->entry.session;
                });
                if (kept == s_entries.end())
                {
                    stored->server = kOfficialServerKey;
                    ++stored;
                    continue;
                }
                kept->entry.friended = kept->entry.friended || stored->entry.friended;
                kept->entry.muted = kept->entry.muted || stored->entry.muted;
                kept->entry.vanished = kept->entry.vanished || stored->entry.vanished;
                if (stored->entry.volume != kDefaultVolume && (kept < stored || kept->entry.volume == kDefaultVolume))
                {
                    kept->entry.volume = stored->entry.volume;
                }
                if (kept < stored)
                {
                    kept->entry.name = std::move(stored->entry.name);
                }
                stored = s_entries.erase(stored);
            }
            if (moved == 0)
            {
                return;
            }
            if (WriteLocked())
            {
                logs::info("Player filters moved {} players of the official server to its key", moved);
            }
            else
            {
                logs::error("Player filters could not move the official server's players to its key; they are "
                            "kept until the game exits");
            }
        }

        void LoadLocked()
        {
            const auto path = GetPath();
            if (s_loaded || path.empty())
            {
                return;
            }
            s_loaded = true;

            const auto text = PluginFiles::ReadFile(path);
            if (!text)
            {
                logs::info("Player filters have no {}; nobody is a friend, muted, or vanished", ToUTF8(path));
                return;
            }
            PluginFiles::ForEachDataLine(*text, [&path](std::string_view a_line) {
                if (auto entry = ParseLine(a_line))
                {
                    s_entries.push_back(std::move(*entry));
                }
                else
                {
                    logs::warn("Player filters ignored a malformed line of {}", ToUTF8(path));
                }
            });
            logs::info("Player filters loaded {} players from {}", s_entries.size(), ToUTF8(path));
            MigrateOfficialLocked();
        }

        bool WriteLocked()
        {
            const auto path = GetPath();
            if (path.empty())
            {
                return false;
            }
            std::string text{ kFileHeader };
            for (const auto& [server, entry] : s_entries)
            {
                if (entry.friended)
                {
                    text.push_back('f');
                }
                if (entry.muted)
                {
                    text.push_back('m');
                }
                if (entry.vanished)
                {
                    text.push_back('v');
                }
                text.push_back(kSeparator);
                text.append(std::to_string(entry.session));
                text.push_back(kSeparator);
                text.append(server);
                text.push_back(kSeparator);
                text.append(entry.name);
                if (entry.volume != kDefaultVolume)
                {
                    text.push_back(kSeparator);
                    text.append(std::to_string(entry.volume));
                }
                text.push_back('\n');
            }
            return PluginFiles::ReplaceFile(path, text);
        }
    }

    bool IsKept(const Entry& a_entry)
    {
        return a_entry.friended || a_entry.muted || a_entry.vanished || a_entry.volume != kDefaultVolume;
    }

    void Copy(std::string_view a_server, std::vector<Entry>& a_entries)
    {
        const std::scoped_lock lock{ s_lock };
        LoadLocked();
        for (const auto& [server, entry] : s_entries)
        {
            if (server == a_server)
            {
                a_entries.push_back(entry);
            }
        }
    }

    void CopyVanished(std::string_view a_server, std::vector<Multiplayer::SessionID>& a_sessions)
    {
        const std::scoped_lock lock{ s_lock };
        LoadLocked();
        for (const auto& [server, entry] : s_entries)
        {
            if (server == a_server && entry.vanished)
            {
                a_sessions.push_back(entry.session);
            }
        }
    }

    bool Save(std::string_view a_server, const Entry& a_entry)
    {
        const std::scoped_lock lock{ s_lock };
        LoadLocked();
        const auto stored = std::ranges::find_if(s_entries, [&](const StoredEntry& a_stored) {
            return a_stored.entry.session == a_entry.session && a_stored.server == a_server;
        });
        if (!IsKept(a_entry))
        {
            if (stored != s_entries.end())
            {
                s_entries.erase(stored);
            }
        }
        else if (stored == s_entries.end())
        {
            s_entries.push_back(StoredEntry{ .server = std::string{ a_server }, .entry = a_entry });
        }
        else
        {
            stored->entry = a_entry;
        }
        if (!WriteLocked())
        {
            logs::error("Player filters could not save {}; the change lasts until the game exits", kFileName);
            return false;
        }
        return true;
    }
}
