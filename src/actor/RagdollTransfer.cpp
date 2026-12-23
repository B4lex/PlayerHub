#include "actor/RagdollTransfer.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace RagdollTransfer
{
    namespace
    {
        constexpr float kScaleTolerance = 0.01F;

        struct Body
        {
            const RE::BSFixedString* bone{ nullptr };
            RE::bhkRigidBody* body{ nullptr };
            RE::hkpRigidBody* rigidBody{ nullptr };
        };

        // The bodies the active graph's ragdoll driver moves (hkbCharacter::ragdollDriver,
        // hkbRagdollDriver::ragdoll at +0x88, which the pre-physics graph step ID 63587 reads).
        std::vector<RE::hkpRigidBody*> GetRagdollBodies(RE::Actor& a_actor)
        {
            std::vector<RE::hkpRigidBody*> bodies;
            RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
            if (!a_actor.GetAnimationGraphManager(manager) || !manager)
            {
                return bodies;
            }
            RE::BSSpinLockGuard lock{ manager->GetRuntimeData().updateLock };
            const auto activeGraph = manager->GetRuntimeData().activeGraph;
            const auto* graph = activeGraph < manager->graphs.size() ? manager->graphs[activeGraph].get() : nullptr;
            const auto* driver = graph ? graph->characterInstance.ragdollDriver.get() : nullptr;
            const auto* ragdoll = driver ? driver->ragdoll : nullptr;
            if (!ragdoll)
            {
                return bodies;
            }
            for (auto* body : ragdoll->rigidBodies)
            {
                if (body)
                {
                    bodies.push_back(body);
                }
            }
            return bodies;
        }

        // The ragdoll's bodies in the actor's third-person 3D, named by the node each one moves.
        std::vector<Body> CollectBodies(RE::Actor& a_actor)
        {
            std::vector<Body> bodies;
            const auto ragdoll = GetRagdollBodies(a_actor);
            auto* root = ragdoll.empty() ? nullptr : a_actor.Get3D(false);
            if (!root)
            {
                return bodies;
            }
            bodies.reserve(ragdoll.size());
            RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_object) {
                auto* body = a_object->body ? a_object->body->AsBhkRigidBody() : nullptr;
                auto* rigidBody = body ? static_cast<RE::hkpRigidBody*>(body->referencedObject.get()) : nullptr;
                if (rigidBody && a_object->sceneObject && std::ranges::contains(ragdoll, rigidBody))
                {
                    bodies.push_back({ &a_object->sceneObject->name, body, rigidBody });
                }
                return RE::BSVisit::BSVisitControl::kContinue;
            });
            return bodies;
        }

        bool IsUnique(const std::vector<Body>& a_bodies, const Body& a_body)
        {
            return std::ranges::count_if(a_bodies, [&](const Body& a_other) { return *a_other.bone == *a_body.bone; })
                == 1;
        }

        struct Pairing
        {
            Match match;
            // Source and target per pair.
            std::vector<std::pair<Body, Body>> pairs;
        };

        Pairing Pair(RE::Actor& a_source, RE::Actor& a_target)
        {
            Pairing pairing;
            const auto source = CollectBodies(a_source);
            const auto target = CollectBodies(a_target);
            auto& match = pairing.match;
            match.sourceBodies = source.size();
            match.targetBodies = target.size();
            match.scaleMatches = std::abs(a_source.GetScale() - a_target.GetScale()) <= kScaleTolerance;
            pairing.pairs.reserve(target.size());
            // A name two bodies of one actor share pairs neither.
            for (const auto& targetBody : target)
            {
                if (!IsUnique(target, targetBody))
                {
                    continue;
                }
                const auto sourceBody = std::ranges::find_if(
                    source, [&](const Body& a_body) { return *a_body.bone == *targetBody.bone; });
                if (sourceBody != source.end() && IsUnique(source, *sourceBody))
                {
                    pairing.pairs.emplace_back(*sourceBody, targetBody);
                }
            }
            match.matched = pairing.pairs.size();
            return pairing;
        }

        bool IsSimulatedMotion(const RE::hkpRigidBody& a_body)
        {
            switch (*a_body.motion.type)
            {
                case RE::hkpMotion::MotionType::kDynamic:
                case RE::hkpMotion::MotionType::kSphereInertia:
                case RE::hkpMotion::MotionType::kBoxInertia:
                case RE::hkpMotion::MotionType::kThinBoxInertia:
                    return true;
                default:
                    return false;
            }
        }
    }

    Match MatchBodies(RE::Actor& a_source, RE::Actor& a_target)
    {
        if (!GameThread::Require("RagdollTransfer::MatchBodies"))
        {
            return {};
        }
        return Pair(a_source, a_target).match;
    }

    bool IsSimulated(RE::Actor& a_actor)
    {
        if (!GameThread::Require("RagdollTransfer::IsSimulated"))
        {
            return false;
        }
        const auto bodies = CollectBodies(a_actor);
        return !bodies.empty()
            && std::ranges::all_of(bodies, [](const Body& a_body) { return IsSimulatedMotion(*a_body.rigidBody); });
    }

    Match Transfer(RE::Actor& a_source, RE::Actor& a_target)
    {
        if (!GameThread::Require("RagdollTransfer::Transfer"))
        {
            return {};
        }
        auto pairing = Pair(a_source, a_target);
        if (!pairing.match.Complete())
        {
            return pairing.match;
        }
        for (const auto& [source, target] : pairing.pairs)
        {
            RE::hkVector4 position;
            RE::hkQuaternion rotation;
            source.body->GetPosition(position);
            source.body->GetRotation(rotation);
            RE::hkVector4 linearVelocity = source.rigidBody->motion.linearVelocity;
            const RE::hkVector4 angularVelocity = source.rigidBody->motion.angularVelocity;
            // Each setter takes the world's write lock (IDs 77928 and 77929); the velocity setters
            // also activate the body.
            target.body->SetPositionAndRotation(position, rotation);
            target.body->SetLinearVelocity(linearVelocity);
            target.body->SetAngularVelocity(angularVelocity);
            pairing.match.maximumSpeed = (std::max)(
                pairing.match.maximumSpeed, linearVelocity.Length3() * RE::bhkWorld::GetWorldScaleInverse());
        }
        return pairing.match;
    }
}
