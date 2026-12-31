package main

import (
	"fmt"
	"math"
	"strconv"
	"strings"
	"time"

	"playerhub/server/internal/testbot"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

const (
	// As the plugin's leader: every 5 s while the party shares time or weather.
	environmentInterval = 5 * time.Second
	// Skyrim's default timescale, game seconds per real second.
	botTimescale = 20
)

// sky is the weather and clock the bot sends as its party's leader.
type sky struct {
	set     bool
	hour    float64
	weather uint32
	class   pb.WeatherClass
	sentAt  time.Time
}

func weatherClassName(c pb.WeatherClass) string {
	return enumName(c.String(), "WEATHER_CLASS_")
}

// setShared turns the party's shared time, weather, enemies, or doors on or off, keeping the other
// settings.
func (b *bot) setShared(what string, on bool) {
	b.changeSettings(func(settings *pb.PartySettings) {
		switch what {
		case "time":
			settings.SharedTime = on
		case "weather":
			settings.SharedWeather = on
		case "enemies":
			settings.SharedEnemies = on
		case "doors":
			settings.SharedMechanisms = on
		}
	})
}

// setEnemyHealth sets the extra health of the leader's enemies for each other member, in percent.
func (b *bot) setEnemyHealth(percent uint32) {
	b.changeSettings(func(settings *pb.PartySettings) { settings.EnemyHealth = percent })
}

func (b *bot) changeSettings(change func(*pb.PartySettings)) {
	if b.party.id == 0 {
		b.say("not in a party")
		return
	}
	if b.party.leader != b.session {
		b.say("the bot does not lead its party; the server ignores the setting")
	}
	settings := b.party.settings()
	change(settings)
	b.postSettings(settings)
}

func (b *bot) postSettings(settings *pb.PartySettings) {
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{PartySettings: settings}})
}

// skyCommand takes `off`, or an hour with an optional Skyrim.esm weather form ID in hex and its class.
func (b *bot) skyCommand(args []string) {
	if len(args) == 1 && args[0] == "off" {
		b.sky = sky{}
		b.say("sends no weather and time")
		return
	}
	usage := "usage: sky off | sky <hour> [weather form ID in hex] [pleasant|cloudy|rainy|snow]"
	hour, err := strconv.ParseFloat(testbot.ArgAt(args, 0), 64)
	if err != nil || len(args) < 1 || len(args) > 3 || hour < 0 || hour >= 24 {
		b.say("%s", usage)
		return
	}
	next := sky{set: true, hour: hour}
	if len(args) >= 2 {
		id, err := strconv.ParseUint(strings.TrimPrefix(args[1], "0x"), 16, 32)
		if err != nil || id == 0 || id > 0xFFFFFF {
			b.say("%s", usage)
			return
		}
		next.weather = uint32(id)
	}
	if len(args) == 3 {
		value, ok := pb.WeatherClass_value["WEATHER_CLASS_"+strings.ToUpper(args[2])]
		if !ok || value == 0 {
			b.say("%s", usage)
			return
		}
		next.class = pb.WeatherClass(value)
	}
	b.sky = next
	if b.party.id == 0 || b.party.leader != b.session {
		b.say("sends it once it leads a party")
	}
}

// advanceSky runs the bot's clock at botTimescale and sends it as the leader would.
func (b *bot) advanceSky(now time.Time, dt float64) {
	if !b.sky.set {
		return
	}
	b.sky.hour = math.Mod(b.sky.hour+dt*botTimescale/3600, 24)
	if b.party.id == 0 || b.party.leader != b.session || !(b.party.sharedTime || b.party.sharedWeather) ||
		now.Sub(b.sky.sentAt) < environmentInterval {
		return
	}
	environment := &pb.PartyEnvironment{Hour: float32(b.sky.hour)}
	if environment.Hour >= 24 {
		environment.Hour = 0
	}
	if worldspace := b.space.Worldspace.Ref(); b.party.sharedWeather && worldspace != nil && b.space.Cell.Plugin == "" {
		environment.Worldspace = worldspace
		if b.sky.weather != 0 {
			environment.Weather = &pb.FormRef{Plugin: "Skyrim.esm", FormId: b.sky.weather}
		}
		environment.WeatherClass = b.sky.class
	}
	if !validate.PartyEnvironment(environment) {
		b.say("cannot send the weather and time: invalid")
		b.sky = sky{}
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_PartyEnvironment{PartyEnvironment: environment}})
	b.sky.sentAt = now
}

func describeEnvironment(e *pb.PartyEnvironment) string {
	s := fmt.Sprintf("hour %.2f", e.GetHour())
	if w := e.GetWorldspace(); w != nil {
		s += fmt.Sprintf(", outdoors in %s|%X", w.GetPlugin(), w.GetFormId())
		if weather := e.GetWeather(); weather != nil {
			s += fmt.Sprintf(", weather %s|%X", weather.GetPlugin(), weather.GetFormId())
		}
		s += ", " + weatherClassName(e.GetWeatherClass())
	} else {
		s += ", indoors"
	}
	return s
}

// receiveEnvironment prints the leader's weather when its place or weather changes.
func (b *bot) receiveEnvironment(e *pb.PartyEnvironment) {
	previous := b.leaderEnvironment
	b.leaderEnvironment = e
	if previous == nil || previous.GetWorldspace().GetFormId() != e.GetWorldspace().GetFormId() ||
		previous.GetWeather().GetFormId() != e.GetWeather().GetFormId() {
		b.say("leader's weather and time: %s", describeEnvironment(e))
	}
}
