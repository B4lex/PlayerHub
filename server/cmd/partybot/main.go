package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"strconv"
	"syscall"
	"time"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/testbot"
	"playerhub/server/internal/validate"
)

const maximumBots = 10

type options struct {
	url        string
	admin      string
	name       string
	bots       uint
	target     string
	sessions   string
	distance   float64
	spacing    float64
	speed      float64
	viewRadius uint
	follow     string
	autoAnswer bool
}

func main() {
	var o options
	flag.StringVar(&o.url, "url", "http://localhost:14201/ws", "server WebSocket URL")
	flag.StringVar(&o.admin, "admin", "http://127.0.0.1:3001", "server admin address: issues the bots' sessions and shows where the target is")
	flag.StringVar(&o.name, "name", "PartyBot", "the bot's display name; with --bots above 1, numbered from 1")
	flag.UintVar(&o.bots, "bots", 1, "how many bots to run, 1..10")
	flag.StringVar(&o.target, "target", "", "display name of the player to follow; empty follows the only other player in the world")
	flag.StringVar(&o.sessions, "sessions", "", "file that keeps the bots' sessions between runs; default in the user cache directory, per --url host")
	flag.Float64Var(&o.distance, "distance", 200, "distance the first bot keeps from the target, in game units")
	flag.Float64Var(&o.spacing, "spacing", 100, "how much farther each next bot keeps")
	flag.Float64Var(&o.speed, "speed", 350, "the bots' least running speed in units per second")
	flag.UintVar(&o.viewRadius, "view-radius", 0, "view radius the bots ask for; 0 is the server's")
	flag.StringVar(&o.follow, "follow", "party", "when the bots run after the target: party (while in a party), always, or never")
	flag.BoolVar(&o.autoAnswer, "auto-answer", true, "accept party invitations at once")
	flag.Parse()

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := run(ctx, o); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run(ctx context.Context, o options) error {
	if o.admin == "" {
		return errors.New("--admin is required: the bots find the target through it")
	}
	if o.bots < 1 || o.bots > maximumBots {
		return fmt.Errorf("--bots must be 1..%d", maximumBots)
	}
	mode, ok := parseMode(o.follow)
	if !ok {
		return fmt.Errorf("--follow must be party, always, or never, not %q", o.follow)
	}
	names := make([]string, o.bots)
	for i := range names {
		names[i] = o.name
		if o.bots > 1 {
			names[i] += strconv.Itoa(i + 1)
		}
		if validate.DisplayName(names[i]) != nil {
			return fmt.Errorf("%q is not a display name: up to %d of A-Z, a-z, 0-9, and _", names[i],
				validate.MaximumDisplayNameBytes)
		}
	}
	admin, err := adminclient.NewClient(ctx, o.admin)
	if err != nil {
		return err
	}
	tokens, err := testbot.Sessions(ctx, admin, o.admin, "partybot", o.url, o.sessions, names)
	if err != nil {
		return err
	}

	s := &shared{o: o, events: make(chan event, 1024)}
	for i, name := range names {
		b := newBot(s, i, name, tokens[i], mode)
		s.bots = append(s.bots, b)
		if err := b.connect(ctx); err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
	}
	defer func() {
		for _, b := range s.bots {
			b.disconnect()
		}
	}()
	testbot.Say("type help for commands")

	lines := testbot.Lines()
	players := make(chan []adminclient.Player, 1)
	go testbot.PollPlayers(ctx, admin, o.admin, players)

	ticker := time.NewTicker(tickInterval)
	defer ticker.Stop()
	last := time.Now()
	for {
		select {
		case <-ctx.Done():
			return nil
		case e := <-s.events:
			e.bot.receive(e)
		case line := <-lines:
			if !s.command(line) {
				return nil
			}
		case list := <-players:
			for _, b := range s.bots {
				b.locate(list)
			}
		case now := <-ticker.C:
			dt := min(now.Sub(last).Seconds(), maximumStepSeconds)
			last = now
			for _, b := range s.bots {
				b.tick(ctx, now, dt)
			}
		}
		if s.allStopped() {
			return errors.New("every bot has stopped")
		}
	}
}
