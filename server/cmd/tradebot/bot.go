package main

import (
	"context"
	"math"
	"strconv"
	"time"

	"github.com/coder/websocket"
	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/testbot"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

const (
	tickInterval       = 50 * time.Millisecond
	maximumStepSeconds = 0.25
	// Past the server's default trade.keep_radius (1000).
	leaveDistance = 1500.0
)

type mode int

const (
	modeFollow mode = iota
	modeStay
	modeLeave
)

type bot struct {
	o    options
	ctx  context.Context
	conn *websocket.Conn
	slot uint32
	err  error

	target   testbot.Target
	mode     mode
	placed   bool
	space    testbot.Space
	pos      testbot.Vec
	heading  float64
	chasing  bool
	sequence uint64

	trade      trade
	offer      []*pb.TradeItem
	skips      []skipRule
	mirror     bool
	autoAnswer bool
	autoAccept bool
}

func newBot(ctx context.Context, o options, conn *websocket.Conn) *bot {
	b := &bot{o: o, ctx: ctx, conn: conn, autoAnswer: o.autoAnswer, autoAccept: o.autoAccept}
	if o.kit {
		b.offer = testKit()
	}
	return b
}

func (b *bot) send(m *pb.ClientMessage) error {
	data, err := proto.Marshal(m)
	if err != nil {
		return err
	}
	return b.conn.Write(b.ctx, websocket.MessageBinary, data)
}

// post sends from the loop, where a failed write ends the run after the current event.
func (b *bot) post(m *pb.ClientMessage) {
	if err := b.send(m); err != nil && b.err == nil {
		b.err = err
	}
}

func (b *bot) locate(players []adminclient.Player) {
	own := strconv.FormatUint(uint64(b.slot), 10)
	skip := func(p *adminclient.Player) bool { return p.ID == own }
	if lost := b.target.Locate(players, b.o.target, skip, say); lost != "" {
		say("%s disconnected; standing still until a target joins", lost)
	}
}

func (b *bot) chooseTarget(name string) {
	b.o.target = name
	b.target = testbot.Target{}
	b.placed = false
}

func (b *bot) tick(dt float64) error {
	b.move(dt)
	if !b.placed {
		return b.err
	}
	sample := wire.Sample{X: b.pos.X, Y: b.pos.Y, Z: b.pos.Z, Heading: b.heading,
		MovementState: pb.MovementState_MOVEMENT_STATE_IDLE}
	if b.chasing || b.mode == modeLeave {
		sample.Speed = max(b.o.speed, b.target.Speed)
		sample.MovementState = pb.MovementState_MOVEMENT_STATE_RUNNING
	}
	c := wire.Quantize(sample, 0)
	b.sequence = max(uint64(time.Now().UnixMicro()), b.sequence+1)
	c.Sequence = b.sequence
	c.Time = wire.SampleTime(time.Now())
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Checkpoint{Checkpoint: c}})
	return b.err
}

func (b *bot) move(dt float64) {
	t := &b.target
	if !t.Located {
		b.chasing = false
		return
	}
	if !b.placed || b.space != t.Space {
		b.teleport()
		return
	}
	dx, dy := t.Pos.X-b.pos.X, t.Pos.Y-b.pos.Y
	d := math.Hypot(dx, dy)
	if d < 1 {
		dx, dy, d = 0, 1, 1
	}
	step := max(b.o.speed, t.Speed) * dt
	switch b.mode {
	case modeFollow:
		if d > testbot.TeleportDistance {
			b.teleport()
			return
		}
		b.chasing = d > b.o.distance+testbot.FollowSlack || b.chasing && d > b.o.distance
		if b.chasing {
			step = min(step, d-b.o.distance)
			b.pos = testbot.Vec{X: b.pos.X + dx/d*step, Y: b.pos.Y + dy/d*step, Z: t.Pos.Z}
		}
	case modeLeave:
		if d >= leaveDistance {
			b.mode = modeStay
			say("stopped %.0f units away", d)
			break
		}
		b.pos = testbot.Vec{X: b.pos.X - dx/d*step, Y: b.pos.Y - dy/d*step, Z: t.Pos.Z}
		b.heading = math.Atan2(-dx, -dy)
		return
	case modeStay:
		b.chasing = false
	}
	b.heading = math.Atan2(dx, dy)
}

func (b *bot) teleport() {
	t := &b.target
	b.pos = testbot.Vec{X: t.Pos.X + math.Sin(t.Heading)*b.o.distance, Y: t.Pos.Y + math.Cos(t.Heading)*b.o.distance, Z: t.Pos.Z}
	b.heading = t.Heading + math.Pi
	b.chasing = false
	if !b.placed || b.space != t.Space {
		b.space = t.Space
		b.post(b.space.Context())
	}
	if !b.placed {
		say("standing in front of %s", t.Name)
	}
	b.placed = true
	if b.mode == modeLeave {
		b.mode = modeStay
	}
}

func (b *bot) distanceToTarget() float64 {
	return b.pos.Distance(b.target.Pos)
}
