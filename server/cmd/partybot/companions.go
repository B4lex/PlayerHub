package main

import (
	"fmt"
	"math"
	"slices"
	"strconv"
	"strings"
	"time"

	"playerhub/server/internal/testbot"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

const (
	// Companions follow the bot in a ring this far out.
	companionRingRadius = 180.0
	// They run once this far behind their place, and are placed there at once beyond the last.
	companionRunDistance  = 250.0
	companionJumpDistance = 3000.0
	// They attack the leader's nearest live enemy within this distance of the bot.
	companionEngageDistance = 2000.0
	companionAttackSeconds  = 1.6
	companionHitDelay       = 0.5
	// A dead one is removed and comes back new after this long.
	companionCorpseSeconds = 10.0
	// A basic attack takes a twentieth of the reference health at the enemy's level.
	companionHitShare = validate.HitShareScale / 20
	firstCompanionID  = 0xFF0C0001
)

type companionKind struct {
	name       string
	base, race *pb.FormRef
	level      uint32
	summoned   bool
	equipment  func() *pb.Equipment
	walk, run  float64
	reach      float64
	attack     string
}

// Skyrim.esm's EncAtronachFlame, EncSummonFamiliar, and HousecarlWhiterun.
var companionKinds = []*companionKind{
	{name: "flame atronach", base: skyrimForm(0x23AA6), race: skyrimForm(0x131F5), level: 12, summoned: true,
		walk: 100, run: 350, reach: 140, attack: "attackStart_R1"},
	{name: "familiar", base: skyrimForm(0x640B5), race: skyrimForm(0x1320A), level: 4, summoned: true,
		walk: 110, run: 420, reach: 110, attack: "attackStart_Attack2"},
	{name: "housecarl", base: skyrimForm(0xA2C8E), race: skyrimForm(0x13746), level: 10, equipment: banditEquipment,
		walk: 90, run: 340, reach: 130, attack: "attackStart"},
}

type scriptedCompanion struct {
	id      uint32
	kind    *companionKind
	slot    int
	pos     testbot.Vec
	heading float64
	// As its graph's Speed; it always faces where it walks.
	speed float64
	// Per mille of the maximum.
	health float64
	// The leader's enemy it attacks, or 0.
	enemy uint32
	// Seconds since its attack started, or since it died.
	elapsed   float64
	attacking bool
	hitSent   bool
	moving    bool
	infoDue   bool
	events    []string
}

// botCompanions is what the bot shares with the members near it, as leader or member.
type botCompanions struct {
	list    []*scriptedCompanion
	nextID  uint32
	epoch   uint32
	attack  bool
	removed []uint32
}

// companionWatch is what the bot receives of one member's companions.
type companionWatch struct {
	epoch  uint32
	roster map[uint32]*pb.SharedActorInfo
}

func newBotCompanions() botCompanions {
	return botCompanions{nextID: firstCompanionID, attack: true}
}

func (b *bot) companionsCommand(args []string) {
	c := &b.companions
	if len(args) == 0 {
		b.describeCompanions()
		return
	}
	if args[0] == "attack" {
		on, ok := testbot.ParseSwitch(args[1:], 0)
		if !ok {
			b.say("usage: companions attack on|off")
			return
		}
		c.attack = on
		b.say("companions attack %s", testbot.OnOff(on))
		return
	}
	n, err := strconv.Atoi(args[0])
	if err != nil || len(args) != 1 || n < 0 || n > validate.MaximumCompanions {
		b.say("usage: companions <0..%d> | companions attack on|off", validate.MaximumCompanions)
		return
	}
	for len(c.list) > n {
		last := c.list[len(c.list)-1]
		c.removed = append(c.removed, last.id)
		c.list = c.list[:len(c.list)-1]
	}
	for len(c.list) < n {
		c.list = append(c.list, b.spawnCompanion(len(c.list)))
	}
	b.say("shares %d companions", n)
	if n != 0 && b.party.id == 0 {
		b.say("they are sent once a party member is near the bot")
	}
}

func (b *bot) spawnCompanion(slot int) *scriptedCompanion {
	c := &b.companions
	companion := &scriptedCompanion{id: c.nextID, kind: companionKinds[slot%len(companionKinds)], slot: slot,
		pos: b.companionPlace(slot), health: 1000, infoDue: true}
	c.nextID++
	return companion
}

// companionPlace is a companion's place in the ring around the bot.
func (b *bot) companionPlace(slot int) testbot.Vec {
	angle := b.heading + math.Pi + (float64(slot)-float64(len(b.companions.list)-1)/2)*math.Pi/8
	return testbot.Vec{X: b.pos.X + math.Sin(angle)*companionRingRadius, Y: b.pos.Y + math.Cos(angle)*companionRingRadius, Z: b.pos.Z}
}

func (b *bot) companionName(c *scriptedCompanion) string {
	return fmt.Sprintf("%s %08X", c.kind.name, c.id)
}

func (b *bot) tickCompanions(now time.Time, dt float64) {
	c := &b.companions
	if len(c.list) == 0 && len(c.removed) == 0 || !b.placed {
		return
	}
	for _, companion := range c.list {
		b.advanceCompanion(companion, dt)
	}
	if c.epoch == 0 {
		c.removed = c.removed[:0]
		for _, companion := range c.list {
			companion.events, companion.infoDue = nil, true
		}
		return
	}
	b.sendCompanions(now)
}

func (c *scriptedCompanion) event(name string) {
	if len(c.events) < validate.MaximumSharedActorGraphEvents {
		c.events = append(c.events, name)
	}
}

// moveTo steps toward a point at a speed that catches up, and returns the distance left.
func (c *scriptedCompanion) moveTo(p testbot.Vec, stop, dt float64) float64 {
	dx, dy := p.X-c.pos.X, p.Y-c.pos.Y
	d := math.Hypot(dx, dy)
	moving := d > stop
	if moving != c.moving {
		c.moving = moving
		c.event(map[bool]string{true: "moveStart", false: "moveStop"}[moving])
	}
	if !moving {
		c.pos.Z = p.Z
		return d
	}
	speed := c.kind.walk
	if d > companionRunDistance || c.enemy != 0 {
		speed = c.kind.run
	}
	step := min(speed*dt, d-stop)
	if d > companionJumpDistance {
		step = d - stop
	}
	c.pos = testbot.Vec{X: c.pos.X + dx/d*step, Y: c.pos.Y + dy/d*step, Z: p.Z}
	c.heading, c.speed = math.Atan2(dx, dy), min(speed, step/dt)
	return d - step
}

// advanceCompanion follows the bot, or as a member's companion attacks the leader's nearest enemy.
func (b *bot) advanceCompanion(c *scriptedCompanion, dt float64) {
	c.elapsed += dt
	c.speed = 0
	if c.health <= 0 {
		if c.elapsed >= companionCorpseSeconds {
			b.companions.removed = append(b.companions.removed, c.id)
			*c = *b.spawnCompanion(c.slot)
		}
		return
	}
	w := &b.enemyWatch
	if !c.attacking {
		c.enemy = 0
		if id, distance := w.nearestLive(b.pos); b.companions.attack && w.epoch != 0 && !w.paused &&
			distance <= companionEngageDistance {
			c.enemy = id
		}
	}
	if c.enemy == 0 {
		c.moveTo(b.companionPlace(c.slot), 20, dt)
		return
	}
	at := w.positions[c.enemy]
	if !c.attacking {
		if c.moveTo(at, c.kind.reach*0.8, dt) <= c.kind.reach*0.8 {
			c.attacking, c.hitSent, c.elapsed = true, false, 0
			c.event(c.kind.attack)
		}
		return
	}
	c.heading = math.Atan2(at.X-c.pos.X, at.Y-c.pos.Y)
	if !c.hitSent && c.elapsed >= companionHitDelay {
		c.hitSent = true
		if !w.dead[c.enemy] && math.Hypot(at.X-c.pos.X, at.Y-c.pos.Y) <= c.kind.reach+60 {
			b.companionHits(c)
		}
	}
	if c.elapsed >= companionAttackSeconds {
		c.attacking = false
	}
}

func (b *bot) companionHits(c *scriptedCompanion) {
	if b.companions.epoch == 0 {
		return
	}
	b.hitSequence++
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: &pb.Hit{Sequence: b.hitSequence,
		TargetEnemyId: c.enemy, AttackerCompanionId: c.id, Kind: pb.HitKind_HIT_KIND_MELEE,
		Physical: companionHitShare}}})
	b.say("%s hits the leader's enemy %08X", b.companionName(c), c.enemy)
}

func (b *bot) sendCompanions(now time.Time) {
	c := &b.companions
	for _, id := range c.removed {
		b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorRemove{
			SharedActorRemove: &pb.SharedActorRemove{Epoch: c.epoch, Id: id}}})
	}
	c.removed = c.removed[:0]
	states := &pb.SharedActorStates{Epoch: c.epoch, Time: wire.SampleTime(now)}
	actions := &pb.SharedActorActions{Epoch: c.epoch, Time: states.Time}
	for _, companion := range c.list {
		k := companion.kind
		if companion.infoDue {
			info := &pb.SharedActorInfo{Epoch: c.epoch, Id: companion.id, Base: k.base, Race: k.race, Level: k.level,
				Scale: 1, Summoned: k.summoned, Equipment: &pb.Equipment{Revision: 1}}
			if k.equipment != nil {
				info.Equipment = k.equipment()
			}
			b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorInfo{SharedActorInfo: info}})
			companion.infoDue = false
		}
		at := wire.Quantize(wire.Sample{X: companion.pos.X, Y: companion.pos.Y, Z: companion.pos.Z,
			Heading: companion.heading, Speed: companion.speed}, 0)
		state := &pb.SharedActorState{Id: companion.id, X: at.GetX(), Y: at.GetY(), Z: at.GetZ(),
			Heading: at.GetHeading(), Health: uint32(math.Ceil(companion.health)), Speed: at.GetSpeed()}
		switch {
		case companion.health <= 0:
			state.Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DEAD)
		case companion.enemy != 0:
			state.Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_IN_COMBAT |
				pb.SharedActorFlag_SHARED_ACTOR_FLAG_WEAPON_DRAWN)
		}
		states.Actors = append(states.Actors, state)
		if len(companion.events) != 0 {
			actions.Actors = append(actions.Actors,
				&pb.SharedActorGraphEvents{Id: companion.id, Events: companion.events})
			companion.events = nil
		}
	}
	if len(states.Actors) == 0 {
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorStates{SharedActorStates: states}})
	if len(actions.Actors) != 0 {
		b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorActions{SharedActorActions: actions}})
	}
}

// companionHitTaken applies the leader's enemy's hit on one of the bot's companions, each of which
// has the reference health at the enemy's level.
func (b *bot) companionHitTaken(h *pb.Hit) {
	attacker := fmt.Sprintf("%s's enemy %08X", b.sessionName(h.GetSessionId(), &b.party), h.GetAttackerEnemyId())
	index := slices.IndexFunc(b.companions.list,
		func(c *scriptedCompanion) bool { return c.id == h.GetTargetCompanionId() })
	if index < 0 || b.companions.list[index].health <= 0 {
		b.say("%s hit companion %08X, which is dead or gone", attacker, h.GetTargetCompanionId())
		return
	}
	c := b.companions.list[index]
	damage := float64(h.GetPhysical())
	for _, effect := range h.GetEffects() {
		damage += float64(effect.GetAmount())
	}
	damage = damage * validate.MaximumSharedActorHealth / validate.HitShareScale
	c.health = max(0, c.health-damage)
	line := fmt.Sprintf("%s hit %s: %s %.0f‰, health %.0f‰", attacker, b.companionName(c),
		enumName(h.GetKind().String(), "HIT_KIND_"), damage, c.health)
	if c.health <= 0 {
		c.elapsed, c.attacking, c.moving, c.enemy = 0, false, false, 0
		line += ", dead"
	}
	b.say("%s, age %d ms", line, h.GetAgeMs())
}

// receiveCompanionAudience starts sharing for a new epoch, the whole roster again, or stops it at 0.
func (b *bot) receiveCompanionAudience(a *pb.SharedActorAudience) {
	c := &b.companions
	c.epoch = a.GetEpoch()
	c.removed = c.removed[:0]
	for _, companion := range c.list {
		companion.infoDue, companion.events = true, nil
	}
	if len(c.list) == 0 {
		return
	}
	if c.epoch == 0 {
		b.say("no member is near; companions are not sent")
		return
	}
	b.say("a member is near; sharing %d companions, epoch %d", len(c.list), c.epoch)
}

func (b *bot) receiveCompanionScope(s *pb.SharedActorScope) {
	if s.GetEpoch() == 0 {
		delete(b.companionWatch, s.GetOwner())
		return
	}
	b.companionWatch[s.GetOwner()] = &companionWatch{epoch: s.GetEpoch(), roster: make(map[uint32]*pb.SharedActorInfo)}
}

// companionOwner is whose companions an epoch names, or 0.
func (b *bot) companionOwner(epoch uint32) (uint64, *companionWatch) {
	for owner, w := range b.companionWatch {
		if w.epoch == epoch {
			return owner, w
		}
	}
	return 0, nil
}

func (b *bot) receiveCompanionInfo(info *pb.SharedActorInfo) {
	owner, w := b.companionOwner(info.GetEpoch())
	if w == nil {
		return
	}
	if _, known := w.roster[info.GetId()]; !known {
		b.say("%s's companion %08X appears: base %s|%06X, summoned %t", b.sessionName(owner, &b.party), info.GetId(),
			info.GetBase().GetPlugin(), info.GetBase().GetFormId(), info.GetSummoned())
	}
	w.roster[info.GetId()] = info
}

func (b *bot) receiveCompanionRemove(remove *pb.SharedActorRemove) {
	owner, w := b.companionOwner(remove.GetEpoch())
	if w == nil || w.roster[remove.GetId()] == nil {
		return
	}
	delete(w.roster, remove.GetId())
	b.say("%s's companion %08X is gone", b.sessionName(owner, &b.party), remove.GetId())
}

func (b *bot) describeCompanions() {
	for owner, w := range b.companionWatch {
		b.say("%s shares %d companions, epoch %d", b.sessionName(owner, &b.party), len(w.roster), w.epoch)
	}
	c := &b.companions
	if len(c.list) == 0 {
		b.say("shares no companions")
		return
	}
	names := make([]string, 0, len(c.list))
	for _, companion := range c.list {
		names = append(names, fmt.Sprintf("%s %.0f‰", b.companionName(companion), companion.health))
	}
	sending := "not sent: no member near"
	if c.epoch != 0 {
		sending = fmt.Sprintf("sent, epoch %d", c.epoch)
	}
	b.say("companions: %s; attack %s; %s", strings.Join(names, ", "), testbot.OnOff(c.attack), sending)
}
