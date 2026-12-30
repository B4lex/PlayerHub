package hub

import (
	"fmt"
	"math"
	"strings"
	"testing"
	"time"

	"playerhub/server/internal/clock"
	"playerhub/server/internal/delivery"
	"playerhub/server/internal/wire/pb"
)

// partySettings keeps the other defaults: shared time, enemies, and mechanisms on, shared weather
// off.
func partySettings(friendlyFire bool) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{
		PartySettings: &pb.PartySettings{FriendlyFire: friendlyFire, SharedTime: true, SharedEnemies: true, SharedMechanisms: true,
			EnemyHealth: defaultEnemyHealth}}}
}

func hitMessage(sequence uint32, target uint64, kind pb.HitKind, physical uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: &pb.Hit{Sequence: sequence,
		SessionId: target, Kind: kind, Physical: physical}}}
}

func melee(sequence uint32, target uint64, physical uint32) *pb.ClientMessage {
	return hitMessage(sequence, target, pb.HitKind_HIT_KIND_MELEE, physical)
}

// describeHit names the attacker's session, the physical share, the flags when set, the
// effects' amounts, and the age when set.
func describeHit(h *pb.Hit) string {
	s := fmt.Sprintf("hit %d from %d %s %d", h.Sequence, h.GetSessionId(),
		strings.ToLower(strings.TrimPrefix(h.Kind.String(), "HIT_KIND_")), h.Physical)
	if h.Flags != 0 {
		s += fmt.Sprintf(" flags %d", h.Flags)
	}
	for _, e := range h.Effects {
		s += fmt.Sprintf(" %s %d", strings.ToLower(strings.TrimPrefix(e.Type.String(), "HIT_EFFECT_TYPE_")), e.Amount)
	}
	for _, i := range h.Items {
		kind := "enchantment"
		if i.Poison {
			kind = "poison"
		}
		if i.Item != nil {
			s += fmt.Sprintf(" %s %s|%X", kind, i.Item.Plugin, i.Item.FormId)
		} else {
			s += " " + kind
			for _, e := range i.Effects {
				s += fmt.Sprintf(" %X %g/%d", e.Effect.FormId, e.Magnitude, e.Duration)
			}
		}
	}
	if h.TargetEnemyId != 0 {
		s += fmt.Sprintf(" on enemy %x", h.TargetEnemyId)
	}
	if h.AttackerEnemyId != 0 {
		s += fmt.Sprintf(" by enemy %x", h.AttackerEnemyId)
	}
	if h.TargetCompanionId != 0 {
		s += fmt.Sprintf(" on companion %x", h.TargetCompanionId)
	}
	if h.AttackerCompanionId != 0 {
		s += fmt.Sprintf(" by companion %x", h.AttackerCompanionId)
	}
	if h.AgeMs != 0 {
		s += fmt.Sprintf(" age %d", h.AgeMs)
	}
	return s
}

type rejections []string

func (r *rejections) note(reason string) { *r = append(*r, reason) }

// combatants forms a party of two placed 100 units apart with friendly fire on, and collects the
// hub's hit rejections.
func combatants(t *testing.T, options CombatOptions) (*fixture, []uint32, *rejections) {
	c := clock.NewFake()
	rejected := &rejections{}
	f := &fixture{t: t, clock: c, boxes: make(map[uint32]*delivery.Outbox),
		hub: New(Options{Clock: c, Combat: options, OnHitRejected: rejected.note})}
	p := []uint32{f.connectAs("Lydia"), f.connectAs("Serana")}
	f.join(1, p[0], p[1])
	f.placeAt(p[0], 1, 0)
	f.placeAt(p[1], 1, 100)
	f.drain(p...)
	return f, p, rejected
}

func TestNewPartyStartsWithFriendlyFireOn(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p[0])
	expect(t, f.received(p[1]), "party invite 1 1>2", "party close 1 ACCEPTED", "party 1 leader 1 1:1 2:2 joined 2")
}

func TestOnlyTheLeaderSetsFriendlyFire(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.reject(p[2], partySettings(true), ErrNotInParty)
	f.reject(p[1], partySettings(true), ErrNotPartyLeader)
	f.send(p[0], partySettings(false))
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 2:2 ff-off")
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off")
	f.send(p[0], partySettings(false))
	expect(t, f.received(p[1]))
	f.send(p[0], partySettings(true))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2")
}

func TestServerWithoutPartyDamageReportsItUnavailable(t *testing.T) {
	options := DefaultCombat()
	options.PartyDamage = false
	f, p, rejected := combatants(t, options)
	f.reject(p[0], partySettings(true), ErrFriendlyFireUnavailable)
	f.send(p[0], melee(1, 2, 500))
	expect(t, f.received(p[1]))
	expect(t, *rejected, HitFriendlyFireOff)
	f.send(p[1], partyLeave())
	f.drain(p...)
	f.join(2, p[0], p[1])
	expect(t, f.received(p[1]), "party invite 2 1>2", "party close 2 ACCEPTED",
		"party 2 leader 1 1:1 2:2 joined 2 ff-unavailable")
}

func TestHitReachesTheTargetFromTheAttacker(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	hit := melee(1, 2, 2500)
	hit.GetHit().Flags = uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK | pb.HitFlag_HIT_FLAG_SNEAK)
	hit.GetHit().Effects = []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FIRE, Amount: 300}}
	f.send(p[0], hit)
	expect(t, f.received(p[1]), "hit 1 from 1 melee 2500 flags 1 fire 300")
	expect(t, f.received(p[0]))
	expect(t, *rejected)
}

func TestHitCarriesItsWeaponItemsUnscaled(t *testing.T) {
	options := DefaultCombat()
	options.PvP = Curve{Scale: 2, Exponent: 1, Pivot: 0.1, Cap: 10}
	f, p, _ := combatants(t, options)
	hit := melee(1, 2, 1000)
	hit.GetHit().Items = []*pb.HitItem{{Item: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1C4F1}},
		{Poison: true, Effects: []*pb.ItemEffect{{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x73F30},
			Magnitude: 1, Duration: 10}}}}
	f.send(p[0], hit)
	expect(t, f.received(p[1]), "hit 1 from 1 melee 2000 enchantment Skyrim.esm|1C4F1 poison 73F30 1/10")
}

func TestHitAgeIsTheAttackersOneWayLatencyAndItsWait(t *testing.T) {
	f, p, _ := combatants(t, DefaultCombat())
	f.hub.SetLatency(p[0], 80*time.Millisecond)
	if err := f.hub.HandleReceived(p[0], melee(1, 2, 100), f.clock.Now().Add(-5*time.Millisecond)); err != nil {
		t.Fatal(err)
	}
	expect(t, f.received(p[1]), "hit 1 from 1 melee 100 age 45")
}

func TestHitsThatMayNotLand(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	outsider := f.connectAs("Aela")
	f.placeAt(outsider, 1, 50)
	f.drain(outsider)
	f.send(p[0], melee(1, 2, 100))
	f.send(p[0], melee(1, 2, 100))
	f.send(p[0], melee(4, 99, 100))
	f.send(p[0], melee(5, 1, 100))
	f.send(p[0], melee(6, 3, 100))
	f.send(outsider, melee(1, 1, 100))
	expect(t, f.received(p[1]), "roster +3 Aela", "enter 3 state 1", "hit 1 from 1 melee 100")
	expect(t, f.received(p[0]), "roster +3 Aela", "enter 3 state 1")
	expect(t, *rejected, HitStaleSequence, HitUnknownTarget, HitSelf, HitNotInParty, HitNotInParty)
}

func TestHitNeedsFriendlyFireOn(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	f.send(p[0], partySettings(false))
	f.drain(p...)
	f.send(p[1], melee(1, 1, 100))
	expect(t, f.received(p[0]))
	expect(t, *rejected, HitFriendlyFireOff)
}

func TestHitNeedsBothPlayersInOneSpaceWithinReach(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	// 400 reach + 800 units/s × 0.25 s of checkpoint slack.
	f.send(p[1], checkpointAt(2, 600))
	f.send(p[0], melee(1, 2, 100))
	f.send(p[1], checkpointAt(3, 601))
	f.send(p[0], melee(2, 2, 100))
	f.send(p[0], hitMessage(3, 2, pb.HitKind_HIT_KIND_ARROW, 100))
	f.send(p[1], interior(2, 7))
	f.send(p[1], checkpointAt(4, 0))
	f.send(p[0], hitMessage(4, 2, pb.HitKind_HIT_KIND_ARROW, 100))
	f.send(p[1], exit())
	f.send(p[0], melee(5, 2, 100))
	// The party is told of the target's new location, then of none.
	expect(t, f.received(p[1]), "hit 1 from 1 melee 100", "hit 3 from 1 arrow 100", "party 1 leader 1 1:1 2:2",
		"leave 1 VIEWER_UNPLACED", "party 1 leader 1 1:1 2:2")
	expect(t, *rejected, HitOutOfReach, HitOtherSpace, HitNotPlaced)
}

func TestLatencyWidensReach(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	f.send(p[1], checkpointAt(2, 760))
	f.send(p[0], melee(1, 2, 100))
	f.hub.SetLatency(p[0], 200*time.Millisecond)
	f.hub.SetLatency(p[1], 200*time.Millisecond)
	f.send(p[0], melee(2, 2, 100))
	expect(t, f.received(p[1]), "hit 2 from 1 melee 100 age 100")
	expect(t, *rejected, HitOutOfReach)
}

func TestHitRatesArePerKind(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	sequence := uint32(0)
	send := func(kind pb.HitKind, n int) {
		for range n {
			sequence++
			f.send(p[0], hitMessage(sequence, 2, kind, 100))
		}
	}
	send(pb.HitKind_HIT_KIND_MELEE, 6)
	send(pb.HitKind_HIT_KIND_BASH, 1)
	send(pb.HitKind_HIT_KIND_ARROW, 4)
	if got := len(f.received(p[1])); got != 9 {
		t.Fatalf("%d hits relayed, want 6 melee and 3 arrows", got)
	}
	expect(t, *rejected, HitRateLimited, HitRateLimited)
	f.clock.Advance(0.25)
	send(pb.HitKind_HIT_KIND_BASH, 1)
	expect(t, f.received(p[1]), "hit 12 from 1 bash 100")
}

func spell(sequence uint32, target uint64, amount uint32) *pb.ClientMessage {
	hit := hitMessage(sequence, target, pb.HitKind_HIT_KIND_SPELL, 0)
	hit.GetHit().Effects = []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FIRE, Amount: amount}}
	return hit
}

func TestSpellHitsHaveTheirOwnRateAndReach(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	for sequence := range uint32(11) {
		f.send(p[0], spell(sequence+1, 2, 100))
	}
	f.send(p[0], melee(12, 2, 100))
	if got := len(f.received(p[1])); got != 11 {
		t.Fatalf("%d hits relayed, want 10 spells and 1 melee", got)
	}
	expect(t, *rejected, HitRateLimited)
	f.clock.Advance(1)
	// 10000 reach + 800 units/s × 0.25 s of checkpoint slack.
	f.send(p[1], checkpointAt(2, 10150))
	f.send(p[0], spell(13, 2, 100))
	f.send(p[1], checkpointAt(3, 10250))
	f.send(p[0], spell(14, 2, 100))
	expect(t, f.received(p[1]), "hit 13 from 1 spell 0 fire 100")
	expect(t, *rejected, HitRateLimited, HitOutOfReach)
}

func heal(sequence uint32, target uint64, amount uint32) *pb.ClientMessage {
	hit := hitMessage(sequence, target, pb.HitKind_HIT_KIND_HEAL, 0)
	hit.GetHit().Effects = []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH, Amount: amount}}
	return hit
}

func TestHealLandsWithoutFriendlyFireOrCurve(t *testing.T) {
	options := DefaultCombat()
	options.PvP = Curve{Scale: 2, Exponent: 0.5, Pivot: 0.1, Cap: 0.5}
	f, p, rejected := combatants(t, options)
	f.send(p[0], partySettings(false))
	f.drain(p...)
	f.send(p[1], heal(1, 1, 8000))
	f.send(p[1], spell(2, 1, 100))
	expect(t, f.received(p[0]), "hit 1 from 2 heal 0 health 8000")
	expect(t, *rejected, HitFriendlyFireOff)
}

func TestHealStaysWithinTheParty(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	outsider := f.connectAs("Aela")
	f.placeAt(outsider, 1, 50)
	f.drain(append(p, outsider)...)
	f.send(outsider, heal(1, 1, 100))
	f.send(p[0], heal(1, 3, 100))
	expect(t, f.received(p[0]))
	expect(t, f.received(outsider))
	expect(t, *rejected, HitNotInParty, HitNotInParty)
}

func TestHealsShareTheSpellRate(t *testing.T) {
	f, p, rejected := combatants(t, DefaultCombat())
	for sequence := range uint32(10) {
		f.send(p[0], spell(sequence+1, 2, 100))
	}
	f.send(p[0], heal(11, 2, 100))
	if got := len(f.received(p[1])); got != 10 {
		t.Fatalf("%d hits relayed, want 10 spells", got)
	}
	expect(t, *rejected, HitRateLimited)
}

func TestCurveScalesTheWholeHit(t *testing.T) {
	options := DefaultCombat()
	options.PvP = Curve{Scale: 2, Exponent: 0.5, Pivot: 0.1, Cap: 0.5}
	f, p, _ := combatants(t, options)
	// 0.4 of a reference health: 2 × 0.1 × (0.4 / 0.1)^0.5 = 0.4, unchanged in total.
	hit := melee(1, 2, 3000)
	hit.GetHit().Effects = []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FROST, Amount: 1000}}
	f.send(p[0], hit)
	// 0.025: 2 × 0.1 × 0.5 = 0.1.
	f.send(p[0], melee(2, 2, 250))
	// 4: capped at 0.5.
	f.send(p[0], melee(3, 2, 40000))
	expect(t, f.received(p[1]), "hit 1 from 1 melee 3000 frost 1000", "hit 2 from 1 melee 1000",
		"hit 3 from 1 melee 5000")
}

func TestCurve(t *testing.T) {
	for _, c := range []struct {
		curve       Curve
		share, want float64
	}{
		{Curve{Scale: 1, Exponent: 1, Pivot: 0.1, Cap: 1}, 0.3, 0.3},
		{Curve{Scale: 0.5, Exponent: 1, Pivot: 0.1, Cap: 1}, 0.3, 0.15},
		{Curve{Scale: 1, Exponent: 0.5, Pivot: 0.1, Cap: 10}, 0.4, 0.2},
		{Curve{Scale: 1, Exponent: 0.5, Pivot: 0.1, Cap: 10}, 0.1, 0.1},
		{Curve{Scale: 1, Exponent: 1, Pivot: 0.1, Cap: 0.2}, 0.3, 0.2},
		{Curve{Scale: 1, Exponent: 0.5, Pivot: 0.1, Cap: 1}, 0, 0},
	} {
		if got := c.curve.Apply(c.share); math.Abs(got-c.want) > 1e-9 {
			t.Errorf("%+v at %v: got %v, want %v", c.curve, c.share, got, c.want)
		}
	}
}
