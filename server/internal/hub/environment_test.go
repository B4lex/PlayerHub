package hub

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func sharing(friendlyFire, time, weather bool) *pb.ClientMessage {
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{
		PartySettings: &pb.PartySettings{FriendlyFire: friendlyFire, SharedTime: time, SharedWeather: weather,
			SharedEnemies: true, SharedMechanisms: true, EnemyHealth: defaultEnemyHealth}}}
}

func environment(hour float32, weather uint32) *pb.ClientMessage {
	e := &pb.PartyEnvironment{Hour: hour}
	if weather != 0 {
		e.Worldspace = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3C}
		e.Weather = &pb.FormRef{Plugin: "Skyrim.esm", FormId: weather}
		e.WeatherClass = pb.WeatherClass_WEATHER_CLASS_RAINY
	}
	return &pb.ClientMessage{Message: &pb.ClientMessage_PartyEnvironment{PartyEnvironment: e}}
}

func TestLeaderEnvironmentReachesTheOtherMembers(t *testing.T) {
	f, p := players(t, 4)
	f.join(1, p[0], p[1])
	f.join(2, p[0], p[2])
	f.drain(p...)
	f.send(p[0], environment(13.5, 0x10A23C))
	expect(t, f.received(p[0]))
	expect(t, f.received(p[1]), "environment 13.5 in 3c weather 10a23c rainy")
	expect(t, f.received(p[2]), "environment 13.5 in 3c weather 10a23c rainy")
	expect(t, f.received(p[3]))
	f.send(p[0], environment(22, 0))
	expect(t, f.received(p[1]), "environment 22")
}

func TestOnlyTheLeaderSendsItsEnvironment(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.reject(p[1], environment(12, 0), ErrNotPartyLeader)
	f.reject(p[2], environment(12, 0), ErrNotInParty)
	expect(t, f.received(p[0]))
}

func TestLeaderSwitchesSharedTimeAndWeather(t *testing.T) {
	f, p := players(t, 3)
	f.join(1, p[0], p[1])
	f.drain(p...)
	f.reject(p[1], sharing(true, false, false), ErrNotPartyLeader)
	f.send(p[0], sharing(true, false, false))
	expect(t, f.received(p[0]), "party 1 leader 1 1:1 2:2 time-off")
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 time-off")
	f.send(p[0], environment(12, 0))
	expect(t, f.received(p[1]))
	f.send(p[0], sharing(true, false, false))
	expect(t, f.received(p[1]))
	f.send(p[0], sharing(true, false, true))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 time-off weather-on")
	f.send(p[0], environment(12, 0x10A23C))
	expect(t, f.received(p[1]), "environment 12 in 3c weather 10a23c rainy")
	f.send(p[0], sharing(false, true, false))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-off")
	f.send(p[0], environment(12, 0))
	expect(t, f.received(p[1]), "environment 12")
	f.join(2, p[0], p[2])
	expect(t, f.received(p[2]), "party invite 2 1>3", "party close 2 ACCEPTED", "party 1 leader 1 1:1 2:2 3:3 joined 3 ff-off")
}

func TestSharedTimeAndWeatherWithoutPartyDamage(t *testing.T) {
	options := DefaultCombat()
	options.PartyDamage = false
	f, p, _ := combatants(t, options)
	f.send(p[0], sharing(false, false, true))
	expect(t, f.received(p[1]), "party 1 leader 1 1:1 2:2 ff-unavailable time-off weather-on")
	f.reject(p[0], sharing(true, true, true), ErrFriendlyFireUnavailable)
	expect(t, f.received(p[1]))
}

func TestLeaderEnvironmentRateLimit(t *testing.T) {
	f, p := players(t, 2)
	f.join(1, p[0], p[1])
	f.drain(p...)
	for range int(partyEnvironmentBurst) {
		f.send(p[0], environment(12, 0))
	}
	f.reject(p[0], environment(12, 0), ErrRateLimited)
}
