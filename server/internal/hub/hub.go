package hub

import (
	"bytes"
	"errors"
	"log/slog"
	"math"
	"slices"
	"time"

	"playerhub/server/internal/clock"
	"playerhub/server/internal/config"
	"playerhub/server/internal/delivery"
	"playerhub/server/internal/interest"
	"playerhub/server/internal/limit"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/voice"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
	"playerhub/server/internal/world"
)

var (
	ErrUnknownPlayer    = errors.New("unknown player")
	ErrRateLimited      = errors.New("rate limited")
	ErrNotPlaced        = errors.New("not in world")
	ErrUnknownRecipient = errors.New("unknown recipient")
	ErrTooManyVanished  = errors.New("too many vanished players")
)

type Recorder interface {
	Record(slot uint32, m *pb.ClientMessage)
	Stop(slot uint32, reason string)
}

type Options struct {
	Clock              clock.Clock
	ActionsPerSecond   float64
	ActionBurst        float64
	Interest           interest.Config
	EntersPerSecond    float64
	ChatNearbyRadius   float64
	TradeRequestRadius float64
	TradeKeepRadius    float64
	TradeInviteSeconds float64
	PartyInviteSeconds float64
	// A disconnected party member's seat is kept this long.
	PartyReconnectSeconds float64
	Recorder              Recorder
	Logger                *slog.Logger
	OnChange              func()
	// OnGlobalChat runs on the hub loop for each accepted Global line, so it must not block.
	OnGlobalChat func(speaker *pb.PlayerIdentity, text string)
	// Listeners beyond it are sent none of a speaker's voice.
	VoiceRadius float64
	Combat      CombatOptions
	Sharing     SharingOptions
	// OnHitRejected runs on the hub loop for each hit dropped, with one of the Hit reasons.
	OnHitRejected func(reason string)
}

type member struct {
	*world.Player
	outbox *delivery.Outbox
	view   interest.View

	subscribers    []*member
	subscribed     map[uint32]*subscription
	heldAppearance map[uint32]uint64
	heldEquipment  map[uint32]uint64
	heldEffects    map[uint32]uint64
	nearby         map[uint32]uint64
	nearbyDue      time.Time

	// The context view.Space was taken from, so a checkpoint recomputes it only after a change.
	spaceContext *pb.Context

	changed     bool
	distributed *pb.Checkpoint
	forceNext   bool
	touched     bool
	phase       int

	actions limit.TokenBucket
	chat    chatThrottle
	enters  limit.TokenBucket
	inspect limit.TokenBucket

	trade         *trade
	tradeRequests limit.TokenBucket
	tradeOffers   limit.TokenBucket

	party *party
	// The invitation waiting for this player's answer; a hidden one is not set.
	partyInvite      *partyInvite
	partyInvites     []*partyInvite
	partyRequests    limit.TokenBucket
	partyVitals      limit.TokenBucket
	partySettings    limit.TokenBucket
	partyEnvironment limit.TokenBucket
	partyTeleports   limit.TokenBucket
	// The destruction stage changes this player relays to its party.
	objectDestructions limit.TokenBucket
	mechanismStates    limit.TokenBucket

	// The last hit sequence accepted from this client.
	hitSequence uint32
	meleeHits   limit.TokenBucket
	arrowHits   limit.TokenBucket
	spellHits   limit.TokenBucket
	// Measured by the session's WebSocket pings; zero until the first.
	roundTrip time.Duration

	// By pb.RosterKind: its enemies as a party leader, and its companions as any member.
	rosters [len(rosterKinds)]roster
	// The epochs of the rosters it receives.
	scopes map[scopeKey]uint32
	// As a leader, its enemies' hits on the members and on their companions.
	enemyHits          limit.TokenBucket
	enemyCompanionHits limit.TokenBucket
	// Its companions' hits on the leader's enemies.
	companionHits limit.TokenBucket

	// Set for a client whose server carries voice.
	voice        *voice.Endpoint
	voiceTargets []*voice.Endpoint
	voiceDirty   bool
}

type subscription struct {
	since    time.Time
	interval time.Duration
	weight   float64
	// The recipient is sent the peer's skeleton pose.
	pose bool
}

type posedPeer struct {
	sub      *subscription
	slot     uint32
	distance float64
}

type candidate struct {
	peer      *member
	distance  float64
	incumbent bool
	pinned    bool
}

type Identity struct {
	Session     uint64
	DisplayName string
	Role        uint32
	Token       []byte
	Voice       *voice.Endpoint
}

type Hub struct {
	opts       Options
	members    map[uint32]*member
	recipients []*member
	nextSlot   uint32
	sessions   map[uint64]uint32
	changed    []*member
	// The Roles message a connecting client is sent; nil without roles.
	roles []byte

	phase     int
	touched   [][]*member
	phaseLoad []int

	rules      *interest.Rules
	grid       *interest.Grid
	hidden     interest.Hidden
	pairs      interest.Pairs
	candidates []candidate
	posed      []posedPeer

	nearbyGrid   *interest.Grid
	nearbyPass   uint64
	nearbyJoined []uint32
	nearbyLeft   []uint32

	trades    map[uint32]*trade
	nextTrade uint32

	parties         map[uint32]*party
	partySessions   map[uint64]*party
	partyInvites    map[uint32]*partyInvite
	nextParty       uint32
	nextPartyInvite uint32
	nextEpoch       uint32
	// Seats kept for disconnected members, so expiry skips the parties without one.
	partyOffline int

	hitRejections       map[string]int
	hitRejectionsLogged time.Time

	voiceDirty   []*member
	voiceScratch []*voice.Endpoint
}

// NewOptions takes what the server's configuration sets.
func NewOptions(c config.Config) Options {
	opts := Options{
		ActionsPerSecond:      c.Limits.ActionsPerSecond,
		ActionBurst:           c.Limits.ActionBurst,
		Interest:              interest.Config(c.Interest),
		ChatNearbyRadius:      c.Chat.NearbyRadius,
		TradeRequestRadius:    c.Trade.RequestRadius,
		TradeKeepRadius:       c.Trade.KeepRadius,
		TradeInviteSeconds:    c.Trade.InviteSeconds,
		PartyInviteSeconds:    c.Party.InviteSeconds,
		PartyReconnectSeconds: c.Party.ReconnectSeconds,
		VoiceRadius:           c.Voice.Radius,
		Combat:                combatOptions(c.Combat),
		Sharing:               SharingOptions{Distance: c.Enemies.ShareDistance},
	}
	if c.Budget.Enabled {
		opts.EntersPerSecond = c.Budget.EntersPerSecond
	}
	return opts
}

func New(opts Options) *Hub {
	defaults := NewOptions(config.Default())
	if opts.Clock == nil {
		opts.Clock = clock.Real{}
	}
	if opts.Logger == nil {
		opts.Logger = slog.Default()
	}
	if opts.OnChange == nil {
		opts.OnChange = func() {}
	}
	if opts.OnGlobalChat == nil {
		opts.OnGlobalChat = func(*pb.PlayerIdentity, string) {}
	}
	if opts.ActionsPerSecond == 0 {
		opts.ActionsPerSecond, opts.ActionBurst = defaults.ActionsPerSecond, defaults.ActionBurst
	}
	if opts.Interest == (interest.Config{}) {
		opts.Interest = defaults.Interest
	}
	if opts.ChatNearbyRadius == 0 {
		opts.ChatNearbyRadius = defaults.ChatNearbyRadius
	}
	if opts.TradeRequestRadius == 0 {
		opts.TradeRequestRadius, opts.TradeKeepRadius = defaults.TradeRequestRadius, defaults.TradeKeepRadius
	}
	if opts.TradeInviteSeconds == 0 {
		opts.TradeInviteSeconds = defaults.TradeInviteSeconds
	}
	if opts.PartyInviteSeconds == 0 {
		opts.PartyInviteSeconds = defaults.PartyInviteSeconds
	}
	if opts.PartyReconnectSeconds == 0 {
		opts.PartyReconnectSeconds = defaults.PartyReconnectSeconds
	}
	if opts.VoiceRadius == 0 {
		opts.VoiceRadius = defaults.VoiceRadius
	}
	if opts.Combat == (CombatOptions{}) {
		opts.Combat = defaults.Combat
	}
	if opts.OnHitRejected == nil {
		opts.OnHitRejected = func(string) {}
	}
	h := &Hub{
		opts: opts, members: make(map[uint32]*member), sessions: make(map[uint64]uint32),
		grid: interest.NewGrid(opts.Interest.LeaveRadius), hidden: interest.Hidden{}, pairs: interest.Pairs{},
		nearbyGrid: interest.NewGrid(opts.ChatNearbyRadius), trades: make(map[uint32]*trade),
		parties: make(map[uint32]*party), partySessions: make(map[uint64]*party),
		partyInvites: make(map[uint32]*partyInvite), hitRejections: make(map[string]int),
	}
	h.rules = interest.NewRules(opts.Interest, h.hidden, h.pairs, interest.Vanished{})
	h.usePhases(1)
	return h
}

// usePhases must run before the first recipient connects.
func (h *Hub) usePhases(phases int) {
	h.phase, h.touched, h.phaseLoad = 0, make([][]*member, phases), make([]int, phases)
}

func (h *Hub) Connect(kind world.Kind, outbox *delivery.Outbox) uint32 {
	return h.connect(kind, outbox, Identity{})
}

func (h *Hub) ConnectClient(outbox *delivery.Outbox, identity Identity) (slot, replaced uint32) {
	if previous, ok := h.sessions[identity.Session]; ok {
		replaced = previous
		h.disconnect(previous, true)
	}
	slot = h.connect(world.KindClient, outbox, identity)
	h.sessions[identity.Session] = slot
	m := h.members[slot]
	if h.roles != nil {
		outbox.AppendGlobal(h.roles)
	}
	roster := &pb.Roster{}
	for _, r := range h.recipients {
		if r.listed() {
			roster.Joined = append(roster.Joined, h.identity(r))
		}
	}
	outbox.AppendGlobal(rosterMessage(roster))
	h.announce(m, &pb.Roster{Joined: []*pb.PlayerIdentity{h.identity(m)}})
	h.rejoinParty(m)
	return slot, replaced
}

// SetRoles sends every client the server's roles in place of those it had. A member whose
// role is not among them is left without one.
func (h *Hub) SetRoles(roles []*pb.Role) {
	known := make(map[uint32]bool, len(roles))
	for _, role := range roles {
		known[role.GetId()] = true
	}
	for _, m := range h.members {
		if !known[m.Role] {
			m.Role = 0
		}
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_Roles{Roles: &pb.Roles{Roles: roles}}})
	h.roles = nil
	if len(roles) != 0 {
		h.roles = bytes
	}
	for _, r := range h.recipients {
		r.outbox.AppendGlobal(bytes)
	}
}

// SetRole gives the role to the session's connected player, if any, and tells every client,
// the player included.
func (h *Hub) SetRole(session uint64, role uint32) {
	slot, ok := h.sessions[session]
	if !ok {
		return
	}
	m := h.members[slot]
	if m.Role == role {
		return
	}
	m.Role = role
	bytes := rosterMessage(&pb.Roster{Joined: []*pb.PlayerIdentity{h.identity(m)}})
	for _, r := range h.recipients {
		if r.listed() {
			r.outbox.AppendGlobal(bytes)
		}
	}
	h.refreshPartyRole(m)
	h.opts.OnChange()
}

func (m *member) listed() bool {
	return m.outbox != nil && m.Session != 0
}

// send does nothing for a nil or disconnected member.
func (m *member) send(message *pb.ServerMessage) {
	if m != nil && m.outbox != nil {
		m.outbox.AppendGlobal(wire.Marshal(message))
	}
}

func rosterMessage(roster *pb.Roster) []byte {
	return wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_Roster{Roster: roster}})
}

func (h *Hub) announce(m *member, roster *pb.Roster) {
	bytes := rosterMessage(roster)
	for _, r := range h.recipients {
		if r != m && r.listed() {
			r.outbox.AppendGlobal(bytes)
		}
	}
}

func (h *Hub) connect(kind world.Kind, outbox *delivery.Outbox, identity Identity) uint32 {
	h.nextSlot++
	m := &member{
		Player: &world.Player{Slot: h.nextSlot, Kind: kind, ConnectedAt: h.opts.Clock.Now(),
			Session: identity.Session, DisplayName: identity.DisplayName, Role: identity.Role},
		outbox:         outbox,
		subscribed:     make(map[uint32]*subscription),
		heldAppearance: make(map[uint32]uint64),
		heldEquipment:  make(map[uint32]uint64),
		heldEffects:    make(map[uint32]uint64),
		nearby:         make(map[uint32]uint64),
		scopes:         make(map[scopeKey]uint32),
		voice:          identity.Voice,
	}
	for kind := range m.rosters {
		m.rosters[kind].actors = make(map[uint32]*sharedActor)
	}
	m.view.Slot, m.view.Session = m.Slot, identity.Session
	h.members[m.Slot] = m
	if outbox != nil {
		m.phase = slices.Index(h.phaseLoad, slices.Min(h.phaseLoad))
		h.phaseLoad[m.phase]++
		h.recipients = append(h.recipients, m)
		welcome := &pb.Welcome{Slot: m.Slot, SessionId: identity.Session, DisplayName: identity.DisplayName,
			SessionToken: identity.Token}
		if m.voice != nil {
			m.voice.SetSlot(m.Slot)
			welcome.Voice = m.voice.Access()
		}
		outbox.AppendGlobal(wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_Welcome{Welcome: welcome}}))
	}
	h.opts.OnChange()
	return m.Slot
}

func (h *Hub) Disconnect(slot uint32) {
	h.disconnect(slot, false)
}

// disconnect with replaced set is for a session whose new connection follows at once.
func (h *Hub) disconnect(slot uint32, replaced bool) {
	m, ok := h.members[slot]
	if !ok {
		return
	}
	if h.opts.Recorder != nil {
		h.opts.Recorder.Stop(slot, "disconnected")
	}
	if m.trade != nil {
		h.closeTrade(m.trade, pb.TradeCloseReason_TRADE_CLOSE_REASON_DISCONNECTED)
	}
	h.disconnectParty(m, replaced)
	for peer := range m.subscribed {
		h.members[peer].subscribers = remove(h.members[peer].subscribers, m)
		h.markVoice(h.members[peer])
	}
	if m.voice != nil {
		m.voice.SetTargets(nil)
	}
	leave := leaveMessage(slot, pb.LeaveReason_LEAVE_REASON_DISCONNECTED)
	for _, r := range h.recipients {
		// The roster's leave takes the slot out of the client's nearby players too.
		delete(r.nearby, slot)
		_, subscribed := r.subscribed[slot]
		_, holdsAppearance := r.heldAppearance[slot]
		_, holdsEquipment := r.heldEquipment[slot]
		_, holdsEffects := r.heldEffects[slot]
		if !subscribed && !holdsAppearance && !holdsEquipment && !holdsEffects {
			continue
		}
		delete(r.subscribed, slot)
		delete(r.heldAppearance, slot)
		delete(r.heldEquipment, slot)
		delete(r.heldEffects, slot)
		r.outbox.Leave(slot, leave)
	}
	delete(h.members, slot)
	if m.outbox != nil {
		h.recipients = remove(h.recipients, m)
		h.phaseLoad[m.phase]--
	}
	h.grid.Remove(slot)
	h.nearbyGrid.Remove(slot)
	delete(h.hidden, slot)
	for pair := range h.pairs {
		if pair.Viewer == slot || pair.Target == slot {
			delete(h.pairs, pair)
		}
	}
	m.changed = false
	if h.sessions[m.Session] == slot {
		delete(h.sessions, m.Session)
	}
	if m.listed() {
		h.announce(m, &pb.Roster{Left: slot})
	}
	h.opts.OnChange()
}

func (h *Hub) Handle(slot uint32, message *pb.ClientMessage) error {
	return h.HandleReceived(slot, message, h.opts.Clock.Now())
}

// HandleReceived handles a message read at received, which ages a relayed hit by its wait.
func (h *Hub) HandleReceived(slot uint32, message *pb.ClientMessage, received time.Time) error {
	m, ok := h.members[slot]
	if !ok {
		return ErrUnknownPlayer
	}
	switch body := message.Message.(type) {
	case *pb.ClientMessage_Enter:
		if m.Enter() {
			h.record(slot, message)
			h.opts.OnChange()
		}
	case *pb.ClientMessage_Exit:
		h.exit(m, message)
	case *pb.ClientMessage_Context:
		return h.setContext(m, body.Context, message)
	case *pb.ClientMessage_Checkpoint:
		return h.setCheckpoint(m, body.Checkpoint, message)
	case *pb.ClientMessage_Action:
		return h.relayAction(m, body.Action, message)
	case *pb.ClientMessage_Appearance:
		return h.setAppearance(m, body.Appearance, message)
	case *pb.ClientMessage_Equipment:
		return h.setEquipment(m, body.Equipment, message)
	case *pb.ClientMessage_Effects:
		return h.setEffects(m, body.Effects, message)
	case *pb.ClientMessage_Chat:
		return h.chat(m, body.Chat)
	case *pb.ClientMessage_Vanish:
		return h.vanish(m, body.Vanish)
	case *pb.ClientMessage_Inspect:
		return h.inspect(m, body.Inspect)
	case *pb.ClientMessage_TradeRequest:
		return h.requestTrade(m, body.TradeRequest)
	case *pb.ClientMessage_TradeAnswer:
		return h.answerTrade(m, body.TradeAnswer)
	case *pb.ClientMessage_TradeOffer:
		return h.offerTrade(m, body.TradeOffer)
	case *pb.ClientMessage_TradeReport:
		return h.reportTrade(m, body.TradeReport)
	case *pb.ClientMessage_TradeAccept:
		return h.acceptTrade(m, body.TradeAccept)
	case *pb.ClientMessage_TradeCancel:
		return h.cancelTrade(m, body.TradeCancel)
	case *pb.ClientMessage_TradePluginQuery:
		return h.queryTradePlugins(m, body.TradePluginQuery)
	case *pb.ClientMessage_TradePluginReply:
		return h.replyTradePlugins(m, body.TradePluginReply)
	case *pb.ClientMessage_PartyRequest:
		return h.requestParty(m, body.PartyRequest)
	case *pb.ClientMessage_PartyAnswer:
		return h.answerParty(m, body.PartyAnswer)
	case *pb.ClientMessage_PartyLeave:
		return h.leaveParty(m)
	case *pb.ClientMessage_PartyKick:
		return h.kickParty(m, body.PartyKick)
	case *pb.ClientMessage_PartyVitals:
		return h.partyVitals(m, body.PartyVitals)
	case *pb.ClientMessage_PartySettings:
		return h.setPartySettings(m, body.PartySettings)
	case *pb.ClientMessage_PartyEnvironment:
		return h.partyEnvironment(m, body.PartyEnvironment)
	case *pb.ClientMessage_ObjectDestruction:
		return h.objectDestruction(m, body.ObjectDestruction)
	case *pb.ClientMessage_MechanismState:
		return h.mechanismState(m, body.MechanismState)
	case *pb.ClientMessage_PartyTeleport:
		return h.partyTeleport(m, body.PartyTeleport)
	case *pb.ClientMessage_Hit:
		return h.hit(m, body.Hit, received)
	case *pb.ClientMessage_SharedActorInfo:
		return h.sharedActorInfo(m, body.SharedActorInfo)
	case *pb.ClientMessage_SharedActorRemove:
		return h.sharedActorRemove(m, body.SharedActorRemove)
	case *pb.ClientMessage_SharedActorStates:
		return h.sharedActorStates(m, body.SharedActorStates)
	case *pb.ClientMessage_SharedActorActions:
		return h.sharedActorActions(m, body.SharedActorActions)
	default:
		return validate.ErrUnexpected
	}
	return nil
}

func (h *Hub) Tick() {
	h.updateDirtyVoice()
	for _, m := range h.changed {
		if m.changed {
			h.distribute(m)
		}
	}
	clear(h.changed)
	h.changed = h.changed[:0]
	touched := h.touched[h.phase]
	for _, r := range touched {
		r.touched = false
		r.outbox.Signal()
	}
	clear(touched)
	h.touched[h.phase] = touched[:0]
	h.phase = (h.phase + 1) % len(h.touched)
}

func (h *Hub) UpdateInterest() {
	now := h.opts.Clock.Now()
	for _, r := range h.recipients {
		if r.Placed() {
			h.evaluateViewer(r, now)
		}
	}
	h.updateNearbyPlayers(now)
	h.expireTrades(now)
	h.expireParties(now)
	h.updateAllRosters()
	// Distances change without subscription changes.
	for _, r := range h.recipients {
		h.updateVoiceTargets(r)
	}
}

func (h *Hub) SetViewRadius(slot uint32, radius float64) {
	if m, ok := h.members[slot]; ok {
		m.view.Radius = radius
	}
}

func (h *Hub) SetVanished(slot uint32, sessions []uint64) {
	m, ok := h.members[slot]
	if !ok || len(sessions) == 0 {
		return
	}
	m.view.Vanished = make(map[uint64]bool, len(sessions))
	for _, session := range sessions {
		m.view.Vanished[session] = true
	}
}

func (h *Hub) vanish(m *member, v *pb.Vanish) error {
	session, vanished := v.GetSessionId(), v.GetVanished()
	if m.view.Vanished[session] == vanished {
		return nil
	}
	if vanished {
		if len(m.view.Vanished) >= validate.MaximumVanished {
			return ErrTooManyVanished
		}
		if m.view.Vanished == nil {
			m.view.Vanished = make(map[uint64]bool)
		}
		m.view.Vanished[session] = true
	} else {
		delete(m.view.Vanished, session)
	}
	if slot, ok := h.sessions[session]; ok {
		h.evaluatePair(m, h.members[slot], h.opts.Clock.Now())
	}
	return nil
}

func (h *Hub) inspect(m *member, request *pb.Inspect) error {
	if m.outbox == nil {
		return nil
	}
	if !m.inspect.Allow(h.opts.Clock.Now(), inspectsPerSecond, inspectBurst) {
		return ErrRateLimited
	}
	inspection := &pb.Inspection{Slot: request.GetSlot()}
	if target := h.members[request.GetSlot()]; target != nil && target.listed() {
		c := target.Context
		inspection.Level = target.Appearance.GetLevel()
		inspection.InteriorCell, inspection.Worldspace, inspection.Location = c.GetInteriorCell(), c.GetWorldspace(), c.GetLocation()
	}
	m.outbox.AppendGlobal(wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_Inspection{Inspection: inspection}}))
	return nil
}

func (h *Hub) SetHidden(slot uint32, hidden bool) bool {
	m, ok := h.members[slot]
	if !ok {
		return false
	}
	if hidden {
		h.hidden[slot] = true
	} else {
		delete(h.hidden, slot)
	}
	if m.Placed() {
		h.evaluateTarget(m, h.opts.Clock.Now())
	}
	h.opts.OnChange()
	return true
}

func (h *Hub) SetExcluded(viewer, target uint32, excluded bool) bool {
	r, ok := h.members[viewer]
	peer, found := h.members[target]
	if !ok || !found || viewer == target {
		return false
	}
	pair := interest.Pair{Viewer: viewer, Target: target}
	if excluded {
		h.pairs[pair] = true
	} else {
		delete(h.pairs, pair)
	}
	h.evaluatePair(r, peer, h.opts.Clock.Now())
	h.opts.OnChange()
	return true
}

func (h *Hub) Hidden(slot uint32) bool {
	return h.hidden[slot]
}

func (h *Hub) Exclusions() []interest.Pair {
	pairs := make([]interest.Pair, 0, len(h.pairs))
	for pair := range h.pairs {
		pairs = append(pairs, pair)
	}
	slices.SortFunc(pairs, func(a, b interest.Pair) int {
		if a.Viewer != b.Viewer {
			return int(a.Viewer) - int(b.Viewer)
		}
		return int(a.Target) - int(b.Target)
	})
	return pairs
}

func (h *Hub) Player(slot uint32) *world.Player {
	if m, ok := h.members[slot]; ok {
		return m.Player
	}
	return nil
}

func (h *Hub) Players(f func(p *world.Player, visible int, outbox *delivery.Outbox)) {
	for _, m := range h.members {
		f(m.Player, len(m.subscribed), m.outbox)
	}
}

func (h *Hub) Name(slot uint32) string {
	if m, ok := h.members[slot]; ok {
		return m.Name()
	}
	return ""
}

func (h *Hub) InitialMessages(slot uint32) []*pb.ClientMessage {
	m, ok := h.members[slot]
	if !ok {
		return nil
	}
	var messages []*pb.ClientMessage
	if m.InWorld {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Enter{Enter: &pb.Enter{}}})
	} else {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Exit{Exit: &pb.Exit{}}})
	}
	if m.Appearance != nil {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Appearance{Appearance: m.Appearance}})
	}
	if m.Equipment != nil {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Equipment{Equipment: m.Equipment}})
	}
	if m.Effects != nil {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Effects{Effects: m.Effects}})
	}
	if m.Context != nil {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Context{Context: m.Context}})
	}
	if m.Checkpoint != nil {
		messages = append(messages, &pb.ClientMessage{Message: &pb.ClientMessage_Checkpoint{Checkpoint: m.Checkpoint}})
	}
	return messages
}

func (h *Hub) exit(m *member, message *pb.ClientMessage) {
	previous := m.Context
	if !m.Exit() {
		return
	}
	m.changed = false
	h.record(m.Slot, message)
	h.unplace(m, pb.LeaveReason_LEAVE_REASON_EXITED)
	h.checkTradeRange(m)
	h.partyMemberMoved(m)
	h.refreshPartyLocation(m, previous)
	h.opts.OnChange()
}

func (h *Hub) unplace(m *member, reason pb.LeaveReason) {
	h.grid.Remove(m.Slot)
	h.nearbyGrid.Remove(m.Slot)
	h.unsubscribeAll(m, reason)
	for peer := range m.subscribed {
		h.unsubscribe(m, h.members[peer], pb.LeaveReason_LEAVE_REASON_VIEWER_UNPLACED)
	}
}

func (h *Hub) setContext(m *member, c *pb.Context, message *pb.ClientMessage) error {
	wasPlaced, previous := m.Placed(), m.Context
	change, err := m.SetContext(c)
	if err != nil || change == world.ContextUnchanged {
		return err
	}
	h.record(m.Slot, message)
	h.opts.OnChange()
	m.forceNext = true
	h.checkTradeForm(m)
	h.refreshPartyLocation(m, previous)
	if change == world.ContextMoved {
		// The stored position belonged to the old space; the next checkpoint places the player
		// in the new one.
		m.changed = false
		if wasPlaced {
			h.unplace(m, pb.LeaveReason_LEAVE_REASON_OUT_OF_RANGE)
		}
		h.checkTradeRange(m)
		h.partyMemberMoved(m)
		return nil
	}
	if !m.Placed() || len(m.subscribers) == 0 {
		return nil
	}
	h.distribute(m)
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerContext{
		PeerContext: &pb.PeerContext{Slot: m.Slot, Context: c}}})
	for _, r := range m.subscribers {
		r.outbox.Append(m.Slot, bytes)
	}
	return nil
}

func (h *Hub) setCheckpoint(m *member, c *pb.Checkpoint, message *pb.ClientMessage) error {
	wasPlaced, wasPosed := m.Placed(), m.Posed()
	if err := m.SetCheckpoint(c); err != nil {
		return err
	}
	h.record(m.Slot, message)
	h.opts.OnChange()
	if m.spaceContext != m.Context {
		m.spaceContext = m.Context
		m.view.Space = interest.SpaceOf(m.Context)
	}
	m.view.X, m.view.Y, _ = wire.Position(c)
	h.grid.Update(&m.view)
	nearby := nearbyView(&m.view)
	h.nearbyGrid.Update(&nearby)
	h.checkTradeRange(m)
	if !wasPlaced {
		// PeerEnter carries this checkpoint.
		m.distributed, m.forceNext = c, false
		now := h.opts.Clock.Now()
		h.evaluateTarget(m, now)
		h.evaluateViewer(m, now)
		return nil
	}
	if m.Posed() != wasPosed {
		for _, r := range m.subscribers {
			h.assignPoses(r)
		}
	}
	if !m.forceNext && sameSample(m.distributed, c) {
		return nil
	}
	if !m.changed {
		m.changed = true
		h.changed = append(h.changed, m)
	}
	return nil
}

func (h *Hub) relayAction(m *member, a *pb.Action, message *pb.ClientMessage) error {
	if !m.actions.Allow(h.opts.Clock.Now(), h.opts.ActionsPerSecond, h.opts.ActionBurst) {
		return ErrRateLimited
	}
	if err := m.AcceptAction(a); err != nil {
		return err
	}
	h.record(m.Slot, message)
	if len(m.subscribers) == 0 {
		return nil
	}
	h.distribute(m)
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerAction{
		PeerAction: &pb.PeerAction{Slot: m.Slot, Action: a}}})
	anchor, sequence := a.GetCheckpointSequence(), m.Checkpoint.GetSequence()
	for _, r := range m.subscribers {
		r.outbox.AppendAnchored(m.Slot, anchor, sequence, m.EntryFor(r.subscribed[m.Slot].pose), bytes)
	}
	return nil
}

func (h *Hub) setAppearance(m *member, a *pb.Appearance, message *pb.ClientMessage) error {
	if err := m.SetAppearance(a); err != nil {
		return err
	}
	h.record(m.Slot, message)
	h.opts.OnChange()
	h.relayAppearance(m)
	h.refreshPartyAppearance(m)
	return nil
}

func (h *Hub) relayAppearance(m *member) {
	if len(m.subscribers) == 0 {
		return
	}
	a := m.Appearance
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerAppearance{
		PeerAppearance: &pb.PeerAppearance{Slot: m.Slot, Appearance: a}}})
	for _, r := range m.subscribers {
		r.heldAppearance[m.Slot] = a.GetRevision()
		r.outbox.Replace(m.Slot, delivery.ReplaceAppearance, bytes)
	}
}

func (h *Hub) setEquipment(m *member, e *pb.Equipment, message *pb.ClientMessage) error {
	if err := m.SetEquipment(e); err != nil {
		return err
	}
	h.record(m.Slot, message)
	if len(m.subscribers) == 0 {
		return nil
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerEquipment{
		PeerEquipment: &pb.PeerEquipment{Slot: m.Slot, Equipment: e}}})
	for _, r := range m.subscribers {
		r.heldEquipment[m.Slot] = e.GetRevision()
		r.outbox.Replace(m.Slot, delivery.ReplaceEquipment, bytes)
	}
	return nil
}

func (h *Hub) setEffects(m *member, e *pb.Effects, message *pb.ClientMessage) error {
	if err := m.SetEffects(e); err != nil {
		return err
	}
	h.record(m.Slot, message)
	if len(m.subscribers) == 0 {
		return nil
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerEffects{
		PeerEffects: &pb.PeerEffects{Slot: m.Slot, Effects: e}}})
	for _, r := range m.subscribers {
		r.heldEffects[m.Slot] = e.GetRevision()
		r.outbox.Replace(m.Slot, delivery.ReplaceEffects, bytes)
	}
	return nil
}

func (h *Hub) identity(m *member) *pb.PlayerIdentity {
	return &pb.PlayerIdentity{Slot: m.Slot, Name: m.Name(), SessionId: m.Session, Role: m.Role}
}

func chatRejection(err error) pb.ChatRejection {
	switch {
	case err == nil:
		return pb.ChatRejection_CHAT_REJECTION_NONE
	case errors.Is(err, ErrRateLimited):
		return pb.ChatRejection_CHAT_REJECTION_RATE_LIMITED
	case errors.Is(err, ErrNotPlaced):
		return pb.ChatRejection_CHAT_REJECTION_NOT_IN_WORLD
	case errors.Is(err, ErrUnknownRecipient):
		return pb.ChatRejection_CHAT_REJECTION_UNKNOWN_RECIPIENT
	case errors.Is(err, ErrNotInParty):
		return pb.ChatRejection_CHAT_REJECTION_NOT_IN_PARTY
	}
	return pb.ChatRejection_CHAT_REJECTION_INVALID
}

func (h *Hub) chat(m *member, request *pb.ChatSend) error {
	line := &pb.ChatMessage{Channel: request.GetChannel()}
	text, err := validate.Chat(request)
	var recipient *member
	if err == nil {
		switch line.Channel {
		case pb.ChatChannel_CHAT_CHANNEL_NEARBY:
			if !m.Placed() {
				err = ErrNotPlaced
			}
		case pb.ChatChannel_CHAT_CHANNEL_WHISPER:
			recipient = h.members[request.GetRecipient()]
			if recipient == nil || recipient.outbox == nil {
				err = ErrUnknownRecipient
			}
		case pb.ChatChannel_CHAT_CHANNEL_PARTY:
			if m.party == nil {
				err = ErrNotInParty
			}
		}
	}
	if err == nil && !m.chat.allow(h.opts.Clock.Now()) {
		err = ErrRateLimited
	}
	if m.outbox != nil {
		result := &pb.ChatResult{RequestId: request.GetRequestId(), Rejection: chatRejection(err)}
		m.outbox.AppendGlobal(wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_ChatResult{ChatResult: result}}))
	}
	if err != nil {
		return err
	}
	line.Sender, line.Text = h.identity(m), text
	if recipient != nil {
		line.Recipient = h.identity(recipient)
	}
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_ChatMessage{ChatMessage: line}})
	switch line.Channel {
	case pb.ChatChannel_CHAT_CHANNEL_NEARBY:
		for _, r := range h.recipients {
			if h.hearsNearby(r, m) {
				r.outbox.AppendGlobal(bytes)
			}
		}
	case pb.ChatChannel_CHAT_CHANNEL_WHISPER:
		if m.outbox != nil {
			m.outbox.AppendGlobal(bytes)
		}
		if recipient != m {
			recipient.outbox.AppendGlobal(bytes)
		}
	case pb.ChatChannel_CHAT_CHANNEL_PARTY:
		h.relayToParty(m.party, nil, bytes)
	default:
		for _, r := range h.recipients {
			r.outbox.AppendGlobal(bytes)
		}
		h.opts.OnGlobalChat(line.Sender, text)
	}
	return nil
}

func (h *Hub) hearsNearby(r, sender *member) bool {
	if !r.Placed() || r.view.Space != sender.view.Space {
		return false
	}
	dx, dy := r.view.X-sender.view.X, r.view.Y-sender.view.Y
	return r.view.Space.Interior || dx*dx+dy*dy <= h.opts.ChatNearbyRadius*h.opts.ChatNearbyRadius
}

// nearbyView places a whole interior in one cell of nearbyGrid, since Nearby chat ignores distance there.
func nearbyView(v *interest.View) interest.View {
	if v.Space.Interior {
		return interest.View{Slot: v.Slot, Space: v.Space}
	}
	return interest.View{Slot: v.Slot, Space: v.Space, X: v.X, Y: v.Y}
}

// A scan checks every player in reach, so in a crowd each viewer is rescanned once a second, the
// viewers spread over the interest passes.
const nearbyPlayersInterval = time.Second

func (h *Hub) updateNearbyPlayers(now time.Time) {
	for _, r := range h.recipients {
		if r.listed() && !now.Before(r.nearbyDue) {
			r.nearbyDue = now.Add(nearbyPlayersInterval)
			h.updateNearby(r)
		}
	}
}

func (h *Hub) updateNearby(r *member) {
	joined, left := h.nearbyJoined[:0], h.nearbyLeft[:0]
	kept := 0
	h.eachNearby(r, func(slot uint32) {
		if _, known := r.nearby[slot]; known {
			kept++
		} else {
			joined = append(joined, slot)
		}
	})
	if kept < len(r.nearby) {
		h.nearbyPass++
		h.eachNearby(r, func(slot uint32) { r.nearby[slot] = h.nearbyPass })
		for slot, pass := range r.nearby {
			if pass != h.nearbyPass {
				left = append(left, slot)
				delete(r.nearby, slot)
			}
		}
	}
	for _, slot := range joined {
		r.nearby[slot] = h.nearbyPass
	}
	if len(joined) > 0 || len(left) > 0 {
		r.outbox.AppendGlobal(wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_NearbyPlayers{
			NearbyPlayers: &pb.NearbyPlayers{Joined: joined, Left: left}}}))
	}
	h.nearbyJoined, h.nearbyLeft = joined, left
}

func (h *Hub) eachNearby(r *member, f func(slot uint32)) {
	if !r.Placed() {
		return
	}
	view := nearbyView(&r.view)
	h.nearbyGrid.Near(&view, func(slot uint32) {
		if peer := h.members[slot]; peer != r && peer.listed() && h.hearsNearby(r, peer) {
			f(slot)
		}
	})
}

func (h *Hub) evaluateViewer(r *member, now time.Time) {
	if r.outbox == nil {
		return
	}
	dwell := time.Duration(h.opts.Interest.MinDwellSeconds * float64(time.Second))
	candidates := h.candidates[:0]
	for slot, sub := range r.subscribed {
		peer := h.members[slot]
		if !h.keep(r, peer, sub, now) {
			continue
		}
		candidates = append(candidates, candidate{peer: peer, distance: interest.Distance(&r.view, &peer.view),
			incumbent: true, pinned: now.Sub(sub.since) < dwell})
	}
	if r.Placed() {
		h.grid.Near(&r.view, func(slot uint32) {
			if _, subscribed := r.subscribed[slot]; subscribed || slot == r.Slot {
				return
			}
			peer := h.members[slot]
			if peer.Placed() && h.rules.Decide(&r.view, &peer.view, time.Time{}, now).Visible {
				candidates = append(candidates, candidate{peer: peer, distance: interest.Distance(&r.view, &peer.view)})
			}
		})
	}
	candidates = h.applyCap(r, candidates)
	if h.opts.EntersPerSecond > 0 {
		slices.SortStableFunc(candidates, func(a, b candidate) int {
			switch {
			case a.distance < b.distance:
				return -1
			case a.distance > b.distance:
				return 1
			}
			return 0
		})
	}
	for _, c := range candidates {
		if !c.incumbent {
			if !h.allowEnter(r, now) {
				continue
			}
			h.subscribe(r, c.peer, now)
		}
		h.setRateClass(r, c.peer, c.distance)
	}
	clear(candidates)
	h.candidates = candidates[:0]
	h.assignPoses(r)
}

func (h *Hub) allowEnter(r *member, now time.Time) bool {
	rate := h.opts.EntersPerSecond
	return rate <= 0 || r.enters.Allow(now, rate, max(rate, 1))
}

func (h *Hub) keep(r, peer *member, sub *subscription, now time.Time) bool {
	if !r.Placed() || !peer.Placed() {
		reason := pb.LeaveReason_LEAVE_REASON_EXITED
		if !r.Placed() {
			reason = pb.LeaveReason_LEAVE_REASON_VIEWER_UNPLACED
		}
		h.unsubscribe(r, peer, reason)
		return false
	}
	if verdict := h.rules.Decide(&r.view, &peer.view, sub.since, now); !verdict.Visible {
		h.unsubscribe(r, peer, verdict.Reason)
		return false
	}
	return true
}

func (h *Hub) applyCap(r *member, candidates []candidate) []candidate {
	limit := h.opts.Interest.MaxVisible
	if limit <= 0 || len(candidates) <= limit {
		return candidates
	}
	hysteresis := h.opts.Interest.CapHysteresis
	key := func(c candidate) float64 {
		if c.incumbent {
			return c.distance - hysteresis
		}
		return c.distance
	}
	slices.SortFunc(candidates, func(a, b candidate) int {
		if a.pinned != b.pinned {
			if a.pinned {
				return -1
			}
			return 1
		}
		switch ka, kb := key(a), key(b); {
		case ka < kb:
			return -1
		case ka > kb:
			return 1
		}
		return int(a.peer.Slot) - int(b.peer.Slot)
	})
	pinned := 0
	for _, c := range candidates {
		if c.pinned {
			pinned++
		}
	}
	limit = max(limit, pinned)
	for _, c := range candidates[limit:] {
		if c.incumbent {
			h.unsubscribe(r, c.peer, pb.LeaveReason_LEAVE_REASON_OUT_OF_RANGE)
		}
	}
	return candidates[:limit]
}

const fullPriorityDistance = 1024

// A peer sent poses keeps them until another posed peer is a fifth nearer, or until it is a quarter
// beyond the near distance, so peers at about the same distance or at the edge do not flap.
const poseSlotHysteresis = 0.8

// assignPoses sends r the skeleton poses of its nearest interest.max_posed posed subscribed peers
// within the near distance.
func (h *Hub) assignPoses(r *member) {
	limit := h.opts.Interest.MaxPosed
	if limit == 0 {
		return
	}
	ranked := h.posed[:0]
	for slot, sub := range r.subscribed {
		peer := h.members[slot]
		if !peer.Posed() {
			sub.pose = false
			continue
		}
		distance := interest.Distance(&r.view, &peer.view)
		if sub.pose {
			distance *= poseSlotHysteresis
		}
		if distance > h.opts.Interest.NearDistance {
			sub.pose = false
			continue
		}
		ranked = append(ranked, posedPeer{sub: sub, slot: slot, distance: distance})
	}
	if len(ranked) > limit {
		slices.SortFunc(ranked, func(a, b posedPeer) int {
			switch {
			case a.distance < b.distance:
				return -1
			case a.distance > b.distance:
				return 1
			}
			return int(a.slot) - int(b.slot)
		})
	}
	for i, p := range ranked {
		p.sub.pose = i < limit
	}
	clear(ranked)
	h.posed = ranked[:0]
}

func (h *Hub) setRateClass(r, peer *member, distance float64) {
	sub := r.subscribed[peer.Slot]
	interval := h.rules.Interval(distance)
	weight := 1.0
	if distance > fullPriorityDistance {
		weight = max(math.Round(fullPriorityDistance/distance*8), 1) / 8
	}
	if interval != sub.interval || weight != sub.weight {
		sub.interval, sub.weight = interval, weight
		r.outbox.SetClass(peer.Slot, interval, weight)
	}
}

func (h *Hub) evaluateTarget(peer *member, now time.Time) {
	for _, r := range slices.Clone(peer.subscribers) {
		h.evaluatePair(r, peer, now)
	}
	if !peer.Placed() {
		return
	}
	h.grid.Near(&peer.view, func(slot uint32) {
		r := h.members[slot]
		if _, subscribed := r.subscribed[peer.Slot]; !subscribed && r.outbox != nil && r != peer {
			h.evaluatePair(r, peer, now)
		}
	})
}

func (h *Hub) evaluatePair(r, peer *member, now time.Time) {
	if r.outbox == nil || r == peer {
		return
	}
	if sub, subscribed := r.subscribed[peer.Slot]; subscribed {
		h.keep(r, peer, sub, now)
		return
	}
	// A full view is left to the periodic pass, which ranks by distance.
	if !r.Placed() || !peer.Placed() ||
		(h.opts.Interest.MaxVisible > 0 && len(r.subscribed) >= h.opts.Interest.MaxVisible) {
		return
	}
	if h.rules.Decide(&r.view, &peer.view, time.Time{}, now).Visible && h.allowEnter(r, now) {
		h.subscribe(r, peer, now)
		h.setRateClass(r, peer, interest.Distance(&r.view, &peer.view))
		if peer.Posed() {
			h.assignPoses(r)
		}
	}
}

func (h *Hub) subscribe(r, peer *member, now time.Time) {
	r.subscribed[peer.Slot] = &subscription{since: now, weight: 1}
	peer.subscribers = append(peer.subscribers, r)
	h.markVoice(peer)
	// A new subscription is sent poses from the next ranking on.
	state := peer.Checkpoint
	if peer.Posed() {
		state = wire.WithoutSkeleton(state)
	}
	enter := &pb.PeerEnter{Slot: peer.Slot, Context: peer.Context, State: state}
	if a := peer.Appearance; a != nil && a.GetRevision() > r.heldAppearance[peer.Slot] {
		enter.Appearance = a
		r.heldAppearance[peer.Slot] = a.GetRevision()
	}
	if e := peer.Equipment; e != nil && e.GetRevision() > r.heldEquipment[peer.Slot] {
		enter.Equipment = e
		r.heldEquipment[peer.Slot] = e.GetRevision()
	}
	r.outbox.Enter(peer.Slot, peer.Checkpoint.GetSequence(),
		wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerEnter{PeerEnter: enter}}))
	// Effects follow the enter: the client's static PeerEnter would exceed nanopb's 64 KB field limit.
	if e := peer.Effects; e != nil && e.GetRevision() > r.heldEffects[peer.Slot] {
		r.heldEffects[peer.Slot] = e.GetRevision()
		r.outbox.Replace(peer.Slot, delivery.ReplaceEffects, wire.Marshal(&pb.ServerMessage{
			Message: &pb.ServerMessage_PeerEffects{PeerEffects: &pb.PeerEffects{Slot: peer.Slot, Effects: e}}}))
	}
}

func (h *Hub) unsubscribe(r, peer *member, reason pb.LeaveReason) {
	delete(r.subscribed, peer.Slot)
	peer.subscribers = remove(peer.subscribers, r)
	h.markVoice(peer)
	r.outbox.Leave(peer.Slot, leaveMessage(peer.Slot, reason))
}

func (h *Hub) unsubscribeAll(peer *member, reason pb.LeaveReason) {
	leave := leaveMessage(peer.Slot, reason)
	for _, r := range peer.subscribers {
		delete(r.subscribed, peer.Slot)
		r.outbox.Leave(peer.Slot, leave)
	}
	clear(peer.subscribers)
	peer.subscribers = peer.subscribers[:0]
	h.markVoice(peer)
}

func (h *Hub) distribute(m *member) {
	if !m.changed {
		return
	}
	m.changed = false
	m.distributed, m.forceNext = m.Checkpoint, false
	sequence := m.Checkpoint.GetSequence()
	now := h.opts.Clock.Now()
	posed := m.Posed()
	for _, r := range m.subscribers {
		entry := m.Entry
		if posed {
			entry = m.EntryFor(r.subscribed[m.Slot].pose)
		}
		r.outbox.SetCheckpoint(m.Slot, sequence, entry, now)
		if !r.touched {
			r.touched = true
			h.touched[r.phase] = append(h.touched[r.phase], r)
		}
	}
}

func (h *Hub) record(slot uint32, message *pb.ClientMessage) {
	if h.opts.Recorder != nil {
		h.opts.Recorder.Record(slot, message)
	}
}

// sameSample compares positions in whole units, so an idle player's sub-unit drift, which
// whole-unit checkpoints used to round away, still suppresses repeats. A changed skeleton
// pose is distributed, so an idle player's breathing streams while the sender sends poses.
func sameSample(a, b *pb.Checkpoint) bool {
	return a != nil && wholeUnits(a.X) == wholeUnits(b.X) && wholeUnits(a.Y) == wholeUnits(b.Y) &&
		wholeUnits(a.Z) == wholeUnits(b.Z) && a.Heading == b.Heading && a.Pitch == b.Pitch &&
		a.Speed == b.Speed && a.Direction == b.Direction && a.Flags == b.Flags && a.LookPitch == b.LookPitch &&
		a.CastTarget == b.CastTarget && a.AimX == b.AimX && a.AimY == b.AimY && a.AimZ == b.AimZ &&
		bytes.Equal(a.Skeleton, b.Skeleton)
}

func wholeUnits(v int32) float64 {
	return math.Round(wire.Units(v))
}

func leaveMessage(slot uint32, reason pb.LeaveReason) []byte {
	return wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PeerLeave{
		PeerLeave: &pb.PeerLeave{Slot: slot, Reason: reason}}})
}

func remove(members []*member, m *member) []*member {
	if i := slices.Index(members, m); i >= 0 {
		last := len(members) - 1
		members[i] = members[last]
		members[last] = nil
		return members[:last]
	}
	return members
}

// markVoice recomputes the speaker's listeners at the next tick, so a listener that stops
// receiving the speaker, such as by a vanish, stops hearing it within a send phase.
func (h *Hub) markVoice(m *member) {
	if m.voice != nil && !m.voiceDirty {
		m.voiceDirty = true
		h.voiceDirty = append(h.voiceDirty, m)
	}
}

func (h *Hub) updateDirtyVoice() {
	for _, m := range h.voiceDirty {
		m.voiceDirty = false
		if h.members[m.Slot] == m {
			h.updateVoiceTargets(m)
		}
	}
	clear(h.voiceDirty)
	h.voiceDirty = h.voiceDirty[:0]
}

// updateVoiceTargets sends m's voice to the clients that receive m within the voice radius, so a
// listener always has the speaker's character to place the voice at, and exclusions, hiding,
// vanishing, and the visible cap apply to voice as to presentation.
func (h *Hub) updateVoiceTargets(m *member) {
	if m.voice == nil {
		return
	}
	targets := h.voiceScratch[:0]
	if m.Placed() {
		radius := h.opts.VoiceRadius
		for _, r := range m.subscribers {
			if r.voice != nil && interest.Distance(&r.view, &m.view) <= radius {
				targets = append(targets, r.voice)
			}
		}
	}
	if !slices.Equal(targets, m.voiceTargets) {
		m.voiceTargets = slices.Clone(targets)
		m.voice.SetTargets(m.voiceTargets)
	}
	clear(targets)
	h.voiceScratch = targets[:0]
}
