package hub

import (
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

// partyEnvironment relays the leader's time and weather to the other connected members. A
// message that crosses the leader turning both off is dropped without an error.
func (h *Hub) partyEnvironment(m *member, environment *pb.PartyEnvironment) error {
	p := m.party
	switch {
	case p == nil:
		return ErrNotInParty
	case p.leader != m.Session:
		return ErrNotPartyLeader
	case !m.partyEnvironment.Allow(h.opts.Clock.Now(), partyEnvironmentPerSecond, partyEnvironmentBurst):
		return ErrRateLimited
	case !p.sharedTime && !p.sharedWeather:
		return nil
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PartyEnvironment{
		PartyEnvironment: environment}})
	for _, s := range p.seats {
		if r := h.members[s.slot]; s.slot != 0 && r != nil && r != m && r.outbox != nil {
			r.outbox.AppendGlobal(bytes)
		}
	}
	return nil
}
