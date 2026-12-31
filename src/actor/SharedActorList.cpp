#include "actor/SharedActorList.h"
#include "config/PluginConfig.h"
#include "config/PluginFiles.h"
#include "config/SettingsSchema.h"
#include "forms/FormLookup.h"
#include "text/ASCIICase.h"

#include <RE/Skyrim.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace SharedActorList
{
    namespace
    {
        using PluginFiles::ToUTF8;

        constexpr std::wstring_view kDirectory = L"PlayerHub/shared-actors";
        constexpr std::string_view kExtension = ".txt";
        // Anything after the form reference, such as the actor's name, is a note.
        constexpr char kSeparator = '\t';

        // Written once at kDataLoaded, before the main loop reads it.
        std::unordered_set<RE::FormID> s_bases;

        std::vector<std::filesystem::path> FindFiles(const std::filesystem::path& a_directory)
        {
            std::vector<std::filesystem::path> files;
            std::error_code error;
            for (std::filesystem::directory_iterator entry{ a_directory, error }, end; !error && entry != end;
                entry.increment(error))
            {
                if (entry->is_regular_file(error) && ASCIICase::Equals(ToUTF8(entry->path().extension()), kExtension))
                {
                    files.push_back(entry->path());
                }
            }
            if (error)
            {
                logs::warn("Shared actor list: could not list {}: {}", ToUTF8(a_directory), error.message());
            }
            std::ranges::sort(files);
            return files;
        }

        void LoadFile(const std::filesystem::path& a_path)
        {
            const auto text = PluginFiles::ReadFile(a_path);
            if (!text)
            {
                logs::warn("Shared actor list: could not read {}", ToUTF8(a_path));
                return;
            }
            std::size_t added = 0;
            std::size_t missing = 0;
            PluginFiles::ForEachDataLine(*text, [&](std::string_view a_line) {
                const auto reference = Config::ParseFormReference(a_line.substr(0, a_line.find(kSeparator)));
                if (!reference)
                {
                    logs::warn("Shared actor list: ignored a malformed line of {}", ToUTF8(a_path));
                    return;
                }
                if (!FormLookup::IsPluginLoaded(reference->plugin))
                {
                    ++missing;
                    return;
                }
                const auto* base = FormLookup::ResolveForm<RE::TESNPC>(*reference);
                if (!base)
                {
                    logs::warn("Shared actor list: {} in {} is not an actor base",
                        Config::FormatFormReference(*reference), ToUTF8(a_path));
                    return;
                }
                added += s_bases.insert(base->GetFormID()).second ? 1 : 0;
            });
            logs::debug("Shared actor list: {} added {} bases, skipped {} from plugins not loaded", ToUTF8(a_path),
                added, missing);
        }

        bool IsListed(const RE::TESForm* a_base) { return a_base && s_bases.contains(a_base->GetFormID()); }
    }

    void Initialize()
    {
        const auto base = Config::GetDirectory();
        if (base.empty())
        {
            return;
        }
        const auto directory = base / kDirectory;
        const auto files = FindFiles(directory);
        for (const auto& path : files)
        {
            LoadFile(path);
        }
        logs::info(
            "Shared actor list: {} actor bases from {} files in {}", s_bases.size(), files.size(), ToUTF8(directory));
    }

    bool Contains(RE::Actor& a_actor)
    {
        if (s_bases.empty())
        {
            return false;
        }
        if (IsListed(a_actor.GetActorBase()))
        {
            return true;
        }
        // A leveled actor runs on a base created at run time; the base it was placed with and the
        // leveled list's pick stay in this extra data (IDs 14374 and 20231).
        const auto* leveled = a_actor.extraList.GetByType<RE::ExtraLeveledCreature>();
        return leveled && (IsListed(leveled->originalBase) || IsListed(leveled->templateBase));
    }
}
