#include "actor/LocalPlacement.h"
#include "actor/ActorFurniture.h"
#include "runtime/GameThread.h"

namespace LocalPlacement
{
    bool IsInAttachedCell(const RE::Actor& a_actor)
    {
        const auto* cell = a_actor.GetParentCell();
        return cell && cell->IsAttached();
    }

    bool IsReachable(const RE::Actor& a_actor, const Place& a_place)
    {
        if (a_place.placeOf)
        {
            return true;
        }
        const auto* cell = a_actor.GetParentCell();
        if (!a_place.position || !cell)
        {
            return false;
        }
        if (cell->IsInteriorCell())
        {
            return true;
        }
        auto* tes = RE::TES::GetSingleton();
        return tes && tes->GetCell(*a_place.position) == cell;
    }

    bool Move(RE::Actor& a_actor, const Place& a_place)
    {
        if (!GameThread::Require("LocalPlacement::Move"))
        {
            return false;
        }
        if (!IsReachable(a_actor, a_place))
        {
            return false;
        }
        // A seated or lying actor's graph holds that state, which only an exit with the graph
        // active leaves; moved without one, the actor kept the pose and died frozen in it.
        if (ActorFurniture::OccupiesLocalFurniture(a_actor))
        {
            return false;
        }
        const auto* cell = a_actor.GetParentCell();
        if (a_place.placeOf && a_place.placeOf->GetParentCell() == cell)
        {
            a_actor.SetPosition(a_place.placeOf->GetPosition(), true);
            a_actor.SetHeading(a_place.placeOf->GetAngleZ());
        }
        else if (a_place.placeOf)
        {
            // Moved into the other's cell too, so the actor is saved and unloaded with the cell it
            // stands in.
            logs::debug("Local actor moved into another cell: actor={:08X} from={:08X} to={:08X}", a_actor.GetFormID(),
                cell ? cell->GetFormID() : 0,
                a_place.placeOf->GetParentCell() ? a_place.placeOf->GetParentCell()->GetFormID() : 0);
            a_actor.MoveTo(a_place.placeOf);
        }
        else
        {
            a_actor.SetPosition(*a_place.position, true);
            a_actor.SetHeading(a_place.heading);
        }
        // SetPosition writes only the reference's and the character controller's positions (IDs
        // 19790 and 37309); the 3D follows on the actor's own update, which a held actor with AI
        // disabled never runs. Markers and a ragdoll at death start from the 3D, so it is warped
        // there now (ID 37315 → 19517: root transform, world update, rigid bodies).
        a_actor.Update3DPosition(true);
        return true;
    }
}
