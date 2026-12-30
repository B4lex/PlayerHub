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

// describeSharedActors names what a roster message is about: enemies or companions by the roster's
// kind, and the later messages by its epoch.
func describeSharedActors(m *pb.ServerMessage) string {
	kind := func(k pb.RosterKind) string {
		return map[pb.RosterKind]string{enemies: "enemies", companions: "companions"}[k]
	}
	switch body := m.Message.(type) {
	case *pb.ServerMessage_SharedActorAudience:
		return fmt.Sprintf("shared %s audience %d", kind(body.SharedActorAudience.Kind), body.SharedActorAudience.Epoch)
	case *pb.ServerMessage_SharedActorScope:
		s := body.SharedActorScope
		return fmt.Sprintf("shared %s of %d epoch %d", kind(s.Kind), s.Owner, s.Epoch)
	case *pb.ServerMessage_SharedActorInfo:
		return fmt.Sprintf("shared info %x epoch %d", body.SharedActorInfo.Id, body.SharedActorInfo.Epoch)
	case *pb.ServerMessage_SharedActorRemove:
		return fmt.Sprintf("shared remove %x epoch %d", body.SharedActorRemove.Id, body.SharedActorRemove.Epoch)
	case *pb.ServerMessage_SharedActorStates:
		s := fmt.Sprintf("shared states at %d", body.SharedActorStates.Time)
		for _, a := range body.SharedActorStates.Actors {
			s += fmt.Sprintf(" %x", a.Id)
		}
		if body.SharedActorStates.Paused {
			s += " paused"
		}
		return s
	case *pb.ServerMessage_SharedActorActions:
		s := fmt.Sprintf("shared actions at %d", body.SharedActorActions.Time)
		for _, a := range body.SharedActorActions.Actors {
			s += fmt.Sprintf(" %x:%s", a.Id, strings.Join(a.Events, ","))
		}
		return s
	}
	return "unknown"
}

// sharedLines is what a slot received about rosters and hits, without the players' own traffic.
func (f *fixture) sharedLines(slot uint32) []string {
	f.t.Helper()
	var lines []string
	for _, line := range f.received(slot) {
		if strings.HasPrefix(line, "shared ") || strings.HasPrefix(line, "hit ") {
			lines = append(lines, line)
		}
	}
	return lines
}

// enemyLines leaves out who shares companions with whom.
func (f *fixture) enemyLines(slot uint32) []string {
	f.t.Helper()
	return slices.DeleteFunc(f.sharedLines(slot), func(line string) bool {
		return strings.HasPrefix(line, "shared companions ")
	})
}

func actorInfo(epoch, id uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorInfo{SharedActorInfo: &pb.SharedActorInfo{
		Epoch: epoch, Id: id, Base: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x39CFC},
		Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746}, Level: 5, Scale: 1,
		Equipment: &pb.Equipment{Revision: 1}}}}
}

func actorRemove(epoch, id uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorRemove{
		SharedActorRemove: &pb.SharedActorRemove{Epoch: epoch, Id: id}}}
}

// actorStatesAt places each actor x world units along the X axis.
func actorStatesAt(epoch, time uint32, x int32, ids ...uint32) *pb.ClientMessage {
	states := &pb.SharedActorStates{Epoch: epoch, Time: time}
	for _, id := range ids {
		states.Actors = append(states.Actors, &pb.SharedActorState{Id: id, X: x * wire.PositionScale, Health: 1000})
	}
	return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorStates{SharedActorStates: states}}
}

func actorActions(epoch, time, id uint32, events ...string) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorActions{SharedActorActions: &pb.SharedActorActions{
		Epoch: epoch, Time: time, Actors: []*pb.SharedActorGraphEvents{{Id: id, Events: events}}}}}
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
		PartySettings: &pb.PartySettings{SharedTime: true, SharedEnemies: on, SharedMechanisms: true,
			EnemyHealth: defaultEnemyHealth}}}
}

// enemyParty forms a party of n led by the first player that shares enemies, all placed along the
// X axis at the given positions in one worldspace, and collects the hub's hit rejections.
func enemyParty(t *testing.T, options SharingOptions, xs ...int32) (*fixture, []uint32, *rejections) {
	c := clock.NewFake()
	rejected := &rejections{}
	f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
		hub: New(Options{Clock: c, Sharing: options, OnHitRejected: rejected.note})}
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
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 12000, 20000)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "shared enemies audience 1")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 1")
	expect(t, f.enemyLines(p[2]))
}

func TestNoMemberNearMeansNoAudience(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 20000)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
	// A message without an audience is dropped quietly.
	f.send(p[0], actorInfo(1, 0x100))
	expect(t, f.enemyLines(p[1]))
}

func TestSharingOffAtZeroDistance(t *testing.T) {
	f, p, _ := enemyParty(t, SharingOptions{}, 0, 100)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
}

func TestTheLeaderTurnsEnemySharingOnAndOff(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.send(p[0], sharingEnemies(false))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off enemies-off", "shared companions of 1 epoch 1",
		"shared companions audience 2")
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]))
	f.drain(p[1])
	f.reject(p[1], sharingEnemies(true), ErrNotPartyLeader)
	f.send(p[0], sharingEnemies(true))
	expect(t, f.enemyLines(p[0]), "shared enemies audience 3")
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off", "shared enemies of 1 epoch 3")
	f.send(p[0], actorInfo(3, 0x100))
	f.drain(p...)
	f.send(p[0], sharingEnemies(false))
	expect(t, f.enemyLines(p[0]), "shared enemies audience 0")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 0")
	// Turned on again, the sharing starts a new epoch with an empty roster.
	f.send(p[0], sharingEnemies(true))
	expect(t, f.enemyLines(p[0]), "shared enemies audience 4")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 4")
}

// enemyHealths lists the enemy health of each party state the player received.
func (f *fixture) enemyHealths(slot uint32) []uint32 {
	var percents []uint32
	for _, m := range f.messages(slot) {
		if state := m.GetPartyState(); state != nil {
			percents = append(percents, state.GetEnemyHealth())
		}
	}
	return percents
}

func enemyHealth(percent uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{
		PartySettings: &pb.PartySettings{SharedTime: true, SharedEnemies: true, SharedMechanisms: true,
			EnemyHealth: percent}}}
}

func TestTheLeaderSetsEnemyHealth(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.reject(p[1], enemyHealth(100), ErrNotPartyLeader)
	for _, step := range []struct {
		percent uint32
		want    []uint32
	}{{defaultEnemyHealth, nil}, {100, []uint32{100}}, {100, nil}, {0, []uint32{0}}} {
		f.send(p[0], enemyHealth(step.percent))
		for _, slot := range p {
			if got := f.enemyHealths(slot); !slices.Equal(got, step.want) {
				t.Fatalf("player %d got enemy health %v after %d, want %v", slot, got, step.percent, step.want)
			}
		}
	}
}

func TestANewPartysEnemyHealth(t *testing.T) {
	for name, test := range map[string]struct {
		sharing SharingOptions
		want    uint32
	}{
		"sharing":    {DefaultSharing(), defaultEnemyHealth},
		"no sharing": {SharingOptions{Distance: DefaultSharing().Distance}, 0},
	} {
		t.Run(name, func(t *testing.T) {
			c := clock.NewFake()
			f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
				hub: New(Options{Clock: c, Sharing: test.sharing})}
			a, b := f.connectAs("Lydia"), f.connectAs("Serana")
			f.drain(a, b)
			f.join(1, a, b)
			if got := f.enemyHealths(b); !slices.Equal(got, []uint32{test.want}) {
				t.Fatalf("a new party has enemy health %v, want %d", got, test.want)
			}
		})
	}
}

func TestANewPartySharesEnemies(t *testing.T) {
	c := clock.NewFake()
	f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
		hub: New(Options{Clock: c, Sharing: DefaultSharing()})}
	p := []uint32{f.connectAs("Lydia"), f.connectAs("Serana")}
	f.join(1, p[0], p[1])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 100)
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "shared enemies audience 1")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 1")
}

func TestAnInteriorSharesAtAnyDistance(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 0)
	f.send(p[0], interior(2, 7))
	f.send(p[0], checkpointAt(2, 0))
	f.send(p[1], interior(2, 7))
	f.send(p[1], checkpointAt(2, 50000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "shared enemies audience 1")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 1")
}

func TestRosterIsRelayedAndGivenToMembersEnteringTheScope(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorInfo(1, 0x200))
	expect(t, f.enemyLines(p[1]), "shared info 100 epoch 1", "shared info 200 epoch 1")
	expect(t, f.enemyLines(p[2]))
	// A new equipment revision replaces the stored info.
	f.send(p[0], actorInfo(1, 0x100))
	expect(t, f.enemyLines(p[1]), "shared info 100 epoch 1")

	f.send(p[2], checkpointAt(2, 300))
	f.hub.UpdateInterest()
	lines := f.enemyLines(p[2])
	if len(lines) != 3 || lines[0] != "shared enemies of 1 epoch 1" {
		t.Fatalf("got %v, want the scope then the roster", lines)
	}
	// The roster follows in no particular order.
	roster := lines[1:]
	slices.Sort(roster)
	expect(t, roster, "shared info 100 epoch 1", "shared info 200 epoch 1")
}

func TestOnlyTheLeaderOfTheCurrentEpochSharesEnemies(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], actorInfo(1, 0x100))
	f.send(p[0], actorInfo(9, 0x100))
	expect(t, f.enemyLines(p[0]))
	expect(t, f.enemyLines(p[1]))
}

func TestMemberLeavesTheScopeBeyondTheHysteresis(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], checkpointAt(2, 14000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[1]))
	f.send(p[1], checkpointAt(3, 15000))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 0")
	expect(t, f.enemyLines(p[0]), "shared enemies audience 0")
}

func TestANewAudienceStartsANewEpochWithAnEmptyRoster(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[1], exit())
	f.drain(p...)
	expect(t, f.enemyLines(p[0]))
	f.send(p[1], enter())
	f.send(p[1], contextMessage(2, false))
	f.send(p[1], checkpointAt(2, 100))
	f.hub.UpdateInterest()
	expect(t, f.enemyLines(p[0]), "shared enemies audience 4")
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 4")
}

func TestLeavingTheWorldOrSpaceEndsSharingAtOnce(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[0], worldspace(2, 61))
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 0")
	expect(t, f.enemyLines(p[0]), "shared enemies audience 0")
}

// A replaced batch leaves its actions ahead of the newer one, still oldest first by time.
func TestStatesAreLatestWinsAndActionsKeepOrder(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.drain(p...)
	f.send(p[0], actorStatesAt(1, 1, 50, 0x100))
	f.send(p[0], actorActions(1, 1, 0x100, "attackStart"))
	f.send(p[0], actorStatesAt(1, 2, 60, 0x100))
	f.send(p[0], actorActions(1, 2, 0x100, "attackRelease", "Bow Release"))
	f.send(p[0], actorStatesAt(1, 3, 70, 0x100))
	expect(t, f.enemyLines(p[1]), "shared actions at 1 100:attackStart",
		"shared actions at 2 100:attackRelease,Bow Release", "shared states at 3 100")
}

func TestAnUnknownEnemyDoesNotHoldBackTheOthers(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	for range sharedActorMessageBurst {
		f.send(p[0], actorInfo(1, 0x100))
	}
	if err := f.hub.Handle(p[0], actorInfo(1, 0x999)); !errors.Is(err, ErrRateLimited) {
		t.Fatalf("info past the burst: %v, want %v", err, ErrRateLimited)
	}
	f.drain(p...)
	f.send(p[0], actorStatesAt(1, 1, 70, 0x999, 0x100))
	both := actorActions(1, 1, 0x999, "attackStart")
	batch := both.GetSharedActorActions()
	batch.Actors = append(batch.Actors, &pb.SharedActorGraphEvents{Id: 0x100, Events: []string{"attackStop"}})
	f.send(p[0], both)
	expect(t, f.enemyLines(p[1]), "shared states at 1 100", "shared actions at 1 100:attackStop")
	// A batch of unknown enemies alone neither reaches a member nor replaces a queued one.
	f.send(p[0], actorStatesAt(1, 2, 80, 0x100))
	f.send(p[0], actorStatesAt(1, 3, 80, 0x999))
	f.send(p[0], actorActions(1, 3, 0x999, "attackStart"))
	expect(t, f.enemyLines(p[1]), "shared states at 2 100")
}

func TestRemovalIsRelayedAndForgotten(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.drain(p...)
	f.send(p[0], actorRemove(1, 0x100))
	f.send(p[0], actorRemove(1, 0x100))
	expect(t, f.enemyLines(p[1]), "shared remove 100 epoch 1")
	f.send(p[0], actorStatesAt(1, 1, 50, 0x100))
	expect(t, f.enemyLines(p[1]))
}

func TestRosterIsLimited(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	for id := range uint32(64) {
		f.send(p[0], actorInfo(1, 0x100+id))
	}
	f.reject(p[0], actorInfo(1, 0x999), ErrTooManySharedActors)
	// A known enemy's new info is still accepted.
	f.send(p[0], actorInfo(1, 0x100))
}

func TestLeavingThePartyEndsSharing(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100, 200)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.send(p[1], partyLeave())
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 0")
	expect(t, f.enemyLines(p[0]))
	f.send(p[2], partyLeave())
	expect(t, f.enemyLines(p[2]), "shared enemies of 1 epoch 0")
	expect(t, f.enemyLines(p[0]), "shared enemies audience 0")
}

func TestLeaderDisconnectEndsTheMembersScope(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 100, 200)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.hub.Disconnect(p[0])
	expect(t, f.enemyLines(p[1]), "shared enemies of 1 epoch 0")
	expect(t, f.enemyLines(p[2]), "shared enemies of 1 epoch 0")
}

func TestMemberHitOnAnEnemyReachesTheLeader(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.drain(p...)
	f.send(p[1], enemyTargetHit(1, 0x100, 500))
	expect(t, *rejected, HitEnemyUnplaced)
	f.send(p[0], actorStatesAt(1, 1, 300, 0x100))
	f.send(p[1], enemyTargetHit(2, 0x100, 500))
	f.send(p[1], enemyTargetHit(3, 0x999, 500))
	expect(t, f.enemyLines(p[0]), "hit 2 from 2 melee 500 on enemy 100")
	expect(t, *rejected, HitEnemyUnplaced, HitUnknownTarget)
	// Melee reach is 400 plus 200 of checkpoint slack.
	f.send(p[0], actorStatesAt(1, 2, 800, 0x100))
	f.send(p[1], enemyTargetHit(4, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitEnemyUnplaced, HitUnknownTarget, HitOutOfReach)
}

func TestAFlyingEnemyReachesFartherBothWays(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	dragon := actorInfo(1, 0x100)
	dragon.GetSharedActorInfo().Flies = true
	f.send(p[0], dragon)
	f.send(p[0], actorInfo(1, 0x200))
	// Melee reach is 400 plus 200 of checkpoint slack, and a flying enemy adds 600.
	f.send(p[0], actorStatesAt(1, 1, 1200, 0x100, 0x200))
	f.drain(p...)
	f.send(p[1], enemyTargetHit(1, 0x100, 500))
	f.send(p[1], enemyTargetHit(2, 0x200, 500))
	expect(t, f.enemyLines(p[0]), "hit 1 from 2 melee 500 on enemy 100")
	f.send(p[0], enemyAttackerHit(1, 2, 0x100, 300))
	f.send(p[0], enemyAttackerHit(2, 2, 0x200, 300))
	expect(t, f.enemyLines(p[1]), "hit 1 from 1 melee 300 by enemy 100")
	f.send(p[0], actorStatesAt(1, 2, 1400, 0x100))
	f.send(p[1], enemyTargetHit(3, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitOutOfReach, HitOutOfReach, HitOutOfReach)
}

func TestMemberOutsideTheScopeCannotHitEnemies(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 20000, 0x100))
	f.drain(p...)
	f.send(p[2], enemyTargetHit(1, 0x100, 500))
	expect(t, f.enemyLines(p[0]))
	expect(t, *rejected, HitNotInScope)
}

func TestEnemyHitOnAMemberReachesTheMember(t *testing.T) {
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100, 20000)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 150, 0x100))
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
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 150, 0x100))
	for sequence := range uint32(sharedActorHitBurst + 1) {
		f.send(p[0], enemyAttackerHit(sequence+1, 2, 0x100, 300))
	}
	expect(t, *rejected, HitRateLimited)
}

func companionHit(sequence, companion, enemy uint32) *pb.ClientMessage {
	m := enemyTargetHit(sequence, enemy, 500)
	m.GetHit().AttackerCompanionId = companion
	return m
}

func enemyHitOnCompanion(sequence uint32, owner uint64, enemy, companion uint32) *pb.ClientMessage {
	m := enemyAttackerHit(sequence, owner, enemy, 300)
	m.GetHit().TargetCompanionId = companion
	return m
}

// companionParty is an enemyParty of a leader and a member near each other, whose enemies are epoch
// 1, the leader's companions 2, and the member's 3.
func companionParty(t *testing.T) (*fixture, []uint32, *rejections) {
	f, p, rejected := enemyParty(t, DefaultSharing(), 0, 100)
	f.hub.UpdateInterest()
	f.drain(p...)
	return f, p, rejected
}

func TestEveryMemberSharesItsCompanionsWithThoseNearIt(t *testing.T) {
	f, p, _ := enemyParty(t, DefaultSharing(), 0, 12000, 20000)
	f.send(p[0], sharingEnemies(false))
	// The second is near both others, who are not near each other.
	expect(t, f.sharedLines(p[0]), "shared companions audience 1", "shared companions of 2 epoch 2")
	expect(t, f.sharedLines(p[1]), "shared companions of 1 epoch 1", "shared companions audience 2",
		"shared companions of 3 epoch 3")
	expect(t, f.sharedLines(p[2]), "shared companions of 2 epoch 2", "shared companions audience 3")
	f.send(p[1], actorInfo(2, 0x100))
	expect(t, f.sharedLines(p[0]), "shared info 100 epoch 2")
	expect(t, f.sharedLines(p[2]), "shared info 100 epoch 2")
	f.send(p[0], actorInfo(1, 0x200))
	expect(t, f.sharedLines(p[1]), "shared info 200 epoch 1")
	expect(t, f.sharedLines(p[2]))
}

func TestCompanionsAreSharedWithoutEnemySharing(t *testing.T) {
	f, p, _ := enemyParty(t, SharingOptions{Distance: 12288}, 0, 100)
	f.hub.UpdateInterest()
	expect(t, f.sharedLines(p[0]), "shared companions audience 1", "shared companions of 2 epoch 2")
	expect(t, f.sharedLines(p[1]), "shared companions of 1 epoch 1", "shared companions audience 2")
}

func TestCompanionRosterIsLimited(t *testing.T) {
	f, p, _ := companionParty(t)
	for id := range uint32(16) {
		f.send(p[1], actorInfo(3, 0x100+id))
	}
	f.reject(p[1], actorInfo(3, 0x999), ErrTooManySharedActors)
	// The leader's enemies have a limit of their own.
	for id := range uint32(17) {
		f.send(p[0], actorInfo(1, 0x200+id))
	}
}

func TestStatesOfOneRosterDoNotReplaceTheOthers(t *testing.T) {
	f, p, _ := companionParty(t)
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorInfo(2, 0x200))
	f.drain(p...)
	f.send(p[0], actorStatesAt(1, 1, 50, 0x100))
	f.send(p[0], actorStatesAt(2, 1, 50, 0x200))
	f.send(p[0], actorStatesAt(2, 2, 50, 0x200))
	expect(t, f.sharedLines(p[1]), "shared states at 1 100", "shared states at 2 200")
}

func TestAMembersCompanionHitsTheLeadersEnemy(t *testing.T) {
	f, p, rejected := companionParty(t)
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 3000, 0x100))
	f.send(p[1], companionHit(1, 0x300, 0x100))
	f.send(p[1], actorInfo(3, 0x300))
	f.send(p[1], companionHit(2, 0x300, 0x100))
	expect(t, *rejected, HitUnknownCompanion, HitCompanionUnplaced)
	// The companion's place counts, not its owner's.
	f.send(p[1], actorStatesAt(3, 1, 2900, 0x300))
	f.drain(p...)
	f.send(p[1], companionHit(3, 0x300, 0x100))
	f.send(p[1], enemyTargetHit(4, 0x100, 500))
	expect(t, f.sharedLines(p[0]), "hit 3 from 2 melee 500 on enemy 100 by companion 300")
	expect(t, *rejected, HitUnknownCompanion, HitCompanionUnplaced, HitOutOfReach)
}

func TestTheLeadersEnemyHitsAMembersCompanion(t *testing.T) {
	f, p, rejected := companionParty(t)
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 3000, 0x100))
	f.send(p[1], actorInfo(3, 0x300))
	f.send(p[1], actorStatesAt(3, 1, 2900, 0x300))
	f.drain(p...)
	f.send(p[0], enemyHitOnCompanion(1, 2, 0x100, 0x300))
	expect(t, f.sharedLines(p[1]), "hit 1 from 1 melee 300 by enemy 100 on companion 300")
	f.send(p[0], enemyHitOnCompanion(2, 2, 0x100, 0x999))
	// A member has no enemies to hit another's companion with.
	f.send(p[1], enemyHitOnCompanion(1, 1, 0x100, 0x300))
	expect(t, f.sharedLines(p[1]))
	expect(t, *rejected, HitUnknownCompanion, HitNotInScope)
}

func TestCompanionHitsHaveTheirOwnRates(t *testing.T) {
	f, p, rejected := companionParty(t)
	f.send(p[0], actorInfo(1, 0x100))
	f.send(p[0], actorStatesAt(1, 1, 100, 0x100))
	f.send(p[1], actorInfo(3, 0x300))
	f.send(p[1], actorStatesAt(3, 1, 100, 0x300))
	var fromMember, fromLeader uint32
	for range uint32(sharedActorHitBurst + 1) {
		fromMember++
		f.send(p[1], companionHit(fromMember, 0x300, 0x100))
		fromLeader++
		f.send(p[0], enemyHitOnCompanion(fromLeader, 2, 0x100, 0x300))
	}
	expect(t, *rejected, HitRateLimited, HitRateLimited)
	f.drain(p...)
	f.send(p[1], enemyTargetHit(fromMember+1, 0x100, 500))
	f.send(p[0], enemyAttackerHit(fromLeader+1, 2, 0x100, 300))
	expect(t, f.sharedLines(p[0]), "hit 34 from 2 melee 500 on enemy 100")
	expect(t, f.sharedLines(p[1]), "hit 34 from 1 melee 300 by enemy 100")
}

func TestCompanionsWithoutEnemySharingTradeNoHits(t *testing.T) {
	f, p, rejected := companionParty(t)
	f.send(p[1], actorInfo(3, 0x300))
	f.send(p[1], actorStatesAt(3, 1, 100, 0x300))
	f.send(p[0], sharingEnemies(false))
	f.drain(p...)
	f.send(p[1], companionHit(1, 0x300, 0x100))
	f.send(p[0], enemyHitOnCompanion(1, 2, 0x100, 0x300))
	expect(t, f.sharedLines(p[0]))
	expect(t, f.sharedLines(p[1]))
	expect(t, *rejected, HitNotInScope, HitNotInScope)
}

func TestADisconnectedMembersCompanionsLeaveTheOthersScopes(t *testing.T) {
	f, p, _ := enemyParty(t, SharingOptions{Distance: 12288}, 0, 100, 200)
	f.hub.UpdateInterest()
	f.drain(p...)
	f.hub.Disconnect(p[2])
	expect(t, f.sharedLines(p[0]), "shared companions of 3 epoch 0")
	expect(t, f.sharedLines(p[1]), "shared companions of 3 epoch 0")
	f.send(p[1], partyLeave())
	expect(t, slices.DeleteFunc(f.sharedLines(p[1]), func(line string) bool {
		return line != "shared companions of 1 epoch 0" && line != "shared companions audience 0"
	}), "shared companions of 1 epoch 0", "shared companions audience 0")
}
