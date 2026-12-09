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
	MaximumHitKind           = pb.HitKind_HIT_KIND_SPELL
	MaximumHitBasis          = pb.HitBasis_HIT_BASIS_ATTACKER_BASE_HIT
	MaximumHitEffectType     = pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH
	MaximumHitWeaponType     = MaximumWeaponType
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
	if h.GetSequence() == 0 || h.GetSessionId() == 0 || h.GetAgeMs() != 0 ||
		h.GetKind() <= pb.HitKind_HIT_KIND_UNSPECIFIED || h.GetKind() > MaximumHitKind ||
		h.GetBasis() <= pb.HitBasis_HIT_BASIS_UNSPECIFIED || h.GetBasis() > MaximumHitBasis ||
		h.GetFlags()&^knownHitFlags != 0 || h.GetPhysical() > MaximumHitShare ||
		h.GetStagger() > MaximumHitStagger || h.GetWeaponType() > MaximumHitWeaponType ||
		!optionalFormRef(h.GetWeapon()) || len(h.GetEffects()) > MaximumHitEffects {
		return ErrHit
	}
	// A spell's damage is its effects alone.
	if h.GetKind() == pb.HitKind_HIT_KIND_SPELL && (h.GetPhysical() != 0 || h.GetFlags() != 0 ||
		h.GetStagger() != 0 || h.GetWeapon() != nil || h.GetWeaponType() != 0 || len(h.GetEffects()) == 0) {
		return ErrHit
	}
	for _, e := range h.GetEffects() {
		if e.GetType() <= pb.HitEffectType_HIT_EFFECT_TYPE_UNSPECIFIED || e.GetType() > MaximumHitEffectType ||
			e.GetAmount() == 0 || e.GetAmount() > MaximumHitShare || e.GetDurationMs() > MaximumHitEffectDuration {
			return ErrHit
		}
	}
	return nil
}
