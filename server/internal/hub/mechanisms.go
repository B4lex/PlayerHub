package hub

import (
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

// mechanismState relays a door or mechanism a member used to its party, or to one member of it. It
// is not limited to the sender's space: an unlocked door leads to another, and a member that passes
// it leaves the space before its message arrives.
func (h *Hub) mechanismState(m *member, state *pb.MechanismState) error {
	p := m.party
	switch {
	case p == nil:
		return ErrNotInParty
	case !m.mechanismStates.Allow(h.opts.Clock.Now(), mechanismStatesPerSecond, mechanismStateBurst):
		return ErrRateLimited
	case !p.sharedMechanisms:
		// Sent before the leader's change arrived.
		return nil
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_MechanismState{
		MechanismState: &pb.MechanismState{SessionId: m.Session, Object: state.GetObject(),
			Activated: state.GetActivated(), Door: state.GetDoor(), Unlocked: state.GetUnlocked(),
			Scripts: state.GetScripts()}}})
	for _, s := range p.seats {
		r := h.members[s.slot]
		if s.slot == 0 || r == nil || r == m || r.outbox == nil ||
			state.GetRecipient() != 0 && state.GetRecipient() != s.session {
			continue
		}
		r.outbox.AppendGlobal(bytes)
	}
	return nil
}
