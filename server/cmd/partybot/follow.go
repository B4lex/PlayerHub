package main

import (
	"math"
	"strconv"
	"strings"
	"time"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

const (
	// Farther than this, or in another space, a bot jumps next to the target instead of running.
	teleportDistance = 2500.0
	// A bot starts running once the target is this much farther than its distance.
	followSlack = 150.0
	// Admin state lags the relay, so it only places the target while the relay is quiet.
	peerQuietSeconds = 1.5
	// The angle between neighbouring bots placed in front of the target.
	placementSpread = 0.45
)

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

type formKey struct {
	plugin string
	id     uint32
}

func (k formKey) ref() *pb.FormRef {
	if k.plugin == "" {
		return nil
	}
	return &pb.FormRef{Plugin: k.plugin, FormId: k.id}
}

type space struct {
	cell, worldspace formKey
}

type vec struct {
	x, y, z float64
}

type target struct {
	slot     uint32
	name     string
	located  bool
	space    space
	pos      vec
	heading  float64
	speed    float64
	peerSeen time.Time
	// Names already listed while waiting for a choice between several players.
	listed string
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
	t := &b.target
	var found *adminclient.Player
	var candidates []*adminclient.Player
	for i := range players {
		p := &players[i]
		if p.Virtual || b.isBotName(p.Name) && !strings.EqualFold(p.Name, b.targetName) || strings.EqualFold(p.Name, b.name) {
			continue
		}
		if t.slot != 0 && p.ID == strconv.FormatUint(uint64(t.slot), 10) {
			found = p
			break
		}
		if t.slot == 0 && p.InWorld && p.Position != nil &&
			(b.targetName == "" || strings.EqualFold(p.Name, b.targetName)) {
			candidates = append(candidates, p)
		}
	}
	if t.slot == 0 {
		switch {
		case len(candidates) == 1:
			found = candidates[0]
			slot, _ := strconv.ParseUint(found.ID, 10, 32)
			*t = target{slot: uint32(slot), name: found.Name}
			b.say("target %s (slot %d)", t.name, t.slot)
		case len(candidates) > 1:
			names := make([]string, len(candidates))
			for i, c := range candidates {
				names[i] = c.Name
			}
			if listed := strings.Join(names, ", "); listed != t.listed {
				t.listed = listed
				b.say("several players are in the world (%s); choose one with target <name>", listed)
			}
		}
	}
	if found == nil {
		if t.slot != 0 {
			b.say("%s disconnected; standing still until it is back", t.name)
			b.targetName = t.name
			*t = target{}
		}
		return
	}
	if !found.InWorld || found.Position == nil {
		t.located = false
		return
	}
	if time.Since(t.peerSeen).Seconds() < peerQuietSeconds {
		return
	}
	t.located = true
	t.space = space{}
	if c := found.InteriorCell; c != nil {
		t.space.cell = formKey{c.Plugin, c.FormID}
	}
	if w := found.Worldspace; w != nil {
		t.space.worldspace = formKey{w.Plugin, w.FormID}
	}
	t.pos = vec{found.Position.X, found.Position.Y, found.Position.Z}
}

func (b *bot) chooseTarget(name string) {
	b.targetName = name
	b.target = target{}
}

// follow makes the player in the slot the target, found by name again after it reconnects.
func (b *bot) follow(p *pb.PlayerIdentity) {
	if p.GetSlot() == b.target.slot {
		return
	}
	b.targetName = p.GetName()
	b.target = target{slot: p.GetSlot(), name: p.GetName()}
	b.say("target %s (slot %d)", p.GetName(), p.GetSlot())
}

func (b *bot) observe(c *pb.Checkpoint) {
	t := &b.target
	x, y, z := wire.Position(c)
	t.pos = vec{x, y, z}
	t.heading = float64(c.GetHeading()) / wire.HeadingSteps * 2 * math.Pi
	t.speed = float64(c.GetSpeed())
	t.peerSeen = time.Now()
	t.located = true
}

func (b *bot) observeContext(c *pb.Context) {
	b.target.space = space{formKey{c.GetInteriorCell().GetPlugin(), c.GetInteriorCell().GetFormId()},
		formKey{c.GetWorldspace().GetPlugin(), c.GetWorldspace().GetFormId()}}
}

func (b *bot) handlePeer(m *pb.ServerMessage) bool {
	t := &b.target
	switch body := m.Message.(type) {
	case *pb.ServerMessage_PeerEnter:
		if body.PeerEnter.GetSlot() == t.slot && t.slot != 0 {
			if c := body.PeerEnter.GetContext(); c != nil {
				b.observeContext(c)
			}
			if s := body.PeerEnter.GetState(); s != nil {
				b.observe(s)
			}
		}
	case *pb.ServerMessage_PeerContext:
		if body.PeerContext.GetSlot() == t.slot && t.slot != 0 {
			b.observeContext(body.PeerContext.GetContext())
		}
	case *pb.ServerMessage_PeerStates:
		for _, s := range body.PeerStates.GetStates() {
			if s.GetPlayer() == t.slot && t.slot != 0 {
				b.observe(s)
			}
		}
	case *pb.ServerMessage_PeerLeave:
		if body.PeerLeave.GetSlot() == t.slot {
			t.peerSeen = time.Time{}
		}
	case *pb.ServerMessage_PeerAction, *pb.ServerMessage_PeerAppearance, *pb.ServerMessage_PeerEquipment,
		*pb.ServerMessage_PeerEffects, *pb.ServerMessage_NearbyPlayers:
	default:
		return false
	}
	return true
}

func (b *bot) chases() bool {
	return b.mode == modeAlways || b.mode == modeParty && b.party.id != 0
}

func (b *bot) keptDistance() float64 {
	return b.s.o.distance + float64(b.index)*b.s.o.spacing
}

func (b *bot) move(dt float64) {
	t := &b.target
	if !t.located {
		b.chasing = false
		return
	}
	if !b.placed || b.space != t.space || b.distanceToTarget() > teleportDistance {
		if !b.placed || b.mode != modeNever {
			b.teleport()
		}
		b.chasing = false
		return
	}
	dx, dy := t.pos.x-b.pos.x, t.pos.y-b.pos.y
	d := math.Hypot(dx, dy)
	if d < 1 {
		dx, dy, d = 0, 1, 1
	}
	b.heading = math.Atan2(dx, dy)
	want := b.keptDistance()
	b.chasing = b.chases() && (d > want+followSlack || b.chasing && d > want)
	if b.chasing {
		step := min(max(b.s.o.speed, t.speed)*dt, d-want)
		b.pos = vec{b.pos.x + dx/d*step, b.pos.y + dy/d*step, t.pos.z}
	}
}

// teleport places the bot in front of the target, facing it, the bots side by side.
func (b *bot) teleport() {
	t := &b.target
	angle := t.heading + (float64(b.index)-float64(len(b.s.bots)-1)/2)*placementSpread
	b.pos = vec{t.pos.x + math.Sin(angle)*b.s.o.distance, t.pos.y + math.Cos(angle)*b.s.o.distance, t.pos.z}
	b.heading = angle + math.Pi
	if !b.placed || b.space != t.space {
		b.space = t.space
		b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Context{Context: &pb.Context{
			InteriorCell: b.space.cell.ref(), Worldspace: b.space.worldspace.ref(), GraphEpoch: 1}}})
	}
	if !b.placed {
		b.say("standing in front of %s", t.name)
	}
	b.placed = true
}

func (b *bot) sendCheckpoint(now time.Time) {
	// The receiver puts a grounded checkpoint on its own ground, since the bot copies the target's height.
	sample := wire.Sample{X: b.pos.x, Y: b.pos.y, Z: b.pos.z, Heading: b.heading,
		MovementState: pb.MovementState_MOVEMENT_STATE_IDLE, Flags: pb.CheckpointFlag_CHECKPOINT_FLAG_GROUNDED}
	if b.chasing {
		sample.Speed = max(b.s.o.speed, b.target.speed)
		sample.MovementState = pb.MovementState_MOVEMENT_STATE_RUNNING
	}
	c := wire.Quantize(sample, 0)
	b.sequence = max(uint64(now.UnixMicro()), b.sequence+1)
	c.Sequence = b.sequence
	c.Time = wire.SampleTime(now)
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Checkpoint{Checkpoint: c}})
}

func (b *bot) distanceToTarget() float64 {
	return math.Hypot(b.target.pos.x-b.pos.x, b.target.pos.y-b.pos.y)
}
