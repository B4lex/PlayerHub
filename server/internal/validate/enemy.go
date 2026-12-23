package validate

import (
	"errors"

	"playerhub/server/internal/wire/pb"
)

const (
	// The leader shares at most this many enemies at once.
	MaximumEnemies = 64
	// Graph events of one enemy in one EnemyActions message.
	MaximumEnemyGraphEvents     = 16
	MaximumEnemyGraphEventBytes = 96
	MaximumEnemyHealth          = 1000
	MinimumEnemyScale           = 0.01
	MaximumEnemyScale           = 10
	// A flying enemy's fly and wing states follow the EnemyFlag bits.
	EnemyFlyStateShift  = 16
	enemyFlyStateMask   = 0x7 << EnemyFlyStateShift
	EnemyWingStateShift = 19
	enemyWingStateMask  = 0x3 << EnemyWingStateShift
	knownEnemyFlags     = uint32(pb.EnemyFlag_ENEMY_FLAG_GHOST)<<1 - 1 | enemyFlyStateMask | enemyWingStateMask
)

var ErrEnemy = errors.New("invalid enemy message")

func enemy(m *pb.ClientMessage) (bool, error) {
	switch body := m.Message.(type) {
	case *pb.ClientMessage_EnemyInfo:
		return true, checkEnemy(EnemyInfo(body.EnemyInfo))
	case *pb.ClientMessage_EnemyRemove:
		r := body.EnemyRemove
		return true, checkEnemy(r.GetEpoch() != 0 && r.GetId() != 0)
	case *pb.ClientMessage_EnemyStates:
		return true, checkEnemy(EnemyStates(body.EnemyStates))
	case *pb.ClientMessage_EnemyActions:
		return true, checkEnemy(EnemyActions(body.EnemyActions))
	}
	return false, nil
}

// EnemyInfo checks an enemy's identity, look, and furniture. Its equipment is a player's without the
// player-only parts: a default outfit, a vampire lord's items, and a voice slot.
func EnemyInfo(i *pb.EnemyInfo) bool {
	e := i.GetEquipment()
	return i.GetEpoch() != 0 && i.GetId() != 0 && optionalFormRef(i.Reference) && i.Base != nil &&
		formRef(i.Base) && i.Race != nil && formRef(i.Race) && i.GetLevel() <= MaximumLevel &&
		between(i.GetScale(), MinimumEnemyScale, MaximumEnemyScale) && e != nil && Equipment(e) == nil &&
		e.DefaultOutfit == nil && e.BeastRightHand == nil && e.BeastLeftHand == nil &&
		len(e.GetBeastArmor()) == 0 && e.Shout == nil && activeEffects(i.GetEffects()) && optionalFormRef(i.Furniture)
}

// EnemyStates checks a batch: each enemy at most once, with a checkpoint's position units, and a
// shout exactly while it shouts.
func EnemyStates(s *pb.EnemyStates) bool {
	if s.GetEpoch() == 0 || s.GetTime() > MaximumTime || len(s.GetEnemies()) > MaximumEnemies {
		return false
	}
	seen := make(map[uint32]struct{}, len(s.GetEnemies()))
	for _, e := range s.GetEnemies() {
		if _, repeated := seen[e.GetId()]; repeated || e.GetId() == 0 || e.GetHeading() > MaximumHeading ||
			e.GetHealth() > MaximumEnemyHealth || !enemyFlags(e.GetFlags()) || !enemyFlight(e.GetFlags()) ||
			e.GetPitch() > MaximumPitch || e.GetPitch() < -MaximumPitch ||
			(e.GetFlags()&uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUTING) != 0) != (e.Shout != nil) || !optionalFormRef(e.Shout) {
			return false
		}
		seen[e.GetId()] = struct{}{}
	}
	return true
}

// enemyFlags reports whether only known bits are set, a release or a dual cast comes with its
// hand's casting flag, and a shout's flags with its shouting flag, as a checkpoint's.
func enemyFlags(flags uint32) bool {
	requires := func(flag, needed pb.EnemyFlag) bool {
		return flags&uint32(flag) == 0 || flags&uint32(needed) != 0
	}
	const words = uint32(pb.EnemyFlag_ENEMY_FLAG_SHOUT_TWO_WORDS | pb.EnemyFlag_ENEMY_FLAG_SHOUT_THREE_WORDS)
	return flags&^knownEnemyFlags == 0 &&
		requires(pb.EnemyFlag_ENEMY_FLAG_CAST_RELEASED_LEFT, pb.EnemyFlag_ENEMY_FLAG_CASTING_LEFT) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_CAST_RELEASED_RIGHT, pb.EnemyFlag_ENEMY_FLAG_CASTING_RIGHT) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_DUAL_CASTING, pb.EnemyFlag_ENEMY_FLAG_CASTING_LEFT) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_SHOUT_RELEASED, pb.EnemyFlag_ENEMY_FLAG_SHOUTING) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_SHOUT_TWO_WORDS, pb.EnemyFlag_ENEMY_FLAG_SHOUTING) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_SHOUT_THREE_WORDS, pb.EnemyFlag_ENEMY_FLAG_SHOUTING) &&
		requires(pb.EnemyFlag_ENEMY_FLAG_SHOUT_FAILED, pb.EnemyFlag_ENEMY_FLAG_SHOUT_RELEASED) &&
		flags&words != words
}

// enemyFlight reports whether the fly state is within FlyState and a wing state comes only with
// cruising or an action in flight.
func enemyFlight(flags uint32) bool {
	fly := flags & enemyFlyStateMask >> EnemyFlyStateShift
	return fly <= MaximumFlyState && (flags&enemyWingStateMask == 0 ||
		fly == uint32(pb.FlyState_FLY_STATE_CRUISING) || fly == uint32(pb.FlyState_FLY_STATE_ACTION))
}

// EnemyActions checks a batch of graph events: each enemy at most once, with at least one event.
func EnemyActions(a *pb.EnemyActions) bool {
	if a.GetEpoch() == 0 || a.GetTime() > MaximumTime || len(a.GetEnemies()) == 0 ||
		len(a.GetEnemies()) > MaximumEnemies {
		return false
	}
	seen := make(map[uint32]struct{}, len(a.GetEnemies()))
	for _, e := range a.GetEnemies() {
		if _, repeated := seen[e.GetId()]; repeated || e.GetId() == 0 || len(e.GetEvents()) == 0 ||
			len(e.GetEvents()) > MaximumEnemyGraphEvents {
			return false
		}
		seen[e.GetId()] = struct{}{}
		for _, event := range e.GetEvents() {
			if !EnemyGraphEvent(event) {
				return false
			}
		}
	}
	return true
}

// EnemyGraphEvent reports whether a name may be relayed as a graph event: printable ASCII, at most
// MaximumEnemyGraphEventBytes. Vanilla behaviors name events with spaces and dots, up to 92 bytes.
// Receivers send it to a graph.
func EnemyGraphEvent(name string) bool {
	if name == "" || len(name) > MaximumEnemyGraphEventBytes {
		return false
	}
	for i := 0; i < len(name); i++ {
		if c := name[i]; c < 0x20 || c > 0x7E {
			return false
		}
	}
	return true
}

func checkEnemy(ok bool) error {
	if !ok {
		return ErrEnemy
	}
	return nil
}
