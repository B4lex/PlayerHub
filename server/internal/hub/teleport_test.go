package hub

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func partyTeleport(session uint64) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyTeleport{PartyTeleport: &pb.PartyTeleport{SessionId: session}}}
}

func TestPartyTeleportNamesWhereADistantMemberStands(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 8193)
	at := checkpointAt(2, 9000)
	at.GetCheckpoint().Y, at.GetCheckpoint().Z, at.GetCheckpoint().Heading = -400, 1200, 1024
	f.send(p[1], at)
	f.placeAt(p[2], 1, 0)
	f.send(p[2], interior(2, 0x70))
	f.send(p[2], checkpointAt(2, 10))
	f.drain(p...)
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2 world 3c at 36000 -400 1200 heading 1024")
	f.send(p[0], partyTeleport(3))
	expect(t, f.received(p[0]), "destination 3 cell 70 at 40 0 0 heading 0")
	// The member is told nothing.
	expect(t, f.received(p[1]))
	expect(t, f.received(p[2]))
}

func TestPartyTeleportIsRefusedToANearbyOrUnplacedMember(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.placeAt(p[1], 1, 0)
	f.drain(p...)
	// The sender is not in the world.
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2")
	f.placeAt(p[0], 1, 8192)
	f.drain(p...)
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2")
	// One interior is nearby at any distance.
	for _, slot := range p {
		f.send(slot, interior(2, 0x70))
	}
	f.send(p[0], checkpointAt(2, 0))
	f.send(p[1], checkpointAt(2, 50000))
	f.drain(p...)
	f.clock.Advance(5)
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2")
	f.send(p[1], exit())
	f.drain(p...)
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2")
	f.hub.Disconnect(p[1])
	f.drain(p[0])
	f.clock.Advance(5)
	f.send(p[0], partyTeleport(2))
	expect(t, f.received(p[0]), "destination 2")
}

func TestPartyTeleportNeedsAnotherMember(t *testing.T) {
	f, p := players(t, 3)
	f.reject(p[0], partyTeleport(2), ErrNotInParty)
	f.join(1, p[0], p[1])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 9000)
	f.placeAt(p[2], 1, 9000)
	f.drain(p...)
	f.reject(p[0], partyTeleport(1), ErrNotPartyMember)
	expect(t, f.received(p[0]), "destination 1")
	f.reject(p[0], partyTeleport(3), ErrNotPartyMember)
	expect(t, f.received(p[0]), "destination 3")
}

func TestPartyTeleportRateLimit(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 9000)
	for range int(partyTeleportBurst) {
		f.send(p[0], partyTeleport(2))
	}
	f.drain(p...)
	f.reject(p[0], partyTeleport(2), ErrRateLimited)
	expect(t, f.received(p[0]), "destination 2")
}
