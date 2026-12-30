package main

import (
	"fmt"
	"math"
	"strings"
	"time"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

const (
	// As the plugin's PartySync: at most this often, on a change of at least vitalsStep per mille.
	vitalsIntervalSeconds = 0.25
	vitalsStep            = 5
	drainPerSecond        = 150.0
	drainFloor            = 100.0
	// A bot's maximum health in whole points, a mid-level character's, so a member's stand-in
	// shows a believable number.
	maximumHealth = 250
)

type partyMirror struct {
	id            uint32
	leader        uint64
	members       []*pb.PartyMember
	friendlyFire  pb.FriendlyFire
	sharedTime    bool
	sharedWeather bool
	sharedEnemies bool
	// In percent for each other connected member.
	enemyHealth uint32
	// The doors and mechanisms a member uses move for every member.
	sharedMechanisms bool
}

// newPartySettings is what a party the bot forms starts with, the plugin's default preferences.
func newPartySettings() *pb.PartySettings {
	return &pb.PartySettings{FriendlyFire: true, SharedTime: true, SharedEnemies: true, EnemyHealth: 50,
		SharedMechanisms: true}
}

// settings is the party's settings as the leader would send them unchanged.
func (p *partyMirror) settings() *pb.PartySettings {
	return &pb.PartySettings{FriendlyFire: p.friendlyFire == pb.FriendlyFire_FRIENDLY_FIRE_ON,
		SharedTime: p.sharedTime, SharedWeather: p.sharedWeather, SharedEnemies: p.sharedEnemies,
		EnemyHealth: p.enemyHealth, SharedMechanisms: p.sharedMechanisms}
}

// enemyHealthFactor is how many times its own health an enemy of the leader has, as the plugin
// scales it.
func (p *partyMirror) enemyHealthFactor() float64 {
	others := -1
	for _, m := range p.members {
		if m.GetPlayer().GetSlot() != 0 {
			others++
		}
	}
	if !p.sharedEnemies {
		return 1
	}
	return 1 + float64(max(0, others))*float64(p.enemyHealth)/100
}

func (p *partyMirror) member(session uint64) *pb.PartyMember {
	for _, m := range p.members {
		if m.GetPlayer().GetSessionId() == session {
			return m
		}
	}
	return nil
}

func (p *partyMirror) memberByName(name string) *pb.PartyMember {
	for _, m := range p.members {
		if strings.EqualFold(m.GetPlayer().GetName(), name) {
			return m
		}
	}
	return nil
}

func (b *bot) handleParty(m *pb.ServerMessage) {
	switch body := m.Message.(type) {
	case *pb.ServerMessage_PartyInvite:
		invite := body.PartyInvite
		if invite.GetSender().GetSlot() == b.slot {
			b.sent[invite.GetInviteId()] = invite.GetRecipient().GetName()
			b.say("invited %s", invite.GetRecipient().GetName())
			return
		}
		b.received = invite
		if b.autoAnswer {
			b.say("%s invites the bot; accepting", invite.GetSender().GetName())
			b.answer(true)
		} else {
			b.say("%s invites the bot; accept or decline", invite.GetSender().GetName())
		}
	case *pb.ServerMessage_PartyInviteClose:
		b.inviteClosed(body.PartyInviteClose)
	case *pb.ServerMessage_PartyState:
		b.receiveState(body.PartyState)
	case *pb.ServerMessage_PartyVitals:
		if member := b.party.member(body.PartyVitals.GetSessionId()); member != nil {
			member.Health = body.PartyVitals.GetHealth()
			member.MaximumHealth = body.PartyVitals.GetMaximumHealth()
		}
	case *pb.ServerMessage_Hit:
		if body.Hit.GetTargetEnemyId() != 0 {
			b.enemyHitTaken(body.Hit)
		} else if body.Hit.GetTargetCompanionId() != 0 {
			b.companionHitTaken(body.Hit)
		} else {
			b.receiveHit(body.Hit)
		}
	case *pb.ServerMessage_PartyEnvironment:
		b.receiveEnvironment(body.PartyEnvironment)
	case *pb.ServerMessage_ObjectDestruction:
		b.receiveDestruction(body.ObjectDestruction)
	case *pb.ServerMessage_MechanismState:
		b.receiveMechanism(body.MechanismState)
	}
}

func (b *bot) inviteClosed(c *pb.PartyInviteClose) {
	reason := enumName(c.GetReason().String(), "PARTY_INVITE_CLOSE_REASON_")
	id := c.GetInviteId()
	if id == 0 {
		b.say("invitation refused: %s", reason)
		return
	}
	if name, ok := b.sent[id]; ok {
		delete(b.sent, id)
		b.say("invitation to %s closed: %s", name, reason)
		return
	}
	invite := b.received
	if invite == nil || invite.GetInviteId() != id {
		return
	}
	b.received = nil
	sender := invite.GetSender()
	b.say("invitation from %s closed: %s", sender.GetName(), reason)
	if c.GetReason() == pb.PartyInviteCloseReason_PARTY_INVITE_CLOSE_REASON_ACCEPTED &&
		!b.s.isBotSession(sender.GetSessionId()) {
		b.follow(sender)
	}
}

func (b *bot) answer(accept bool) {
	if b.received == nil {
		b.say("no invitation to answer")
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{
		InviteId: b.received.GetInviteId(), Accept: accept}}})
}

func (b *bot) invite(name string) {
	var p *pb.PlayerIdentity
	if name == "" {
		if b.target.slot == 0 {
			b.say("no target to invite; name a player")
			return
		}
		name, p = b.target.name, b.players[b.target.slot]
	} else {
		p = b.playerByName(name)
	}
	if p == nil {
		b.say("%s is not connected", name)
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{
		Slot: p.GetSlot(), Settings: newPartySettings()}}})
}

func (b *bot) withdraw(name string) {
	withdrawn := 0
	for id, recipient := range b.sent {
		if name == "" || strings.EqualFold(recipient, name) {
			b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{InviteId: id}}})
			withdrawn++
		}
	}
	if withdrawn == 0 {
		b.say("no invitation to withdraw")
	}
}

func (b *bot) leave() {
	if b.party.id == 0 {
		b.say("not in a party")
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyLeave{PartyLeave: &pb.PartyLeave{}}})
}

func (b *bot) kick(name string) {
	member := b.party.memberByName(name)
	if member == nil {
		b.say("%s is not in the bot's party", name)
		return
	}
	if b.party.leader != b.session {
		b.say("the bot does not lead its party; the server ignores the kick")
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{
		SessionId: member.GetPlayer().GetSessionId()}}})
}

func (b *bot) chat(text string) {
	b.chatID++
	send := &pb.ChatSend{RequestId: b.chatID, Text: text, Channel: pb.ChatChannel_CHAT_CHANNEL_PARTY}
	if _, err := validate.Chat(send); err != nil {
		b.say("the server would refuse that text")
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Chat{Chat: send}})
}

func (b *bot) receiveChat(m *pb.ChatMessage) {
	switch m.GetChannel() {
	case pb.ChatChannel_CHAT_CHANNEL_PARTY:
		b.s.sayOnce(fmt.Sprintf("party chat, %s: %s", m.GetSender().GetName(), m.GetText()))
	case pb.ChatChannel_CHAT_CHANNEL_WHISPER:
		if m.GetRecipient().GetSlot() == b.slot {
			b.say("whisper from %s: %s", m.GetSender().GetName(), m.GetText())
		}
	}
}

func (b *bot) receiveState(st *pb.PartyState) {
	previous := b.party
	b.party = partyMirror{id: st.GetPartyId(), leader: st.GetLeader(), members: st.GetMembers(),
		friendlyFire: st.GetFriendlyFire(), sharedTime: st.GetSharedTime(), sharedWeather: st.GetSharedWeather(),
		sharedEnemies: st.GetSharedEnemies(), enemyHealth: st.GetEnemyHealth(),
		sharedMechanisms: st.GetSharedMechanisms()}
	if st.GetPartyId() == 0 || !(st.GetSharedTime() || st.GetSharedWeather()) {
		b.leaderEnvironment = nil
	}
	subject := b.sessionName(st.GetSubject(), &previous)
	change := st.GetChange()
	if st.GetPartyId() == 0 {
		if previous.id != 0 || change != pb.PartyChange_PARTY_CHANGE_NONE {
			b.say("not in a party: %s", describeChange(change, subject))
		}
		return
	}
	if previous.id != st.GetPartyId() {
		b.vitalsDue = true
	}
	line := b.describeParty(change, subject)
	// A refresh for a member's new location, level, or role shows nothing new here.
	if change != pb.PartyChange_PARTY_CHANGE_NONE || line != b.partyLine {
		b.s.sayOnce(line)
	}
	b.partyLine = line
}

func (b *bot) sessionName(session uint64, previous *partyMirror) string {
	if session == 0 {
		return ""
	}
	for _, p := range []*partyMirror{&b.party, previous} {
		if m := p.member(session); m != nil {
			return m.GetPlayer().GetName()
		}
	}
	for _, p := range b.players {
		if p.GetSessionId() == session {
			return p.GetName()
		}
	}
	return fmt.Sprintf("session %d", session)
}

func describeChange(change pb.PartyChange, subject string) string {
	verb := map[pb.PartyChange]string{
		pb.PartyChange_PARTY_CHANGE_JOINED:       "joined",
		pb.PartyChange_PARTY_CHANGE_LEFT:         "left",
		pb.PartyChange_PARTY_CHANGE_KICKED:       "was removed",
		pb.PartyChange_PARTY_CHANGE_DISCONNECTED: "disconnected",
		pb.PartyChange_PARTY_CHANGE_RECONNECTED:  "reconnected",
		pb.PartyChange_PARTY_CHANGE_TIMED_OUT:    "timed out",
		pb.PartyChange_PARTY_CHANGE_DISBANDED:    "disbanded the party",
	}[change]
	switch {
	case verb == "":
		return "refresh"
	case subject == "":
		return verb
	}
	return subject + " " + verb
}

// describeParty is the same line for every member, so bots of one party print it once.
func (b *bot) describeParty(change pb.PartyChange, subject string) string {
	members := make([]string, len(b.party.members))
	for i, m := range b.party.members {
		entry := m.GetPlayer().GetName()
		if m.GetPlayer().GetSessionId() == b.party.leader {
			entry += " (leader)"
		}
		if m.GetPlayer().GetSlot() == 0 {
			entry += " offline"
		}
		members[i] = fmt.Sprintf("%s %d%%", entry, m.GetHealth()/10)
	}
	return fmt.Sprintf("party %d, %s: %s; friendly fire %s; shared time %s; shared weather %s; "+
		"shared enemies %s, health +%d%% per member; shared doors %s",
		b.party.id, describeChange(change, subject), strings.Join(members, ", "),
		friendlyFireName(b.party.friendlyFire), onOff(b.party.sharedTime), onOff(b.party.sharedWeather),
		onOff(b.party.sharedEnemies), b.party.enemyHealth, onOff(b.party.sharedMechanisms))
}

func (b *bot) setHealth(perMille float64) {
	b.health = max(0, min(validate.MaximumPartyHealth, perMille))
	b.drain = false
}

func (b *bot) updateHealth(dt float64) {
	if !b.drain {
		return
	}
	if b.draining {
		b.health -= drainPerSecond * dt
		if b.health <= drainFloor {
			b.health, b.draining = drainFloor, false
		}
		return
	}
	b.health += drainPerSecond * dt
	if b.health >= validate.MaximumPartyHealth {
		b.health, b.draining = validate.MaximumPartyHealth, true
	}
}

func (b *bot) sendVitals(now time.Time) {
	if b.party.id == 0 {
		return
	}
	health := int(math.Round(b.health))
	changed := b.vitalsDue || b.sentHealth < 0 || abs(health-b.sentHealth) >= vitalsStep ||
		(health == 0 || health == validate.MaximumPartyHealth) && health != b.sentHealth
	if !changed || now.Sub(b.vitalsAt).Seconds() < vitalsIntervalSeconds {
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyVitals{
		PartyVitals: &pb.PartyVitals{Health: uint32(health), MaximumHealth: maximumHealth}}})
	b.sentHealth, b.vitalsAt, b.vitalsDue = health, now, false
	if own := b.party.member(b.session); own != nil {
		own.Health, own.MaximumHealth = uint32(health), maximumHealth
	}
}

func abs(v int) int {
	if v < 0 {
		return -v
	}
	return v
}
