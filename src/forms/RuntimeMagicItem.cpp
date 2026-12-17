#include "forms/RuntimeMagicItem.h"
#include "forms/DynamicForm.h"
#include "forms/FormLookup.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

namespace RuntimeMagicItem
{
    namespace
    {
        using Multiplayer::ItemEffect;

        // Each effect's record, magnitude, area, duration, and cost.
        using Key = std::pair<Kind, std::vector<std::tuple<RE::FormID, float, std::uint32_t, std::uint32_t, float>>>;
        using ResolvedEffects = std::vector<std::pair<RE::EffectSetting*, const ItemEffect*>>;

        // A runtime form rather than one of BGSCreatedObjectManager's created objects, which a
        // save keeps. Game thread only; never deleted. A peer sends a new one only when a player
        // makes one, so the cap only stops a peer that invents them.
        std::map<Key, RE::MagicItem*> s_items;
        constexpr std::size_t kMaximumItems = 256;

        float ClampValue(float a_value)
        {
            return std::isfinite(a_value) ? std::clamp(a_value, 0.0F, Multiplayer::kMaximumItemEffectValue) : 0.0F;
        }

        std::uint32_t ClampValue(std::uint32_t a_value)
        {
            return (std::min)(a_value, static_cast<std::uint32_t>(Multiplayer::kMaximumItemEffectValue));
        }

        RE::MagicItem* Create(Kind a_kind)
        {
            if (a_kind == Kind::kPoison)
            {
                auto* poison = DynamicForm::Create<RE::AlchemyItem>();
                if (poison)
                {
                    poison->data.flags.set(RE::AlchemyItem::AlchemyFlag::kPoison);
                }
                return poison;
            }
            auto* enchantment = DynamicForm::Create<RE::EnchantmentItem>();
            if (enchantment)
            {
                enchantment->data.castingType = RE::MagicSystem::CastingType::kFireAndForget;
                enchantment->data.delivery = RE::MagicSystem::Delivery::kTouch;
                enchantment->data.spellType = RE::MagicSystem::SpellType::kEnchantment;
            }
            return enchantment;
        }

        RE::MagicItem* Build(Kind a_kind, const ResolvedEffects& a_effects)
        {
            auto* item = Create(a_kind);
            if (!item)
            {
                logs::error("Runtime magic item could not be created: poison={}", a_kind == Kind::kPoison);
                return nullptr;
            }
            for (const auto& [setting, values] : a_effects)
            {
                auto* effect = new RE::Effect();
                effect->baseEffect = setting;
                effect->effectItem.magnitude = values->magnitude;
                effect->effectItem.area = values->area;
                effect->effectItem.duration = values->duration;
                effect->cost = values->cost;
                item->effects.push_back(effect);
                // Actor::CheckResistance (ID 38737) resists only an item with hostile effects.
                if (effect->IsHostile())
                {
                    ++item->hostileCount;
                }
            }
            item->avEffectSetting = a_effects.front().first;
            item->fullName = a_effects.front().first->GetFullName();
            logs::debug("Runtime magic item created: item={:08X} poison={} effects={}", item->GetFormID(),
                a_kind == Kind::kPoison, a_effects.size());
            return item;
        }
    }

    std::vector<ItemEffect> ReadEffects(const RE::MagicItem& a_item)
    {
        std::vector<ItemEffect> effects;
        for (const auto* effect : a_item.effects)
        {
            auto reference = effect ? FormLookup::MakeFormReference(effect->baseEffect) : std::nullopt;
            if (!reference)
            {
                continue;
            }
            effects.push_back(ItemEffect{ .effect = std::move(*reference),
                .magnitude = ClampValue(effect->effectItem.magnitude),
                .area = ClampValue(effect->effectItem.area),
                .duration = ClampValue(effect->effectItem.duration),
                .cost = ClampValue(effect->cost) });
            if (effects.size() == Multiplayer::kMaximumItemEffects)
            {
                break;
            }
        }
        return effects;
    }

    RE::MagicItem* Get(Kind a_kind, std::span<const ItemEffect> a_effects)
    {
        if (a_effects.empty() || !GameThread::Require("RuntimeMagicItem::Get"))
        {
            return nullptr;
        }
        ResolvedEffects effects;
        Key key{ a_kind, {} };
        for (const auto& entry : a_effects)
        {
            if (auto* setting = FormLookup::ResolveForm<RE::EffectSetting>(entry.effect))
            {
                effects.emplace_back(setting, &entry);
                key.second.emplace_back(setting->GetFormID(), entry.magnitude, entry.area, entry.duration, entry.cost);
            }
        }
        if (effects.empty())
        {
            return nullptr;
        }
        if (const auto found = s_items.find(key); found != s_items.end())
        {
            return found->second;
        }
        if (s_items.size() >= kMaximumItems)
        {
            logs::warn("Runtime magic item dropped: {} player-made items were already created", s_items.size());
            return nullptr;
        }
        auto* item = Build(a_kind, effects);
        s_items.emplace(std::move(key), item);
        return item;
    }
}
