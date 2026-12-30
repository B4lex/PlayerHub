package validate

import (
	"errors"

	"playerhub/server/internal/wire/pb"
)

const (
	// A roster holds at most this many actors, one of companions fewer.
	MaximumSharedActors = 64
	MaximumCompanions   = 16
	// Graph events of one actor in one SharedActorActions message.
	MaximumSharedActorGraphEvents     = 16
	MaximumSharedActorGraphEventBytes = 96
	// Shots of one actor in one SharedActorActions message.
	MaximumSharedActorShots  = 4
	MaximumSharedActorHealth = 1000
	MinimumSharedActorScale  = 0.01
	MaximumSharedActorScale  = 10
	// A flying actor's fly and wing states follow the SharedActorFlag bits.
	SharedActorFlyStateShift  = 16
	sharedActorFlyStateMask   = 0x7 << SharedActorFlyStateShift
	SharedActorWingStateShift = 19
	sharedActorWingStateMask  = 0x3 << SharedActorWingStateShift
	knownSharedActorFlags     = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_GHOST)<<1 - 1 | sharedActorFlyStateMask | sharedActorWingStateMask
)

var ErrSharedActor = errors.New("invalid shared actor message")

func sharedActor(m *pb.ClientMessage) (bool, error) {
	switch body := m.Message.(type) {
	case *pb.ClientMessage_SharedActorInfo:
		return true, checkSharedActor(SharedActorInfo(body.SharedActorInfo))
	case *pb.ClientMessage_SharedActorRemove:
		r := body.SharedActorRemove
		return true, checkSharedActor(r.GetEpoch() != 0 && r.GetId() != 0)
	case *pb.ClientMessage_SharedActorStates:
		return true, checkSharedActor(SharedActorStates(body.SharedActorStates))
	case *pb.ClientMessage_SharedActorActions:
		return true, checkSharedActor(SharedActorActions(body.SharedActorActions))
	}
	return false, nil
}

// SharedActorInfo checks an actor's identity, look, and furniture. Its equipment is a player's without
// the player-only parts: a default outfit, a vampire lord's items, and a voice slot.
func SharedActorInfo(i *pb.SharedActorInfo) bool {
	e := i.GetEquipment()
	return i.GetEpoch() != 0 && i.GetId() != 0 && optionalFormRef(i.Reference) && i.Base != nil &&
		formRef(i.Base) && i.Race != nil && formRef(i.Race) && i.GetLevel() <= MaximumLevel &&
		between(i.GetScale(), MinimumSharedActorScale, MaximumSharedActorScale) && e != nil && Equipment(e) == nil &&
		e.DefaultOutfit == nil && e.BeastRightHand == nil && e.BeastLeftHand == nil &&
		len(e.GetBeastArmor()) == 0 && e.Shout == nil && activeEffects(i.GetEffects()) && optionalFormRef(i.Furniture)
}

// SharedActorStates checks a batch: each actor at most once, with a checkpoint's position units, a shout
// exactly while it shouts, and a companion to look at only with its owner's session.
func SharedActorStates(s *pb.SharedActorStates) bool {
	if s.GetEpoch() == 0 || s.GetTime() > MaximumTime || len(s.GetActors()) > MaximumSharedActors {
		return false
	}
	seen := make(map[uint32]struct{}, len(s.GetActors()))
	for _, e := range s.GetActors() {
		if _, repeated := seen[e.GetId()]; repeated || e.GetId() == 0 || e.GetHeading() > MaximumHeading ||
			e.GetHealth() > MaximumSharedActorHealth || !sharedActorFlags(e.GetFlags()) || !sharedActorFlight(e.GetFlags()) ||
			e.GetPitch() > MaximumPitch || e.GetPitch() < -MaximumPitch ||
			e.GetSpeed() > MaximumSpeed || e.GetDirection() > MaximumDirection ||
			e.GetLookCompanionId() != 0 && e.GetLookTarget() == 0 ||
			(e.GetFlags()&uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING) != 0) != (e.Shout != nil) || !optionalFormRef(e.Shout) {
			return false
		}
		seen[e.GetId()] = struct{}{}
	}
	return true
}

// sharedActorFlags reports whether only known bits are set, a release or a dual cast comes with its
// hand's casting flag, and a shout's flags with its shouting flag, as a checkpoint's.
func sharedActorFlags(flags uint32) bool {
	requires := func(flag, needed pb.SharedActorFlag) bool {
		return flags&uint32(flag) == 0 || flags&uint32(needed) != 0
	}
	const words = uint32(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_TWO_WORDS | pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_THREE_WORDS)
	return flags&^knownSharedActorFlags == 0 &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_LEFT, pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_LEFT) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_CAST_RELEASED_RIGHT, pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_RIGHT) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_DUAL_CASTING, pb.SharedActorFlag_SHARED_ACTOR_FLAG_CASTING_LEFT) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_RELEASED, pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_TWO_WORDS, pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_THREE_WORDS, pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUTING) &&
		requires(pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_FAILED, pb.SharedActorFlag_SHARED_ACTOR_FLAG_SHOUT_RELEASED) &&
		flags&words != words
}

// sharedActorFlight reports whether the fly state is within FlyState and a wing state comes only with
// cruising or an action in flight.
func sharedActorFlight(flags uint32) bool {
	fly := flags & sharedActorFlyStateMask >> SharedActorFlyStateShift
	return fly <= MaximumFlyState && (flags&sharedActorWingStateMask == 0 ||
		fly == uint32(pb.FlyState_FLY_STATE_CRUISING) || fly == uint32(pb.FlyState_FLY_STATE_ACTION))
}

// SharedActorActions checks a batch of graph events and shots: each actor at most once, with at least one
// of either.
func SharedActorActions(a *pb.SharedActorActions) bool {
	if a.GetEpoch() == 0 || a.GetTime() > MaximumTime || len(a.GetActors()) == 0 ||
		len(a.GetActors()) > MaximumSharedActors {
		return false
	}
	seen := make(map[uint32]struct{}, len(a.GetActors()))
	for _, e := range a.GetActors() {
		if _, repeated := seen[e.GetId()]; repeated || e.GetId() == 0 || len(e.GetEvents())+len(e.GetShots()) == 0 ||
			len(e.GetEvents()) > MaximumSharedActorGraphEvents || len(e.GetShots()) > MaximumSharedActorShots {
			return false
		}
		seen[e.GetId()] = struct{}{}
		for _, s := range e.GetShots() {
			if !shot(s) {
				return false
			}
		}
		for _, event := range e.GetEvents() {
			if !SharedActorGraphEvent(event) {
				return false
			}
		}
	}
	return true
}

// SharedActorGraphEvent reports whether a name may be relayed as a graph event: printable ASCII, at most
// MaximumSharedActorGraphEventBytes. Vanilla behaviors name events with spaces and dots, up to 92 bytes.
// Receivers send it to a graph.
func SharedActorGraphEvent(name string) bool {
	if name == "" || len(name) > MaximumSharedActorGraphEventBytes {
		return false
	}
	for i := 0; i < len(name); i++ {
		if c := name[i]; c < 0x20 || c > 0x7E {
			return false
		}
	}
	return true
}

func checkSharedActor(ok bool) error {
	if !ok {
		return ErrSharedActor
	}
	return nil
}
