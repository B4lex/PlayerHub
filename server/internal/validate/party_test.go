package validate

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func TestPartyMessages(t *testing.T) {
	valid := []*pb.ClientMessage{
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{Slot: 2}}},
		{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{InviteId: 1}}},
		{Message: &pb.ClientMessage_PartyLeave{PartyLeave: &pb.PartyLeave{}}},
		{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{SessionId: 3}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: MaximumPartyHealth}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: 5,
			MaximumHealth: MaximumHealthPoints}}},
	}
	for _, m := range valid {
		if err := Message(m); err != nil {
			t.Errorf("%v rejected: %v", m, err)
		}
	}
	invalid := []*pb.ClientMessage{
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{}}},
		{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{Accept: true}}},
		{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: MaximumPartyHealth + 1}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{SessionId: 1, Health: 5}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: 5,
			MaximumHealth: MaximumHealthPoints + 1}}},
	}
	for _, m := range invalid {
		if err := Message(m); err != ErrParty {
			t.Errorf("%v: got %v", m, err)
		}
	}
	if _, err := Chat(&pb.ChatSend{Text: "hi", Channel: pb.ChatChannel_CHAT_CHANNEL_PARTY}); err != nil {
		t.Errorf("party chat rejected: %v", err)
	}
	if _, err := Chat(&pb.ChatSend{Text: "hi", Channel: pb.ChatChannel_CHAT_CHANNEL_PARTY, Recipient: 2}); err == nil {
		t.Error("party chat with a recipient accepted")
	}
}
