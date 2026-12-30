package hub

import (
	"fmt"
	"strings"
	"testing"

	"playerhub/server/internal/wire/pb"
)

const defaultEnemyHealth = 50

// defaultPartySettings are the plugin's default party preferences.
func defaultPartySettings() *pb.PartySettings {
	return &pb.PartySettings{FriendlyFire: true, SharedTime: true, SharedEnemies: true, EnemyHealth: defaultEnemyHealth,
		SharedMechanisms: true}
}

func partyRequest(slot uint32) *pb.ClientMessage {
	return partyRequestWith(slot, defaultPartySettings())
}

func partyRequestWith(slot uint32, settings *pb.PartySettings) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyRequest{
		PartyRequest: &pb.PartyRequest{Slot: slot, Settings: settings}}}
}

func partyAnswer(id uint32, accept bool) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{InviteId: id, Accept: accept}}}
}

func partyLeave() *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyLeave{PartyLeave: &pb.PartyLeave{}}}
}

func partyKick(session uint64) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{SessionId: session}}}
}

func partyVitals(health uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: health}}}
}

func partyVitalsOf(health, maximum uint32) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyVitals{
		PartyVitals: &pb.PartyVitals{Health: health, MaximumHealth: maximum}}}
}

// players connects players with sessions 1..n in slots 1..n and drains their welcomes.
func players(t *testing.T, n int) (*fixture, []uint32) {
	f := newFixture(t)
	names := []string{"Lydia", "Serana", "Aela", "Jordis", "Mjoll", "Uthgerd", "Brelyna"}
	slots := make([]uint32, n)
	for i := range n {
		slots[i] = f.connectAs(names[i])
	}
	for _, slot := range slots {
		f.received(slot)
	}
	return f, slots
}

// join has the player in slot b accept invitation id from a.
func (f *fixture) join(id, a, b uint32) {
	f.t.Helper()
	f.send(a, partyRequest(b))
	f.send(b, partyAnswer(id, true))
}

func (f *fixture) drain(slots ...uint32) {
	for _, slot := range slots {
		f.received(slot)
	}
}

func TestPartyFormsWhenTheFirstInvitationIsAccepted(t *testing.T) {
	f, p := players(t, 2)
	f.send(p[0], partyRequest(p[1]))
	expect(t, f.received(p[0]), "party invite 1 1>2")
	expect(t, f.received(p[1]), "party invite 1 1>2")
	f.send(p[1], partyAnswer(1, true))
	expect(t, f.received(p[0]), "party close 1 ACCEPTED", "party 1 leader 1 1:1 2:2 joined 2")
	expect(t, f.received(p[1]), "party close 1 ACCEPTED", "party 1 leader 1 1:1 2:2 joined 2")
}

func TestANewPartyTakesTheSettingsOfItsInvitation(t *testing.T) {
	f, p := players(t, 4)
	f.send(p[0], partyRequestWith(p[1], &pb.PartySettings{SharedWeather: true, EnemyHealth: 20}))
	f.send(p[1], partyAnswer(1, true))
	f.drain(p[0])
	messages := f.messages(p[1])
	state := messages[len(messages)-1].GetPartyState()
	if state.GetFriendlyFire() != pb.FriendlyFire_FRIENDLY_FIRE_OFF || state.GetSharedTime() ||
		!state.GetSharedWeather() || state.GetSharedEnemies() || state.GetSharedMechanisms() {
		t.Fatalf("a new party has settings %v", state)
	}
	// Neither another invitation of the leader nor a member's changes them.
	for i, sender := range []uint32{p[0], p[1]} {
		f.send(sender, partyRequest(p[i+2]))
		f.send(p[i+2], partyAnswer(uint32(i+2), true))
		messages = f.messages(p[i+2])
		joined := messages[len(messages)-1].GetPartyState()
		if joined.GetFriendlyFire() != state.GetFriendlyFire() || joined.GetSharedTime() ||
			!joined.GetSharedWeather() || joined.GetSharedEnemies() || joined.GetSharedMechanisms() {
			t.Fatalf("an invitation into the party changed its settings to %v", joined)
		}
	}
}

// The plugin disables a switch for 3 s after a click but not the enemy health slider, and a refused
// change is lost.
func TestALeaderIsNotRefusedSettingsItChangesByHand(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	settings := defaultPartySettings()
	change := func() {
		f.send(p[0], &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{PartySettings: settings}})
	}
	for range 10 {
		for _, on := range []*bool{&settings.FriendlyFire, &settings.SharedTime, &settings.SharedWeather,
			&settings.SharedEnemies, &settings.SharedMechanisms} {
			*on = !*on
			change()
		}
		for range 9 {
			settings.EnemyHealth = (settings.EnemyHealth + 5) % 100
			change()
			f.drain(p...)
			f.clock.Advance(1.0 / 3)
		}
	}
}

func TestAnyMemberInvitesIntoTheSameParty(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.send(p[1], partyRequest(p[2]))
	expect(t, f.received(p[2]), "party invite 2 2>3")
	f.send(p[2], partyAnswer(2, true))
	want := "party 1 leader 1 1:1 2:2 3:3 joined 3"
	expect(t, f.received(p[0]), want)
	expect(t, f.received(p[1]), "party invite 2 2>3", "party close 2 ACCEPTED", want)
	expect(t, f.received(p[2]), "party close 2 ACCEPTED", want)
}

func TestPartyInvitationsWaitingCountAgainstTheSeats(t *testing.T) {
	f, p := players(t, 6)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	// Three members and two invitations out fill five seats.
	f.send(p[0], partyRequest(p[3]))
	f.send(p[1], partyRequest(p[4]))
	f.drain(p...)
	f.send(p[2], partyRequest(p[5]))
	expect(t, f.received(p[2]), "party close 0 FULL")
	f.send(p[3], partyAnswer(3, true))
	f.send(p[4], partyAnswer(4, true))
	f.drain(p...)
	f.send(p[3], partyRequest(p[5]))
	expect(t, f.received(p[3]), "party close 0 FULL")
}

func TestSoloSenderInvitationsJoinThePartyTheyForm(t *testing.T) {
	f, p := players(t, 6)
	f.send(p[0], partyRequest(p[1]))
	f.send(p[0], partyRequest(p[2]))
	f.send(p[0], partyRequest(p[3]))
	f.clock.Advance(2)
	f.send(p[0], partyRequest(p[4]))
	f.drain(p...)
	for i, id := range []uint32{1, 2, 3, 4} {
		f.send(p[i+1], partyAnswer(id, true))
	}
	expect(t, f.received(p[4]), "party close 4 ACCEPTED", "party 1 leader 1 1:1 2:2 3:3 4:4 5:5 joined 5")
	f.send(p[5], partyRequest(p[1]))
	expect(t, f.received(p[5]), "party close 0 BUSY")
	f.drain(p[1])
	f.send(p[1], partyRequest(p[5]))
	expect(t, f.received(p[1]), "party close 0 FULL")
}

func TestPartyRequestRefusals(t *testing.T) {
	f, p := players(t, 4)
	f.reject(p[0], partyRequest(p[0]), ErrUnknownRecipient)
	expect(t, f.received(p[0]), "party close 0 UNAVAILABLE")
	f.reject(p[0], partyRequest(99), ErrUnknownRecipient)
	expect(t, f.received(p[0]), "party close 0 UNAVAILABLE")
	f.clock.Advance(10)

	f.send(p[0], partyRequest(p[1]))
	f.drain(p...)
	f.send(p[0], partyRequest(p[1]))
	expect(t, f.received(p[0]), "party close 0 BUSY")
	// A player with an invitation waiting cannot be sent another.
	f.send(p[2], partyRequest(p[1]))
	expect(t, f.received(p[2]), "party close 0 BUSY")
	f.send(p[1], partyAnswer(1, true))
	f.drain(p...)
	f.send(p[2], partyRequest(p[1]))
	expect(t, f.received(p[2]), "party close 0 BUSY")

	f.send(p[3], vanish(1, true))
	f.reject(p[3], partyRequest(p[0]), ErrUnknownRecipient)
	expect(t, f.received(p[3]), "party close 0 UNAVAILABLE")
}

func TestPartyRequestRateLimit(t *testing.T) {
	f, p := players(t, 5)
	for i := 1; i <= 3; i++ {
		f.send(p[0], partyRequest(p[i]))
	}
	f.drain(p...)
	f.reject(p[0], partyRequest(p[4]), ErrRateLimited)
	expect(t, f.received(p[0]), "party close 0 UNAVAILABLE")
}

func TestPartyInvitationDeclinedWithdrawnAndExpired(t *testing.T) {
	f, p := players(t, 2)
	f.send(p[0], partyRequest(p[1]))
	f.drain(p...)
	f.send(p[1], partyAnswer(1, false))
	expect(t, f.received(p[0]), "party close 1 DECLINED")
	expect(t, f.received(p[1]), "party close 1 DECLINED")

	f.send(p[0], partyRequest(p[1]))
	f.drain(p...)
	f.reject(p[0], partyAnswer(2, true), ErrUnknownPartyInvite)
	f.send(p[0], partyAnswer(2, false))
	expect(t, f.received(p[0]), "party close 2 CANCELLED")
	expect(t, f.received(p[1]), "party close 2 CANCELLED")

	f.send(p[0], partyRequest(p[1]))
	f.drain(p...)
	f.clock.Advance(30.1)
	f.hub.UpdateInterest()
	expect(t, f.received(p[0]), "party close 3 EXPIRED")
	expect(t, f.received(p[1]), "party close 3 EXPIRED")
	f.reject(p[1], partyAnswer(3, true), ErrUnknownPartyInvite)
}

func TestPartyInvitationFromAVanishedSenderIsNeverShown(t *testing.T) {
	f, p := players(t, 3)
	f.send(p[1], vanish(1, true))
	f.send(p[0], partyRequest(p[1]))
	expect(t, f.received(p[0]), "party invite 1 1>2")
	expect(t, f.received(p[1]))
	f.reject(p[1], partyAnswer(1, true), ErrUnknownPartyInvite)
	// The hidden invitation leaves the target free.
	f.send(p[2], partyRequest(p[1]))
	expect(t, f.received(p[1]), "party invite 2 3>2")
	f.clock.Advance(30.1)
	f.hub.UpdateInterest()
	expect(t, f.received(p[0]), "party close 1 EXPIRED")
}

func TestPartyInvitationsOfASoloSenderEndWhenItJoinsAnotherParty(t *testing.T) {
	f, p := players(t, 3)
	f.send(p[0], partyRequest(p[1]))
	f.send(p[2], partyRequest(p[0]))
	f.drain(p...)
	f.send(p[0], partyAnswer(2, true))
	expect(t, f.received(p[0]), "party close 2 ACCEPTED", "party close 1 CANCELLED", "party 1 leader 3 3:3 1:1 joined 1")
	expect(t, f.received(p[1]), "party close 1 CANCELLED")
}

func TestMemberLeavingAndTheLastMemberEndingTheParty(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.send(p[2], partyLeave())
	expect(t, f.received(p[2]), "party none left 3")
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 2:2 left 3")
	f.drain(p[1])
	f.send(p[1], partyLeave())
	expect(t, f.received(p[1]), "party none left 2")
	expect(t, f.received(p[0]), "party none left 2")
	// Leaving outside a party does nothing.
	f.send(p[1], partyLeave())
	expect(t, f.received(p[1]))
}

func TestLeaderLeavingDisbandsTheParty(t *testing.T) {
	f, p := players(t, 4)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.send(p[1], partyRequest(p[3]))
	f.drain(p...)
	f.send(p[0], partyLeave())
	expect(t, f.received(p[0]), "party none left 1")
	expect(t, f.received(p[1]), "party close 3 CANCELLED", "party none disbanded 1")
	expect(t, f.received(p[2]), "party none disbanded 1")
	expect(t, f.received(p[3]), "party close 3 CANCELLED")
}

func TestOnlyTheLeaderRemovesMembers(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.reject(p[1], partyKick(3), ErrNotPartyLeader)
	f.reject(p[0], partyKick(1), ErrNotPartyMember)
	f.reject(p[0], partyKick(9), ErrNotPartyMember)
	f.send(p[0], partyKick(3))
	expect(t, f.received(p[2]), "party none kicked 3")
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 kicked 3")
}

func TestPartyMemberKeepsItsSeatThroughAReconnect(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.hub.Disconnect(p[1])
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 0:2 3:3 disconnected 2", "roster -2")
	f.clock.Advance(59)
	f.hub.UpdateInterest()
	again, _ := f.connectSession(2, "Serana")
	want := "party 1 leader 1 1:1 4:2 3:3 reconnected 2"
	expect(t, f.received(again), "welcome 4", "roster +1 Lydia +3 Aela +4 Serana", want)
	expect(t, f.received(p[0]), "roster +4 Serana", want)
	f.clock.Advance(2)
	f.hub.UpdateInterest()
	expect(t, f.received(p[0]))
}

func TestPartySeatIsGivenUpAfterTheReconnectTime(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.hub.Disconnect(p[2])
	f.drain(p...)
	f.clock.Advance(60.1)
	f.hub.UpdateInterest()
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 2:2 timed_out 3")
	again, _ := f.connectSession(3, "Aela")
	expect(t, f.received(again), "welcome 4", "roster +1 Lydia +2 Serana +4 Aela", "party none")
}

func TestPartyLeaderNotReturningDisbandsIt(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.hub.Disconnect(p[0])
	f.drain(p...)
	// Members still talk and invite while the leader is away.
	f.send(p[1], chatOn(pb.ChatChannel_CHAT_CHANNEL_PARTY, 1, "where"))
	expect(t, f.received(p[2]), "chat party 2 Serana: where")
	f.drain(p[1])
	f.clock.Advance(60.1)
	f.hub.UpdateInterest()
	expect(t, f.received(p[1]), "party none disbanded 1")
	expect(t, f.received(p[2]), "party none disbanded 1")
}

func TestPartyEndingWhileAMemberIsAwayTellsItOnReconnect(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.hub.Disconnect(p[1])
	f.send(p[0], partyLeave())
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 0:2 disconnected 2", "roster -2", "party none left 1")
	again, _ := f.connectSession(2, "Serana")
	expect(t, f.received(again), "welcome 3", "roster +1 Lydia +3 Serana", "party none")
}

func TestReplacedConnectionTakesItsSeatUnseen(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	again, replaced := f.connectSession(2, "Serana")
	if replaced != p[1] {
		t.Fatalf("replaced %d", replaced)
	}
	expect(t, f.received(p[0]), "roster -2", "roster +3 Serana", "party 1 leader 1 1:1 3:2")
	expect(t, f.received(again), "welcome 3", "roster +1 Lydia +3 Serana", "party 1 leader 1 1:1 3:2")
}

func TestPartyInvitationsCloseWhenEitherPlayerDisconnects(t *testing.T) {
	f, p := players(t, 3)
	f.send(p[0], partyRequest(p[1]))
	f.send(p[2], partyRequest(p[0]))
	f.drain(p...)
	f.hub.Disconnect(p[0])
	expect(t, f.received(p[1]), "party close 1 DISCONNECTED", "roster -1")
	expect(t, f.received(p[2]), "party close 2 DISCONNECTED", "roster -1")
}

func TestPartyVitalsReachTheOtherMembers(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.send(p[1], partyVitals(420))
	expect(t, f.received(p[0]), "party vitals 2 420")
	expect(t, f.received(p[1]))
	expect(t, f.received(p[2]))
	// An unchanged value is not relayed, and a new member sees the last one.
	f.send(p[1], partyVitals(420))
	expect(t, f.received(p[0]))
	f.join(2, p[1], p[2])
	expect(t, f.received(p[2]), "party invite 2 2>3", "party close 2 ACCEPTED", "party 1 leader 1 1:1 2:2@420 3:3 joined 3")
	// Outside a party nothing is relayed.
	f.send(p[2], partyLeave())
	f.drain(p...)
	f.send(p[2], partyVitals(10))
	expect(t, f.received(p[0]))
}

func TestPartyVitalsCarryTheMaximum(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.send(p[1], partyVitalsOf(420, 250))
	expect(t, f.received(p[0]), "party vitals 2 420/250")
	// A new maximum alone is relayed, and a new member sees it in the state.
	f.send(p[1], partyVitalsOf(420, 310))
	expect(t, f.received(p[0]), "party vitals 2 420/310")
	f.join(2, p[1], p[2])
	expect(t, f.received(p[2]), "party invite 2 2>3", "party close 2 ACCEPTED",
		"party 1 leader 1 1:1 2:2@420/310 3:3 joined 3")
}

// The last health stays without its maximum, so the members' panels take the next one as it is
// instead of showing the difference as damage.
func TestPartyVitalsAreUnconfirmedAfterAReconnect(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.send(p[1], partyVitalsOf(900, 250))
	f.drain(p...)
	f.hub.Disconnect(p[1])
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 0:2@900/250 disconnected 2", "roster -2")
	again, _ := f.connectSession(2, "Serana")
	expect(t, f.received(p[0]), "roster +3 Serana", "party 1 leader 1 1:1 3:2@900 reconnected 2")
	// Unchanged health is relayed too, since it confirms the kept one.
	f.send(again, partyVitalsOf(900, 250))
	expect(t, f.received(p[0]), "party vitals 2 900/250")
}

func TestPartyVitalsRateLimit(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	for i := range 10 {
		f.send(p[1], partyVitals(uint32(i)))
	}
	f.reject(p[1], partyVitals(500), ErrRateLimited)
}

func TestPartyChatReachesOnlyMembers(t *testing.T) {
	f, p := players(t, 3)
	f.reject(p[0], chatOn(pb.ChatChannel_CHAT_CHANNEL_PARTY, 1, "hello"), ErrNotInParty)
	expect(t, f.received(p[0]), "chat result 1 not_in_party")
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.send(p[0], chatOn(pb.ChatChannel_CHAT_CHANNEL_PARTY, 2, "hello"))
	expect(t, f.received(p[0]), "chat result 2 none", "chat party 1 Lydia: hello")
	expect(t, f.received(p[1]), "chat party 1 Lydia: hello")
	expect(t, f.received(p[2]))
}

func leveled(revision uint64, name string, level uint32, race uint32) *pb.ClientMessage {
	message := appearance(revision, name)
	message.GetAppearance().Level = level
	message.GetAppearance().Race = &pb.FormRef{Plugin: "Skyrim.esm", FormId: race}
	return message
}

func TestPartyListsLevelsAndRacesAndRefreshesOnAChange(t *testing.T) {
	f, p := players(t, 2)
	f.send(p[0], leveled(1, "Lydia", 12, 0x13746))
	f.join(1, p[0], p[1])
	expect(t, f.received(p[0]), "party invite 1 1>2", "party close 1 ACCEPTED",
		"party 1 leader 1 1:1^12~13746 2:2 joined 2")
	f.drain(p...)
	f.send(p[1], leveled(1, "Serana", 3, 0x13741))
	expect(t, f.received(p[0]), "party 1 leader 1 1:1^12~13746 2:2^3~13741")
	// An appearance at the same level and race sends no refresh.
	f.send(p[1], leveled(2, "Serana", 3, 0x13741))
	expect(t, f.received(p[0]))
	f.send(p[1], leveled(3, "Serana", 3, 0x8883c))
	expect(t, f.received(p[0]), "party 1 leader 1 1:1^12~13746 2:2^3~8883c")
}

// partyLocations lists where each member is in every party state the slot received: its cell, worldspace,
// and location in hex, "-" for none.
func (f *fixture) partyLocations(slot uint32) []string {
	f.t.Helper()
	var states []string
	for _, m := range f.messages(slot) {
		if m.GetPartyState() == nil {
			continue
		}
		var locations []string
		for _, member := range m.GetPartyState().GetMembers() {
			location := ""
			for _, form := range []*pb.FormRef{member.InteriorCell, member.Worldspace, member.Location} {
				if form == nil {
					location += "-"
				} else {
					location += fmt.Sprintf("%x", form.FormId)
				}
				location += "/"
			}
			locations = append(locations, strings.TrimSuffix(location, "/"))
		}
		states = append(states, strings.Join(locations, " "))
	}
	return states
}

func located(message *pb.ClientMessage, location uint32) *pb.ClientMessage {
	message.GetContext().Location = &pb.FormRef{Plugin: "Skyrim.esm", FormId: location}
	return message
}

func TestPartyListsLocationsAndRefreshesOnAMove(t *testing.T) {
	f, p := players(t, 2)
	f.placeAt(p[0], 1, 0)
	f.join(1, p[0], p[1])
	expect(t, f.partyLocations(p[0]), "-/3c/- -/-/-")
	f.placeAt(p[1], 1, 9000)
	expect(t, f.partyLocations(p[0]), "-/3c/- -/3c/-")
	f.send(p[1], located(worldspace(1, 0x3c), 0x18a56))
	expect(t, f.partyLocations(p[0]), "-/3c/- -/3c/18a56")
	// A context that changes something else sends no refresh.
	f.send(p[1], located(worldspace(2, 0x3c), 0x18a56))
	f.send(p[1], checkpointAt(2, 20000))
	expect(t, f.partyLocations(p[0]))
	f.send(p[1], located(interior(3, 0x70), 0x18a56))
	expect(t, f.partyLocations(p[0]), "-/3c/- 70/-/18a56")
	f.send(p[1], exit())
	expect(t, f.partyLocations(p[0]), "-/3c/- -/-/-")
	f.send(p[1], enter())
	f.send(p[1], interior(1, 0x70))
	expect(t, f.partyLocations(p[0]), "-/3c/- 70/-/-")
	f.hub.Disconnect(p[1])
	expect(t, f.partyLocations(p[0]), "-/3c/- -/-/-")
}

func TestPartyShowsANewRole(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.hub.SetRole(2, 7)
	expect(t, f.received(p[0]), "roster +2 Serana", "party 1 leader 1 1:1 2:2")
	if role := f.hub.partySessions[2].seat(2).role; role != 7 {
		t.Fatalf("role %d", role)
	}
}
