// Package testbot is what cmd/partybot and cmd/tradebot, which let one player test features between
// players, have in common.
package testbot

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"time"

	"github.com/coder/websocket"
	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/adminclient"
	"playerhub/server/internal/wire/pb"
)

// Sessions returns a token for each name, from the file at path, or the tool's default for an empty
// path, and from the admin API.
func Sessions(ctx context.Context, client *http.Client, admin, tool, serverURL, path string, names []string) ([][]byte, error) {
	if path == "" {
		var err error
		if path, err = adminclient.DefaultSessionsPath(tool, serverURL); err != nil {
			return nil, err
		}
	}
	file, err := adminclient.LoadSessions(path)
	if err != nil {
		return nil, err
	}
	return adminclient.IssueSessions(ctx, client, admin, path, file, names, "pick another --name")
}

// Connect dials the server and says hello.
func Connect(ctx context.Context, url string, viewRadius uint, name string, token []byte) (*websocket.Conn, *pb.Welcome, error) {
	conn, _, err := websocket.Dial(ctx, url, &websocket.DialOptions{CompressionMode: websocket.CompressionDisabled})
	if err != nil {
		return nil, nil, err
	}
	conn.SetReadLimit(1 << 22)
	welcome, err := hello(ctx, conn, &pb.Hello{ProtocolVersion: uint32(pb.Protocol_PROTOCOL_VERSION),
		ViewRadius: uint32(viewRadius), DisplayName: name, SessionToken: token})
	if err != nil {
		conn.CloseNow()
		return nil, nil, err
	}
	return conn, welcome, nil
}

func hello(ctx context.Context, conn *websocket.Conn, h *pb.Hello) (*pb.Welcome, error) {
	data, err := proto.Marshal(&pb.ClientMessage{Message: &pb.ClientMessage_Hello{Hello: h}})
	if err != nil {
		return nil, err
	}
	if err := conn.Write(ctx, websocket.MessageBinary, data); err != nil {
		return nil, err
	}
	_, data, err = conn.Read(ctx)
	if err != nil {
		var closeErr websocket.CloseError
		if errors.As(err, &closeErr) {
			return nil, fmt.Errorf("the server refused the bot: %d %s", closeErr.Code, closeErr.Reason)
		}
		return nil, err
	}
	var m pb.ServerMessage
	if err := proto.Unmarshal(data, &m); err != nil {
		return nil, err
	}
	welcome := m.GetWelcome()
	if welcome == nil {
		return nil, errors.New("the server's first message is not a welcome")
	}
	return welcome, nil
}

// Entry is what a bot sends to enter the world: a Nord's appearance, and the enter.
func Entry(name string) []*pb.ClientMessage {
	return []*pb.ClientMessage{
		{Message: &pb.ClientMessage_Appearance{Appearance: &pb.Appearance{
			Revision: 1, Name: name, Level: 10, Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746},
			Weight: 50, Height: 1, BodyTint: &pb.Color{R: 200, G: 170, B: 150},
			FaceMorphs: make([]float32, 19), FaceParts: make([]int32, 4)}}},
		{Message: &pb.ClientMessage_Enter{Enter: &pb.Enter{}}},
	}
}

// PollPlayers sends the admin state's players to out every second until ctx ends.
func PollPlayers(ctx context.Context, client *http.Client, admin string, out chan<- []adminclient.Player) {
	ticker := time.NewTicker(time.Second)
	defer ticker.Stop()
	reported := false
	for {
		pollCtx, cancel := context.WithTimeout(ctx, 2*time.Second)
		list, err := adminclient.Players(pollCtx, client, admin)
		cancel()
		switch {
		case err != nil && !reported && ctx.Err() == nil:
			Say("cannot read the players from %s: %v", admin, err)
			reported = true
		case err == nil:
			reported = false
			select {
			case out <- list:
			default:
			}
		}
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
	}
}
