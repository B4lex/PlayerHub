package validate

import (
	"errors"

	"playerhub/server/internal/wire/pb"
)

const (
	// A hit's shares are fixed point: 10000 is one whole basis, such as one reference health.
	HitShareScale = 10000
	// The validation ceiling of a hit's physical share and of each effect's: 10 bases.
	MaximumHitShare          = 10 * HitShareScale
	MaximumHitEffects        = 4
	MaximumHitEffectDuration = 60000 // milliseconds
	HitStaggerScale          = 1000
	MaximumHitStagger        = 10 * HitStaggerScale
	knownHitFlags            = uint32(pb.HitFlag_HIT_FLAG_SNEAK)<<1 - 1
	MaximumHitKind           = pb.HitKind_HIT_KIND_HEAL
	MaximumHitBasis          = pb.HitBasis_HIT_BASIS_ATTACKER_BASE_HIT
	MaximumHitEffectType     = pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH
	MaximumHitWeaponType     = MaximumWeaponType
	// A weapon's enchantment and its poison.
	MaximumHitItems = 2
	// A player-made enchantment's or poison's effects, at its own values.
	MaximumItemEffects     = 8
	MaximumItemEffectValue = 1e6
)

var ErrHit = errors.New("invalid hit")

func combat(m *pb.ClientMessage) (bool, error) {
	switch body := m.Message.(type) {
	case *pb.ClientMessage_PartySettings:
		return true, nil
	case *pb.ClientMessage_Hit:
		return true, Hit(body.Hit)
	}
	return false, nil
}

// Hit checks a client's hit fields; whether it may land is the hub's rule.
func Hit(h *pb.Hit) error {
	if h.GetSequence() == 0 || h.GetAgeMs() != 0 || !hitParties(h) ||
		h.GetKind() <= pb.HitKind_HIT_KIND_UNSPECIFIED || h.GetKind() > MaximumHitKind ||
		h.GetBasis() <= pb.HitBasis_HIT_BASIS_UNSPECIFIED || h.GetBasis() > MaximumHitBasis ||
		h.GetFlags()&^knownHitFlags != 0 || h.GetPhysical() > MaximumHitShare ||
		h.GetStagger() > MaximumHitStagger || h.GetWeaponType() > MaximumHitWeaponType ||
		!optionalFormRef(h.GetWeapon()) || len(h.GetEffects()) > MaximumHitEffects ||
		len(h.GetItems()) > MaximumHitItems {
		return ErrHit
	}
	// Only a melee hit or an arrow carries its weapon's enchantment and poison.
	if len(h.GetItems()) != 0 && h.GetKind() != pb.HitKind_HIT_KIND_MELEE &&
		h.GetKind() != pb.HitKind_HIT_KIND_ARROW {
		return ErrHit
	}
	for _, i := range h.GetItems() {
		if !hitItem(i) {
			return ErrHit
		}
	}
	// A spell's damage and a heal are their effects alone.
	effectsOnly := h.GetKind() == pb.HitKind_HIT_KIND_SPELL || h.GetKind() == pb.HitKind_HIT_KIND_HEAL
	if effectsOnly && (h.GetPhysical() != 0 || h.GetFlags() != 0 || h.GetStagger() != 0 || h.GetWeapon() != nil ||
		h.GetWeaponType() != 0 || len(h.GetEffects()) == 0) {
		return ErrHit
	}
	for _, e := range h.GetEffects() {
		if e.GetType() <= pb.HitEffectType_HIT_EFFECT_TYPE_UNSPECIFIED || e.GetType() > MaximumHitEffectType ||
			e.GetAmount() == 0 || e.GetAmount() > MaximumHitShare || e.GetDurationMs() > MaximumHitEffectDuration {
			return ErrHit
		}
		// A heal restores health without a type of damage.
		if h.GetKind() == pb.HitKind_HIT_KIND_HEAL && e.GetType() != pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH {
			return ErrHit
		}
	}
	return nil
}

// hitParties checks who a hit is between: a player hits a player, a member the leader's enemy, or
// the leader's enemy a member. Shares against an enemy are measured by its health; an enemy's own,
// by its basic attack. Neither heals.
func hitParties(h *pb.Hit) bool {
	switch {
	case h.GetTargetEnemyId() != 0:
		return h.GetSessionId() == 0 && h.GetAttackerEnemyId() == 0 &&
			h.GetBasis() == pb.HitBasis_HIT_BASIS_TARGET_HEALTH && h.GetKind() != pb.HitKind_HIT_KIND_HEAL
	case h.GetAttackerEnemyId() != 0:
		return h.GetSessionId() != 0 && h.GetBasis() == pb.HitBasis_HIT_BASIS_ATTACKER_BASE_HIT &&
			h.GetKind() != pb.HitKind_HIT_KIND_HEAL
	}
	return h.GetSessionId() != 0
}

// hitItem checks a plugin's enchantment or poison, or the effects of one a player made.
func hitItem(i *pb.HitItem) bool {
	return (i.Item == nil) != (len(i.GetEffects()) == 0) && optionalFormRef(i.Item) && itemEffects(i.GetEffects())
}

// itemEffects checks the effects of a player-made enchantment or poison.
func itemEffects(effects []*pb.ItemEffect) bool {
	if len(effects) > MaximumItemEffects {
		return false
	}
	for _, e := range effects {
		if e.Effect == nil || !formRef(e.Effect) || !between(e.GetMagnitude(), 0, MaximumItemEffectValue) ||
			!between(e.GetCost(), 0, MaximumItemEffectValue) || e.GetArea() > MaximumItemEffectValue ||
			e.GetDuration() > MaximumItemEffectValue {
			return false
		}
	}
	return true
}
