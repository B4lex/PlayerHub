package hub

import (
	"errors"
	"math"
	"slices"
	"time"

	"playerhub/server/internal/delivery"
	"playerhub/server/internal/interest"
	"playerhub/server/internal/limit"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

var ErrTooManySharedActors = errors.New("too many shared actors")

// Why the hub dropped a hit on or by a shared actor, beside the Hit reasons of combat.go.
const (
	HitNotInScope        = "not_in_scope"
	HitEnemyUnplaced     = "enemy_unplaced"
	HitUnknownCompanion  = "unknown_companion"
	HitCompanionUnplaced = "companion_unplaced"
)

const (
	// A member leaves a roster's scope this much farther out than it enters it.
	scopeHysteresis = 1.2

	// The roster at an audience's start, then equipment changes and removals.
	sharedActorMessagesPerSecond = 20.0
	sharedActorMessageBurst      = 2 * validate.MaximumSharedActors
	// An owner sends states and actions at most 20 times a second each.
	sharedActorBatchesPerSecond = 25.0
	sharedActorBatchBurst       = 40.0
	// Added to the reach of a hit on or by a flying enemy: a dragon's head, tail, and wingtips are
	// this far from its position.
	flyingEnemyReach = 600.0
	// Each for the hits of all the leader's enemies on the members, theirs on the members'
	// companions, and those of all a member's companions on the enemies.
	sharedActorHitsPerSecond = 16.0
	sharedActorHitBurst      = 32.0
)

type SharingOptions struct {
	// Whether party leaders may share their enemies.
	Enemies bool
	// Game units between two members in one worldspace within which one receives the other's
	// companions and, from its leader, the enemies; 0 turns all sharing off. Members in one interior
	// cell receive them whatever the distance.
	Distance float64
}

func DefaultSharing() SharingOptions {
	return SharingOptions{Enemies: true, Distance: 12288}
}

const (
	enemies    = pb.RosterKind_ROSTER_KIND_ENEMIES
	companions = pb.RosterKind_ROSTER_KIND_COMPANIONS
)

// rosterKinds holds each kind's largest roster and the queue slot of its states, which one kind's
// must not take from the other's.
var rosterKinds = [...]struct {
	limit  int
	states delivery.Replaceable
}{
	enemies:    {limit: validate.MaximumSharedActors, states: delivery.ReplaceEnemyStates},
	companions: {limit: validate.MaximumCompanions, states: delivery.ReplaceCompanionStates},
}

// roster is one kind of a party member's own actors, shared with the members near it: a leader's
// enemies or any member's companions.
type roster struct {
	// Of its audience, 0 while it has none.
	epoch         uint32
	actors        map[uint32]*sharedActor
	messages      limit.TokenBucket
	stateBatches  limit.TokenBucket
	actionBatches limit.TokenBucket
}

type sharedActor struct {
	// The SharedActorInfo as a server message, sent to a member entering the scope.
	info []byte
	// Of a flying race.
	flies bool
	// The position of its latest state, in game units; placed once it has one.
	placed  bool
	x, y, z float64
}

// scopeKey names the roster a member receives by its owner's session and kind.
type scopeKey struct {
	owner uint64
	kind  pb.RosterKind
}

func (h *Hub) connectedMembers(p *party) []*member {
	connected := make([]*member, 0, validate.MaximumPartyMembers)
	for _, s := range p.seats {
		if m := h.members[s.slot]; s.slot != 0 && m != nil && m.party == p {
			connected = append(connected, m)
		}
	}
	return connected
}

// nearOwner reports whether a member receives an owner's roster: both placed in one space, and,
// outdoors, within the sharing distance.
func (h *Hub) nearOwner(r, owner *member, inScope bool) bool {
	if r.outbox == nil || owner.outbox == nil || !r.Placed() || !owner.Placed() || r.view.Space != owner.view.Space {
		return false
	}
	if r.view.Space.Interior {
		return true
	}
	distance := h.opts.Sharing.Distance
	if inScope {
		distance *= scopeHysteresis
	}
	return interest.Distance(&r.view, &owner.view) <= distance
}

// updateRosters recomputes who in a party receives whose rosters: the leader's enemies while the
// party shares them, and every member's companions always.
func (h *Hub) updateRosters(p *party) {
	members := h.connectedMembers(p)
	// Those of members who left or disconnected.
	for _, r := range members {
		for key := range r.scopes {
			if !slices.ContainsFunc(members, func(m *member) bool { return m.Session == key.owner }) {
				h.setScope(r, key, 0)
			}
		}
	}
	for _, owner := range members {
		h.updateRoster(members, owner, enemies, p.sharedEnemies && h.opts.Sharing.Enemies && p.leader == owner.Session)
		h.updateRoster(members, owner, companions, true)
	}
}

// updateRoster keeps an owner's audience while a member is near it; each new one starts a new epoch
// with an empty roster.
func (h *Hub) updateRoster(members []*member, owner *member, kind pb.RosterKind, shares bool) {
	key := scopeKey{owner: owner.Session, kind: kind}
	near := make([]*member, 0, validate.MaximumPartyMembers)
	if shares && h.opts.Sharing.Distance > 0 {
		for _, r := range members {
			if r != owner && h.nearOwner(r, owner, r.scopes[key] != 0) {
				near = append(near, r)
			}
		}
	}
	switch epoch := owner.rosters[kind].epoch; {
	case len(near) != 0 && epoch == 0:
		h.nextEpoch++
		if h.nextEpoch == 0 {
			h.nextEpoch++
		}
		h.setAudience(owner, kind, h.nextEpoch)
	case len(near) == 0 && epoch != 0:
		h.setAudience(owner, kind, 0)
	}
	for _, r := range members {
		if r == owner {
			continue
		}
		epoch := uint32(0)
		if slices.Contains(near, r) {
			epoch = owner.rosters[kind].epoch
		}
		h.setScope(r, key, epoch)
	}
}

func (h *Hub) updateAllRosters() {
	for _, p := range h.parties {
		h.updateRosters(p)
	}
}

func (h *Hub) setAudience(owner *member, kind pb.RosterKind, epoch uint32) {
	r := &owner.rosters[kind]
	if r.epoch == epoch {
		return
	}
	r.epoch = epoch
	clear(r.actors)
	h.sendParty(owner, &pb.ServerMessage{Message: &pb.ServerMessage_SharedActorAudience{
		SharedActorAudience: &pb.SharedActorAudience{Epoch: epoch, Kind: kind}}})
}

func (h *Hub) setScope(m *member, key scopeKey, epoch uint32) {
	if m.scopes[key] == epoch {
		return
	}
	if epoch == 0 {
		delete(m.scopes, key)
	} else {
		m.scopes[key] = epoch
	}
	h.sendParty(m, &pb.ServerMessage{Message: &pb.ServerMessage_SharedActorScope{
		SharedActorScope: &pb.SharedActorScope{Owner: key.owner, Epoch: epoch, Kind: key.kind}}})
	if epoch == 0 || m.outbox == nil {
		return
	}
	if owner := h.members[h.sessions[key.owner]]; owner != nil {
		for _, a := range owner.rosters[key.kind].actors {
			m.outbox.AppendGlobal(a.info)
		}
	}
}

// endSharing stops a player leaving its party from sharing or receiving rosters.
func (h *Hub) endSharing(m *member) {
	for key := range m.scopes {
		h.setScope(m, key, 0)
	}
	for kind := range m.rosters {
		h.setAudience(m, pb.RosterKind(kind), 0)
	}
}

// partyMemberMoved reevaluates the sharing of m's party at once, after m moved to another space or
// left the world.
func (h *Hub) partyMemberMoved(m *member) {
	if m.party != nil {
		h.updateRosters(m.party)
	}
}

// rosterOf is the kind and roster of the sender's current audience with the epoch, or a nil roster.
// A message sent before the audience changed or the party ended has none and is dropped without an
// error.
func (m *member) rosterOf(epoch uint32) (pb.RosterKind, *roster) {
	for kind := range m.rosters {
		if r := &m.rosters[kind]; m.party != nil && r.epoch != 0 && r.epoch == epoch {
			return pb.RosterKind(kind), r
		}
	}
	return 0, nil
}

// relayRoster sends an owner's message to the members in the roster's scope; states replace any
// batch of the roster still queued.
func (h *Hub) relayRoster(owner *member, kind pb.RosterKind, bytes []byte, states bool) {
	key := scopeKey{owner: owner.Session, kind: kind}
	for _, r := range h.connectedMembers(owner.party) {
		if r == owner || r.outbox == nil || r.scopes[key] != owner.rosters[kind].epoch {
			continue
		}
		if states {
			r.outbox.Replace(owner.Slot, rosterKinds[kind].states, bytes)
		} else {
			r.outbox.AppendGlobal(bytes)
		}
	}
}

func (h *Hub) sharedActorInfo(m *member, info *pb.SharedActorInfo) error {
	kind, r := m.rosterOf(info.GetEpoch())
	if r == nil {
		return nil
	}
	if !r.messages.Allow(h.opts.Clock.Now(), sharedActorMessagesPerSecond, sharedActorMessageBurst) {
		return ErrRateLimited
	}
	a := r.actors[info.GetId()]
	if a == nil {
		if len(r.actors) >= rosterKinds[kind].limit {
			return ErrTooManySharedActors
		}
		a = &sharedActor{}
		r.actors[info.GetId()] = a
	}
	a.info = wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_SharedActorInfo{SharedActorInfo: info}})
	a.flies = info.GetFlies()
	h.relayRoster(m, kind, a.info, false)
	return nil
}

func (h *Hub) sharedActorRemove(m *member, remove *pb.SharedActorRemove) error {
	kind, r := m.rosterOf(remove.GetEpoch())
	if r == nil {
		return nil
	}
	if !r.messages.Allow(h.opts.Clock.Now(), sharedActorMessagesPerSecond, sharedActorMessageBurst) {
		return ErrRateLimited
	}
	if _, known := r.actors[remove.GetId()]; !known {
		return nil
	}
	delete(r.actors, remove.GetId())
	h.relayRoster(m, kind, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_SharedActorRemove{
		SharedActorRemove: remove}}), false)
	return nil
}

// knownActors takes the actors the roster does not hold out of a batch, so one whose info was
// refused does not hold back the others.
func knownActors[A interface{ GetId() uint32 }](r *roster, batch []A) []A {
	return slices.DeleteFunc(batch, func(a A) bool { return r.actors[a.GetId()] == nil })
}

// sharedActorStates relays a batch latest-wins and keeps each actor's position for hit reach. One
// left without actors is dropped, so it does not replace a queued batch.
func (h *Hub) sharedActorStates(m *member, states *pb.SharedActorStates) error {
	kind, r := m.rosterOf(states.GetEpoch())
	if r == nil {
		return nil
	}
	if !r.stateBatches.Allow(h.opts.Clock.Now(), sharedActorBatchesPerSecond, sharedActorBatchBurst) {
		return ErrRateLimited
	}
	if len(states.Actors) != 0 {
		if states.Actors = knownActors(r, states.Actors); len(states.Actors) == 0 {
			return nil
		}
	}
	for _, state := range states.GetActors() {
		a := r.actors[state.GetId()]
		a.placed = true
		a.x, a.y, a.z = wire.Units(state.GetX()), wire.Units(state.GetY()), wire.Units(state.GetZ())
	}
	h.relayRoster(m, kind, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_SharedActorStates{
		SharedActorStates: states}}), true)
	return nil
}

// sharedActorActions relays a batch in order. One left without actors is dropped.
func (h *Hub) sharedActorActions(m *member, actions *pb.SharedActorActions) error {
	kind, r := m.rosterOf(actions.GetEpoch())
	if r == nil {
		return nil
	}
	if !r.actionBatches.Allow(h.opts.Clock.Now(), sharedActorBatchesPerSecond, sharedActorBatchBurst) {
		return ErrRateLimited
	}
	if actions.Actors = knownActors(r, actions.Actors); len(actions.Actors) == 0 {
		return nil
	}
	h.relayRoster(m, kind, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_SharedActorActions{
		SharedActorActions: actions}}), false)
	return nil
}

type position struct{ x, y, z float64 }

func (m *member) position() position {
	x, y, z := wire.Position(m.Checkpoint)
	return position{x, y, z}
}

// enemyReach reports whether what an enemy hits or is hit by is within reach of the enemy's last
// state, widened by the movement both sides' latencies allow and by a flying enemy's size.
func (h *Hub) enemyReach(other position, member, leader *member, e *sharedActor, reach float64) bool {
	if e.flies {
		reach += flyingEnemyReach
	}
	slack := (member.oneWay() + leader.oneWay()).Seconds() + hitCheckpointSlackSeconds
	return math.Sqrt((other.x-e.x)*(other.x-e.x)+(other.y-e.y)*(other.y-e.y)+(other.z-e.z)*(other.z-e.z)) <=
		reach+h.opts.Combat.ReachSpeed*slack
}

// leaderScope is the leader whose enemies a member receives, or nil.
func (h *Hub) leaderScope(m *member) *member {
	if m.party == nil {
		return nil
	}
	leader := h.members[h.sessions[m.party.leader]]
	if leader == nil || leader == m {
		return nil
	}
	epoch := m.scopes[scopeKey{owner: leader.Session, kind: enemies}]
	if epoch == 0 || epoch != leader.rosters[enemies].epoch {
		return nil
	}
	return leader
}

// checkEnemyHit returns why a hit between a shared enemy and a member, or the companion of the
// member that the hit names, may not land, or "" when it may.
func (h *Hub) checkEnemyHit(leader, m *member, enemy, companion uint32, allowed bool, reach float64) string {
	if !allowed {
		return HitRateLimited
	}
	if leader == nil || m == nil || h.leaderScope(m) != leader {
		return HitNotInScope
	}
	e := leader.rosters[enemies].actors[enemy]
	switch {
	case e == nil:
		return HitUnknownTarget
	case !e.placed:
		return HitEnemyUnplaced
	case !m.Placed():
		return HitNotPlaced
	}
	other := m.position()
	if companion != 0 {
		c := m.rosters[companions].actors[companion]
		switch {
		case c == nil:
			return HitUnknownCompanion
		case !c.placed:
			return HitCompanionUnplaced
		}
		other = position{c.x, c.y, c.z}
	}
	if !h.enemyReach(other, m, leader, e, reach) {
		return HitOutOfReach
	}
	return ""
}

// hitEnemy relays a member's or its companion's hit on one of its leader's shared enemies to the
// leader, with session_id the member's.
func (h *Hub) hitEnemy(m *member, hit *pb.Hit, allowed bool, now, received time.Time) {
	leader := h.leaderScope(m)
	if reason := h.checkEnemyHit(leader, m, hit.GetTargetEnemyId(), hit.GetAttackerCompanionId(), allowed,
		h.hitReach(hit.GetKind())); reason != "" {
		h.rejectHit(reason)
		return
	}
	hit.SessionId = m.Session
	h.sendHit(leader, m, hit, now, received)
}

// enemyHit relays a leader's enemy's hit to the member it names, or whose companion it names, with
// session_id the leader's.
func (h *Hub) enemyHit(m *member, hit *pb.Hit, now, received time.Time) {
	rate := &m.enemyHits
	if hit.GetTargetCompanionId() != 0 {
		rate = &m.enemyCompanionHits
	}
	allowed := rate.Allow(now, sharedActorHitsPerSecond, sharedActorHitBurst)
	target := h.members[h.sessions[hit.GetSessionId()]]
	if reason := h.checkEnemyHit(m, target, hit.GetAttackerEnemyId(), hit.GetTargetCompanionId(), allowed,
		h.hitReach(hit.GetKind())); reason != "" {
		h.rejectHit(reason)
		return
	}
	hit.SessionId = m.Session
	h.sendHit(target, m, hit, now, received)
}

func (h *Hub) sendHit(recipient, sender *member, hit *pb.Hit, now, received time.Time) {
	age := sender.oneWay() + max(0, now.Sub(received))
	hit.AgeMs = uint32(min(age.Milliseconds(), math.MaxUint32))
	h.sendParty(recipient, &pb.ServerMessage{Message: &pb.ServerMessage_Hit{Hit: hit}})
}
