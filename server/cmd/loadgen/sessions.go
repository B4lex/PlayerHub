package main

import (
	"context"
	"fmt"
	"math/rand/v2"

	"playerhub/server/internal/adminclient"
)

func randomRun() string {
	return fmt.Sprintf("%06x", rand.Uint32()&0xFFFFFF)
}

func displayName(kind, run string, index int) string {
	return fmt.Sprintf("%s%s_%d", kind, run, index+1)
}

// prepareSessions sets o.run and returns each bot's token. Without an admin address the bots
// take new sessions under names of a new run.
func prepareSessions(ctx context.Context, o *options, kind string) ([][]byte, error) {
	if o.admin == "" {
		o.run = randomRun()
		return make([][]byte, o.bots), nil
	}
	path := o.sessions
	if path == "" {
		var err error
		if path, err = adminclient.DefaultSessionsPath("loadgen", o.url); err != nil {
			return nil, err
		}
	}
	file, err := adminclient.LoadSessions(path)
	if err != nil {
		return nil, err
	}
	if file.Run == "" {
		file.Run = randomRun()
	}
	o.run = file.Run

	client, err := adminclient.NewClient(ctx, o.admin)
	if err != nil {
		return nil, err
	}
	names := make([]string, o.bots)
	for i := range names {
		names[i] = displayName(kind, o.run, i)
	}
	return adminclient.IssueSessions(ctx, client, o.admin, path, file, names, "delete the file for new names")
}
