package main

import (
	"math"
	"strings"
	"time"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/testbot"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

// The angle between neighbouring bots placed in front of the target.
const placementSpread = 0.45

type mode int

const (
	// Run after the target while in a party; outside one, only jump next to it.
	modeParty mode = iota
	modeAlways
	modeNever
)

var modeNames = [...]string{"party", "always", "never"}

func parseMode(s string) (mode, bool) {
	for i, name := range modeNames {
		if s == name {
			return mode(i), true
		}
	}
	return 0, false
}

func (b *bot) isBotName(name string) bool {
	for _, other := range b.s.bots {
		if strings.EqualFold(other.name, name) {
			return true
		}
	}
	return false
}

func (b *bot) locate(players []adminclient.Player) {
	skip := func(p *adminclient.Player) bool {
		return b.isBotName(p.Name) && !strings.EqualFold(p.Name, b.targetName) || strings.EqualFold(p.Name, b.name)
	}
	if lost := b.target.Locate(players, b.targetName, skip, b.say); lost != "" {
		b.say("%s disconnected; standing still until it is back", lost)
		b.targetName = lost
	}
}

func (b *bot) chooseTarget(name string) {
	b.targetName = name
	b.target = testbot.Target{}
}

// follow makes the player in the slot the target, found by name again after it reconnects.
func (b *bot) follow(p *pb.PlayerIdentity) {
	if p.GetSlot() == b.target.Slot {
		return
	}
	b.targetName = p.GetName()
	b.target = testbot.Target{Slot: p.GetSlot(), Name: p.GetName()}
	b.say("target %s (slot %d)", p.GetName(), p.GetSlot())
}

func (b *bot) chases() bool {
	return b.mode == modeAlways || b.mode == modeParty && b.party.id != 0
}

func (b *bot) keptDistance() float64 {
	return b.s.o.distance + float64(b.index)*b.s.o.spacing
}

func (b *bot) move(dt float64) {
	t := &b.target
	if !t.Located {
		b.chasing = false
		return
	}
	if !b.placed || b.space != t.Space || b.distanceToTarget() > testbot.TeleportDistance {
		if !b.placed || b.mode != modeNever {
			b.teleport()
		}
		b.chasing = false
		return
	}
	dx, dy := t.Pos.X-b.pos.X, t.Pos.Y-b.pos.Y
	d := math.Hypot(dx, dy)
	if d < 1 {
		dx, dy, d = 0, 1, 1
	}
	b.heading = math.Atan2(dx, dy)
	want := b.keptDistance()
	b.chasing = b.chases() && (d > want+testbot.FollowSlack || b.chasing && d > want)
	if b.chasing {
		step := min(max(b.s.o.speed, t.Speed)*dt, d-want)
		b.pos = testbot.Vec{X: b.pos.X + dx/d*step, Y: b.pos.Y + dy/d*step, Z: t.Pos.Z}
	}
}

// teleport places the bot in front of the target, facing it, the bots side by side.
func (b *bot) teleport() {
	t := &b.target
	angle := t.Heading + (float64(b.index)-float64(len(b.s.bots)-1)/2)*placementSpread
	b.pos = testbot.Vec{X: t.Pos.X + math.Sin(angle)*b.s.o.distance, Y: t.Pos.Y + math.Cos(angle)*b.s.o.distance, Z: t.Pos.Z}
	b.heading = angle + math.Pi
	if !b.placed || b.space != t.Space {
		b.space = t.Space
		b.post(b.space.Context())
	}
	if !b.placed {
		b.say("standing in front of %s", t.Name)
	}
	b.placed = true
}

func (b *bot) sendCheckpoint(now time.Time) {
	// The receiver puts a grounded checkpoint on its own ground, since the bot copies the target's height.
	sample := wire.Sample{X: b.pos.X, Y: b.pos.Y, Z: b.pos.Z, Heading: b.heading,
		MovementState: pb.MovementState_MOVEMENT_STATE_IDLE, Flags: pb.CheckpointFlag_CHECKPOINT_FLAG_GROUNDED}
	if b.chasing {
		sample.Speed = max(b.s.o.speed, b.target.Speed)
		sample.MovementState = pb.MovementState_MOVEMENT_STATE_RUNNING
	}
	c := wire.Quantize(sample, 0)
	b.sequence = max(uint64(now.UnixMicro()), b.sequence+1)
	c.Sequence = b.sequence
	c.Time = wire.SampleTime(now)
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Checkpoint{Checkpoint: c}})
}

func (b *bot) distanceToTarget() float64 {
	return b.pos.Distance(b.target.Pos)
}
