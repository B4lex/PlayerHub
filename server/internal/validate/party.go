package validate

import (
	"errors"
	"strings"

	"playerhub/server/internal/wire/pb"
)

const (
	MaximumPartyMembers = 5
	MaximumPartyHealth  = 1000
	// Whole health points; far above any modlist's player.
	MaximumHealthPoints = 1_000_000
	// ObjectDestruction.health is per mille.
	MaximumObjectHealth = 1000
	// PartySettings.enemy_health is a percentage for each other member.
	MaximumEnemyHealth = 100
	// The nanopb max_count and max_size in messages.options.
	MaximumMechanismScripts  = 4
	MaximumScriptNameLength  = 64
	MaximumScriptStateLength = 32
)

var ErrParty = errors.New("invalid party message")

func party(m *pb.ClientMessage) (bool, error) {
	switch body := m.Message.(type) {
	case *pb.ClientMessage_PartyRequest:
		settings := body.PartyRequest.GetSettings()
		return true, checkParty(body.PartyRequest.GetSlot() != 0 && settings != nil && PartySettings(settings))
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
	case *pb.ClientMessage_PartyEnvironment:
		return true, checkParty(PartyEnvironment(body.PartyEnvironment))
	case *pb.ClientMessage_ObjectDestruction:
		return true, checkParty(ObjectDestruction(body.ObjectDestruction))
	case *pb.ClientMessage_MechanismState:
		return true, checkParty(MechanismState(body.MechanismState))
	case *pb.ClientMessage_PartyTeleport:
		return true, checkParty(body.PartyTeleport.GetSessionId() != 0)
	}
	return false, nil
}

func PartySettings(s *pb.PartySettings) bool {
	return s.GetEnemyHealth() <= MaximumEnemyHealth
}

// PartyEnvironment checks the leader's hour, and its weather, which only an outdoor leader has.
func PartyEnvironment(e *pb.PartyEnvironment) bool {
	hour := e.GetHour()
	if !finite(hour) || hour < 0 || hour >= 24 ||
		e.GetWeatherClass() < pb.WeatherClass_WEATHER_CLASS_NONE ||
		e.GetWeatherClass() > pb.WeatherClass_WEATHER_CLASS_SNOW {
		return false
	}
	if e.GetWorldspace() == nil {
		return e.GetWeather() == nil && e.GetWeatherClass() == pb.WeatherClass_WEATHER_CLASS_NONE
	}
	return formRef(e.GetWorldspace()) && optionalFormRef(e.GetWeather())
}

// ObjectDestruction checks a member's object and its health; the server sets the session.
func ObjectDestruction(d *pb.ObjectDestruction) bool {
	return d.GetSessionId() == 0 && d.GetObject() != nil && formRef(d.GetObject()) &&
		d.GetHealth() <= MaximumObjectHealth
}

// MechanismState checks a member's door or mechanism, which must say something about it; the server
// sets the session.
func MechanismState(s *pb.MechanismState) bool {
	door := s.GetDoor()
	if s.GetSessionId() != 0 || s.GetObject() == nil || !formRef(s.GetObject()) ||
		door < pb.DoorState_DOOR_STATE_NONE || door > pb.DoorState_DOOR_STATE_OPEN ||
		len(s.GetScripts()) > MaximumMechanismScripts {
		return false
	}
	for _, script := range s.GetScripts() {
		if !scriptText(script.GetName(), MaximumScriptNameLength) ||
			!scriptText(script.GetState(), MaximumScriptStateLength) {
			return false
		}
	}
	return s.GetActivated() || door != pb.DoorState_DOOR_STATE_NONE || s.GetUnlocked() || len(s.GetScripts()) != 0
}

// scriptText checks a Papyrus script's or state's name, which is visible ASCII.
func scriptText(text string, maximum int) bool {
	return text != "" && len(text) <= maximum &&
		!strings.ContainsFunc(text, func(c rune) bool { return c <= ' ' || c > '~' })
}

func checkParty(ok bool) error {
	if !ok {
		return ErrParty
	}
	return nil
}
