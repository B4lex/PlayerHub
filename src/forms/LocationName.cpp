#include "forms/LocationName.h"
#include "forms/FormLookup.h"

namespace Forms
{
    namespace
    {
        template <class T>
        const char* GetFormName(const Multiplayer::FormReference& a_reference)
        {
            const auto* form = a_reference.IsEmpty() ? nullptr : FormLookup::ResolveForm<T>(a_reference);
            const char* name = form ? form->GetFullName() : nullptr;
            return name && *name != '\0' ? name : nullptr;
        }
    }

    // Most exterior cells have no name, so a worldspace is named by the location within it.
    std::optional<std::string> GetLocationName(const Multiplayer::FormReference& a_interiorCell,
        const Multiplayer::FormReference& a_worldspace, const Multiplayer::FormReference& a_location)
    {
        if (a_interiorCell.IsEmpty() && a_worldspace.IsEmpty() && a_location.IsEmpty())
        {
            return std::nullopt;
        }
        const char* name = GetFormName<RE::TESObjectCELL>(a_interiorCell);
        name = name ? name : GetFormName<RE::BGSLocation>(a_location);
        name = name ? name : GetFormName<RE::TESWorldSpace>(a_worldspace);
        return std::string{ name ? name : "" };
    }
}
