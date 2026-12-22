#include "actor/DragonCorpse.h"
#include "actor/RemoteActor.h"
#include "forms/FormLookup.h"
#include "protocol/FormReference.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"

#include <array>
#include <utility>

// windows.h, which the precompiled header includes after CommonLib, renames Variable::GetObject.
#undef GetObject

namespace DragonCorpse
{
    namespace
    {
        using ScriptObject = RE::BSTSmartPointer<RE::BSScript::Object>;
        using ScriptCallback = RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>;
        using VirtualMachine = RE::BSScript::Internal::VirtualMachine;

        // MQKillDragon of Skyrim.esm, whose script holds the burn's effects as properties.
        const Multiplayer::FormReference kKillDragonQuest{ "Skyrim.esm", 0x00035D56 };
        constexpr const char* kKillDragonScript = "MQKillDragonScript";
        constexpr const char* kDragonScript = "dragonActorScript";
        // dragonActorScript's deathFXrange on every vanilla dragon that sets it.
        constexpr float kBurnDistance = 1024.0F;
        constexpr float kDistanceCheckSeconds = 1.0F;
        // The script's time for its hand effects, and Papyrus' "until stopped" for a shader.
        constexpr float kHandEffectSeconds = 12.0F;
        constexpr float kUntilStopped = -1.0F;

        // Runs on the script engine's thread.
        class SoundInstance final : public RE::BSScript::IStackCallbackFunctor
        {
        public:
            explicit SoundInstance(std::shared_ptr<std::atomic_int32_t> a_instance)
                : _instance(std::move(a_instance))
            {
            }

            void operator()(RE::BSScript::Variable a_result) override
            {
                if (a_result.IsInt())
                {
                    _instance->store(a_result.GetSInt(), std::memory_order_release);
                }
            }

            [[nodiscard]] bool CanSave() const override { return false; }
            void SetObject(const ScriptObject&) override {}

        private:
            std::shared_ptr<std::atomic_int32_t> _instance;
        };

        ScriptObject FindScript(const RE::TESForm& a_form, RE::FormType a_type, const char* a_script)
        {
            ScriptObject object;
            auto* vm = VirtualMachine::GetSingleton();
            auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
            if (!policy)
            {
                return object;
            }
            const auto handle = policy->GetHandleForObject(static_cast<RE::VMTypeID>(a_type), &a_form);
            if (handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_script, object))
            {
                object.reset();
            }
            return object;
        }

        ScriptObject FindKillDragonScript()
        {
            const auto* quest = FormLookup::ResolveForm<RE::TESQuest>(kKillDragonQuest);
            return quest ? FindScript(*quest, RE::FormType::Quest, kKillDragonScript) : ScriptObject{};
        }

        ScriptObject GetProperty(const ScriptObject& a_script, const char* a_name)
        {
            const auto* property = a_script->GetProperty(RE::BSFixedString{ a_name });
            return property && property->IsObject() ? property->GetObject() : ScriptObject{};
        }

        template <class T>
        T* GetPropertyForm(const ScriptObject& a_script, const char* a_name)
        {
            const auto* property = a_script->GetProperty(RE::BSFixedString{ a_name });
            return property && property->IsObject() ? property->Unpack<T*>() : nullptr;
        }

        // The script engine copies the arguments during the call (IDs 104802 and 104804).
        template <class... Args>
        bool Call(ScriptObject a_object, const char* a_function, ScriptCallback a_callback, Args... a_args)
        {
            auto* vm = VirtualMachine::GetSingleton();
            if (!vm || !a_object)
            {
                return false;
            }
            RE::FunctionArguments<Args...> arguments{ std::move(a_args)... };
            return vm->DispatchMethodCall1(a_object, RE::BSFixedString{ a_function }, &arguments, a_callback);
        }

        // The corpse and what the steps call on it.
        struct Scene
        {
            const ScriptObject& script;
            RE::Actor& corpse;
            Burn& burn;

            void PlayShader(const char* a_shader) const
            {
                Call(GetProperty(script, a_shader), "Play", {}, static_cast<RE::TESObjectREFR*>(&corpse),
                    float{ kUntilStopped });
            }

            void StopShader(const char* a_shader) const
            {
                Call(GetProperty(script, a_shader), "Stop", {}, static_cast<RE::TESObjectREFR*>(&corpse));
            }

            void PlayHandEffect(const char* a_effect) const
            {
                Call(GetProperty(script, a_effect), "Play", {}, static_cast<RE::TESObjectREFR*>(&corpse),
                    float{ kHandEffectSeconds }, static_cast<RE::TESObjectREFR*>(nullptr));
            }

            [[nodiscard]] std::shared_ptr<std::atomic_int32_t> StartSound(const char* a_sound) const
            {
                auto instance = std::make_shared<std::atomic_int32_t>(0);
                Call(GetProperty(script, a_sound), "Play", ScriptCallback{ new SoundInstance(instance) },
                    static_cast<RE::TESObjectREFR*>(&corpse));
                return instance;
            }

            // The actor's own script functions; its bound scripts are detached.
            template <class... Args>
            void CallCorpse(const char* a_function, Args... a_args) const
            {
                RE::BSScript::Variable actor;
                actor.Pack(&corpse);
                if (actor.IsObject())
                {
                    Call(actor.GetObject(), a_function, {}, std::move(a_args)...);
                }
            }

            void Equip(const char* a_armor, bool a_preventRemoval) const
            {
                if (auto* armor = GetPropertyForm<RE::TESObjectARMO>(script, a_armor))
                {
                    CallCorpse("EquipItem", static_cast<RE::TESForm*>(armor), bool{ a_preventRemoval }, bool{ true });
                }
            }

            void AnimateSkin(const char* a_event) const
            {
                CallCorpse("PlaySubGraphAnimation", RE::BSFixedString{ a_event });
            }
        };

        void StopSound(std::shared_ptr<std::atomic_int32_t>& a_instance)
        {
            const auto instance = std::exchange(a_instance, nullptr);
            const auto id = instance ? instance->load(std::memory_order_acquire) : 0;
            auto* vm = VirtualMachine::GetSingleton();
            if (id == 0 || !vm)
            {
                return;
            }
            RE::FunctionArguments<std::int32_t> arguments{ std::int32_t{ id } };
            ScriptCallback callback;
            vm->DispatchStaticCall("Sound", "StopInstance", &arguments, callback);
        }

        struct Step
        {
            float seconds;
            void (*run)(const Scene&);
        };

        // MQKillDragonScript.DeathSequence for the player, at its waits' times, without what gives
        // or shows the soul.
        constexpr std::array kSteps{
            Step{ 0.0F,
                [](const Scene& a_scene) {
                    a_scene.PlayHandEffect("FXDragonDeathLHandBits");
                    a_scene.PlayHandEffect("FXDragonDeathRHandBits");
                } },
            Step{ 0.2F, [](const Scene& a_scene) { a_scene.Equip("DragonUnderskin", false); } },
            Step{ 0.7F,
                [](const Scene& a_scene) {
                    a_scene.AnimateSkin("UnderSkinFadeOut");
                    a_scene.PlayShader("DragonHolesFXS");
                    a_scene.AnimateSkin("SkinFadeOut");
                    a_scene.burn.fireSound = a_scene.StartSound("NPCDragonDeathSequenceFireLPM");
                } },
            Step{ 1.7F, [](const Scene& a_scene) { a_scene.PlayShader("DragonHolesBitsLiteFXS"); } },
            Step{ 2.7F, [](const Scene& a_scene) { a_scene.PlayShader("DragonHolesBitsFXS"); } },
            Step{ 6.45F,
                [](const Scene& a_scene) {
                    a_scene.AnimateSkin("BloodFade");
                    a_scene.PlayHandEffect("FXDragonDeathRHandFire");
                    a_scene.PlayHandEffect("FXDragonDeathLHandFire");
                } },
            Step{ 7.7F,
                [](const Scene& a_scene) {
                    a_scene.StopShader("DragonHolesBitsFXS");
                    a_scene.StopShader("DragonHolesBitsLiteFXS");
                    a_scene.StopShader("DragonHolesFXS");
                } },
            Step{ 15.6F,
                [](const Scene& a_scene) {
                    StopSound(a_scene.burn.fireSound);
                    a_scene.PlayShader("DragonHolesSmokeFXS");
                    a_scene.burn.smolderSound = a_scene.StartSound("NPCDragonDeathSequenceSmolderLPM");
                } },
            Step{ 19.6F, [](const Scene& a_scene) { a_scene.StopShader("DragonHolesSmokeFXS"); } },
            Step{ 23.6F,
                [](const Scene& a_scene) {
                    StopSound(a_scene.burn.smolderSound);
                    a_scene.Equip("SkinDragonHider", true);
                } },
        };

        bool IsPlayerNear(RE::Actor& a_corpse)
        {
            const auto* player = RE::PlayerCharacter::GetSingleton();
            return player && a_corpse.Is3DLoaded()
                && a_corpse.GetPosition().GetSquaredDistance(player->GetPosition()) <= kBurnDistance * kBurnDistance;
        }

        void Start(Burn& a_burn, const ScriptObject& a_script, RE::Actor& a_corpse, bool a_absorbs)
        {
            a_burn.phase = Phase::kDone;
            const auto* noAbsorb = a_script ? GetPropertyForm<RE::TESFaction>(a_script, "NoDragonAbsorb") : nullptr;
            if (!a_script || (noAbsorb && a_corpse.IsInFaction(noAbsorb)))
            {
                logs::debug("Dragon stand-in corpse does not burn: actor={:08X} script={}", a_corpse.GetFormID(),
                    static_cast<bool>(a_script));
                return;
            }
            bool started = true;
            if (a_absorbs)
            {
                // No absorbing actor stands for the player.
                started
                    = Call(a_script, "DeathSequence", {}, &a_corpse, static_cast<RE::Actor*>(nullptr), bool{ false });
            }
            else
            {
                a_burn.phase = Phase::kBurning;
            }
            logs::debug("Dragon stand-in corpse burns: actor={:08X} absorbs={} started={}", a_corpse.GetFormID(),
                a_absorbs, started);
        }
    }

    bool HasDeathScript(const RemoteActor& a_remote)
    {
        if (!GameThread::Require("DragonCorpse::HasDeathScript"))
        {
            return false;
        }
        const auto actor = a_remote.handle.get();
        return actor && FindScript(*actor, RE::Actor::FORMTYPE, kDragonScript);
    }

    void Advance(Burn& a_burn, RE::Actor& a_corpse, bool a_absorbs, float a_deltaTime)
    {
        if (a_burn.phase == Phase::kDone || !GameThread::Require("DragonCorpse::Advance"))
        {
            return;
        }
        PROFILE_FUNCTION();
        const float deltaTime = FrameTime::Clamp(a_deltaTime);
        if (a_burn.phase == Phase::kWaiting)
        {
            a_burn.checkElapsed += deltaTime;
            if (a_burn.checkElapsed < kDistanceCheckSeconds)
            {
                return;
            }
            a_burn.checkElapsed = 0.0F;
            if (IsPlayerNear(a_corpse))
            {
                Start(a_burn, FindKillDragonScript(), a_corpse, a_absorbs);
            }
            return;
        }
        a_burn.elapsed += deltaTime;
        if (a_burn.elapsed < kSteps[a_burn.nextStep].seconds)
        {
            return;
        }
        const auto script = FindKillDragonScript();
        if (!script)
        {
            Stop(a_burn);
            return;
        }
        kSteps[a_burn.nextStep].run(Scene{ .script = script, .corpse = a_corpse, .burn = a_burn });
        if (++a_burn.nextStep == kSteps.size())
        {
            a_burn.phase = Phase::kDone;
        }
    }

    void Stop(Burn& a_burn)
    {
        StopSound(a_burn.fireSound);
        StopSound(a_burn.smolderSound);
        a_burn.phase = Phase::kDone;
    }
}
