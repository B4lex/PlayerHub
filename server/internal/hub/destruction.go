package hub

import (
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

// objectDestruction relays a member's destruction stage change to the other connected members
// placed in its space. One from a member that is not placed, as around a load, is dropped without
// an error.
func (h *Hub) objectDestruction(m *member, destruction *pb.ObjectDestruction) error {
	p := m.party
	switch {
	case p == nil:
		return ErrNotInParty
	case !m.objectDestructions.Allow(h.opts.Clock.Now(), objectDestructionsPerSecond, objectDestructionBurst):
		return ErrRateLimited
	case !m.Placed():
		return nil
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_ObjectDestruction{
		ObjectDestruction: &pb.ObjectDestruction{
			SessionId: m.Session, Object: destruction.GetObject(), Health: destruction.GetHealth()}}})
	for _, s := range p.seats {
		r := h.members[s.slot]
		if s.slot == 0 || r == nil || r == m || r.outbox == nil || !r.Placed() || r.view.Space != m.view.Space {
			continue
		}
		r.outbox.AppendGlobal(bytes)
	}
	return nil
}
