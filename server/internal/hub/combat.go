package hub

import (
	"errors"
	"math"
	"time"

	"playerhub/server/internal/config"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

var ErrFriendlyFireUnavailable = errors.New("friendly fire unavailable")

// Why the hub dropped a hit, as counted in metrics.
const (
	HitStaleSequence   = "stale_sequence"
	HitRateLimited     = "rate_limited"
	HitUnknownTarget   = "unknown_target"
	HitSelf            = "self"
	HitNotInParty      = "not_in_party"
	HitFriendlyFireOff = "friendly_fire_off"
	HitNotPlaced       = "not_placed"
	HitOtherSpace      = "other_space"
	HitOutOfReach      = "out_of_reach"
)

const (
	hitRejectionLogSeconds = 5
	// A last checkpoint is at most about this old, so reach allows the movement since.
	hitCheckpointSlackSeconds = 0.25
	// A latency above this widens reach no further.
	maximumHitLatency = time.Second
)

// Curve maps a hit's share to the share the target takes:
// min(Cap, Scale × Pivot × (share / Pivot)^Exponent).
type Curve struct {
	Scale, Exponent, Pivot, Cap float64
}

func (c Curve) Apply(share float64) float64 {
	if share <= 0 {
		return 0
	}
	return min(c.Cap, c.Scale*c.Pivot*math.Pow(share/c.Pivot, c.Exponent))
}

type CombatOptions struct {
	// Whether party leaders may turn friendly fire on.
	PartyDamage bool
	PvP         Curve
	// Game units between the players' last checkpoints, plus ReachSpeed × their one-way latencies.
	MeleeReach, ArrowReach, SpellReach, ReachSpeed float64
	// Melee covers swings and bashes.
	MeleeHitsPerSecond, MeleeHitBurst float64
	ArrowHitsPerSecond, ArrowHitBurst float64
	// Spells cover staves, shouts, and heals.
	SpellHitsPerSecond, SpellHitBurst float64
}

func combatOptions(c config.Combat) CombatOptions {
	return CombatOptions{
		PartyDamage:        c.PartyDamage,
		PvP:                Curve{Scale: c.PvPScale, Exponent: c.PvPExponent, Pivot: c.PvPPivot, Cap: c.PvPHitCap},
		MeleeReach:         c.MeleeReach,
		ArrowReach:         c.ArrowReach,
		SpellReach:         c.SpellReach,
		ReachSpeed:         c.ReachSpeed,
		MeleeHitsPerSecond: c.MeleeHitsPerSecond,
		MeleeHitBurst:      c.MeleeHitBurst,
		ArrowHitsPerSecond: c.ArrowHitsPerSecond,
		ArrowHitBurst:      c.ArrowHitBurst,
		SpellHitsPerSecond: c.SpellHitsPerSecond,
		SpellHitBurst:      c.SpellHitBurst,
	}
}

func DefaultCombat() CombatOptions {
	return combatOptions(config.Default().Combat)
}

func (h *Hub) friendlyFire(p *party) pb.FriendlyFire {
	switch {
	case !h.opts.Combat.PartyDamage:
		return pb.FriendlyFire_FRIENDLY_FIRE_UNAVAILABLE
	case p.friendlyFire:
		return pb.FriendlyFire_FRIENDLY_FIRE_ON
	}
	return pb.FriendlyFire_FRIENDLY_FIRE_OFF
}

func (h *Hub) setPartySettings(m *member, settings *pb.PartySettings) error {
	p := m.party
	switch {
	case p == nil:
		return ErrNotInParty
	case p.leader != m.Session:
		return ErrNotPartyLeader
	case !h.opts.Combat.PartyDamage && settings.GetFriendlyFire():
		return ErrFriendlyFireUnavailable
	case !m.partySettings.Allow(h.opts.Clock.Now(), partySettingsPerSecond, partySettingsBurst):
		return ErrRateLimited
	}
	changed := false
	if h.opts.Combat.PartyDamage && p.friendlyFire != settings.GetFriendlyFire() {
		p.friendlyFire = settings.GetFriendlyFire()
		h.opts.Logger.Info("party friendly fire", "party", p.id, "on", p.friendlyFire)
		changed = true
	}
	if p.sharedTime != settings.GetSharedTime() {
		p.sharedTime = settings.GetSharedTime()
		h.opts.Logger.Info("party shared time", "party", p.id, "on", p.sharedTime)
		changed = true
	}
	if p.sharedWeather != settings.GetSharedWeather() {
		p.sharedWeather = settings.GetSharedWeather()
		h.opts.Logger.Info("party shared weather", "party", p.id, "on", p.sharedWeather)
		changed = true
	}
	if p.sharedMechanisms != settings.GetSharedMechanisms() {
		p.sharedMechanisms = settings.GetSharedMechanisms()
		h.opts.Logger.Info("party shared mechanisms", "party", p.id, "on", p.sharedMechanisms)
		changed = true
	}
	if p.enemyHealth != settings.GetEnemyHealth() {
		p.enemyHealth = settings.GetEnemyHealth()
		h.opts.Logger.Info("party enemy health", "party", p.id, "percent", p.enemyHealth)
		changed = true
	}
	enemies := p.sharedEnemies != settings.GetSharedEnemies()
	if enemies {
		p.sharedEnemies = settings.GetSharedEnemies()
		h.opts.Logger.Info("party shared enemies", "party", p.id, "on", p.sharedEnemies)
	}
	if changed || enemies {
		h.broadcastParty(p, pb.PartyChange_PARTY_CHANGE_NONE, m.Session)
	}
	if enemies {
		h.updateRosters(p)
	}
	return nil
}

// SetLatency keeps a connection's measured round trip, which widens hit reach and ages its hits.
func (h *Hub) SetLatency(slot uint32, roundTrip time.Duration) {
	if m := h.members[slot]; m != nil {
		m.roundTrip = roundTrip
	}
}

func (m *member) oneWay() time.Duration {
	return min(m.roundTrip, 2*maximumHitLatency) / 2
}

// hit relays a hit between party members, or on or by a leader's shared enemy (rosters.go).
// received is when the session read it.
func (h *Hub) hit(m *member, hit *pb.Hit, received time.Time) error {
	if !m.listed() {
		return nil
	}
	if hit.GetSequence() <= m.hitSequence {
		h.rejectHit(HitStaleSequence)
		return nil
	}
	m.hitSequence = hit.GetSequence()
	now := h.opts.Clock.Now()
	// The leader's enemies have rates of their own.
	if hit.GetAttackerEnemyId() != 0 {
		h.enemyHit(m, hit, now, received)
		return nil
	}
	// So have a member's companions, whose hits never use up the member's own.
	if hit.GetAttackerCompanionId() != 0 {
		allowed := m.companionHits.Allow(now, sharedActorHitsPerSecond, sharedActorHitBurst)
		h.hitEnemy(m, hit, allowed, now, received)
		return nil
	}
	c := &h.opts.Combat
	var allowed bool
	switch hit.GetKind() {
	case pb.HitKind_HIT_KIND_ARROW:
		allowed = m.arrowHits.Allow(now, c.ArrowHitsPerSecond, c.ArrowHitBurst)
	case pb.HitKind_HIT_KIND_SPELL, pb.HitKind_HIT_KIND_HEAL:
		allowed = m.spellHits.Allow(now, c.SpellHitsPerSecond, c.SpellHitBurst)
	default:
		allowed = m.meleeHits.Allow(now, c.MeleeHitsPerSecond, c.MeleeHitBurst)
	}
	if hit.GetTargetEnemyId() != 0 {
		h.hitEnemy(m, hit, allowed, now, received)
		return nil
	}
	if reason := h.checkHit(m, hit, allowed, h.hitReach(hit.GetKind())); reason != "" {
		h.rejectHit(reason)
		return nil
	}
	target := h.members[h.sessions[hit.GetSessionId()]]
	hit.Flags &^= uint32(pb.HitFlag_HIT_FLAG_SNEAK)
	// The curve balances damage between modlists and builds; a heal lands as measured.
	if hit.GetKind() != pb.HitKind_HIT_KIND_HEAL {
		scaleHit(hit, c.PvP)
	}
	hit.SessionId = m.Session
	h.sendHit(target, m, hit, now, received)
	return nil
}

func (h *Hub) hitReach(kind pb.HitKind) float64 {
	switch kind {
	case pb.HitKind_HIT_KIND_ARROW:
		return h.opts.Combat.ArrowReach
	case pb.HitKind_HIT_KIND_SPELL, pb.HitKind_HIT_KIND_HEAL:
		return h.opts.Combat.SpellReach
	}
	return h.opts.Combat.MeleeReach
}

// checkHit returns why the hit may not land, or "" when it may.
func (h *Hub) checkHit(m *member, hit *pb.Hit, allowed bool, reach float64) string {
	if !allowed {
		return HitRateLimited
	}
	slot, ok := h.sessions[hit.GetSessionId()]
	target := h.members[slot]
	switch {
	case !ok || target == nil || !target.listed():
		return HitUnknownTarget
	case target == m:
		return HitSelf
	case m.party == nil || target.party != m.party:
		return HitNotInParty
	// Friendly fire governs harm alone, so a member heals another whatever it says.
	case hit.GetKind() != pb.HitKind_HIT_KIND_HEAL && h.friendlyFire(m.party) != pb.FriendlyFire_FRIENDLY_FIRE_ON:
		return HitFriendlyFireOff
	case !m.Placed() || !target.Placed():
		return HitNotPlaced
	case m.view.Space != target.view.Space:
		return HitOtherSpace
	}
	ax, ay, az := wire.Position(m.Checkpoint)
	tx, ty, tz := wire.Position(target.Checkpoint)
	slack := (m.oneWay() + target.oneWay()).Seconds() + hitCheckpointSlackSeconds
	if math.Sqrt((ax-tx)*(ax-tx)+(ay-ty)*(ay-ty)+(az-tz)*(az-tz)) > reach+h.opts.Combat.ReachSpeed*slack {
		return HitOutOfReach
	}
	return ""
}

// scaleHit applies the curve to the hit's whole share and scales each part by the same factor, so
// the cap bounds the hit as a whole.
func scaleHit(hit *pb.Hit, curve Curve) {
	total := float64(hit.GetPhysical())
	for _, e := range hit.GetEffects() {
		total += float64(e.GetAmount())
	}
	if total == 0 {
		return
	}
	factor := curve.Apply(total/validate.HitShareScale) * validate.HitShareScale / total
	scale := func(v uint32) uint32 {
		return uint32(min(math.Round(float64(v)*factor), validate.MaximumHitShare))
	}
	hit.Physical = scale(hit.GetPhysical())
	effects := hit.Effects[:0]
	for _, e := range hit.GetEffects() {
		if e.Amount = scale(e.GetAmount()); e.Amount != 0 {
			effects = append(effects, e)
		}
	}
	hit.Effects = effects
}

func (h *Hub) rejectHit(reason string) {
	h.opts.OnHitRejected(reason)
	h.hitRejections[reason]++
	now := h.opts.Clock.Now()
	if now.Sub(h.hitRejectionsLogged).Seconds() < hitRejectionLogSeconds {
		return
	}
	h.hitRejectionsLogged = now
	for reason, count := range h.hitRejections {
		h.opts.Logger.Warn("rejected hits", "reason", reason, "count", count)
	}
	clear(h.hitRejections)
}
