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
				DurationMs: MaximumHitEffectDuration}},
		Items: []*pb.HitItem{{Item: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1C4F1}},
			{Poison: true, Effects: []*pb.ItemEffect{{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x73F30},
				Magnitude: MaximumItemEffectValue, Area: 0, Duration: 10}}}}}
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
		"items": func(h *pb.Hit) {
			for len(h.Items) <= MaximumHitItems {
				h.Items = append(h.Items, h.Items[0])
			}
		},
		"items on a bash":      func(h *pb.Hit) { h.Kind = pb.HitKind_HIT_KIND_BASH },
		"item empty":           item(&pb.HitItem{}),
		"item and effects":     item(&pb.HitItem{Item: itemForm(), Effects: []*pb.ItemEffect{itemEffect()}}),
		"item form":            item(&pb.HitItem{Item: &pb.FormRef{FormId: 1}}),
		"item effects":         item(&pb.HitItem{Effects: make([]*pb.ItemEffect, MaximumItemEffects+1)}),
		"item effect missing":  item(&pb.HitItem{Effects: []*pb.ItemEffect{{Magnitude: 1}}}),
		"item effect negative": itemEffectChange(func(e *pb.ItemEffect) { e.Magnitude = -1 }),
		"item effect large":    itemEffectChange(func(e *pb.ItemEffect) { e.Magnitude = MaximumItemEffectValue * 2 }),
		"item effect area":     itemEffectChange(func(e *pb.ItemEffect) { e.Area = MaximumItemEffectValue + 1 }),
		"item effect duration": itemEffectChange(func(e *pb.ItemEffect) { e.Duration = MaximumItemEffectValue + 1 }),
	} {
		hit := validHit()
		change(hit)
		if err := Hit(hit); err != ErrHit {
			t.Errorf("%s: got %v", name, err)
		}
	}
}

func itemForm() *pb.FormRef { return &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x1C4F1} }

func itemEffect() *pb.ItemEffect {
	return &pb.ItemEffect{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x73F30}, Magnitude: 1, Duration: 10}
}

func item(i *pb.HitItem) func(*pb.Hit) {
	return func(h *pb.Hit) { h.Items = []*pb.HitItem{i} }
}

func itemEffectChange(change func(*pb.ItemEffect)) func(*pb.Hit) {
	e := itemEffect()
	change(e)
	return item(&pb.HitItem{Effects: []*pb.ItemEffect{e}})
}

func TestArrowHitCarriesItems(t *testing.T) {
	hit := validHit()
	hit.Kind = pb.HitKind_HIT_KIND_ARROW
	if err := Hit(hit); err != nil {
		t.Fatalf("arrow hit with items rejected: %v", err)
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
		"items":       item(&pb.HitItem{Item: itemForm()}),
	} {
		hit := validSpellHit()
		change(hit)
		if err := Hit(hit); err != ErrHit {
			t.Errorf("%s: got %v", name, err)
		}
	}
}

func validHeal() *pb.Hit {
	return &pb.Hit{Sequence: 1, Target: &pb.Hit_SessionId{SessionId: 7}, Kind: pb.HitKind_HIT_KIND_HEAL,
		Basis:   pb.HitBasis_HIT_BASIS_REFERENCE_HEALTH,
		Effects: []*pb.HitEffect{{Type: pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH, Amount: 900}}}
}

func TestHealCarriesHealthEffectsOnly(t *testing.T) {
	if err := Hit(validHeal()); err != nil {
		t.Fatalf("valid heal rejected: %v", err)
	}
	for name, change := range map[string]func(*pb.Hit){
		"physical":    func(h *pb.Hit) { h.Physical = 1 },
		"flags":       func(h *pb.Hit) { h.Flags = uint32(pb.HitFlag_HIT_FLAG_LEFT_HAND) },
		"stagger":     func(h *pb.Hit) { h.Stagger = 1 },
		"weapon":      func(h *pb.Hit) { h.Weapon = &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x12EB7} },
		"weapon type": func(h *pb.Hit) { h.WeaponType = 1 },
		"no effects":  func(h *pb.Hit) { h.Effects = nil },
		"fire":        func(h *pb.Hit) { h.Effects[0].Type = pb.HitEffectType_HIT_EFFECT_TYPE_FIRE },
		"items":       item(&pb.HitItem{Item: itemForm()}),
	} {
		hit := validHeal()
		change(hit)
		if err := Hit(hit); err != ErrHit {
			t.Errorf("%s: got %v", name, err)
		}
	}
}
