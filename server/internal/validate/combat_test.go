package validate

import (
	"testing"

	"playerhub/server/internal/wire/pb"
)

func validHit() *pb.Hit {
	return &pb.Hit{Sequence: 1, Target: &pb.Hit_SessionId{SessionId: 7}, Kind: pb.HitKind_HIT_KIND_MELEE,
		Flags: uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK | pb.HitFlag_HIT_FLAG_SNEAK),
		Basis: pb.HitBasis_HIT_BASIS_REFERENCE_HEALTH, Physical: MaximumHitShare, Stagger: MaximumHitStagger,
		Weapon: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x12EB7}, WeaponType: 1,
		Effects: []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FIRE, Amount: 100, DurationMs: 0},
			{Type: pb.HitEffectType_HIT_EFFECT_TYPE_POISON, Amount: MaximumHitShare,
				DurationMs: MaximumHitEffectDuration}}}
}

func TestHit(t *testing.T) {
	if err := Message(&pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: validHit()}}); err != nil {
		t.Fatalf("valid hit rejected: %v", err)
	}
	if err := Message(&pb.ClientMessage{Message: &pb.ClientMessage_PartySettings{
		PartySettings: &pb.PartySettings{FriendlyFire: true}}}); err != nil {
		t.Fatalf("party settings rejected: %v", err)
	}
	effect := func(e *pb.HitEffect) func(*pb.Hit) {
		return func(h *pb.Hit) { h.Effects = []*pb.HitEffect{e} }
	}
	for name, change := range map[string]func(*pb.Hit){
		"no sequence":     func(h *pb.Hit) { h.Sequence = 0 },
		"no target":       func(h *pb.Hit) { h.Target = nil },
		"zero target":     func(h *pb.Hit) { h.Target = &pb.Hit_SessionId{} },
		"age from client": func(h *pb.Hit) { h.AgeMs = 5 },
		"no kind":         func(h *pb.Hit) { h.Kind = pb.HitKind_HIT_KIND_UNSPECIFIED },
		"unknown kind":    func(h *pb.Hit) { h.Kind = MaximumHitKind + 1 },
		"no basis":        func(h *pb.Hit) { h.Basis = pb.HitBasis_HIT_BASIS_UNSPECIFIED },
		"unknown basis":   func(h *pb.Hit) { h.Basis = MaximumHitBasis + 1 },
		"unknown flag":    func(h *pb.Hit) { h.Flags = 1 << 5 },
		"physical":        func(h *pb.Hit) { h.Physical = MaximumHitShare + 1 },
		"stagger":         func(h *pb.Hit) { h.Stagger = MaximumHitStagger + 1 },
		"weapon type":     func(h *pb.Hit) { h.WeaponType = MaximumHitWeaponType + 1 },
		"weapon":          func(h *pb.Hit) { h.Weapon = &pb.FormRef{FormId: 1} },
		"effects": func(h *pb.Hit) {
			for len(h.Effects) <= MaximumHitEffects {
				h.Effects = append(h.Effects, h.Effects[0])
			}
		},
		"effect type":     effect(&pb.HitEffect{Amount: 1}),
		"effect unknown":  effect(&pb.HitEffect{Type: MaximumHitEffectType + 1, Amount: 1}),
		"effect empty":    effect(&pb.HitEffect{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FROST}),
		"effect amount":   effect(&pb.HitEffect{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FROST, Amount: MaximumHitShare + 1}),
		"effect duration": effect(&pb.HitEffect{Type: pb.HitEffectType_HIT_EFFECT_TYPE_FROST, Amount: 1, DurationMs: MaximumHitEffectDuration + 1}),
	} {
		hit := validHit()
		change(hit)
		if err := Hit(hit); err != ErrHit {
			t.Errorf("%s: got %v", name, err)
		}
	}
}

func validSpellHit() *pb.Hit {
	return &pb.Hit{Sequence: 1, Target: &pb.Hit_SessionId{SessionId: 7}, Kind: pb.HitKind_HIT_KIND_SPELL,
		Basis:   pb.HitBasis_HIT_BASIS_REFERENCE_HEALTH,
		Effects: []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_SHOCK, Amount: 250}}}
}

func TestSpellHitCarriesEffectsOnly(t *testing.T) {
	if err := Hit(validSpellHit()); err != nil {
		t.Fatalf("valid spell hit rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.Hit){
		"physical":    func(h *pb.Hit) { h.Physical = 1 },
		"flags":       func(h *pb.Hit) { h.Flags = uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK) },
		"stagger":     func(h *pb.Hit) { h.Stagger = 1 },
		"weapon":      func(h *pb.Hit) { h.Weapon = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x12EB7} },
		"weapon type": func(h *pb.Hit) { h.WeaponType = 1 },
		"no effects":  func(h *pb.Hit) { h.Effects = nil },
	} {
		hit := validSpellHit()
		change(hit)
		if err := Hit(hit); err != ErrHit {
			t.Errorf("%s: got %v", name, err)
		}
	}
}
