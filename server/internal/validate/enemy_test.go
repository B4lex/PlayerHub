package validate

import (
	"math"
	"strings"
	"testing"

	"playerhub/server/internal/wire/pb"
)

func validEnemyInfo() *pb.EnemyInfo {
	return &pb.EnemyInfo{Epoch: 1, Id: 0xFF000801, Base: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x39CFC},
		Race: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x13746}, Female: true, Level: 12, Scale: 1.05,
		Equipment: &pb.Equipment{Revision: 1, Armor: []*pb.Armor{{Form: &pb.FormRef{Plugin: "Skyrim.esm",
			FormId: 0x12E49}, SlotMask: 4}}}}
}

func validEnemyStates() *pb.EnemyStates {
	return &pb.EnemyStates{Epoch: 1, Time: MaximumTime, Paused: true, Enemies: []*pb.EnemyState{
		{Id: 0x100, X: -4, Y: 8, Z: 12, Heading: MaximumHeading, Health: MaximumEnemyHealth,
			Flags: uint32(pb.EnemyFlag_ENEMY_FLAG_DEAD | pb.EnemyFlag_ENEMY_FLAG_SNEAKING |
				pb.EnemyFlag_ENEMY_FLAG_IN_FURNITURE | pb.EnemyFlag_ENEMY_FLAG_GHOST)},
		{Id: 0x200, Flags: uint32(pb.EnemyFlag_ENEMY_FLAG_CASTING_LEFT | pb.EnemyFlag_ENEMY_FLAG_CAST_RELEASED_LEFT |
			pb.EnemyFlag_ENEMY_FLAG_DUAL_CASTING | pb.EnemyFlag_ENEMY_FLAG_CASTING_RIGHT |
			pb.EnemyFlag_ENEMY_FLAG_CAST_RELEASED_RIGHT)},
		{Id: 0x300, Flags: uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUTING | pb.EnemyFlag_ENEMY_FLAG_SHOUT_RELEASED |
			pb.EnemyFlag_ENEMY_FLAG_SHOUT_THREE_WORDS | pb.EnemyFlag_ENEMY_FLAG_SHOUT_FAILED),
			Shout: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x013E07}},
		{Id: 0x400, Pitch: -MaximumPitch, Flags: uint32(pb.FlyState_FLY_STATE_ACTION)<<EnemyFlyStateShift |
			uint32(pb.WingState_WING_STATE_FEATHERING)<<EnemyWingStateShift}}}
}

func validEnemyActions() *pb.EnemyActions {
	return &pb.EnemyActions{Epoch: 1, Time: MaximumTime, Enemies: []*pb.EnemyGraphEvents{
		{Id: 0x100, Events: []string{"attackStart", "SoundPlay.NPCHumanCombatShieldBash"}},
		{Id: 0x200, Events: []string{"AggroWarning State_to_1HM Readied State"}}}}
}

func enemyMessage(m any) *pb.ClientMessage {
	switch body := m.(type) {
	case *pb.EnemyInfo:
		return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyInfo{EnemyInfo: body}}
	case *pb.EnemyStates:
		return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyStates{EnemyStates: body}}
	case *pb.EnemyActions:
		return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyActions{EnemyActions: body}}
	case *pb.EnemyRemove:
		return &pb.ClientMessage{Message: &pb.ClientMessage_EnemyRemove{EnemyRemove: body}}
	}
	return nil
}

func TestEnemyInfo(t *testing.T) {
	if err := Message(enemyMessage(validEnemyInfo())); err != nil {
		t.Fatalf("valid info rejected: %v", err)
	}
	reference := validEnemyInfo()
	reference.Reference = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1A2B3}
	if err := Message(enemyMessage(reference)); err != nil {
		t.Fatalf("placed reference rejected: %v", err)
	}
	effects := validEnemyInfo()
	effects.Effects = []*pb.ActiveEffect{{Effect: &pb.FormRef{Plugin: "Dragonborn.esm", FormId: 0x01DF9A},
		Magnitude: 25}}
	if err := Message(enemyMessage(effects)); err != nil {
		t.Fatalf("effects rejected: %v", err)
	}
	furniture := validEnemyInfo()
	furniture.Furniture = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3809A}
	if err := Message(enemyMessage(furniture)); err != nil {
		t.Fatalf("furniture rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.EnemyInfo){
		"no epoch":            func(i *pb.EnemyInfo) { i.Epoch = 0 },
		"no id":               func(i *pb.EnemyInfo) { i.Id = 0 },
		"bad reference":       func(i *pb.EnemyInfo) { i.Reference = &pb.FormRef{FormId: 1} },
		"no base":             func(i *pb.EnemyInfo) { i.Base = nil },
		"bad base":            func(i *pb.EnemyInfo) { i.Base = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1000000} },
		"bad furniture":       func(i *pb.EnemyInfo) { i.Furniture = &pb.FormRef{FormId: 0x3809A} },
		"no race":             func(i *pb.EnemyInfo) { i.Race = nil },
		"level":               func(i *pb.EnemyInfo) { i.Level = MaximumLevel + 1 },
		"zero scale":          func(i *pb.EnemyInfo) { i.Scale = 0 },
		"large scale":         func(i *pb.EnemyInfo) { i.Scale = MaximumEnemyScale + 1 },
		"NaN scale":           func(i *pb.EnemyInfo) { i.Scale = float32(math.NaN()) },
		"no equipment":        func(i *pb.EnemyInfo) { i.Equipment = nil },
		"bad equipment":       func(i *pb.EnemyInfo) { i.Equipment.Revision = 0 },
		"default outfit":      func(i *pb.EnemyInfo) { i.Equipment.DefaultOutfit = &pb.DefaultOutfit{} },
		"beast hand":          func(i *pb.EnemyInfo) { i.Equipment.BeastRightHand = &pb.Hand{} },
		"shout":               func(i *pb.EnemyInfo) { i.Equipment.Shout = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 1} },
		"effect without form": func(i *pb.EnemyInfo) { i.Effects = []*pb.ActiveEffect{{Magnitude: 1}} },
		"repeated effect": func(i *pb.EnemyInfo) {
			effect := &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3AE9F}
			i.Effects = []*pb.ActiveEffect{{Effect: effect}, {Effect: effect}}
		},
		"effect magnitude": func(i *pb.EnemyInfo) {
			i.Effects = []*pb.ActiveEffect{{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x3AE9F},
				Magnitude: float32(math.Inf(1))}}
		},
		"too many effects": func(i *pb.EnemyInfo) {
			for id := range uint32(MaximumEffects + 1) {
				i.Effects = append(i.Effects, &pb.ActiveEffect{Effect: &pb.FormRef{Plugin: "Skyrim.esm",
					FormId: 0x800 + id}})
			}
		},
	} {
		i := validEnemyInfo()
		change(i)
		if err := Message(enemyMessage(i)); err != ErrEnemy {
			t.Errorf("%s: got %v, want %v", name, err, ErrEnemy)
		}
	}
}

func TestEnemyRemove(t *testing.T) {
	if err := Message(enemyMessage(&pb.EnemyRemove{Epoch: 1, Id: 2})); err != nil {
		t.Fatalf("valid removal rejected: %v", err)
	}
	for _, r := range []*pb.EnemyRemove{{Id: 2}, {Epoch: 1}} {
		if err := Message(enemyMessage(r)); err != ErrEnemy {
			t.Errorf("%v: got %v, want %v", r, err, ErrEnemy)
		}
	}
}

func TestEnemyStates(t *testing.T) {
	if err := Message(enemyMessage(validEnemyStates())); err != nil {
		t.Fatalf("valid states rejected: %v", err)
	}
	if err := Message(enemyMessage(&pb.EnemyStates{Epoch: 1})); err != nil {
		t.Fatalf("empty batch rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.EnemyStates){
		"no epoch":     func(s *pb.EnemyStates) { s.Epoch = 0 },
		"time":         func(s *pb.EnemyStates) { s.Time = MaximumTime + 1 },
		"no id":        func(s *pb.EnemyStates) { s.Enemies[1].Id = 0 },
		"repeated id":  func(s *pb.EnemyStates) { s.Enemies[1].Id = s.Enemies[0].Id },
		"heading":      func(s *pb.EnemyStates) { s.Enemies[0].Heading = MaximumHeading + 1 },
		"health":       func(s *pb.EnemyStates) { s.Enemies[0].Health = MaximumEnemyHealth + 1 },
		"unknown flag": func(s *pb.EnemyStates) { s.Enemies[0].Flags = 1 << 21 },
		"pitch":        func(s *pb.EnemyStates) { s.Enemies[3].Pitch = MaximumPitch + 1 },
		"pitch below":  func(s *pb.EnemyStates) { s.Enemies[3].Pitch = -MaximumPitch - 1 },
		"fly state":    func(s *pb.EnemyStates) { s.Enemies[3].Flags = 7 << EnemyFlyStateShift },
		"wings on the ground": func(s *pb.EnemyStates) {
			s.Enemies[3].Flags = uint32(pb.WingState_WING_STATE_FLAPPING) << EnemyWingStateShift
		},
		"wings while hovering": func(s *pb.EnemyStates) {
			s.Enemies[3].Flags = uint32(pb.FlyState_FLY_STATE_HOVERING)<<EnemyFlyStateShift |
				uint32(pb.WingState_WING_STATE_FLAPPING)<<EnemyWingStateShift
		},
		"lone release": func(s *pb.EnemyStates) {
			s.Enemies[0].Flags = uint32(pb.EnemyFlag_ENEMY_FLAG_CAST_RELEASED_RIGHT | pb.EnemyFlag_ENEMY_FLAG_CASTING_LEFT)
		},
		"lone dual cast": func(s *pb.EnemyStates) {
			s.Enemies[0].Flags = uint32(pb.EnemyFlag_ENEMY_FLAG_DUAL_CASTING | pb.EnemyFlag_ENEMY_FLAG_CASTING_RIGHT)
		},
		"lone shout release": func(s *pb.EnemyStates) {
			s.Enemies[0].Flags = uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUT_RELEASED)
		},
		"lone shout words": func(s *pb.EnemyStates) {
			s.Enemies[0].Flags = uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUT_TWO_WORDS)
		},
		"two and three words": func(s *pb.EnemyStates) {
			s.Enemies[2].Flags |= uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUT_TWO_WORDS)
		},
		"failed unreleased": func(s *pb.EnemyStates) {
			s.Enemies[2].Flags &^= uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUT_RELEASED)
		},
		"shouting without shout": func(s *pb.EnemyStates) { s.Enemies[2].Shout = nil },
		"shout without shouting": func(s *pb.EnemyStates) {
			s.Enemies[0].Shout = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x013E07}
		},
		"shout reference": func(s *pb.EnemyStates) { s.Enemies[2].Shout.Plugin = "" },
		"too many": func(s *pb.EnemyStates) {
			for id := range uint32(MaximumEnemies) {
				s.Enemies = append(s.Enemies, &pb.EnemyState{Id: 0x1000 + id})
			}
		},
	} {
		s := validEnemyStates()
		change(s)
		if err := Message(enemyMessage(s)); err != ErrEnemy {
			t.Errorf("%s: got %v, want %v", name, err, ErrEnemy)
		}
	}
}

func TestEnemyActions(t *testing.T) {
	if err := Message(enemyMessage(validEnemyActions())); err != nil {
		t.Fatalf("valid actions rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.EnemyActions){
		"no epoch":     func(a *pb.EnemyActions) { a.Epoch = 0 },
		"time":         func(a *pb.EnemyActions) { a.Time = MaximumTime + 1 },
		"no enemies":   func(a *pb.EnemyActions) { a.Enemies = nil },
		"no id":        func(a *pb.EnemyActions) { a.Enemies[0].Id = 0 },
		"repeated id":  func(a *pb.EnemyActions) { a.Enemies[1].Id = a.Enemies[0].Id },
		"no events":    func(a *pb.EnemyActions) { a.Enemies[0].Events = nil },
		"empty event":  func(a *pb.EnemyActions) { a.Enemies[0].Events[0] = "" },
		"long event":   func(a *pb.EnemyActions) { a.Enemies[0].Events[0] = strings.Repeat("a", MaximumEnemyGraphEventBytes+1) },
		"control byte": func(a *pb.EnemyActions) { a.Enemies[0].Events[0] = "attack\nStart" },
		"non-ASCII":    func(a *pb.EnemyActions) { a.Enemies[0].Events[0] = "attaqueé" },
		"too many events": func(a *pb.EnemyActions) {
			for len(a.Enemies[0].Events) <= MaximumEnemyGraphEvents {
				a.Enemies[0].Events = append(a.Enemies[0].Events, "moveStart")
			}
		},
		"too many enemies": func(a *pb.EnemyActions) {
			for id := range uint32(MaximumEnemies) {
				a.Enemies = append(a.Enemies, &pb.EnemyGraphEvents{Id: 0x1000 + id, Events: []string{"moveStart"}})
			}
		},
	} {
		a := validEnemyActions()
		change(a)
		if err := Message(enemyMessage(a)); err != ErrEnemy {
			t.Errorf("%s: got %v, want %v", name, err, ErrEnemy)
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
	for name, h := range map[string]*pb.Hit{"on enemy": onEnemy(), "by enemy": byEnemy()} {
		if err := Hit(h); err != nil {
			t.Errorf("%s: valid hit rejected: %v", name, err)
		}
	}
	for name, change := range map[string]func() *pb.Hit{
		"on enemy with a session":   func() *pb.Hit { h := onEnemy(); h.SessionId = 7; return h },
		"on enemy by an enemy":      func() *pb.Hit { h := onEnemy(); h.AttackerEnemyId = 0x200; return h },
		"by enemy without a target": func() *pb.Hit { h := byEnemy(); h.SessionId = 0; return h },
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
