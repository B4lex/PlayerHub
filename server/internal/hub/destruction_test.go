package hub

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func destruction(object, health uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_ObjectDestruction{ObjectDestruction: &pb.ObjectDestruction{
		Object: &pb.FormRef{Plugin: "Skyrim.esm", FormId: object}, Health: health}}}
}

func TestObjectDestructionReachesPlacedMembersInTheSendersSpace(t *testing.T) {
	f, p := players(t, 5)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.join(3, p[0], p[3])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 5000)
	f.placeAt(p[2], 1, 0)
	f.send(p[2], interior(2, 7))
	f.placeAt(p[4], 1, 0)
	f.drain(p...)
	f.send(p[1], destruction(0x1000F5, 400))
	expect(t, f.received(p[0]), "destruction 1000f5 from 2 health 400")
	expect(t, f.received(p[1]))
	expect(t, f.received(p[2]))
	expect(t, f.received(p[3]))
	expect(t, f.received(p[4]))
}

func TestObjectDestructionNeedsAPartyAndAPlacedSender(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.placeAt(p[1], 1, 0)
	f.drain(p...)
	f.reject(p[2], destruction(0x1000F5, 0), ErrNotInParty)
	f.send(p[0], destruction(0x1000F5, 0))
	expect(t, f.received(p[1]))
	f.placeAt(p[0], 1, 0)
	f.drain(p...)
	f.send(p[0], destruction(0x1000F5, 0))
	expect(t, f.received(p[1]), "destruction 1000f5 from 1 health 0")
}

func TestObjectDestructionRateLimit(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	for range int(objectDestructionBurst) {
		f.send(p[0], destruction(0x1000F5, 0))
	}
	f.reject(p[0], destruction(0x1000F5, 0), ErrRateLimited)
}
