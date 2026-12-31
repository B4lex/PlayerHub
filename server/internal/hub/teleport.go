package hub

import (
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

// partyTeleport tells a member where another one stands, for its client to move its player there.
// The answer names no space while the two are nearby or either is not placed, as around a load.
func (h *Hub) partyTeleport(m *member, request *pb.PartyTeleport) error {
	p := m.party
	if p == nil {
		return ErrNotInParty
	}
	destination := &pb.PartyDestination{SessionId: request.GetSessionId()}
	var err error
	seat := p.seat(request.GetSessionId())
	switch {
	case seat == nil || seat.session == m.Session:
		err = ErrNotPartyMember
	case !m.partyTeleports.Allow(h.opts.Clock.Now(), partyTeleportsPerSecond, partyTeleportBurst):
		err = ErrRateLimited
	default:
		target := h.members[seat.slot]
		if seat.slot != 0 && target != nil && target.Placed() && m.Placed() && !h.hearsNearby(target, m) {
			c := target.Checkpoint
			destination.InteriorCell, destination.Worldspace = target.Context.InteriorCell, target.Context.Worldspace
			destination.X, destination.Y, destination.Z, destination.Heading = c.X, c.Y, c.Z, c.Heading
		}
	}
	// Answered with an error too, since the client waits for it.
	if m.outbox != nil {
		m.outbox.AppendGlobal(wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PartyDestination{
			PartyDestination: destination}}))
	}
	return err
}
