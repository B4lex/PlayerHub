package main

import (
	"context"
	"errors"
	"fmt"
	"strings"
	"time"

	"github.com/coder/websocket"
	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/session"
	"playerhub/server/internal/wire/pb"
)

const (
	tickInterval       = 50 * time.Millisecond
	maximumStepSeconds = 0.25
	connectTimeout     = 10 * time.Second
	reconnectDelay     = 5 * time.Second
	// A line every bot of a party receives, such as a party state, is printed once in this time.
	sharedLineSeconds = 2.0
)

// Closes after which reconnecting would be refused again or would take a session back from its
// new holder.
var finalCloses = []websocket.StatusCode{session.StatusProtocolMismatch, session.StatusDisplayNameTaken,
	session.StatusDisplayNameInvalid, session.StatusReplaced, session.StatusBanned, session.StatusKicked}

type shared struct {
	o      options
	events chan event
	bots   []*bot

	lastLine   string
	lastLineAt time.Time
}

type event struct {
	bot        *bot
	generation int
	message    *pb.ServerMessage
	err        error
}

func (s *shared) isBot(slot uint32) bool {
	for _, b := range s.bots {
		if b.conn != nil && b.slot == slot {
			return true
		}
	}
	return false
}

func (s *shared) isBotSession(session uint64) bool {
	for _, b := range s.bots {
		if b.session == session {
			return true
		}
	}
	return false
}

func (s *shared) allStopped() bool {
	for _, b := range s.bots {
		if !b.stopped {
			return false
		}
	}
	return true
}

func (s *shared) sayOnce(line string) {
	now := time.Now()
	if line == s.lastLine && now.Sub(s.lastLineAt).Seconds() < sharedLineSeconds {
		return
	}
	s.lastLine, s.lastLineAt = line, now
	say("%s", line)
}

type bot struct {
	s     *shared
	index int
	name  string
	token []byte
	ctx   context.Context

	conn *websocket.Conn
	// Counts connections, so events from a closed one are dropped.
	generation  int
	slot        uint32
	session     uint64
	stopped     bool
	reconnectAt time.Time
	players     map[uint32]*pb.PlayerIdentity

	mode       mode
	target     target
	targetName string
	placed     bool
	space      space
	pos        vec
	heading    float64
	chasing    bool
	sequence   uint64

	party      partyMirror
	partyLine  string
	received   *pb.PartyInvite
	sent       map[uint32]string
	autoAnswer bool
	health     float64
	drain      bool
	draining   bool
	vitalsDue  bool
	sentHealth int
	vitalsAt   time.Time
	chatID     uint32
	// Per connection, as the server counts it.
	hitSequence uint32

	sky               sky
	leaderEnvironment *pb.PartyEnvironment

	enemies    botEnemies
	enemyWatch enemyWatch

	companions     botCompanions
	companionWatch map[uint64]*companionWatch
}

func newBot(s *shared, index int, name string, token []byte, m mode) *bot {
	return &bot{s: s, index: index, name: name, token: token, mode: m, targetName: s.o.target,
		autoAnswer: s.o.autoAnswer, health: 1000, draining: true, enemies: newBotEnemies(),
		companions: newBotCompanions()}
}

func (b *bot) say(format string, args ...any) {
	say("[%s] "+format, append([]any{b.name}, args...)...)
}

func (b *bot) connect(ctx context.Context) error {
	b.ctx = ctx
	dialCtx, cancel := context.WithTimeout(ctx, connectTimeout)
	defer cancel()
	conn, _, err := websocket.Dial(dialCtx, b.s.o.url, &websocket.DialOptions{CompressionMode: websocket.CompressionDisabled})
	if err != nil {
		return err
	}
	conn.SetReadLimit(1 << 22)
	welcome, err := hello(dialCtx, conn, &pb.Hello{ProtocolVersion: uint32(pb.Protocol_PROTOCOL_VERSION),
		ViewRadius: uint32(b.s.o.viewRadius), DisplayName: b.name, SessionToken: b.token})
	if err != nil {
		conn.CloseNow()
		return err
	}
	b.conn = conn
	b.generation++
	b.slot, b.session = welcome.GetSlot(), welcome.GetSessionId()
	b.players = make(map[uint32]*pb.PlayerIdentity)
	b.party, b.received, b.sent = partyMirror{}, nil, make(map[uint32]string)
	b.vitalsDue, b.sentHealth = false, -1
	b.hitSequence = 0
	b.enemies.epoch, b.enemyWatch = 0, enemyWatch{}
	b.companions.epoch, b.companionWatch = 0, make(map[uint64]*companionWatch)
	b.placed, b.chasing = false, false
	b.say("connected, slot %d", b.slot)
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Appearance{Appearance: &pb.Appearance{
		Revision: 1, Name: b.name, Level: 10, Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746},
		Weight: 50, Height: 1, BodyTint: &pb.Color{R: 200, G: 170, B: 150},
		FaceMorphs: make([]float32, 19), FaceParts: make([]int32, 4)}}})
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Enter{Enter: &pb.Enter{}}})
	go b.read(ctx, conn, b.generation)
	return nil
}

func hello(ctx context.Context, conn *websocket.Conn, h *pb.Hello) (*pb.Welcome, error) {
	data, err := proto.Marshal(&pb.ClientMessage{Message: &pb.ClientMessage_Hello{Hello: h}})
	if err != nil {
		return nil, err
	}
	if err := conn.Write(ctx, websocket.MessageBinary, data); err != nil {
		return nil, err
	}
	_, data, err = conn.Read(ctx)
	if err != nil {
		var closeErr websocket.CloseError
		if errors.As(err, &closeErr) {
			return nil, fmt.Errorf("the server refused the bot: %d %s", closeErr.Code, closeErr.Reason)
		}
		return nil, err
	}
	var m pb.ServerMessage
	if err := proto.Unmarshal(data, &m); err != nil {
		return nil, err
	}
	welcome := m.GetWelcome()
	if welcome == nil {
		return nil, errors.New("the server's first message is not a welcome")
	}
	return welcome, nil
}

func (b *bot) read(ctx context.Context, conn *websocket.Conn, generation int) {
	for {
		_, data, err := conn.Read(ctx)
		e := event{bot: b, generation: generation, err: err}
		if err == nil {
			var m pb.ServerMessage
			if proto.Unmarshal(data, &m) != nil {
				continue
			}
			e.message = &m
		}
		select {
		case b.s.events <- e:
		case <-ctx.Done():
			return
		}
		if err != nil {
			return
		}
	}
}

func (b *bot) disconnect() {
	if b.conn != nil {
		b.conn.Close(websocket.StatusNormalClosure, "")
		b.conn = nil
	}
}

func (b *bot) post(m *pb.ClientMessage) {
	if b.conn == nil {
		return
	}
	data, err := proto.Marshal(m)
	if err == nil {
		err = b.conn.Write(b.ctx, websocket.MessageBinary, data)
	}
	if err != nil {
		b.lost(err)
	}
}

func (b *bot) lost(err error) {
	if b.conn == nil || b.ctx.Err() != nil {
		return
	}
	b.conn.CloseNow()
	b.conn = nil
	code := websocket.CloseStatus(err)
	for _, final := range finalCloses {
		if code == final {
			b.stopped = true
			b.say("disconnected by the server (%d); stopped", code)
			return
		}
	}
	b.reconnectAt = time.Now().Add(reconnectDelay)
	b.say("disconnected: %v; reconnecting in %.0f s", err, reconnectDelay.Seconds())
}

func (b *bot) receive(e event) {
	if e.generation != b.generation || b.conn == nil {
		return
	}
	if e.err != nil {
		b.lost(e.err)
		return
	}
	switch body := e.message.Message.(type) {
	case *pb.ServerMessage_Roster:
		for _, p := range body.Roster.GetJoined() {
			b.players[p.GetSlot()] = p
		}
		if left := body.Roster.GetLeft(); left != 0 {
			delete(b.players, left)
		}
	case *pb.ServerMessage_ChatMessage:
		b.receiveChat(body.ChatMessage)
	case *pb.ServerMessage_ChatResult:
		if r := body.ChatResult; r.GetRejection() != pb.ChatRejection_CHAT_REJECTION_NONE {
			b.say("chat message %d rejected: %s", r.GetRequestId(), enumName(r.GetRejection().String(), "CHAT_REJECTION_"))
		}
	default:
		if !b.handlePeer(e.message) && !b.handleSharedActors(e.message) {
			b.handleParty(e.message)
		}
	}
}

func (b *bot) tick(ctx context.Context, now time.Time, dt float64) {
	if b.conn == nil {
		if b.stopped || now.Before(b.reconnectAt) {
			return
		}
		if err := b.connect(ctx); err != nil {
			b.reconnectAt = now.Add(reconnectDelay)
			b.say("cannot reconnect: %v; retrying in %.0f s", err, reconnectDelay.Seconds())
		}
		return
	}
	b.updateHealth(dt)
	b.sendVitals(now)
	b.advanceSky(now, dt)
	b.move(dt)
	if b.placed {
		b.sendCheckpoint(now)
	}
	b.tickEnemies(now, dt)
	b.tickCompanions(now, dt)
}

func (b *bot) playerByName(name string) *pb.PlayerIdentity {
	for _, p := range b.players {
		if strings.EqualFold(p.GetName(), name) {
			return p
		}
	}
	return nil
}

func enumName(value, prefix string) string {
	return strings.ToLower(strings.TrimPrefix(value, prefix))
}
