package validate

import (
	"math"
	"strings"
	"testing"

	"playerhub/server/internal/wire/pb"
)

func TestPartyMessages(t *testing.T) {
	valid := []*pb.ClientMessage{
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{Slot: 2,
			Settings: &pb.PartySettings{EnemyHealth: MaximumEnemyHealth}}}},
		{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{InviteId: 1}}},
		{Message: &pb.ClientMessage_PartyLeave{PartyLeave: &pb.PartyLeave{}}},
		{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{SessionId: 3}}},
		{Message: &pb.ClientMessage_PartyTeleport{PartyTeleport: &pb.PartyTeleport{SessionId: 3}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: MaximumPartyHealth}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: 5,
			MaximumHealth: MaximumHealthPoints}}},
		environment(func(*pb.PartyEnvironment) {}),
		environment(func(e *pb.PartyEnvironment) { e.Weather = nil }),
		environment(func(e *pb.PartyEnvironment) { e.WeatherClass = pb.WeatherClass_WEATHER_CLASS_NONE }),
		environment(func(e *pb.PartyEnvironment) { *e = pb.PartyEnvironment{Hour: 0} }),
		destruction(func(*pb.ObjectDestruction) {}),
		destruction(func(d *pb.ObjectDestruction) { d.Health = 0 }),
		destruction(func(d *pb.ObjectDestruction) { d.Health = MaximumObjectHealth }),
		mechanism(func(*pb.MechanismState) {}),
		mechanism(func(s *pb.MechanismState) { s.Recipient = 3 }),
		mechanism(func(s *pb.MechanismState) { s.Activated, s.Scripts = true, nil }),
		mechanism(func(s *pb.MechanismState) { s.Door, s.Scripts = pb.DoorState_DOOR_STATE_OPEN, nil }),
		mechanism(func(s *pb.MechanismState) { s.Unlocked, s.Scripts = true, nil }),
		mechanism(func(s *pb.MechanismState) {
			s.Scripts[0].Name = strings.Repeat("n", MaximumScriptNameLength)
			s.Scripts[0].State = strings.Repeat("s", MaximumScriptStateLength)
		}),
	}
	for _, m := range valid {
		if err := Message(m); err != nil {
			t.Errorf("%v rejected: %v", m, err)
		}
	}
	invalid := []*pb.ClientMessage{
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{Settings: &pb.PartySettings{}}}},
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{Slot: 2}}},
		{Message: &pb.ClientMessage_PartyRequest{PartyRequest: &pb.PartyRequest{Slot: 2,
			Settings: &pb.PartySettings{EnemyHealth: MaximumEnemyHealth + 1}}}},
		{Message: &pb.ClientMessage_PartyAnswer{PartyAnswer: &pb.PartyAnswer{Accept: true}}},
		{Message: &pb.ClientMessage_PartyKick{PartyKick: &pb.PartyKick{}}},
		{Message: &pb.ClientMessage_PartyTeleport{PartyTeleport: &pb.PartyTeleport{}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: MaximumPartyHealth + 1}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{SessionId: 1, Health: 5}}},
		{Message: &pb.ClientMessage_PartyVitals{PartyVitals: &pb.PartyVitals{Health: 5,
			MaximumHealth: MaximumHealthPoints + 1}}},
		environment(func(e *pb.PartyEnvironment) { e.Hour = 24 }),
		environment(func(e *pb.PartyEnvironment) { e.Hour = -0.5 }),
		environment(func(e *pb.PartyEnvironment) { e.Hour = float32(math.NaN()) }),
		environment(func(e *pb.PartyEnvironment) { e.WeatherClass = pb.WeatherClass_WEATHER_CLASS_SNOW + 1 }),
		environment(func(e *pb.PartyEnvironment) { e.Worldspace = nil }),
		environment(func(e *pb.PartyEnvironment) { e.Worldspace, e.Weather = nil, nil }),
		environment(func(e *pb.PartyEnvironment) { e.Worldspace = &pb.FormRef{FormId: 0x3C} }),
		environment(func(e *pb.PartyEnvironment) { e.Weather = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 1 << 24} }),
		destruction(func(d *pb.ObjectDestruction) { d.SessionId = 2 }),
		destruction(func(d *pb.ObjectDestruction) { d.Object = nil }),
		destruction(func(d *pb.ObjectDestruction) { d.Object = &pb.FormRef{FormId: 0x10} }),
		destruction(func(d *pb.ObjectDestruction) { d.Object.FormId = 1 << 24 }),
		destruction(func(d *pb.ObjectDestruction) { d.Health = MaximumObjectHealth + 1 }),
		mechanism(func(s *pb.MechanismState) { s.SessionId = 2 }),
		mechanism(func(s *pb.MechanismState) { s.Object = nil }),
		mechanism(func(s *pb.MechanismState) { s.Object.Plugin = "" }),
		mechanism(func(s *pb.MechanismState) { s.Scripts = nil }),
		mechanism(func(s *pb.MechanismState) { s.Door = pb.DoorState_DOOR_STATE_OPEN + 1 }),
		mechanism(func(s *pb.MechanismState) { s.Door = -1 }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].Name = "" }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].State = "" }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].State = "a b" }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].Name = "é" }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].Name = strings.Repeat("n", MaximumScriptNameLength+1) }),
		mechanism(func(s *pb.MechanismState) { s.Scripts[0].State = strings.Repeat("s", MaximumScriptStateLength+1) }),
		mechanism(func(s *pb.MechanismState) {
			for len(s.Scripts) <= MaximumMechanismScripts {
				s.Scripts = append(s.Scripts, s.Scripts[0])
			}
		}),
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

// destruction changes a valid ObjectDestruction.
func destruction(change func(*pb.ObjectDestruction)) *pb.ClientMessage {
	d := &pb.ObjectDestruction{Object: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1000F5}, Health: 500}
	change(d)
	return &pb.ClientMessage{Message: &pb.ClientMessage_ObjectDestruction{ObjectDestruction: d}}
}

// mechanism changes a valid MechanismState of a puzzle ring.
func mechanism(change func(*pb.MechanismState)) *pb.ClientMessage {
	s := &pb.MechanismState{Object: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x4E2B9},
		Scripts: []*pb.MechanismScript{{Name: "HallofStoriesDiskScript", State: "position02"}}}
	change(s)
	return &pb.ClientMessage{Message: &pb.ClientMessage_MechanismState{MechanismState: s}}
}

// environment changes a valid outdoor PartyEnvironment.
func environment(change func(*pb.PartyEnvironment)) *pb.ClientMessage {
	e := &pb.PartyEnvironment{Hour: 23.99, Worldspace: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3C},
		Weather: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x10A23C}, WeatherClass: pb.WeatherClass_WEATHER_CLASS_SNOW}
	change(e)
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyEnvironment{PartyEnvironment: e}}
}
