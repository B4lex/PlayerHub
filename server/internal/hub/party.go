package hub

import (
	"errors"
	"slices"
	"time"

	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

var (
	ErrUnknownPartyInvite = errors.New("unknown party invitation")
	ErrNotPartyLeader     = errors.New("not the party leader")
	ErrNotPartyMember     = errors.New("not a party member")
	ErrNotInParty         = errors.New("not in a party")
)

type party struct {
	id     uint32
	leader uint64
	// In joining order, the leader first.
	seats []*partySeat
	// Set by the leader; a new party starts with those of the invitation that formed it.
	friendlyFire  bool
	sharedTime    bool
	sharedWeather bool
	sharedEnemies bool
	// The doors and mechanisms a member uses move for every member.
	sharedMechanisms bool
	// Extra health of the leader's enemies for each other connected member, in percent.
	enemyHealth uint32
}

// A member's place in its party, kept by session while it is disconnected.
type partySeat struct {
	session uint64
	// 0 while disconnected.
	slot   uint32
	name   string
	role   uint32
	health uint32
	// Whole points; 0 until the member sends it, again after a reconnect.
	maximumHealth uint32
	// From the member's appearance; 0 and nil until it sends one.
	level uint32
	race  *pb.FormRef
	// When a disconnected member's seat is given up; zero while connected.
	offlineUntil time.Time
}

type partyInvite struct {
	id     uint32
	sender uint32
	target uint32
	// The sender's party when it invited, nil when it had none: an invitation joins the party
	// its sender is in at the answer, and is cancelled when the sender leaves that party.
	party *party
	// The sender's, for the party the invitation forms.
	settings *pb.PartySettings
	// The target vanished the sender: it is never told, and the invitation expires.
	hidden  bool
	expires time.Time
}

func (p *party) seat(session uint64) *partySeat {
	for _, s := range p.seats {
		if s.session == session {
			return s
		}
	}
	return nil
}

func (h *Hub) sendParty(m *member, message *pb.ServerMessage) {
	if m != nil && m.outbox != nil {
		m.outbox.AppendGlobal(wire.Marshal(message))
	}
}

func partyInviteClose(id uint32, reason pb.PartyInviteCloseReason) *pb.ServerMessage {
	return &pb.ServerMessage{Message: &pb.ServerMessage_PartyInviteClose{
		PartyInviteClose: &pb.PartyInviteClose{InviteId: id, Reason: reason}}}
}

func noParty(change pb.PartyChange, subject uint64) *pb.ServerMessage {
	return &pb.ServerMessage{Message: &pb.ServerMessage_PartyState{
		PartyState: &pb.PartyState{Change: change, Subject: subject}}}
}

// partyInvitesOut counts the invitations waiting to join p, or, for a nil p, m's own without a party.
func (h *Hub) partyInvitesOut(m *member, p *party) int {
	count := 0
	countFrom := func(sender *member) {
		for _, invite := range sender.partyInvites {
			if invite.party == p {
				count++
			}
		}
	}
	if p == nil {
		countFrom(m)
		return count
	}
	for _, s := range p.seats {
		if sender := h.members[s.slot]; s.slot != 0 && sender != nil {
			countFrom(sender)
		}
	}
	return count
}

func (h *Hub) requestParty(m *member, request *pb.PartyRequest) error {
	if !m.listed() {
		return nil
	}
	refuse := func(reason pb.PartyInviteCloseReason, err error) error {
		h.sendParty(m, partyInviteClose(0, reason))
		return err
	}
	if !m.partyRequests.Allow(h.opts.Clock.Now(), partyRequestsPerSecond, partyRequestBurst) {
		return refuse(pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_UNAVAILABLE, ErrRateLimited)
	}
	target := h.members[request.GetSlot()]
	if target == nil || !target.listed() || target == m || m.view.Vanished[target.Session] {
		return refuse(pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_UNAVAILABLE, ErrUnknownRecipient)
	}
	if target.party != nil || target.partyInvite != nil ||
		slices.ContainsFunc(m.partyInvites, func(i *partyInvite) bool { return i.target == target.Slot }) {
		return refuse(pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_BUSY, nil)
	}
	size := 1
	if m.party != nil {
		size = len(m.party.seats)
	}
	if size+h.partyInvitesOut(m, m.party) >= validate.MaximumPartyMembers {
		return refuse(pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_FULL, nil)
	}
	h.nextPartyInvite++
	if h.nextPartyInvite == 0 {
		h.nextPartyInvite++
	}
	invite := &partyInvite{id: h.nextPartyInvite, sender: m.Slot, target: target.Slot, party: m.party,
		settings: request.GetSettings(),
		hidden:   target.view.Vanished[m.Session],
		expires:  h.opts.Clock.Now().Add(time.Duration(h.opts.PartyInviteSeconds * float64(time.Second)))}
	h.partyInvites[invite.id] = invite
	m.partyInvites = append(m.partyInvites, invite)
	message := &pb.ServerMessage{Message: &pb.ServerMessage_PartyInvite{PartyInvite: &pb.PartyInvite{
		InviteId: invite.id, Sender: h.identity(m), Recipient: h.identity(target)}}}
	h.sendParty(m, message)
	if !invite.hidden {
		target.partyInvite = invite
		h.sendParty(target, message)
	}
	return nil
}

func (h *Hub) answerParty(m *member, answer *pb.PartyAnswer) error {
	invite := h.partyInvites[answer.GetInviteId()]
	if invite == nil {
		return ErrUnknownPartyInvite
	}
	if invite.sender == m.Slot {
		if answer.GetAccept() {
			return ErrUnknownPartyInvite
		}
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_CANCELLED)
		return nil
	}
	if m.partyInvite != invite {
		return ErrUnknownPartyInvite
	}
	if !answer.GetAccept() {
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DECLINED)
		return nil
	}
	// A sender who disconnected, left its party, or joined another has closed the invitation already.
	sender := h.members[invite.sender]
	if sender == nil {
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_UNAVAILABLE)
		return nil
	}
	p := sender.party
	switch {
	case m.party != nil:
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_BUSY)
		return nil
	case p != nil && len(p.seats) >= validate.MaximumPartyMembers:
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_FULL)
		return nil
	}
	h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_ACCEPTED)
	if p == nil {
		h.nextParty++
		if h.nextParty == 0 {
			h.nextParty++
		}
		settings := invite.settings
		p = &party{id: h.nextParty, leader: sender.Session, friendlyFire: settings.GetFriendlyFire(),
			sharedTime: settings.GetSharedTime(), sharedWeather: settings.GetSharedWeather(),
			sharedEnemies: settings.GetSharedEnemies(), enemyHealth: settings.GetEnemyHealth(),
			sharedMechanisms: settings.GetSharedMechanisms()}
		h.parties[p.id] = p
		h.addSeat(p, sender)
		// The sender's other invitations now join the party they formed.
		for _, other := range sender.partyInvites {
			other.party = p
		}
		h.opts.Logger.Info("party formed", "party", p.id, "leader", sender.Slot, "friendly_fire", p.friendlyFire,
			"shared_time", p.sharedTime, "shared_weather", p.sharedWeather, "shared_enemies", p.sharedEnemies,
			"enemy_health", p.enemyHealth, "shared_mechanisms", p.sharedMechanisms)
	}
	// Invitations sent before joining were for a party of the new member's own.
	h.closePartyInvitesFrom(m, nil, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_CANCELLED)
	h.addSeat(p, m)
	h.broadcastParty(p, pb.PartyChange_PARTY_CHANGE_JOINED, m.Session)
	return nil
}

func (h *Hub) addSeat(p *party, m *member) {
	p.seats = append(p.seats, &partySeat{session: m.Session, slot: m.Slot, name: m.Name(), role: m.Role,
		health: validate.MaximumPartyHealth, level: m.Appearance.GetLevel(), race: m.Appearance.GetRace()})
	m.party = p
	h.partySessions[m.Session] = p
}

func (h *Hub) leaveParty(m *member) error {
	if m.party != nil {
		h.removeSeat(m.party, m.Session, pb.PartyChange_PARTY_CHANGE_LEFT)
	}
	return nil
}

func (h *Hub) kickParty(m *member, kick *pb.PartyKick) error {
	p := m.party
	if p == nil || p.leader != m.Session {
		return ErrNotPartyLeader
	}
	if kick.GetSessionId() == m.Session || p.seat(kick.GetSessionId()) == nil {
		return ErrNotPartyMember
	}
	h.removeSeat(p, kick.GetSessionId(), pb.PartyChange_PARTY_CHANGE_KICKED)
	return nil
}

func (h *Hub) partyVitals(m *member, vitals *pb.PartyVitals) error {
	if !m.partyVitals.Allow(h.opts.Clock.Now(), partyVitalsPerSecond, partyVitalsBurst) {
		return ErrRateLimited
	}
	p := m.party
	if p == nil {
		return nil
	}
	seat := p.seat(m.Session)
	if seat.health == vitals.GetHealth() && seat.maximumHealth == vitals.GetMaximumHealth() {
		return nil
	}
	seat.health, seat.maximumHealth = vitals.GetHealth(), vitals.GetMaximumHealth()
	bytes := wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PartyVitals{PartyVitals: &pb.PartyVitals{
		SessionId: m.Session, Health: seat.health, MaximumHealth: seat.maximumHealth}}})
	for _, s := range p.seats {
		if r := h.members[s.slot]; s.slot != 0 && r != m && r.outbox != nil {
			r.outbox.AppendGlobal(bytes)
		}
	}
	return nil
}

func (h *Hub) partyState(p *party, change pb.PartyChange, subject uint64) []byte {
	state := &pb.PartyState{PartyId: p.id, Leader: p.leader, Change: change, Subject: subject,
		Members: make([]*pb.PartyMember, 0, len(p.seats)), FriendlyFire: h.friendlyFire(p),
		SharedTime: p.sharedTime, SharedWeather: p.sharedWeather, SharedEnemies: p.sharedEnemies,
		EnemyHealth: p.enemyHealth, SharedMechanisms: p.sharedMechanisms}
	for _, s := range p.seats {
		listed := &pb.PartyMember{
			Player: &pb.PlayerIdentity{Slot: s.slot, Name: s.name, SessionId: s.session, Role: s.role},
			Health: s.health, MaximumHealth: s.maximumHealth, Level: s.level, Race: s.race}
		if m := h.members[s.slot]; s.slot != 0 && m != nil {
			listed.InteriorCell, listed.Worldspace, listed.Location =
				m.Context.GetInteriorCell(), m.Context.GetWorldspace(), m.Context.GetLocation()
		}
		state.Members = append(state.Members, listed)
	}
	return wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_PartyState{PartyState: state}})
}

func (h *Hub) broadcastParty(p *party, change pb.PartyChange, subject uint64) {
	bytes := h.partyState(p, change, subject)
	for _, s := range p.seats {
		if r := h.members[s.slot]; s.slot != 0 && r != nil && r.outbox != nil {
			r.outbox.AppendGlobal(bytes)
		}
	}
}

// removeSeat ends the party when its leader goes or one member would be left.
func (h *Hub) removeSeat(p *party, session uint64, change pb.PartyChange) {
	index := slices.IndexFunc(p.seats, func(s *partySeat) bool { return s.session == session })
	seat := p.seats[index]
	p.seats = slices.Delete(p.seats, index, index+1)
	delete(h.partySessions, session)
	if !seat.offlineUntil.IsZero() {
		h.partyOffline--
	}
	if m := h.members[seat.slot]; seat.slot != 0 && m != nil {
		m.party = nil
		h.closePartyInvitesFrom(m, p, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_CANCELLED)
		h.endSharing(m)
		h.sendParty(m, noParty(change, session))
	}
	if session == p.leader {
		h.endParty(p, pb.PartyChange_PARTY_CHANGE_DISBANDED, session)
		return
	}
	if len(p.seats) < 2 {
		h.endParty(p, change, session)
		return
	}
	h.broadcastParty(p, change, session)
	h.updateRosters(p)
}

func (h *Hub) endParty(p *party, change pb.PartyChange, subject uint64) {
	message := noParty(change, subject)
	for _, s := range p.seats {
		delete(h.partySessions, s.session)
		if !s.offlineUntil.IsZero() {
			h.partyOffline--
		}
		if m := h.members[s.slot]; s.slot != 0 && m != nil {
			m.party = nil
			h.closePartyInvitesFrom(m, p, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_CANCELLED)
			h.endSharing(m)
			h.sendParty(m, message)
		}
	}
	p.seats = nil
	delete(h.parties, p.id)
	h.opts.Logger.Info("party ended", "party", p.id, "change", change.String())
}

func (h *Hub) closePartyInvite(invite *partyInvite, reason pb.PartyInviteCloseReason) {
	message := partyInviteClose(invite.id, reason)
	if sender := h.members[invite.sender]; sender != nil {
		sender.partyInvites = slices.DeleteFunc(sender.partyInvites, func(i *partyInvite) bool { return i == invite })
		h.sendParty(sender, message)
	}
	if target := h.members[invite.target]; target != nil && target.partyInvite == invite {
		target.partyInvite = nil
		h.sendParty(target, message)
	}
	delete(h.partyInvites, invite.id)
}

// closePartyInvitesFrom closes m's invitations to join p, or, for a nil p, those it sent without a party.
func (h *Hub) closePartyInvitesFrom(m *member, p *party, reason pb.PartyInviteCloseReason) {
	for _, invite := range slices.Clone(m.partyInvites) {
		if invite.party == p {
			h.closePartyInvite(invite, reason)
		}
	}
}

// disconnectParty keeps a member's seat for party.reconnect_seconds; a session replaced by a new
// connection takes its seat back at once, unseen by the other members.
func (h *Hub) disconnectParty(m *member, replaced bool) {
	for _, invite := range slices.Clone(m.partyInvites) {
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DISCONNECTED)
	}
	if invite := m.partyInvite; invite != nil {
		h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DISCONNECTED)
	}
	// Hidden invitations do not set target.partyInvite.
	for _, invite := range h.partyInvites {
		if invite.target == m.Slot {
			h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_DISCONNECTED)
		}
	}
	p := m.party
	if p == nil {
		return
	}
	m.party = nil
	seat := p.seat(m.Session)
	seat.slot = 0
	// The connection is gone: its sharing ends untold, and the members it shared with are told.
	clear(m.scopes)
	for kind := range m.rosters {
		m.rosters[kind].epoch = 0
		clear(m.rosters[kind].actors)
	}
	h.updateRosters(p)
	if replaced {
		return
	}
	seat.offlineUntil = h.opts.Clock.Now().Add(time.Duration(h.opts.PartyReconnectSeconds * float64(time.Second)))
	h.partyOffline++
	h.broadcastParty(p, pb.PartyChange_PARTY_CHANGE_DISCONNECTED, m.Session)
}

// rejoinParty gives a connecting client its party state: the seat its session kept, or none.
func (h *Hub) rejoinParty(m *member) {
	p := h.partySessions[m.Session]
	if p == nil {
		h.sendParty(m, noParty(pb.PartyChange_PARTY_CHANGE_NONE, 0))
		return
	}
	seat := p.seat(m.Session)
	seat.slot, seat.name, seat.role = m.Slot, m.Name(), m.Role
	// A new connection's appearance comes after its welcome; the seat keeps the last level and race until then.
	if m.Appearance != nil {
		seat.level, seat.race = m.Appearance.GetLevel(), m.Appearance.GetRace()
	}
	m.party = p
	change := pb.PartyChange_PARTY_CHANGE_NONE
	if !seat.offlineUntil.IsZero() {
		seat.offlineUntil = time.Time{}
		h.partyOffline--
		// The kept health may be outdated, as after loading another save, until the member sends its own.
		seat.maximumHealth = 0
		change = pb.PartyChange_PARTY_CHANGE_RECONNECTED
	}
	h.broadcastParty(p, change, m.Session)
}

// refreshPartyRole shows a member's new role to its party.
func (h *Hub) refreshPartyRole(m *member) {
	if p := m.party; p != nil {
		p.seat(m.Session).role = m.Role
		h.broadcastParty(p, pb.PartyChange_PARTY_CHANGE_NONE, m.Session)
	}
}

// refreshPartyAppearance shows a member's new level or race to its party.
func (h *Hub) refreshPartyAppearance(m *member) {
	p := m.party
	if p == nil {
		return
	}
	seat := p.seat(m.Session)
	level, race := m.Appearance.GetLevel(), m.Appearance.GetRace()
	if seat.level != level || !proto.Equal(seat.race, race) {
		seat.level, seat.race = level, race
		h.broadcastParty(p, pb.PartyChange_PARTY_CHANGE_NONE, m.Session)
	}
}

// refreshPartyLocation shows a member's new location to its party; previous is its context before the change.
func (h *Hub) refreshPartyLocation(m *member, previous *pb.Context) {
	if m.party != nil && !sameLocation(previous, m.Context) {
		h.broadcastParty(m.party, pb.PartyChange_PARTY_CHANGE_NONE, m.Session)
	}
}

func sameLocation(a, b *pb.Context) bool {
	return proto.Equal(a.GetInteriorCell(), b.GetInteriorCell()) && proto.Equal(a.GetWorldspace(), b.GetWorldspace()) &&
		proto.Equal(a.GetLocation(), b.GetLocation())
}

func (h *Hub) partyChat(m *member, bytes []byte) {
	for _, s := range m.party.seats {
		if r := h.members[s.slot]; s.slot != 0 && r != nil && r.outbox != nil {
			r.outbox.AppendGlobal(bytes)
		}
	}
}

func (h *Hub) expireParties(now time.Time) {
	for _, invite := range h.partyInvites {
		if now.After(invite.expires) {
			h.closePartyInvite(invite, pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_EXPIRED)
		}
	}
	if h.partyOffline == 0 {
		return
	}
	for _, p := range h.parties {
		for _, s := range slices.Clone(p.seats) {
			if !s.offlineUntil.IsZero() && now.After(s.offlineUntil) && p.seats != nil {
				h.removeSeat(p, s.session, pb.PartyChange_PARTY_CHANGE_TIMED_OUT)
			}
		}
	}
}
