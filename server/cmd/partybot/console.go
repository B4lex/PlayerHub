package main

import (
	"fmt"
	"strconv"
	"strings"
	"time"

	"playerhub/server/internal/validate"
)

const help = `Party:
  invite [name]               invite the target, or the named player (another bot too)
  withdraw [name]             withdraw the bot's invitations, or the one to name
  accept | decline            answer the invitation the bot holds
  auto on|off                 accept invitations on their own
  leave                       leave the party
  kick <name>                 remove a member; only the leader may
  say <text>                  write to the party chat
Combat:
  ff on|off                   turn the party's friendly fire on or off; only the leader may
  hit [name] <share> [melee|bash|arrow|spell|heal] [power] [poison]
                              hit the target, or the named member, for a share of a reference
                              enemy's health (0.2 is a fifth; a spell's is fire damage, a heal's
                              health restored); power is for weapon hits, and poison, which
                              paralyzes and damages stamina, for melee and arrows; received hits
                              are printed
  hit enemy <share> [melee|bash|arrow|spell] [power] [poison]
                              as a member, hit the leader's nearest live enemy for a share of
                              its health
Weather and time:
  share time|weather on|off   turn the party's shared time of day or weather on or off; only the
                              leader may
  sky <hour> [weather] [class]
                              as the leader, send this hour every 5 s, running at timescale 20,
                              and while outdoors a Skyrim.esm weather (hex form ID) and its class
                              (pleasant|cloudy|rainy|snow); the leader's received weather is printed
  sky off                     stop sending
Enemies:
  share enemies on|off        turn the party's shared enemies on or off, on for a new party; only
                              the leader may
  enemies health <percent>    extra health of the leader's enemies for each other connected member
                              (0..100), 50 for a new party; only the leader may
  enemies <n>                 as the party's leader, share n scripted enemies (0..64) around the bot,
                              by turns a Nord bandit, a wolf, a stranger (a base and race from a
                              plugin no one has), a dragon, which circles, lands by the target,
                              bites, and takes off again, a troll, and a Nord bandit (both with a base
                              no one has); all but the dragon patrol rings, run at the target and
                              attack it; all take, print, and die of members' hits, and corpses come
                              back new after 20 s
  enemies attack|hits on|off  whether they attack the target, and whether their attacks send hits
  enemies pause on|off        publish the game as paused: enemies freeze, members' hits are dropped
  enemies                     what the bot shares, or as a member what it receives of the leader's
Companions:
  companions <n>              share n scripted companions (0..16) with every party member near the
                              bot, by turns a conjured flame atronach, a conjured familiar, and a
                              housecarl, who follow the bot; as a member, they run at the leader's
                              nearest live enemy and attack it; they take, print, and die of the
                              enemies' hits, and come back new after 10 s
  companions attack on|off    whether they attack the leader's enemies
  companions                  what the bot shares and receives
Objects:
  destroy <id> [health] [plugin]
                              send that the bot's side moved a placed reference (hex form ID in
                              the plugin, Skyrim.esm by default) to a destruction stage, leaving it
                              health per mille of its maximum (0, destroyed, by default); members'
                              destructions are printed
  share doors on|off          turn the party's shared doors, levers, and puzzles on or off, on for a
                              new party; only the leader may
  use <id> [open|closed] [unlocked] [settled] [<script>=<state>...] [plugin]
                              send that the bot's side activated a placed door or mechanism (hex form
                              ID in the plugin, Skyrim.esm by default): a door with the state it
                              ends in, a lock alone with unlocked, a puzzle piece with its script's
                              state before, or with settled the state it ended in; members' are
                              printed
Health:
  health <percent>            the health the party sees, 0..100 (stops drain)
  drain on|off                health falls to 10 % and refills, over and over
Connection:
  drop [seconds]              disconnect, and connect again after that many seconds (5);
                              past party.reconnect_seconds (60) the seat times out
Movement:
  follow party|always|never   when to run after the target
  target <name>               follow another player
Other:
  status | help | quit
A line goes to every bot; start it with a bot's name or number to send it to that bot only.`

// command runs one console line and returns false to quit.
func (s *shared) command(line string) bool {
	args := strings.Fields(line)
	if len(args) == 0 {
		return true
	}
	bots := s.bots
	if b := s.botAt(args[0]); b != nil {
		bots, args = []*bot{b}, args[1:]
		if len(args) == 0 {
			return true
		}
	}
	switch args[0] {
	case "help", "?":
		fmt.Println(help)
		return true
	case "quit", "exit":
		return false
	}
	for _, b := range bots {
		b.command(args[0], args[1:])
	}
	return true
}

func (s *shared) botAt(arg string) *bot {
	if n, err := strconv.Atoi(arg); err == nil && n >= 1 && n <= len(s.bots) {
		return s.bots[n-1]
	}
	for _, b := range s.bots {
		if strings.EqualFold(b.name, arg) {
			return b
		}
	}
	return nil
}

func (b *bot) command(name string, args []string) {
	if b.conn == nil && name != "status" && name != "follow" && name != "target" && name != "health" && name != "drain" &&
		name != "sky" {
		b.say("not connected")
		return
	}
	switch name {
	case "status":
		b.status()
	case "invite":
		b.invite(strings.Join(args, " "))
	case "withdraw":
		b.withdraw(strings.Join(args, " "))
	case "accept", "decline":
		b.answer(name == "accept")
	case "auto":
		on, ok := parseSwitch(args)
		if !ok {
			b.say("usage: auto on|off")
			return
		}
		b.autoAnswer = on
		b.say("auto answer %s", onOff(on))
	case "leave":
		b.leave()
	case "kick":
		if len(args) != 1 {
			b.say("usage: kick <name>")
			return
		}
		b.kick(args[0])
	case "say":
		b.chat(strings.Join(args, " "))
	case "ff":
		on, ok := parseSwitch(args)
		if !ok {
			b.say("usage: ff on|off")
			return
		}
		b.setFriendlyFire(on)
	case "share":
		on, ok := parseSwitch(args[min(1, len(args)):])
		if !ok || (args[0] != "time" && args[0] != "weather" && args[0] != "enemies" &&
			args[0] != "doors") {
			b.say("usage: share time|weather|enemies|doors on|off")
			return
		}
		b.setShared(args[0], on)
	case "sky":
		b.skyCommand(args)
	case "hit":
		b.hitCommand(args)
	case "enemies":
		if argAt(args, 0) == "health" {
			percent, err := strconv.ParseUint(argAt(args, 1), 10, 32)
			if err != nil || len(args) != 2 || percent > validate.MaximumEnemyHealth {
				b.say("usage: enemies health <0..%d>", validate.MaximumEnemyHealth)
				return
			}
			b.setEnemyHealth(uint32(percent))
			return
		}
		b.enemiesCommand(args)
	case "companions":
		b.companionsCommand(args)
	case "destroy":
		b.destroyCommand(args)
	case "use":
		b.useCommand(args)
	case "health":
		percent, err := strconv.ParseFloat(argAt(args, 0), 64)
		if err != nil || len(args) != 1 || percent < 0 || percent > 100 {
			b.say("usage: health <0..100>")
			return
		}
		b.setHealth(percent * 10)
		b.say("health %.0f%%", percent)
	case "drain":
		on, ok := parseSwitch(args)
		if !ok {
			b.say("usage: drain on|off")
			return
		}
		b.drain = on
		b.say("drain %s", onOff(on))
	case "drop":
		seconds := 5.0
		if len(args) > 0 {
			var err error
			if seconds, err = strconv.ParseFloat(args[0], 64); err != nil || seconds < 0 {
				b.say("usage: drop [seconds]")
				return
			}
		}
		b.disconnect()
		b.reconnectAt = time.Now().Add(time.Duration(seconds * float64(time.Second)))
		b.say("disconnected; connecting again in %.0f s", seconds)
	case "follow":
		m, ok := parseMode(argAt(args, 0))
		if !ok || len(args) != 1 {
			b.say("usage: follow party|always|never")
			return
		}
		b.mode = m
		b.say("follow %s", modeNames[m])
	case "target":
		if len(args) != 1 {
			b.say("usage: target <name>")
			return
		}
		b.chooseTarget(args[0])
		b.say("looking for %s", args[0])
	default:
		b.say("unknown command %q; type help", name)
	}
}

func (b *bot) status() {
	switch {
	case b.stopped:
		b.say("stopped")
		return
	case b.conn == nil:
		b.say("disconnected, connecting again in %.0f s", max(0, time.Until(b.reconnectAt).Seconds()))
	default:
		b.say("slot %d, session %d", b.slot, b.session)
	}
	t := &b.target
	switch {
	case t.slot == 0:
		b.say("target: none yet")
	case !t.located:
		b.say("target: %s (slot %d), not in the world", t.name, t.slot)
	default:
		b.say("target: %s (slot %d), %.0f units away", t.name, t.slot, b.distanceToTarget())
	}
	health := fmt.Sprintf("%.0f%%", b.health/10)
	if b.drain {
		health += ", draining"
	}
	b.say("follow %s, auto answer %s, health %s", modeNames[b.mode], onOff(b.autoAnswer), health)
	if b.party.id == 0 {
		b.say("no party")
	} else {
		b.say("%s", b.describeParty(0, ""))
	}
	if b.sky.set {
		b.say("sends hour %.2f, weather %X %s", b.sky.hour, b.sky.weather, weatherClassName(b.sky.class))
	}
	if b.leaderEnvironment != nil {
		b.say("leader's weather and time: %s", describeEnvironment(b.leaderEnvironment))
	}
	if len(b.enemies.list) != 0 || b.enemyWatch.epoch != 0 {
		b.describeEnemies()
	}
	if len(b.companions.list) != 0 || len(b.companionWatch) != 0 {
		b.describeCompanions()
	}
	if b.received != nil {
		b.say("holds an invitation from %s", b.received.GetSender().GetName())
	}
	for _, name := range b.sent {
		b.say("invited %s, no answer yet", name)
	}
}

func argAt(args []string, i int) string {
	if i < len(args) {
		return args[i]
	}
	return ""
}

func parseSwitch(args []string) (bool, bool) {
	if len(args) != 1 {
		return false, false
	}
	switch args[0] {
	case "on":
		return true, true
	case "off":
		return false, true
	}
	return false, false
}

func onOff(on bool) string {
	if on {
		return "on"
	}
	return "off"
}
