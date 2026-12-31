package main

import (
	"fmt"
	"math"
	"strconv"
	"strings"
	"time"

	"playerhub/server/internal/testbot"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

const (
	// Rings around the bot that the enemies patrol, the first this far out and each next one farther.
	enemyRingRadius = 500.0
	enemyRingStep   = 150.0
	enemiesPerRing  = 8
	// The speed of an enemy's point on its ring, below every kind's walking speed so it keeps up.
	enemyPatrolSpeed = 70.0
	// An enemy runs at the target when it is this close, for at most enemyEngageSeconds.
	enemyEngageDistance = 2500.0
	enemyEngageSeconds  = 5.0
	enemyAttackSeconds  = 1.4
	// The hit lands this long after the attack event, about a swing's hit frame.
	enemyHitDelaySeconds      = 0.45
	enemyAttacksPerEngagement = 2
	enemyStaggerSeconds       = 1.2
	// A corpse stays shared this long, then a new enemy takes its place.
	enemyCorpseSeconds = 20.0
	// While paused, the states batch that carries the flag goes this often.
	pausedStatesSeconds = 0.5
	// The enemies move with the bot when it is this far from their center or in another space.
	enemyAnchorDistance = 3000.0
	// A member bot prints what it receives at most this often.
	enemyWatchSeconds = 5.0
	// Like a reference created at run time, so no member hides a reference of its own.
	firstEnemyID = 0xFF0B0001
	// A plugin no player has, so members make the stand-in from another base of the enemy's race, or
	// from a storm atronach when the race is missing too.
	missingEnemyPlugin = "PartyBotEnemies.esp"
)

type enemyAttack struct {
	event string
	power bool
}

// enemyKind is an actor base whose attacks and staggers use event names its vanilla behavior graph
// accepts, or names no vanilla graph has when its race is missing.
type enemyKind struct {
	name       string
	base, race *pb.FormRef
	level      uint32
	equipment  func() *pb.Equipment
	walk, run  float64
	reach      float64
	attacks    []enemyAttack
	stagger    string
	weapon     *pb.FormRef
	weaponType uint32
	flies      bool
}

func skyrimForm(id uint32) *pb.FormRef {
	return &pb.FormRef{Plugin: "Skyrim.esm", FormId: id}
}

func missingForm(id uint32) *pb.FormRef {
	return &pb.FormRef{Plugin: missingEnemyPlugin, FormId: id}
}

var enemyKinds = []*enemyKind{
	{name: "bandit", base: skyrimForm(0x3DE8A), race: skyrimForm(0x13746), level: 9, equipment: banditEquipment,
		walk: 90, run: 320, reach: 130, stagger: "staggerStart", weapon: skyrimForm(0x12EB7), weaponType: 1,
		attacks: []enemyAttack{{"attackStart", false}, {"attackStart", false}, {"attackPowerStartForward", true}}},
	{name: "wolf", base: skyrimForm(0x23ABE), race: skyrimForm(0x1320A), level: 4,
		walk: 110, run: 420, reach: 110, stagger: "staggerStart",
		attacks: []enemyAttack{{"attackStart_Attack2", false}, {"attackStart_Attack2", false},
			{"attackStart_ForwardPower", true}}},
	{name: "stranger", base: missingForm(0x800), race: missingForm(0x801), level: 10, walk: 90, run: 300,
		reach: 140, stagger: "staggerStart",
		attacks: []enemyAttack{{"attackStart_Unknown", false}, {"attackStart_Unknown", false},
			{"attackPowerStart_Unknown", true}}},
	{name: "dragon", base: skyrimForm(0x1CA03), race: skyrimForm(0x12E82), level: 10, reach: 700, flies: true,
		attacks: []enemyAttack{{"attackStartBite", false}, {"attackStartBiteLeft", false},
			{"attackStartWingRight", false}}},
	{name: "modded troll", base: missingForm(0x802), race: skyrimForm(0x13205), level: 14, walk: 100, run: 380,
		reach: 150, stagger: "staggerStart",
		attacks: []enemyAttack{{"attackStartLeftA", false}, {"attackStartRightA", false},
			{"attackStartForwardPower", true}}},
	{name: "modded bandit", base: missingForm(0x803), race: skyrimForm(0x13746), level: 9, equipment: banditEquipment,
		walk: 90, run: 320, reach: 130, stagger: "staggerStart", weapon: skyrimForm(0x12EB7), weaponType: 1,
		attacks: []enemyAttack{{"attackStart", false}, {"attackStart", false}, {"attackPowerStartForward", true}}},
}

// banditEquipment is EncBandit01Melee1HTankNordM's look: iron armor, sword, and shield.
func banditEquipment() *pb.Equipment {
	armor := []struct{ id, slots uint32 }{{0x12E49, 0x4}, {0x12E4B, 0x80}, {0x12E46, 0x8}, {0x12E4D, 0x1002},
		{0x12EB6, 0x200}}
	e := &pb.Equipment{Revision: 1, RightHand: &pb.Hand{Kind: pb.HandKind_HAND_KIND_WEAPON,
		Form: skyrimForm(0x12EB7), WeaponType: 1}}
	for _, a := range armor {
		e.Armor = append(e.Armor, &pb.Armor{Form: skyrimForm(a.id), SlotMask: a.slots})
	}
	return e
}

type enemyPhase int

const (
	enemyPatrol enemyPhase = iota
	enemyEngage
	enemyAttacking
	enemyStaggered
	enemyDead
	// A dragon's, which circles in enemyPatrol.
	enemyLanding
	enemyGrounded
	enemyTakingOff
)

type scriptedEnemy struct {
	id      uint32
	kind    *enemyKind
	slot    int
	pos     testbot.Vec
	heading float64
	// On the ground, as its graph's Speed; it always faces where it walks.
	speed float64
	// A dragon's.
	pitch   float64
	fly     pb.FlyState
	landing testbot.Vec
	// Per mille of the maximum.
	health float64
	phase  enemyPhase
	// Seconds in the phase.
	elapsed      float64
	patrolFor    float64
	moving       bool
	attacks      int
	attacksLeft  int
	hitSent      bool
	target       uint64
	infoDue      bool
	events       []string
	droppedEvent bool
}

// botEnemies is what the bot shares as its party's leader.
type botEnemies struct {
	list     []*scriptedEnemy
	nextID   uint32
	epoch    uint32
	attack   bool
	hits     bool
	paused   bool
	clock    float64
	anchor   testbot.Vec
	space    testbot.Space
	placed   bool
	removed  []uint32
	statesAt time.Time
}

func newBotEnemies() botEnemies {
	return botEnemies{nextID: firstEnemyID, attack: true, hits: true}
}

// enemyWatch is what a member bot receives of its leader's enemies.
type enemyWatch struct {
	leader         uint64
	epoch          uint32
	roster         map[uint32]*pb.SharedActorInfo
	dead           map[uint32]bool
	positions      map[uint32]testbot.Vec
	paused         bool
	added, removed int
	batches        int
	events         int
	since          time.Time
	reported       string
}

func (b *bot) enemiesCommand(args []string) {
	e := &b.enemies
	if len(args) == 0 {
		b.describeEnemies()
		return
	}
	switch args[0] {
	case "attack", "hits", "pause":
		on, ok := testbot.ParseSwitch(args[1:], 0)
		if !ok {
			b.say("usage: enemies %s on|off", args[0])
			return
		}
		switch args[0] {
		case "attack":
			e.attack = on
		case "hits":
			e.hits = on
		case "pause":
			e.paused = on
			e.statesAt = time.Time{}
		}
		b.say("enemies %s %s", args[0], testbot.OnOff(on))
		return
	case "off":
		args[0] = "0"
	}
	n, err := strconv.Atoi(args[0])
	if err != nil || len(args) != 1 || n < 0 || n > validate.MaximumSharedActors {
		b.say("usage: enemies <0..%d> | enemies attack|hits|pause on|off", validate.MaximumSharedActors)
		return
	}
	for len(e.list) > n {
		last := e.list[len(e.list)-1]
		e.removed = append(e.removed, last.id)
		e.list = e.list[:len(e.list)-1]
	}
	for len(e.list) < n {
		e.list = append(e.list, b.spawnEnemy(len(e.list)))
	}
	if n == 0 {
		e.placed = false
	}
	b.say("shares %d enemies", n)
	if n != 0 && (b.party.id == 0 || b.party.leader != b.session) {
		b.say("they are sent once the bot leads a party with a member near it; invite the player")
	}
}

func (b *bot) spawnEnemy(slot int) *scriptedEnemy {
	e := &b.enemies
	enemy := &scriptedEnemy{id: e.nextID, kind: enemyKinds[slot%len(enemyKinds)], slot: slot, health: 1000,
		infoDue: true, patrolFor: 4 + float64(slot%3)}
	e.nextID++
	enemy.pos = e.ringPoint(slot)
	if enemy.kind.flies {
		enemy.pos, enemy.patrolFor = e.dragonPoint(slot, 0), dragonCircleSeconds
	}
	return enemy
}

func (e *botEnemies) ringRadius(slot int) float64 {
	return enemyRingRadius + float64(slot/enemiesPerRing)*enemyRingStep
}

func (e *botEnemies) ringPoint(slot int) testbot.Vec {
	r := e.ringRadius(slot)
	angle := 2*math.Pi*float64(slot%enemiesPerRing)/enemiesPerRing + e.clock*enemyPatrolSpeed/r
	return testbot.Vec{X: e.anchor.X + math.Sin(angle)*r, Y: e.anchor.Y + math.Cos(angle)*r, Z: e.anchor.Z}
}

func (b *bot) enemyName(enemy *scriptedEnemy) string {
	return fmt.Sprintf("%s %08X", enemy.kind.name, enemy.id)
}

func (b *bot) leadsParty() bool {
	return b.party.id != 0 && b.party.leader == b.session
}

func (b *bot) tickEnemies(now time.Time, dt float64) {
	b.reportEnemyWatch(now)
	e := &b.enemies
	if len(e.list) == 0 && len(e.removed) == 0 || !b.placed {
		return
	}
	b.anchorEnemies()
	if !e.paused {
		e.clock += dt
		for _, enemy := range e.list {
			b.advanceEnemy(enemy, dt)
		}
	}
	if e.epoch == 0 || !b.leadsParty() {
		e.removed = e.removed[:0]
		for _, enemy := range e.list {
			enemy.events, enemy.infoDue = enemy.events[:0], true
		}
		return
	}
	b.sendEnemies(now)
}

// anchorEnemies centers the rings on the bot, and moves them with it when it jumps away.
func (b *bot) anchorEnemies() {
	e := &b.enemies
	d := math.Hypot(b.pos.X-e.anchor.X, b.pos.Y-e.anchor.Y)
	if e.placed && e.space == b.space && d <= enemyAnchorDistance {
		e.anchor.Z = b.pos.Z
		return
	}
	shift := testbot.Vec{X: b.pos.X - e.anchor.X, Y: b.pos.Y - e.anchor.Y, Z: b.pos.Z - e.anchor.Z}
	e.anchor, e.space = b.pos, b.space
	for _, enemy := range e.list {
		if e.placed {
			enemy.pos = testbot.Vec{X: enemy.pos.X + shift.X, Y: enemy.pos.Y + shift.Y, Z: enemy.pos.Z + shift.Z}
		} else {
			enemy.pos = e.ringPoint(enemy.slot)
			if enemy.kind.flies {
				enemy.pos = e.dragonPoint(enemy.slot, 0)
			}
		}
	}
	e.placed = true
}

func (enemy *scriptedEnemy) event(name string) {
	if name == "" {
		return
	}
	if len(enemy.events) >= validate.MaximumSharedActorGraphEvents {
		enemy.droppedEvent = true
		return
	}
	enemy.events = append(enemy.events, name)
}

func (enemy *scriptedEnemy) setMoving(moving bool) {
	if moving != enemy.moving {
		enemy.moving = moving
		if moving {
			enemy.event("moveStart")
		} else {
			enemy.event("moveStop")
		}
	}
}

func (enemy *scriptedEnemy) enter(phase enemyPhase) {
	enemy.phase, enemy.elapsed, enemy.hitSent = phase, 0, false
}

// moveTo steps toward a point and returns the distance left.
func (enemy *scriptedEnemy) moveTo(p testbot.Vec, speed, stop, dt float64) float64 {
	dx, dy := p.X-enemy.pos.X, p.Y-enemy.pos.Y
	d := math.Hypot(dx, dy)
	if d <= stop {
		enemy.setMoving(false)
		enemy.pos.Z = p.Z
		return d
	}
	step := min(speed*dt, d-stop)
	enemy.pos = testbot.Vec{X: enemy.pos.X + dx/d*step, Y: enemy.pos.Y + dy/d*step, Z: p.Z}
	enemy.heading, enemy.speed = math.Atan2(dx, dy), step/dt
	enemy.setMoving(true)
	return d - step
}

func (enemy *scriptedEnemy) face(p testbot.Vec) {
	if dx, dy := p.X-enemy.pos.X, p.Y-enemy.pos.Y; dx != 0 || dy != 0 {
		enemy.heading = math.Atan2(dx, dy)
	}
}

// attackTarget is the followed player the enemies fight: placed in the bot's space and in its party.
func (b *bot) attackTarget() (uint64, bool) {
	t := &b.target
	p := b.players[t.Slot]
	if t.Slot == 0 || !t.Located || p == nil || t.Space != b.space || b.party.member(p.GetSessionId()) == nil {
		return 0, false
	}
	return p.GetSessionId(), true
}

func (b *bot) advanceEnemy(enemy *scriptedEnemy, dt float64) {
	e := &b.enemies
	k := enemy.kind
	if k.flies && enemy.phase != enemyDead {
		b.advanceDragon(enemy, dt)
		return
	}
	enemy.elapsed += dt
	enemy.speed = 0
	target, ok := b.attackTarget()
	t := b.target.Pos
	switch enemy.phase {
	case enemyDead:
		if enemy.elapsed >= enemyCorpseSeconds {
			e.removed = append(e.removed, enemy.id)
			*enemy = *b.spawnEnemy(enemy.slot)
		}
	case enemyStaggered:
		if enemy.elapsed >= enemyStaggerSeconds {
			enemy.enter(enemyEngage)
		}
	case enemyPatrol:
		p := e.ringPoint(enemy.slot)
		speed := k.walk
		if math.Hypot(p.X-enemy.pos.X, p.Y-enemy.pos.Y) > 400 {
			speed = k.run
		}
		enemy.moveTo(p, speed, 0, dt)
		if enemy.elapsed >= enemy.patrolFor && e.attack && ok &&
			math.Hypot(t.X-enemy.pos.X, t.Y-enemy.pos.Y) <= enemyEngageDistance {
			enemy.enter(enemyEngage)
			enemy.attacksLeft = enemyAttacksPerEngagement
		}
	case enemyEngage:
		if !e.attack || !ok || enemy.elapsed >= enemyEngageSeconds {
			b.patrol(enemy)
			return
		}
		enemy.target = target
		if enemy.moveTo(t, k.run, k.reach*0.8, dt) <= k.reach*0.8 {
			enemy.face(t)
			enemy.enter(enemyAttacking)
			a := k.attacks[enemy.attacks%len(k.attacks)]
			enemy.attacks++
			enemy.event(a.event)
		}
	case enemyAttacking:
		enemy.face(t)
		if !enemy.hitSent && enemy.elapsed >= enemyHitDelaySeconds {
			enemy.hitSent = true
			a := k.attacks[(enemy.attacks-1)%len(k.attacks)]
			if ok && math.Hypot(t.X-enemy.pos.X, t.Y-enemy.pos.Y) <= k.reach+60 {
				b.enemyHits(enemy, target, a.power)
			}
		}
		if enemy.elapsed >= enemyAttackSeconds {
			enemy.attacksLeft--
			if enemy.attacksLeft > 0 && ok && e.attack {
				enemy.enter(enemyEngage)
			} else {
				b.patrol(enemy)
			}
		}
	}
}

func (b *bot) patrol(enemy *scriptedEnemy) {
	enemy.enter(enemyPatrol)
	enemy.target = 0
	enemy.patrolFor = 4 + float64(enemy.slot%3)
	if enemy.kind.flies {
		enemy.patrolFor = dragonCircleSeconds
	}
}

// A basic attack takes a tenth of the reference health at the enemy's level.
const enemyHitShare = validate.HitShareScale / 10

// enemyHits sends one basic attack of the enemy to the target, as the leader's hit capture would.
func (b *bot) enemyHits(enemy *scriptedEnemy, target uint64, power bool) {
	if !b.enemies.hits || b.enemies.epoch == 0 || !b.leadsParty() {
		return
	}
	k := enemy.kind
	hit := &pb.Hit{SessionId: target, AttackerEnemyId: enemy.id, Kind: pb.HitKind_HIT_KIND_MELEE,
		Physical: enemyHitShare, Weapon: k.weapon,
		WeaponType: k.weaponType}
	if power {
		hit.Flags = uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK)
	}
	b.hitSequence++
	hit.Sequence = b.hitSequence
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: hit}})
	attack := "attack"
	if power {
		attack = "power attack"
	}
	b.say("%s hits %s: %s", b.enemyName(enemy), b.sessionName(target, &b.party), attack)
}

func (b *bot) sendEnemies(now time.Time) {
	e := &b.enemies
	for _, id := range e.removed {
		b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorRemove{SharedActorRemove: &pb.SharedActorRemove{
			Epoch: e.epoch, Id: id}}})
	}
	e.removed = e.removed[:0]
	for _, enemy := range e.list {
		if !enemy.infoDue {
			continue
		}
		k := enemy.kind
		info := &pb.SharedActorInfo{Epoch: e.epoch, Id: enemy.id, Base: k.base, Race: k.race, Level: k.level, Scale: 1,
			Flies: k.flies, DragonScript: k.flies, Equipment: &pb.Equipment{Revision: 1}}
		if k.equipment != nil {
			info.Equipment = k.equipment()
		}
		if !validate.SharedActorInfo(info) {
			b.say("cannot share %s: the server would refuse its info", b.enemyName(enemy))
			continue
		}
		b.post(&pb.ClientMessage{Message: &pb.ClientMessage_SharedActorInfo{SharedActorInfo: info}})
		enemy.infoDue = false
	}
	if e.paused && now.Sub(e.statesAt).Seconds() < pausedStatesSeconds {
		return
	}
	e.statesAt = now
	states := &pb.SharedActorStates{Epoch: e.epoch, Time: wire.SampleTime(now), Paused: e.paused}
	actions := &pb.SharedActorActions{Epoch: e.epoch, Time: states.Time}
	for _, enemy := range e.list {
		if enemy.infoDue {
			continue
		}
		speed := enemy.speed
		if e.paused {
			speed = 0
		}
		c := wire.Quantize(wire.Sample{X: enemy.pos.X, Y: enemy.pos.Y, Z: enemy.pos.Z, Heading: enemy.heading,
			Pitch: enemy.pitch, Speed: speed}, 0)
		state := &pb.SharedActorState{Id: enemy.id, X: c.GetX(), Y: c.GetY(), Z: c.GetZ(), Heading: c.GetHeading(),
			Health: uint32(math.Ceil(enemy.health)), Pitch: c.GetPitch(), Speed: c.GetSpeed()}
		switch {
		case enemy.phase == enemyDead:
			state.Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DEAD)
		case enemy.target != 0:
			state.Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_IN_COMBAT | pb.SharedActorFlag_SHARED_ACTOR_FLAG_WEAPON_DRAWN)
		}
		if enemy.kind.flies && enemy.phase != enemyDead {
			state.Flags |= enemy.flightFlags(now)
			state.LookTarget = enemy.target
		}
		states.Actors = append(states.Actors, state)
		if len(enemy.events) != 0 {
			actions.Actors = append(actions.Actors, &pb.SharedActorGraphEvents{Id: enemy.id, Events: enemy.events})
			enemy.events = nil
		}
		if enemy.droppedEvent {
			enemy.droppedEvent = false
			b.say("%s: more than %d graph events in one batch; the rest were dropped", b.enemyName(enemy),
				validate.MaximumSharedActorGraphEvents)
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

func (b *bot) enemyByID(id uint32) *scriptedEnemy {
	for _, enemy := range b.enemies.list {
		if enemy.id == id {
			return enemy
		}
	}
	return nil
}

// enemyHitTaken applies a member's hit on one of the bot's enemies, each of which has the reference
// health at its level, times the party's enemy health factor.
func (b *bot) enemyHitTaken(h *pb.Hit) {
	attacker := b.sessionName(h.GetSessionId(), &b.party)
	if id := h.GetAttackerCompanionId(); id != 0 {
		attacker = fmt.Sprintf("%s's companion %08X", attacker, id)
	}
	enemy := b.enemyByID(h.GetTargetEnemyId())
	switch {
	case enemy == nil:
		b.say("%s hit enemy %08X, which the bot no longer shares", attacker, h.GetTargetEnemyId())
		return
	case b.enemies.paused:
		b.say("%s hit %s while paused; dropped", attacker, b.enemyName(enemy))
		return
	case enemy.phase == enemyDead:
		b.say("%s hit the corpse of %s", attacker, b.enemyName(enemy))
		return
	}
	damage := float64(h.GetPhysical())
	for _, effect := range h.GetEffects() {
		damage += float64(effect.GetAmount())
	}
	damage = damage * validate.MaximumSharedActorHealth / validate.HitShareScale / b.party.enemyHealthFactor()
	enemy.health = max(0, enemy.health-damage)
	line := fmt.Sprintf("%s hit %s: %s %.0f‰, health %.0f‰", attacker, b.enemyName(enemy),
		enumName(h.GetKind().String(), "HIT_KIND_"), damage, enemy.health)
	if h.GetStagger() != 0 {
		line += fmt.Sprintf(", stagger %.3f", float64(h.GetStagger())/validate.HitStaggerScale)
	}
	switch {
	case enemy.health <= 0:
		enemy.setMoving(false)
		enemy.target = 0
		if enemy.kind.flies {
			enemy.pos.Z, enemy.pitch, enemy.fly = b.enemies.anchor.Z, 0, pb.FlyState_FLY_STATE_NONE
		}
		enemy.enter(enemyDead)
		line += ", dead"
	case enemy.kind.flies:
		// Neither a hit nor a power attack interrupts a dragon.
	case h.GetStagger() != 0 || h.GetFlags()&uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK) != 0:
		enemy.setMoving(false)
		enemy.event(enemy.kind.stagger)
		enemy.enter(enemyStaggered)
		enemy.attacksLeft = enemyAttacksPerEngagement
	case enemy.phase == enemyPatrol:
		enemy.patrolFor = 0
	}
	b.say("%s, age %d ms", line, h.GetAgeMs())
}

// receiveEnemyAudience starts sharing for a new epoch, the whole roster again, or stops it at 0.
func (b *bot) receiveEnemyAudience(a *pb.SharedActorAudience) {
	e := &b.enemies
	e.epoch = a.GetEpoch()
	e.removed = e.removed[:0]
	for _, enemy := range e.list {
		enemy.infoDue, enemy.events = true, nil
	}
	if e.epoch == 0 {
		b.say("no member is near; enemies are not sent")
		return
	}
	b.say("a member is near; sharing %d enemies, epoch %d", len(e.list), e.epoch)
}

func (b *bot) handleSharedActors(m *pb.ServerMessage) bool {
	w := &b.enemyWatch
	switch body := m.Message.(type) {
	case *pb.ServerMessage_SharedActorAudience:
		if body.SharedActorAudience.GetKind() == pb.RosterKind_ROSTER_KIND_COMPANIONS {
			b.receiveCompanionAudience(body.SharedActorAudience)
			return true
		}
		b.receiveEnemyAudience(body.SharedActorAudience)
	case *pb.ServerMessage_SharedActorScope:
		s := body.SharedActorScope
		if s.GetKind() == pb.RosterKind_ROSTER_KIND_COMPANIONS {
			b.receiveCompanionScope(s)
			return true
		}
		*w = enemyWatch{leader: s.GetOwner(), epoch: s.GetEpoch(), roster: make(map[uint32]*pb.SharedActorInfo),
			dead: make(map[uint32]bool), positions: make(map[uint32]testbot.Vec), since: time.Now()}
		if s.GetEpoch() == 0 {
			b.say("receives no leader's enemies")
		} else {
			b.say("receives %s's enemies, epoch %d", b.sessionName(s.GetOwner(), &b.party), s.GetEpoch())
		}
	case *pb.ServerMessage_SharedActorInfo:
		if body.SharedActorInfo.GetEpoch() == w.epoch && w.epoch != 0 {
			if _, known := w.roster[body.SharedActorInfo.GetId()]; !known {
				w.added++
			}
			w.roster[body.SharedActorInfo.GetId()] = body.SharedActorInfo
		} else {
			b.receiveCompanionInfo(body.SharedActorInfo)
		}
	case *pb.ServerMessage_SharedActorRemove:
		if _, known := w.roster[body.SharedActorRemove.GetId()]; known && body.SharedActorRemove.GetEpoch() == w.epoch {
			delete(w.roster, body.SharedActorRemove.GetId())
			delete(w.dead, body.SharedActorRemove.GetId())
			delete(w.positions, body.SharedActorRemove.GetId())
			w.removed++
		} else {
			b.receiveCompanionRemove(body.SharedActorRemove)
		}
	case *pb.ServerMessage_SharedActorStates:
		if body.SharedActorStates.GetEpoch() == w.epoch && w.epoch != 0 {
			w.batches++
			w.paused = body.SharedActorStates.GetPaused()
			for _, s := range body.SharedActorStates.GetActors() {
				w.dead[s.GetId()] = s.GetFlags()&uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DEAD) != 0
				w.positions[s.GetId()] = testbot.Vec{X: wire.Units(s.GetX()), Y: wire.Units(s.GetY()), Z: wire.Units(s.GetZ())}
			}
		}
	case *pb.ServerMessage_SharedActorActions:
		if body.SharedActorActions.GetEpoch() == w.epoch && w.epoch != 0 {
			for _, e := range body.SharedActorActions.GetActors() {
				w.events += len(e.GetEvents())
			}
		}
	default:
		return false
	}
	return true
}

// hitEnemy sends a member's hit on the leader's nearest live enemy, as a share of the reference
// health at its level.
func (b *bot) hitEnemy(hit *pb.Hit, share float64) {
	w := &b.enemyWatch
	if hit.Kind == pb.HitKind_HIT_KIND_HEAL {
		b.say("a heal does not go to an enemy")
		return
	}
	id, nearest := w.nearestLive(b.pos)
	if id == 0 {
		b.say("no live enemy of the leader's to hit")
		return
	}
	hit.TargetEnemyId = id
	b.hitSequence++
	hit.Sequence = b.hitSequence
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: hit}})
	b.say("hit the leader's enemy %08X, %.0f units away, for %.4f of the reference health", id, nearest, share)
}

// nearestLive is the leader's living enemy nearest to a point and its distance, or 0.
func (w *enemyWatch) nearestLive(from testbot.Vec) (uint32, float64) {
	var id uint32
	nearest := math.Inf(1)
	for candidate, p := range w.positions {
		if _, known := w.roster[candidate]; !known || w.dead[candidate] {
			continue
		}
		if d := math.Hypot(p.X-from.X, p.Y-from.Y); d < nearest {
			id, nearest = candidate, d
		}
	}
	return id, nearest
}

func (w *enemyWatch) deadCount() int {
	n := 0
	for id, dead := range w.dead {
		if _, known := w.roster[id]; known && dead {
			n++
		}
	}
	return n
}

// reportEnemyWatch prints what a member bot received, when the roster or pause changed.
func (b *bot) reportEnemyWatch(now time.Time) {
	w := &b.enemyWatch
	if w.epoch == 0 || now.Sub(w.since).Seconds() < enemyWatchSeconds {
		return
	}
	key := fmt.Sprintf("%d %d %t", len(w.roster), w.deadCount(), w.paused)
	if w.added != 0 || w.removed != 0 || key != w.reported {
		b.say("%s", b.describeEnemyWatch(now))
		w.reported = key
	}
	w.added, w.removed, w.batches, w.events, w.since = 0, 0, 0, 0, now
}

func (b *bot) describeEnemyWatch(now time.Time) string {
	w := &b.enemyWatch
	seconds := max(now.Sub(w.since).Seconds(), 0.001)
	line := fmt.Sprintf("%s's enemies: %d shared, %d dead, +%d -%d; %.1f state batches/s, %.1f graph events/s",
		b.sessionName(w.leader, &b.party), len(w.roster), w.deadCount(), w.added, w.removed,
		float64(w.batches)/seconds, float64(w.events)/seconds)
	if w.paused {
		line += "; paused"
	}
	return line
}

func (b *bot) describeEnemies() {
	e := &b.enemies
	if b.enemyWatch.epoch != 0 {
		b.say("%s", b.describeEnemyWatch(time.Now()))
	}
	if len(e.list) == 0 {
		if b.enemyWatch.epoch == 0 {
			b.say("shares no enemies")
		}
		return
	}
	counts := map[string]int{}
	dead := 0
	for _, enemy := range e.list {
		counts[enemy.kind.name]++
		if enemy.phase == enemyDead {
			dead++
		}
	}
	var kinds []string
	for _, k := range enemyKinds {
		if counts[k.name] != 0 {
			kinds = append(kinds, fmt.Sprintf("%d %s", counts[k.name], k.name))
		}
	}
	sending := "not sent: no member near"
	if !b.leadsParty() {
		sending = "not sent: the bot does not lead a party"
	} else if e.epoch != 0 {
		sending = fmt.Sprintf("sent, epoch %d", e.epoch)
	}
	b.say("enemies: %s, %d dead; attack %s, hits %s, pause %s; %s", strings.Join(kinds, ", "), dead,
		testbot.OnOff(e.attack), testbot.OnOff(e.hits), testbot.OnOff(e.paused), sending)
}
