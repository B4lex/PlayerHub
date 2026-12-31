#pragma once

#include <RE/Skyrim.h>

#include <string_view>
#include <type_traits>

namespace EventSinks
{
    // Adds a sink that lives as long as the game to the source of Event, which exists from kDataLoaded on.
    // a_name names the sink in the log.
    template <class Event>
    void Add(RE::BSTEventSink<Event>* a_sink, std::string_view a_name)
    {
        RE::BSTEventSource<Event>* source = nullptr;
        if constexpr (std::is_same_v<Event, RE::MenuOpenCloseEvent>)
        {
            auto* ui = RE::UI::GetSingleton();
            source = ui ? ui->GetEventSource<Event>() : nullptr;
        }
        else
        {
            auto* sources = RE::ScriptEventSourceHolder::GetSingleton();
            source = sources ? sources->GetEventSource<Event>() : nullptr;
        }
        if (!source)
        {
            logs::critical("Unable to register the {} event sink", a_name);
            return;
        }
        source->AddEventSink(a_sink);
    }
}
