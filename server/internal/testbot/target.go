package testbot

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
	// Farther than this, or in another space, a bot jumps next to its target instead of running.
	TeleportDistance = 2500.0
	// A bot starts running once its target is this much farther than its distance.
	FollowSlack = 150.0
	// Admin state lags the relay, so it only places the target while the relay is quiet.
	peerQuietSeconds = 1.5
)

type Vec struct {
	X, Y, Z float64
}

// Distance ignores the height.
func (v Vec) Distance(w Vec) float64 {
	return math.Hypot(w.X-v.X, w.Y-v.Y)
}

type FormKey struct {
	Plugin string
	ID     uint32
}

func (k FormKey) Ref() *pb.FormRef {
	if k.Plugin == "" {
		return nil
	}
	return &pb.FormRef{Plugin: k.Plugin, FormId: k.ID}
}

type Space struct {
	Cell, Worldspace FormKey
}

func (s Space) Context() *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_Context{Context: &pb.Context{
		InteriorCell: s.Cell.Ref(), Worldspace: s.Worldspace.Ref(), GraphEpoch: 1}}}
}

// Target is the player a bot stays with: found in the admin state, followed from the relay.
type Target struct {
	Slot    uint32
	Name    string
	Located bool
	Space   Space
	Pos     Vec
	Heading float64
	Speed   float64

	peerSeen time.Time
	// Names already listed while waiting for a choice between several players.
	listed string
}

// Locate finds the target by its slot, or without one the only player in the world that is not
// skipped and has the wanted name, if any. It returns the name of a target that has disconnected,
// which it forgets.
func (t *Target) Locate(players []adminclient.Player, wanted string, skip func(*adminclient.Player) bool,
	say func(format string, args ...any)) (lost string) {
	var found *adminclient.Player
	var candidates []*adminclient.Player
	for i := range players {
		p := &players[i]
		if p.Virtual || skip(p) {
			continue
		}
		if t.Slot != 0 && p.ID == strconv.FormatUint(uint64(t.Slot), 10) {
			found = p
			break
		}
		if t.Slot == 0 && p.InWorld && p.Position != nil && (wanted == "" || strings.EqualFold(p.Name, wanted)) {
			candidates = append(candidates, p)
		}
	}
	if t.Slot == 0 {
		switch {
		case len(candidates) == 1:
			found = candidates[0]
			slot, _ := strconv.ParseUint(found.ID, 10, 32)
			*t = Target{Slot: uint32(slot), Name: found.Name}
			say("target %s (slot %d)", t.Name, t.Slot)
		case len(candidates) > 1:
			names := make([]string, len(candidates))
			for i, c := range candidates {
				names[i] = c.Name
			}
			if listed := strings.Join(names, ", "); listed != t.listed {
				t.listed = listed
				say("several players are in the world (%s); choose one with target <name>", listed)
			}
		}
	}
	if found == nil {
		if t.Slot != 0 {
			lost = t.Name
			*t = Target{}
		}
		return lost
	}
	if !found.InWorld || found.Position == nil {
		t.Located = false
		return ""
	}
	if time.Since(t.peerSeen).Seconds() < peerQuietSeconds {
		return ""
	}
	t.Located = true
	t.Space = Space{}
	if c := found.InteriorCell; c != nil {
		t.Space.Cell = FormKey{c.Plugin, c.FormID}
	}
	if w := found.Worldspace; w != nil {
		t.Space.Worldspace = FormKey{w.Plugin, w.FormID}
	}
	t.Pos = Vec{found.Position.X, found.Position.Y, found.Position.Z}
	return ""
}

func (t *Target) observe(c *pb.Checkpoint) {
	x, y, z := wire.Position(c)
	t.Pos = Vec{x, y, z}
	t.Heading = float64(c.GetHeading()) / wire.HeadingSteps * 2 * math.Pi
	t.Speed = float64(c.GetSpeed())
	t.peerSeen = time.Now()
	t.Located = true
}

func (t *Target) observeContext(c *pb.Context) {
	t.Space = Space{FormKey{c.GetInteriorCell().GetPlugin(), c.GetInteriorCell().GetFormId()},
		FormKey{c.GetWorldspace().GetPlugin(), c.GetWorldspace().GetFormId()}}
}

// HandlePeer follows the target through a message on where peers are, and reports whether m is one.
func (t *Target) HandlePeer(m *pb.ServerMessage) bool {
	switch body := m.Message.(type) {
	case *pb.ServerMessage_PeerEnter:
		if body.PeerEnter.GetSlot() == t.Slot && t.Slot != 0 {
			if c := body.PeerEnter.GetContext(); c != nil {
				t.observeContext(c)
			}
			if s := body.PeerEnter.GetState(); s != nil {
				t.observe(s)
			}
		}
	case *pb.ServerMessage_PeerContext:
		if body.PeerContext.GetSlot() == t.Slot && t.Slot != 0 {
			t.observeContext(body.PeerContext.GetContext())
		}
	case *pb.ServerMessage_PeerStates:
		for _, s := range body.PeerStates.GetStates() {
			if s.GetPlayer() == t.Slot && t.Slot != 0 {
				t.observe(s)
			}
		}
	case *pb.ServerMessage_PeerLeave:
		if body.PeerLeave.GetSlot() == t.Slot {
			t.peerSeen = time.Time{}
		}
	default:
		return false
	}
	return true
}
