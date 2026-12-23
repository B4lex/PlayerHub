package hub

import (
	"errors"
	"fmt"
	"slices"
	"strings"
	"testing"

	"playerhub/server/internal/clock"
	"playerhub/server/internal/delivery"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

func describeEnemyMessage(m *pb.ServerMessage) string {
	switch body := m.Message.(type) {
	case *pb.ServerMessage_EnemyAudience:
		return fmt.Sprintf("enemy audience %d", body.EnemyAudience.Epoch)
	case *pb.ServerMessage_EnemyScope:
		return fmt.Sprintf("enemy scope %d epoch %d", body.EnemyScope.Leader, body.EnemyScope.Epoch)
	case *pb.ServerMessage_EnemyInfo:
		return fmt.Sprintf("enemy info %x epoch %d", body.EnemyInfo.Id, body.EnemyInfo.Epoch)
	case *pb.ServerMessage_EnemyRemove:
		return fmt.Sprintf("enemy remove %x epoch %d", body.EnemyRemove.Id, body.EnemyRemove.Epoch)
	case *pb.ServerMessage_EnemyStates:
		s := fmt.Sprintf("enemy states at %d", body.EnemyStates.Time)
		for _, e := range body.EnemyStates.Enemies {
			s += fmt.Sprintf(" %x", e.Id)
		}
		if body.EnemyStates.Paused {
			s += " paused"
		}
		return s
	case *pb.ServerMessage_EnemyActions:
		s := fmt.Sprintf("enemy actions at %d", body.EnemyActions.Time)
		for _, e := range body.EnemyActions.Enemies {
			s += fmt.Sprintf(" %x:%s", e.Id, strings.Join(e.Events, ","))
		}
		return s
	}
	return "unknown"
}

// enemyLines is what a slot received about enemies and hits, without the players' own traffic.
func (f *fixture) enemyLines(slot uint32) []string {
	f.t.Helper()
	var lines []string
	for _, line := range f.received(slot) {
		if strings.HasPrefix(line, "enemy ") || strings.HasPrefix(line, "hit ") {
			lines = append(lines, line)
		}
	}
	return lines
}

func enemyInfo(epoch, id uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyInfo{EnemyInfo: &pb.EnemyInfo{Epoch: epoch, Id: id,
		Base: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x39CFC}, Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746},
		Level: 5, Scale: 1, Equipment: &pb.Equipment{Revision: 1}}}}
}

func enemyRemove(epoch, id uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyRemove{EnemyRemove: &pb.EnemyRemove{Epoch: epoch, Id: id}}}
}

// enemyStatesAt places each enemy x world units along the X axis.
func enemyStatesAt(epoch, time uint32, x int32, ids ...uint32) *pb.ClientMessage {
	states := &pb.EnemyStates{Epoch: epoch, Time: time}
	for _, id := range ids {
		states.Enemies = append(states.Enemies, &pb.EnemyState{Id: id, X: x * wire.PositionScale, Health: 1000})
	}
	return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyStates{EnemyStates: states}}
}

func enemyActions(epoch, time, id uint32, events ...string) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyActions{EnemyActions: &pb.EnemyActions{Epoch: epoch,
		Time: time, Enemies: []*pb.EnemyGraphEvents{{Id: id, Events: events}}}}}
}

func enemyTargetHit(sequence, id uint32, physical uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: &pb.Hit{Sequence: sequence, TargetEnemyId: id,
		Kind: pb.HitKind_HIT_KIND_MELEE, Physical: physical}}}
}

func enemyAttackerHit(sequence uint32, target uint64, id uint32, physical uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: &pb.Hit{Sequence: sequence, SessionId: target,
		AttackerEnemyId: id, Kind: pb.HitKind_HIT_KIND_MELEE, Physical: physical}}}
}

func sharingEnemies(on bool) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{
		PartySettings: &pb.PartySettings{SharedTime: true, SharedEnemies: on}}}
}

// enemyParty forms a party of n led by the first player that shares enemies, all placed along the
// X axis at the given positions in one worldspace, and collects the hub's hit rejections.
func enemyParty(t *testing.T, options EnemyOptions, xs ...int32) (*fixture, []uint32, *rejections) {
	c := clock.NewFake()
	rejected := &rejections{}
	f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
		hub: New(Options{Clock: c, Enemies: options, OnHitRejected: rejected.note})}
	names := []string{"Lydia", "Serana", "Aela", "Jordis", "Mjoll"}
	p := make([]uint32, len(xs))
	for i := range xs {
		p[i] = f.connectAs(names[i])
	}
	for i := 1; i < len(p); i++ {
		f.join(uint32(i), p[0], p[i])
	}
	f.send(p[0], sharingEnemies(true))
	for i, x := range xs {
		f.placeAt(p[i], 1, x)
	}
	f.drain(p...)
	return f, p, rejected
}

func TestEnemySharingStartsWhenAMemberIsNearTheLeader(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 12000, 20000)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "enemy audience 1")
	expect(t, f.enemyLines(p[1]), "enemy scope 1 epoch 1")
	expect(t, f.enemyLines(p[2]))
}

func TestNoMemberNearMeansNoAudience(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 20000)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
	// A message without an audience is dropped quietly.
	f.send(p[0], enemyInfo(1, 0x100))
	expect(t, f.enemyLines(p[1]))
}

func TestSharingOffAtZeroDistance(t *testing.T) {
	f, p, _ := enemyParty(t, EnemyOptions{}, 0, 100)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
}

func TestTheLeaderTurnsEnemySharingOnAndOff(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.send(p[0], sharingEnemies(false))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off enemies-off")
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	f.drain(p[1])
	f.reject(p[1], sharingEnemies(true), ErrNotPartyLeader)
	f.send(p[0], sharingEnemies(true))
	expect(t, f.enemyLines(p[0]), "enemy audience 1")
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off", "enemy scope 1 epoch 1")
	f.send(p[0], enemyInfo(1, 0x100))
	f.drain(p...)
	f.send(p[0], sharingEnemies(false))
	expect(t, f.enemyLines(p[0]), "enemy audience 0")
	expect(t, f.enemyLines(p[1]), "enemy scope 0 epoch 0")
	// Turned on again, the sharing starts a new epoch with an empty roster.
	f.send(p[0], sharingEnemies(true))
	expect(t, f.enemyLines(p[0]), "enemy audience 2")
	expect(t, f.enemyLines(p[1]), "enemy scope 1 epoch 2")
}

func TestANewPartySharesEnemies(t *testing.T) {
	c := clock.NewFake()
	f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
		hub: New(Options{Clock: c, Enemies: DefaultEnemies()})}
	p := []uint32{f.connectAs("Lydia"), f.connectAs("Serana")}
	f.join(1, p[0], p[1])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 100)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "enemy audience 1")
	expect(t, f.enemyLines(p[1]), "enemy scope 1 epoch 1")
}

func TestAnInteriorSharesAtAnyDistance(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 0)
	f.send(p[0], interior(2, 7))
	f.send(p[0], checkpointAt(2, 0))
	f.send(p[1], interior(2, 7))
	f.send(p[1], checkpointAt(2, 50000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "enemy audience 1")
	expect(t, f.enemyLines(p[1]), "enemy scope 1 epoch 1")
}

func TestRosterIsRelayedAndGivenToMembersEnteringTheScope(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[0], enemyInfo(1, 0x100))
	f.send(p[0], enemyInfo(1, 0x200))
	expect(t, f.enemyLines(p[1]), "enemy info 100 epoch 1", "enemy info 200 epoch 1")
	expect(t, f.enemyLines(p[2]))
	// A new equipment revision replaces the stored info.
	f.send(p[0], enemyInfo(1, 0x100))
	expect(t, f.enemyLines(p[1]), "enemy info 100 epoch 1")

	f.send(p[2], checkpointAt(2, 300))
	f.hub.UpdateInterest()
	lines := f.enemyLines(p[2])
	if len(lines) != 3 || lines[0] != "enemy scope 1 epoch 1" {
		t.Fatalf("got %v, want the scope then the roster", lines)
	}
	// The roster follows in no particular order.
	roster := lines[1:]
	slices.Sort(roster)
	expect(t, roster, "enemy info 100 epoch 1", "enemy info 200 epoch 1")
}

func TestOnlyTheLeaderOfTheCurrentEpochSharesEnemies(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], enemyInfo(1, 0x100))
	f.send(p[0], enemyInfo(2, 0x100))
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
}

func TestMemberLeavesTheScopeBeyondTheHysteresis(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], checkpointAt(2, 14000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[1]))
	f.send(p[1], checkpointAt(3, 15000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[1]), "enemy scope 0 epoch 0")
	expect(t, f.enemyLines(p[0]), "enemy audience 0")
}

func TestANewAudienceStartsANewEpochWithAnEmptyRoster(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.send(p[1], exit())
	f.drain(p...)
	expect(t, f.enemyLines(p[0]))
	f.send(p[1], enter())
	f.send(p[1], contextMessage(2, false))
	f.send(p[1], checkpointAt(2, 100))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "enemy audience 2")
	expect(t, f.enemyLines(p[1]), "enemy scope 1 epoch 2")
}

func TestLeavingTheWorldOrSpaceEndsSharingAtOnce(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[0], worldspace(2, 61))
	expect(t, f.enemyLines(p[1]), "enemy scope 0 epoch 0")
	expect(t, f.enemyLines(p[0]), "enemy audience 0")
}

// A replaced batch leaves its actions ahead of the newer one, still oldest first by time.
func TestStatesAreLatestWinsAndActionsKeepOrder(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.drain(p...)
	f.send(p[0], enemyStatesAt(1, 1, 50, 0x100))
	f.send(p[0], enemyActions(1, 1, 0x100, "attackStart"))
	f.send(p[0], enemyStatesAt(1, 2, 60, 0x100))
	f.send(p[0], enemyActions(1, 2, 0x100, "attackRelease", "Bow Release"))
	f.send(p[0], enemyStatesAt(1, 3, 70, 0x100))
	expect(t, f.enemyLines(p[1]), "enemy actions at 1 100:attackStart",
		"enemy actions at 2 100:attackRelease,Bow Release", "enemy states at 3 100")
}

func TestAnUnknownEnemyDoesNotHoldBackTheOthers(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	for range enemyMessageBurst {
		f.send(p[0], enemyInfo(1, 0x100))
	}
	if err := f.hub.Handle(p[0], enemyInfo(1, 0x999)); !errors.Is(err, ErrRateLimited) {
		t.Fatalf("info past the burst: %v, want %v", err, ErrRateLimited)
	}
	f.drain(p...)
	f.send(p[0], enemyStatesAt(1, 1, 70, 0x999, 0x100))
	both := enemyActions(1, 1, 0x999, "attackStart")
	batch := both.GetEnemyActions()
	batch.Enemies = append(batch.Enemies, &pb.EnemyGraphEvents{Id: 0x100, Events: []string{"attackStop"}})
	f.send(p[0], both)
	expect(t, f.enemyLines(p[1]), "enemy states at 1 100", "enemy actions at 1 100:attackStop")
	// A batch of unknown enemies alone neither reaches a member nor replaces a queued one.
	f.send(p[0], enemyStatesAt(1, 2, 80, 0x100))
	f.send(p[0], enemyStatesAt(1, 3, 80, 0x999))
	f.send(p[0], enemyActions(1, 3, 0x999, "attackStart"))
	expect(t, f.enemyLines(p[1]), "enemy states at 2 100")
}

func TestRemovalIsRelayedAndForgotten(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.drain(p...)
	f.send(p[0], enemyRemove(1, 0x100))
	f.send(p[0], enemyRemove(1, 0x100))
	expect(t, f.enemyLines(p[1]), "enemy remove 100 epoch 1")
	f.send(p[0], enemyStatesAt(1, 1, 50, 0x100))
	expect(t, f.enemyLines(p[1]))
}

func TestRosterIsLimited(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	for id := range uint32(64) {
		f.send(p[0], enemyInfo(1, 0x100+id))
	}
	f.reject(p[0], enemyInfo(1, 0x999), ErrTooManyEnemies)
	// A known enemy's new info is still accepted.
	f.send(p[0], enemyInfo(1, 0x100))
}

func TestLeavingThePartyEndsSharing(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100, 200)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], partyLeave())
	expect(t, f.enemyLines(p[1]), "enemy scope 0 epoch 0")
	expect(t, f.enemyLines(p[0]))
	f.send(p[2], partyLeave())
	expect(t, f.enemyLines(p[2]), "enemy scope 0 epoch 0")
	expect(t, f.enemyLines(p[0]), "enemy audience 0")
}

func TestLeaderDisconnectEndsTheMembersScope(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultEnemies(), 0, 100, 200)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.hub.Disconnect(p[0])
	expect(t, f.enemyLines(p[1]), "enemy scope 0 epoch 0")
	expect(t, f.enemyLines(p[2]), "enemy scope 0 epoch 0")
}

func TestMemberHitOnAnEnemyReachesTheLeader(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.drain(p...)
	f.send(p[1], enemyTargetHit(1, 0x100, 500))
	expect(t, *rejected, HitEnemyUnplaced)
	f.send(p[0], enemyStatesAt(1, 1, 300, 0x100))
	f.send(p[1], enemyTargetHit(2, 0x100, 500))
	f.send(p[1], enemyTargetHit(3, 0x999, 500))
	expect(t, f.enemyLines(p[0]), "hit 2 from 2 melee 500 on enemy 100")
	expect(t, *rejected, HitEnemyUnplaced, HitUnknownTarget)
	// Melee reach is 400 plus 200 of checkpoint slack.
	f.send(p[0], enemyStatesAt(1, 2, 800, 0x100))
	f.send(p[1], enemyTargetHit(4, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitEnemyUnplaced, HitUnknownTarget, HitOutOfReach)
}

func TestAFlyingEnemyReachesFartherBothWays(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	dragon := enemyInfo(1, 0x100)
	dragon.GetEnemyInfo().Flies = true
	f.send(p[0], dragon)
	f.send(p[0], enemyInfo(1, 0x200))
	// Melee reach is 400 plus 200 of checkpoint slack, and a flying enemy adds 600.
	f.send(p[0], enemyStatesAt(1, 1, 1200, 0x100, 0x200))
	f.drain(p...)
	f.send(p[1], enemyTargetHit(1, 0x100, 500))
	f.send(p[1], enemyTargetHit(2, 0x200, 500))
	expect(t, f.enemyLines(p[0]), "hit 1 from 2 melee 500 on enemy 100")
	f.send(p[0], enemyAttackerHit(1, 2, 0x100, 300))
	f.send(p[0], enemyAttackerHit(2, 2, 0x200, 300))
	expect(t, f.enemyLines(p[1]), "hit 1 from 1 melee 300 by enemy 100")
	f.send(p[0], enemyStatesAt(1, 2, 1400, 0x100))
	f.send(p[1], enemyTargetHit(3, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitOutOfReach, HitOutOfReach, HitOutOfReach)
}

func TestMemberOutsideTheScopeCannotHitEnemies(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultEnemies(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.send(p[0], enemyStatesAt(1, 1, 20000, 0x100))
	f.drain(p...)
	f.send(p[2], enemyTargetHit(1, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitNotInScope)
}

func TestEnemyHitOnAMemberReachesTheMember(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultEnemies(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.send(p[0], enemyStatesAt(1, 1, 150, 0x100))
	f.drain(p...)
	f.send(p[0], enemyAttackerHit(1, 2, 0x100, 300))
	expect(t, f.enemyLines(p[1]), "hit 1 from 1 melee 300 by enemy 100")
	f.send(p[0], enemyAttackerHit(2, 3, 0x100, 300))
	f.send(p[0], enemyAttackerHit(3, 2, 0x999, 300))
	expect(t, f.enemyLines(p[2]))
	expect(t, f.enemyLines(p[1]))
	expect(t, *rejected, HitNotInScope, HitUnknownTarget)
}

func TestEnemyHitsShareOneRate(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultEnemies(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], enemyInfo(1, 0x100))
	f.send(p[0], enemyStatesAt(1, 1, 150, 0x100))
	for sequence := range uint32(enemyHitBurst + 1) {
		f.send(p[0], enemyAttackerHit(sequence+1, 2, 0x100, 300))
	}
	expect(t, *rejected, HitRateLimited)
}
