package main

import (
	"strconv"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

// destroyCommand sends a destruction stage change for a placed reference, as a member whose side
// damaged it would.
func (b *bot) destroyCommand(args []string) {
	usage := func() {
		b.say("usage: destroy <form ID, hex> [health per mille, 0..1000] [plugin]")
	}
	if len(args) < 1 || len(args) > 3 {
		usage()
		return
	}
	id, err := strconv.ParseUint(args[0], 16, 32)
	if err != nil {
		usage()
		return
	}
	health := uint64(0)
	if len(args) > 1 {
		if health, err = strconv.ParseUint(args[1], 10, 32); err != nil {
			usage()
			return
		}
	}
	plugin := "Skyrim.esm"
	if len(args) > 2 {
		plugin = args[2]
	}
	destruction := &pb.ObjectDestruction{Object: &pb.FormRef{Plugin: plugin, FormId: uint32(id)},
		Health: uint32(health)}
	if !validate.ObjectDestruction(destruction) {
		usage()
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_ObjectDestruction{ObjectDestruction: destruction}})
	b.say("sent destruction of %s|%X at health %d", plugin, id, health)
}

func (b *bot) receiveDestruction(d *pb.ObjectDestruction) {
	name := strconv.FormatUint(d.GetSessionId(), 10)
	if member := b.party.member(d.GetSessionId()); member != nil {
		name = member.GetPlayer().GetName()
	}
	b.say("%s moved %s|%X to a destruction stage at health %d", name, d.GetObject().GetPlugin(),
		d.GetObject().GetFormId(), d.GetHealth())
}
