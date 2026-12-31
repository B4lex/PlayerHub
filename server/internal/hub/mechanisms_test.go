package hub

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func mechanism(change func(*pb.MechanismState)) *pb.ClientMessage {
	s := &pb.MechanismState{Object: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x4E2B9}, Activated: true,
		Scripts: []*pb.MechanismScript{{Name: "HallofStoriesDiskScript", State: "position02"}}}
	if change != nil {
		change(s)
	}
	return &pb.ClientMessage{Message: &pb.ClientMessage_MechanismState{MechanismState: s}}
}

func TestMechanismStateReachesTheOtherMembersInAnySpace(t *testing.T) {
	f, p := players(t, 4)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 0)
	f.placeAt(p[3], 1, 0)
	f.drain(p...)
	f.send(p[1], mechanism(nil))
	expect(t, f.received(p[0]), "mechanism 4e2b9 from 2 activated HallofStoriesDiskScript=position02")
	expect(t, f.received(p[1]))
	expect(t, f.received(p[2]), "mechanism 4e2b9 from 2 activated HallofStoriesDiskScript=position02")
	expect(t, f.received(p[3]))
	// A member that is not placed passed the door it unlocked.
	f.send(p[2], mechanism(func(s *pb.MechanismState) { s.Activated, s.Unlocked, s.Scripts = false, true, nil }))
	expect(t, f.received(p[0]), "mechanism 4e2b9 from 3 unlocked")
	expect(t, f.received(p[1]), "mechanism 4e2b9 from 3 unlocked")
}

func TestMechanismStateForOneMember(t *testing.T) {
	f, p := players(t, 4)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	open := func(recipient uint64) *pb.ClientMessage {
		return mechanism(func(s *pb.MechanismState) {
			*s = pb.MechanismState{Object: s.Object, Recipient: recipient, Door: pb.DoorState_DOOR_STATE_OPEN}
		})
	}
	f.send(p[0], open(3))
	expect(t, f.received(p[1]))
	expect(t, f.received(p[2]), "mechanism 4e2b9 from 1 open")
	// Neither the sender nor a player outside the party.
	f.send(p[0], open(1))
	f.send(p[0], open(4))
	for _, slot := range p {
		expect(t, f.received(slot))
	}
}

func TestMechanismStateNeedsAPartyThatSharesMechanisms(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.reject(p[2], mechanism(nil), ErrNotInParty)
	settings := defaultPartySettings()
	settings.SharedMechanisms = false
	f.send(p[0], &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{PartySettings: settings}})
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 mechanisms-off")
	f.drain(p...)
	f.send(p[1], mechanism(nil))
	expect(t, f.received(p[0]))
}

func TestMechanismStateRateLimit(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	for range int(mechanismStateBurst) {
		f.send(p[0], mechanism(nil))
	}
	f.reject(p[0], mechanism(nil), ErrRateLimited)
}
