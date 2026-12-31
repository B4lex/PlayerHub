package validate

import (
	"math"
	"strings"
	"testing"

	"playerhub/server/internal/wire/pb"
)

func validSharedActorInfo() *pb.SharedActorInfo {
	return &pb.SharedActorInfo{Epoch: 1, Id: 0xFF000801, Base: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x39CFC},
		Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746}, Female: true, Level: 12, Scale: 1.05,
		Equipment: &pb.Equipment{Revision: 1, Armor: []*pb.Armor{{Form: &pb.FormRef{Plugin: "Skyrim.esm",
			FormId: 0x12E49}, SlotMask: 4}}}}
}

func validSharedActorStates() *pb.SharedActorStates {
	return &pb.SharedActorStates{Epoch: 1, Time: MaximumTime, Paused: true, Actors: []*pb.SharedActorState{
		{Id: 0x100, X: -4, Y: 8, Z: 12, Heading: MaximumHeading, Health: MaximumSharedActorHealth,
			Speed: MaximumSpeed, Direction: MaximumDirection,
			Flags: uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DEAD | pb.SharedActorFlag_SHARED_ACTOR_FLAG_SNEAKING |
				pb.SharedActorFlag_SHARED_ACTOR_FLAG_IN_FURNITURE | pb.SharedActorFlag_SHARED_ACTOR_FLAG_GHOST)},
		{Id: 0x200, Flags: uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_LEFT | pb.SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_LEFT |
			pb.SharedActorFlag_SHARED_ACTOR_FLAG_DUAL_CASTING | pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_RIGHT |
			pb.SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_RIGHT)},
		{Id: 0x300, Flags: uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING | pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_RELEASED |
			pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_THREE_WORDS | pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_FAILED),
			Shout: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x013E07}},
		{Id: 0x400, Pitch: -MaximumPitch, Flags: uint32(pb.FlyState_FLY_STATE_ACTION)<<SharedActorFlyStateShift |
			uint32(pb.WingState_WING_STATE_FEATHERING)<<SharedActorWingStateShift, LookTarget: math.MaxUint64},
		{Id: 0x500, LookTarget: 7, LookCompanionId: 0xFF000801}}}
}

func validSharedActorActions() *pb.SharedActorActions {
	return &pb.SharedActorActions{Epoch: 1, Time: MaximumTime, Actors: []*pb.SharedActorGraphEvents{
		{Id: 0x100, Events: []string{"attackStart", "SoundPlay.NPCHumanCombatShieldBash"}},
		{Id: 0x200, Events: []string{"AggroWarning State_to_1HM Readied State"}},
		{Id: 0x300, Events: []string{"attackRelease"}, Shots: []*pb.Shot{{Pitch: MaximumPitch, Power: 1, OriginZ: 98}}},
		{Id: 0x400, Shots: []*pb.Shot{{Pitch: -MaximumPitch, Heading: MaximumHeading, Power: MaximumShotPower}}}}}
}

func sharedActorMessage(m any) *pb.ClientMessage {
	switch body := m.(type) {
	case *pb.SharedActorInfo:
		return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorInfo{SharedActorInfo: body}}
	case *pb.SharedActorStates:
		return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorStates{SharedActorStates: body}}
	case *pb.SharedActorActions:
		return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorActions{SharedActorActions: body}}
	case *pb.SharedActorRemove:
		return &pb.ClientMessage{Message: &pb.ClientMessage_SharedActorRemove{SharedActorRemove: body}}
	}
	return nil
}

func TestSharedActorInfo(t *testing.T) {
	if err := Message(sharedActorMessage(validSharedActorInfo())); err != nil {
		t.Fatalf("valid info rejected: %v", err)
	}
	reference := validSharedActorInfo()
	reference.Reference = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1A2B3}
	if err := Message(sharedActorMessage(reference)); err != nil {
		t.Fatalf("placed reference rejected: %v", err)
	}
	effects := validSharedActorInfo()
	effects.Effects = []*pb.ActiveEffect{{Effect: &pb.FormRef{Plugin: "Dragonborn.esm", FormId: 0x01DF9A},
		Magnitude: 25}}
	if err := Message(sharedActorMessage(effects)); err != nil {
		t.Fatalf("effects rejected: %v", err)
	}
	furniture := validSharedActorInfo()
	furniture.Furniture = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3809A}
	if err := Message(sharedActorMessage(furniture)); err != nil {
		t.Fatalf("furniture rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.SharedActorInfo){
		"no epoch":            func(i *pb.SharedActorInfo) { i.Epoch = 0 },
		"no id":               func(i *pb.SharedActorInfo) { i.Id = 0 },
		"bad reference":       func(i *pb.SharedActorInfo) { i.Reference = &pb.FormRef{FormId: 1} },
		"no base":             func(i *pb.SharedActorInfo) { i.Base = nil },
		"bad base":            func(i *pb.SharedActorInfo) { i.Base = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1000000} },
		"bad furniture":       func(i *pb.SharedActorInfo) { i.Furniture = &pb.FormRef{FormId: 0x3809A} },
		"no race":             func(i *pb.SharedActorInfo) { i.Race = nil },
		"level":               func(i *pb.SharedActorInfo) { i.Level = MaximumLevel + 1 },
		"zero scale":          func(i *pb.SharedActorInfo) { i.Scale = 0 },
		"large scale":         func(i *pb.SharedActorInfo) { i.Scale = MaximumSharedActorScale + 1 },
		"NaN scale":           func(i *pb.SharedActorInfo) { i.Scale = float32(math.NaN()) },
		"no equipment":        func(i *pb.SharedActorInfo) { i.Equipment = nil },
		"bad equipment":       func(i *pb.SharedActorInfo) { i.Equipment.Revision = 0 },
		"default outfit":      func(i *pb.SharedActorInfo) { i.Equipment.DefaultOutfit = &pb.DefaultOutfit{} },
		"beast hand":          func(i *pb.SharedActorInfo) { i.Equipment.BeastRightHand = &pb.Hand{} },
		"shout":               func(i *pb.SharedActorInfo) { i.Equipment.Shout = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 1} },
		"effect without form": func(i *pb.SharedActorInfo) { i.Effects = []*pb.ActiveEffect{{Magnitude: 1}} },
		"repeated effect": func(i *pb.SharedActorInfo) {
			effect := &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3AE9F}
			i.Effects = []*pb.ActiveEffect{{Effect: effect}, {Effect: effect}}
		},
		"effect magnitude": func(i *pb.SharedActorInfo) {
			i.Effects = []*pb.ActiveEffect{{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3AE9F},
				Magnitude: float32(math.Inf(1))}}
		},
		"too many effects": func(i *pb.SharedActorInfo) {
			for id := range uint32(MaximumEffects + 1) {
				i.Effects = append(i.Effects, &pb.ActiveEffect{Effect: &pb.FormRef{Plugin: "Skyrim.esm",
					FormId: 0x800 + id}})
			}
		},
	} {
		i := validSharedActorInfo()
		change(i)
		if err := Message(sharedActorMessage(i)); err != ErrSharedActor {
			t.Errorf("%s: got %v, want %v", name, err, ErrSharedActor)
		}
	}
}

func TestSharedActorRemove(t *testing.T) {
	if err := Message(sharedActorMessage(&pb.SharedActorRemove{Epoch: 1, Id: 2})); err != nil {
		t.Fatalf("valid removal rejected: %v", err)
	}
	for _, r := range []*pb.SharedActorRemove{{Id: 2}, {Epoch: 1}} {
		if err := Message(sharedActorMessage(r)); err != ErrSharedActor {
			t.Errorf("%v: got %v, want %v", r, err, ErrSharedActor)
		}
	}
}

func TestSharedActorStates(t *testing.T) {
	if err := Message(sharedActorMessage(validSharedActorStates())); err != nil {
		t.Fatalf("valid states rejected: %v", err)
	}
	if err := Message(sharedActorMessage(&pb.SharedActorStates{Epoch: 1})); err != nil {
		t.Fatalf("empty batch rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.SharedActorStates){
		"no epoch":     func(s *pb.SharedActorStates) { s.Epoch = 0 },
		"time":         func(s *pb.SharedActorStates) { s.Time = MaximumTime + 1 },
		"no id":        func(s *pb.SharedActorStates) { s.Actors[1].Id = 0 },
		"repeated id":  func(s *pb.SharedActorStates) { s.Actors[1].Id = s.Actors[0].Id },
		"heading":      func(s *pb.SharedActorStates) { s.Actors[0].Heading = MaximumHeading + 1 },
		"health":       func(s *pb.SharedActorStates) { s.Actors[0].Health = MaximumSharedActorHealth + 1 },
		"unknown flag": func(s *pb.SharedActorStates) { s.Actors[0].Flags = 1 << 21 },
		"pitch":        func(s *pb.SharedActorStates) { s.Actors[3].Pitch = MaximumPitch + 1 },
		"pitch below":  func(s *pb.SharedActorStates) { s.Actors[3].Pitch = -MaximumPitch - 1 },
		"speed":        func(s *pb.SharedActorStates) { s.Actors[0].Speed = MaximumSpeed + 1 },
		"direction":    func(s *pb.SharedActorStates) { s.Actors[0].Direction = MaximumDirection + 1 },
		"fly state":    func(s *pb.SharedActorStates) { s.Actors[3].Flags = 7 << SharedActorFlyStateShift },
		"wings on the ground": func(s *pb.SharedActorStates) {
			s.Actors[3].Flags = uint32(pb.WingState_WING_STATE_FLAPPING) << SharedActorWingStateShift
		},
		"wings while hovering": func(s *pb.SharedActorStates) {
			s.Actors[3].Flags = uint32(pb.FlyState_FLY_STATE_HOVERING)<<SharedActorFlyStateShift |
				uint32(pb.WingState_WING_STATE_FLAPPING)<<SharedActorWingStateShift
		},
		"lone release": func(s *pb.SharedActorStates) {
			s.Actors[0].Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_RIGHT | pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_LEFT)
		},
		"lone dual cast": func(s *pb.SharedActorStates) {
			s.Actors[0].Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DUAL_CASTING | pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_RIGHT)
		},
		"lone shout release": func(s *pb.SharedActorStates) {
			s.Actors[0].Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_RELEASED)
		},
		"lone shout words": func(s *pb.SharedActorStates) {
			s.Actors[0].Flags = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_TWO_WORDS)
		},
		"two and three words": func(s *pb.SharedActorStates) {
			s.Actors[2].Flags |= uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_TWO_WORDS)
		},
		"failed unreleased": func(s *pb.SharedActorStates) {
			s.Actors[2].Flags &^= uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_RELEASED)
		},
		"shouting without shout": func(s *pb.SharedActorStates) { s.Actors[2].Shout = nil },
		"shout without shouting": func(s *pb.SharedActorStates) {
			s.Actors[0].Shout = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x013E07}
		},
		"shout reference":                        func(s *pb.SharedActorStates) { s.Actors[2].Shout.Plugin = "" },
		"companion to look at without a session": func(s *pb.SharedActorStates) { s.Actors[4].LookTarget = 0 },
		"too many": func(s *pb.SharedActorStates) {
			for id := range uint32(MaximumSharedActors) {
				s.Actors = append(s.Actors, &pb.SharedActorState{Id: 0x1000 + id})
			}
		},
	} {
		s := validSharedActorStates()
		change(s)
		if err := Message(sharedActorMessage(s)); err != ErrSharedActor {
			t.Errorf("%s: got %v, want %v", name, err, ErrSharedActor)
		}
	}
}

func TestSharedActorActions(t *testing.T) {
	if err := Message(sharedActorMessage(validSharedActorActions())); err != nil {
		t.Fatalf("valid actions rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.SharedActorActions){
		"no epoch":    func(a *pb.SharedActorActions) { a.Epoch = 0 },
		"time":        func(a *pb.SharedActorActions) { a.Time = MaximumTime + 1 },
		"no actors":   func(a *pb.SharedActorActions) { a.Actors = nil },
		"no id":       func(a *pb.SharedActorActions) { a.Actors[0].Id = 0 },
		"repeated id": func(a *pb.SharedActorActions) { a.Actors[1].Id = a.Actors[0].Id },
		"no events":   func(a *pb.SharedActorActions) { a.Actors[0].Events = nil },
		"shot":        func(a *pb.SharedActorActions) { a.Actors[3].Shots[0].Power = 0 },
		"too many shots": func(a *pb.SharedActorActions) {
			for len(a.Actors[3].Shots) <= MaximumSharedActorShots {
				a.Actors[3].Shots = append(a.Actors[3].Shots, &pb.Shot{Power: 1})
			}
		},
		"empty event": func(a *pb.SharedActorActions) { a.Actors[0].Events[0] = "" },
		"long event": func(a *pb.SharedActorActions) {
			a.Actors[0].Events[0] = strings.Repeat("a", MaximumSharedActorGraphEventBytes+1)
		},
		"control byte": func(a *pb.SharedActorActions) { a.Actors[0].Events[0] = "attack\nStart" },
		"non-ASCII":    func(a *pb.SharedActorActions) { a.Actors[0].Events[0] = "attaqueé" },
		"too many events": func(a *pb.SharedActorActions) {
			for len(a.Actors[0].Events) <= MaximumSharedActorGraphEvents {
				a.Actors[0].Events = append(a.Actors[0].Events, "moveStart")
			}
		},
		"too many actors": func(a *pb.SharedActorActions) {
			for id := range uint32(MaximumSharedActors) {
				a.Actors = append(a.Actors, &pb.SharedActorGraphEvents{Id: 0x1000 + id, Events: []string{"moveStart"}})
			}
		},
	} {
		a := validSharedActorActions()
		change(a)
		if err := Message(sharedActorMessage(a)); err != ErrSharedActor {
			t.Errorf("%s: got %v, want %v", name, err, ErrSharedActor)
		}
	}
}

func TestEnemyHitParties(t *testing.T) {
	onEnemy := func() *pb.Hit {
		h := validHit()
		h.SessionId, h.TargetEnemyId = 0, 0x100
		return h
	}
	byEnemy := func() *pb.Hit {
		h := validHit()
		h.AttackerEnemyId = 0x100
		return h
	}
	byCompanion := func() *pb.Hit {
		h := onEnemy()
		h.AttackerCompanionId = 0xFF000900
		return h
	}
	onCompanion := func() *pb.Hit {
		h := byEnemy()
		h.TargetCompanionId = 0xFF000900
		return h
	}
	for name, h := range map[string]*pb.Hit{"on enemy": onEnemy(), "by enemy": byEnemy(),
		"on enemy by a companion": byCompanion(), "by enemy on a companion": onCompanion()} {
		if err := Hit(h); err != nil {
			t.Errorf("%s: valid hit rejected: %v", name, err)
		}
	}
	for name, change := range map[string]func() *pb.Hit{
		"on enemy with a session":   func() *pb.Hit { h := onEnemy(); h.SessionId = 7; return h },
		"on enemy by an enemy":      func() *pb.Hit { h := onEnemy(); h.AttackerEnemyId = 0x200; return h },
		"by enemy without a target": func() *pb.Hit { h := byEnemy(); h.SessionId = 0; return h },
		"companion on a player": func() *pb.Hit {
			h := validHit()
			h.AttackerCompanionId = 0x300
			return h
		},
		"player on a companion": func() *pb.Hit {
			h := validHit()
			h.TargetCompanionId = 0x300
			return h
		},
		"enemy by a companion on a player": func() *pb.Hit { h := byEnemy(); h.AttackerCompanionId = 0x300; return h },
		"companion on a companion":         func() *pb.Hit { h := onEnemy(); h.TargetCompanionId = 0x300; return h },
		"heal on enemy": func() *pb.Hit {
			h := validHeal()
			h.SessionId, h.TargetEnemyId = 0, 0x100
			return h
		},
	} {
		if err := Hit(change()); err != ErrHit {
			t.Errorf("%s: got %v, want %v", name, err, ErrHit)
		}
	}
}
