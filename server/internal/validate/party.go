package validate

import (
	"errors"

	"playerhub/server/internal/wire/pb"
)

const (
	MaximumPartyMembers = 5
	MaximumPartyHealth  = 1000
	// Whole health points; far above any modlist's player.
	MaximumHealthPoints = 1_000_000
)

var ErrParty = errors.New("invalid party message")

func party(m *pb.ClientMessage) (bool, error) {
	switch body := m.Message.(type) {
	case *pb.ClientMessage_PartyRequest:
		return true, checkParty(body.PartyRequest.GetSlot() != 0)
	case *pb.ClientMessage_PartyAnswer:
		return true, checkParty(body.PartyAnswer.GetInviteId() != 0)
	case *pb.ClientMessage_PartyLeave:
		return true, nil
	case *pb.ClientMessage_PartyKick:
		return true, checkParty(body.PartyKick.GetSessionId() != 0)
	case *pb.ClientMessage_PartyVitals:
		v := body.PartyVitals
		return true, checkParty(v.GetSessionId() == 0 && v.GetHealth() <= MaximumPartyHealth &&
			v.GetMaximumHealth() <= MaximumHealthPoints)
	}
	return false, nil
}

func checkParty(ok bool) error {
	if !ok {
		return ErrParty
	}
	return nil
}
