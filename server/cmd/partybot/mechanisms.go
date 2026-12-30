package main

import (
	"strconv"
	"strings"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

const useUsage = "usage: use <form ID, hex> [open|closed] [unlocked] [settled] [<script>=<state>...] [plugin]"

// parseMechanism reads the arguments of the use command: without a door's state, a lock, or settled
// it is an activation, as of a lever.
func parseMechanism(args []string) *pb.MechanismState {
	if len(args) == 0 {
		return nil
	}
	id, err := strconv.ParseUint(strings.TrimPrefix(args[0], "0x"), 16, 32)
	if err != nil {
		return nil
	}
	state := &pb.MechanismState{Object: &pb.FormRef{Plugin: "Skyrim.esm", FormId: uint32(id)}, Activated: true}
	for _, arg := range args[1:] {
		name, value, script := strings.Cut(arg, "=")
		switch {
		case script:
			state.Scripts = append(state.Scripts, &pb.MechanismScript{Name: name, State: value})
		case arg == "open":
			state.Door = pb.DoorState_DOOR_STATE_OPEN
		case arg == "closed":
			state.Door = pb.DoorState_DOOR_STATE_CLOSED
		case arg == "unlocked":
			state.Unlocked = true
		case arg == "settled":
			state.Activated = false
		default:
			state.Object.Plugin = arg
		}
	}
	// The lock alone, as for a door to another space.
	if state.Unlocked && state.Door == pb.DoorState_DOOR_STATE_NONE {
		state.Activated = false
	}
	if !validate.MechanismState(state) {
		return nil
	}
	return state
}

// useCommand sends a door or mechanism as a member that used it would.
func (b *bot) useCommand(args []string) {
	state := parseMechanism(args)
	if state == nil {
		b.say("%s", useUsage)
		return
	}
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_MechanismState{MechanismState: state}})
	b.say("sent %s", describeMechanism(state))
}

func (b *bot) receiveMechanism(state *pb.MechanismState) {
	name := strconv.FormatUint(state.GetSessionId(), 10)
	if member := b.party.member(state.GetSessionId()); member != nil {
		name = member.GetPlayer().GetName()
	}
	b.say("%s: %s", name, describeMechanism(state))
}

func describeMechanism(state *pb.MechanismState) string {
	s := state.GetObject().GetPlugin() + "|" + strings.ToUpper(strconv.FormatUint(uint64(state.GetObject().GetFormId()), 16))
	if state.GetActivated() {
		s += " activated"
	}
	if state.GetDoor() != pb.DoorState_DOOR_STATE_NONE {
		s += " " + enumName(state.GetDoor().String(), "DOOR_STATE_")
	}
	if state.GetUnlocked() {
		s += " unlocked"
	}
	for _, script := range state.GetScripts() {
		s += " " + script.GetName() + "=" + script.GetState()
	}
	return s
}
