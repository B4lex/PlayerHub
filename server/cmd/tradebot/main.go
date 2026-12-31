package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/coder/websocket"
	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/testbot"
	"playerhub/server/internal/wire/pb"
)

type options struct {
	url        string
	admin      string
	name       string
	target     string
	sessions   string
	distance   float64
	speed      float64
	viewRadius uint
	kit        bool
	autoAnswer bool
	autoAccept bool
}

func main() {
	var o options
	flag.StringVar(&o.url, "url", "http://localhost:14201/ws", "server WebSocket URL")
	flag.StringVar(&o.admin, "admin", "http://127.0.0.1:3001", "server admin address: issues the bot's session and shows where the target is")
	flag.StringVar(&o.name, "name", "TradeBot", "the bot's display name")
	flag.StringVar(&o.target, "target", "", "display name of the player to follow; empty follows the only other player in the world")
	flag.StringVar(&o.sessions, "sessions", "", "file that keeps the bot's session between runs; default in the user cache directory, per --url host")
	flag.Float64Var(&o.distance, "distance", 150, "distance the bot keeps from the target, in game units")
	flag.Float64Var(&o.speed, "speed", 350, "the bot's least running speed in units per second")
	flag.UintVar(&o.viewRadius, "view-radius", 0, "view radius the bot asks for; 0 is the server's")
	flag.BoolVar(&o.kit, "kit", false, "start with the test kit in the bot's offer")
	flag.BoolVar(&o.autoAnswer, "auto-answer", true, "accept invitations at once")
	flag.BoolVar(&o.autoAccept, "auto-accept", true, "accept the exchange once the target accepted it")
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
		return errors.New("--admin is required: the bot finds the target through it")
	}
	admin, err := adminclient.NewClient(ctx, o.admin)
	if err != nil {
		return err
	}
	tokens, err := testbot.Sessions(ctx, admin, o.admin, "tradebot", o.url, o.sessions, []string{o.name})
	if err != nil {
		return err
	}
	conn, welcome, err := testbot.Connect(ctx, o.url, o.viewRadius, o.name, tokens[0])
	if err != nil {
		return err
	}
	defer conn.CloseNow()

	b := newBot(ctx, o, conn)
	b.slot = welcome.GetSlot()
	say("connected as %s, slot %d; type help for commands", welcome.GetDisplayName(), b.slot)
	for _, m := range testbot.Entry(o.name) {
		if err := b.send(m); err != nil {
			return err
		}
	}

	messages := make(chan *pb.ServerMessage, 256)
	readErr := make(chan error, 1)
	go func() {
		for {
			_, data, err := conn.Read(ctx)
			if err != nil {
				readErr <- err
				return
			}
			var m pb.ServerMessage
			if proto.Unmarshal(data, &m) == nil {
				messages <- &m
			}
		}
	}()
	lines := testbot.Lines()
	players := make(chan []adminclient.Player, 1)
	go testbot.PollPlayers(ctx, admin, o.admin, players)

	ticker := time.NewTicker(tickInterval)
	defer ticker.Stop()
	last := time.Now()
	for {
		select {
		case <-ctx.Done():
			conn.Close(websocket.StatusNormalClosure, "")
			return nil
		case err := <-readErr:
			if ctx.Err() != nil {
				return nil
			}
			return fmt.Errorf("disconnected: %w", err)
		case m := <-messages:
			b.handle(m)
		case line := <-lines:
			if !b.command(line) {
				conn.Close(websocket.StatusNormalClosure, "")
				return nil
			}
		case list := <-players:
			b.locate(list)
		case now := <-ticker.C:
			dt := min(now.Sub(last).Seconds(), maximumStepSeconds)
			last = now
			if err := b.tick(dt); err != nil {
				return err
			}
		}
		if b.err != nil {
			return b.err
		}
	}
}

func say(format string, args ...any) {
	testbot.Say(format, args...)
}
