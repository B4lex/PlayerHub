package hub

import (
	"errors"
	"math"
	"slices"
	"time"

	"playerhub/server/internal/delivery"
	"playerhub/server/internal/interest"
	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire"
	"playerhub/server/internal/wire/pb"
)

var ErrTooManyEnemies = errors.New("too many shared enemies")

// Why the hub dropped a hit on or by a shared enemy, beside the Hit reasons of combat.go.
const (
	HitNotInScope    = "not_in_scope"
	HitEnemyUnplaced = "enemy_unplaced"
)

const (
	// A member leaves the leader's enemy scope this much farther out than it enters it.
	enemyScopeHysteresis = 1.2

	// The roster at an audience's start, then equipment changes and removals.
	enemyMessagesPerSecond = 20.0
	enemyMessageBurst      = 2 * validate.MaximumEnemies
	// The leader sends states and actions at most 20 times a second each.
	enemyBatchesPerSecond = 25.0
	enemyBatchBurst       = 40.0
	// Added to the reach of a hit on or by a flying enemy: a dragon's head, tail, and wingtips are
	// this far from its position.
	flyingEnemyReach = 600.0
	// The hits of all the leader's enemies on the members.
	enemyHitsPerSecond = 16.0
	enemyHitBurst      = 32.0
)

type EnemyOptions struct {
	// Game units between a member and its leader in one worldspace within which the member
	// receives the leader's enemies; 0 turns sharing off. Members in the leader's interior
	// cell receive them whatever the distance.
	ShareDistance float64
}

func DefaultEnemies() EnemyOptions {
	return EnemyOptions{ShareDistance: 12288}
}

// enemyScope is the leader session and epoch whose enemies a member receives.
type enemyScope struct {
	leader uint64
	epoch  uint32
}

// sharedEnemy is one enemy of a leader's roster.
type sharedEnemy struct {
	// The EnemyInfo as a server message, sent to a member entering the scope.
	info []byte
	// Of a flying race.
	flies bool
	// The position of its latest state, in game units; placed once it has one.
	placed  bool
	x, y, z float64
}

// partyLeader is the connected member who leads the party, or nil.
func (h *Hub) partyLeader(p *party) *member {
	seat := p.seat(p.leader)
	if seat == nil || seat.slot == 0 {
		return nil
	}
	if m := h.members[seat.slot]; m != nil && m.party == p {
		return m
	}
	return nil
}

// nearLeader reports whether a member receives its leader's enemies: both placed in one space,
// and, outdoors, within the share distance.
func (h *Hub) nearLeader(r, leader *member, inScope bool) bool {
	if leader == nil || r == nil || r.outbox == nil || !r.Placed() || !leader.Placed() ||
		r.view.Space != leader.view.Space {
		return false
	}
	if r.view.Space.Interior {
		return true
	}
	limit := h.opts.Enemies.ShareDistance
	if inScope {
		limit *= enemyScopeHysteresis
	}
	return interest.Distance(&r.view, &leader.view) <= limit
}

// updateEnemies recomputes a party's enemy sharing: while the party shares enemies, the leader's
// audience lasts while a member is near it, and each new one starts a new epoch with an empty
// roster.
func (h *Hub) updateEnemies(p *party) {
	leader := h.partyLeader(p)
	if leader == nil || leader.outbox == nil || !p.sharedEnemies || h.opts.Enemies.ShareDistance <= 0 {
		if leader != nil {
			h.setEnemyAudience(leader, 0)
		}
		for _, s := range p.seats {
			if r := h.members[s.slot]; s.slot != 0 && r != nil && r.party == p {
				h.setEnemyScope(r, enemyScope{})
			}
		}
		return
	}
	near := make([]*member, 0, validate.MaximumPartyMembers)
	for _, s := range p.seats {
		if r := h.members[s.slot]; s.slot != 0 && r != nil && r != leader && r.party == p &&
			h.nearLeader(r, leader, r.enemyScope.leader == leader.Session && r.enemyScope.epoch != 0) {
			near = append(near, r)
		}
	}
	switch {
	case len(near) != 0 && leader.enemyEpoch == 0:
		h.nextEnemyEpoch++
		if h.nextEnemyEpoch == 0 {
			h.nextEnemyEpoch++
		}
		h.setEnemyAudience(leader, h.nextEnemyEpoch)
	case len(near) == 0 && leader.enemyEpoch != 0:
		h.setEnemyAudience(leader, 0)
	}
	for _, s := range p.seats {
		r := h.members[s.slot]
		if s.slot == 0 || r == nil || r == leader || r.party != p {
			continue
		}
		scope := enemyScope{}
		if slices.Contains(near, r) {
			scope = enemyScope{leader: leader.Session, epoch: leader.enemyEpoch}
		}
		h.setEnemyScope(r, scope)
	}
}

func (h *Hub) updateAllEnemies() {
	for _, p := range h.parties {
		h.updateEnemies(p)
	}
}

func (h *Hub) setEnemyAudience(leader *member, epoch uint32) {
	if leader.enemyEpoch == epoch {
		return
	}
	leader.enemyEpoch = epoch
	clear(leader.enemies)
	h.sendParty(leader, &pb.ServerMessage{Message: &pb.ServerMessage_EnemyAudience{
		EnemyAudience: &pb.EnemyAudience{Epoch: epoch}}})
}

func (h *Hub) setEnemyScope(m *member, scope enemyScope) {
	if m.enemyScope == scope {
		return
	}
	m.enemyScope = scope
	h.sendParty(m, &pb.ServerMessage{Message: &pb.ServerMessage_EnemyScope{
		EnemyScope: &pb.EnemyScope{Leader: scope.leader, Epoch: scope.epoch}}})
	if scope.epoch == 0 || m.outbox == nil {
		return
	}
	if leader := h.members[h.sessions[scope.leader]]; leader != nil {
		for _, e := range leader.enemies {
			m.outbox.AppendGlobal(e.info)
		}
	}
}

// endEnemySharing stops a player leaving its party from sharing or receiving enemies. A
// disconnected player is not told.
func (h *Hub) endEnemySharing(m *member) {
	h.setEnemyScope(m, enemyScope{})
	h.setEnemyAudience(m, 0)
}

// partyEnemiesChanged reevaluates the sharing of m's party at once, after m moved to another
// space or left the world.
func (h *Hub) partyEnemiesChanged(m *member) {
	if m.party != nil {
		h.updateEnemies(m.party)
	}
}

// leadsEnemies reports whether a message of the epoch is from a party leader for its current
// audience. A message sent before the audience changed or the party ended is dropped without an
// error.
func (m *member) leadsEnemies(epoch uint32) bool {
	return m.party != nil && m.party.leader == m.Session && m.enemyEpoch != 0 && epoch == m.enemyEpoch
}

// relayEnemies sends a leader's message to the members in its scope; states replace any batch
// still queued.
func (h *Hub) relayEnemies(leader *member, bytes []byte, states bool) {
	scope := enemyScope{leader: leader.Session, epoch: leader.enemyEpoch}
	for _, s := range leader.party.seats {
		r := h.members[s.slot]
		if s.slot == 0 || r == nil || r == leader || r.enemyScope != scope || r.outbox == nil {
			continue
		}
		if states {
			r.outbox.Replace(leader.Slot, delivery.ReplaceEnemyStates, bytes)
		} else {
			r.outbox.AppendGlobal(bytes)
		}
	}
}

func (h *Hub) enemyInfo(m *member, info *pb.EnemyInfo) error {
	if !m.enemyMessages.Allow(h.opts.Clock.Now(), enemyMessagesPerSecond, enemyMessageBurst) {
		return ErrRateLimited
	}
	if !m.leadsEnemies(info.GetEpoch()) {
		return nil
	}
	e := m.enemies[info.GetId()]
	if e == nil {
		if len(m.enemies) >= validate.MaximumEnemies {
			return ErrTooManyEnemies
		}
		e = &sharedEnemy{}
		m.enemies[info.GetId()] = e
	}
	e.info = wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_EnemyInfo{EnemyInfo: info}})
	e.flies = info.GetFlies()
	h.relayEnemies(m, e.info, false)
	return nil
}

func (h *Hub) enemyRemove(m *member, remove *pb.EnemyRemove) error {
	if !m.enemyMessages.Allow(h.opts.Clock.Now(), enemyMessagesPerSecond, enemyMessageBurst) {
		return ErrRateLimited
	}
	if _, known := m.enemies[remove.GetId()]; !known || !m.leadsEnemies(remove.GetEpoch()) {
		return nil
	}
	delete(m.enemies, remove.GetId())
	h.relayEnemies(m, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_EnemyRemove{
		EnemyRemove: remove}}), false)
	return nil
}

// knownEnemies takes the enemies the roster does not hold out of a batch, so one whose EnemyInfo was
// refused does not hold back the others.
func knownEnemies[E interface{ GetId() uint32 }](leader *member, batch []E) []E {
	return slices.DeleteFunc(batch, func(e E) bool { return leader.enemies[e.GetId()] == nil })
}

// enemyStates relays a batch latest-wins and keeps each enemy's position for hit reach. One left
// without enemies is dropped, so it does not replace a queued batch.
func (h *Hub) enemyStates(m *member, states *pb.EnemyStates) error {
	if !m.enemyStateBatches.Allow(h.opts.Clock.Now(), enemyBatchesPerSecond, enemyBatchBurst) {
		return ErrRateLimited
	}
	if !m.leadsEnemies(states.GetEpoch()) {
		return nil
	}
	if len(states.Enemies) != 0 {
		if states.Enemies = knownEnemies(m, states.Enemies); len(states.Enemies) == 0 {
			return nil
		}
	}
	for _, state := range states.GetEnemies() {
		e := m.enemies[state.GetId()]
		e.placed = true
		e.x, e.y, e.z = wire.Units(state.GetX()), wire.Units(state.GetY()),
			wire.Units(state.GetZ())
	}
	h.relayEnemies(m, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_EnemyStates{
		EnemyStates: states}}), true)
	return nil
}

// enemyActions relays a batch in order. One left without enemies is dropped.
func (h *Hub) enemyActions(m *member, actions *pb.EnemyActions) error {
	if !m.enemyActionBatches.Allow(h.opts.Clock.Now(), enemyBatchesPerSecond, enemyBatchBurst) {
		return ErrRateLimited
	}
	if !m.leadsEnemies(actions.GetEpoch()) {
		return nil
	}
	if actions.Enemies = knownEnemies(m, actions.Enemies); len(actions.Enemies) == 0 {
		return nil
	}
	h.relayEnemies(m, wire.Marshal(&pb.ServerMessage{Message: &pb.ServerMessage_EnemyActions{
		EnemyActions: actions}}), false)
	return nil
}

// enemyReach reports whether a player's last checkpoint is within reach of an enemy's last state,
// widened by the movement both sides' latencies allow and by a flying enemy's size.
func (h *Hub) enemyReach(player, leader *member, e *sharedEnemy, reach float64) bool {
	px, py, pz := wire.Position(player.Checkpoint)
	if e.flies {
		reach += flyingEnemyReach
	}
	slack := (player.oneWay() + leader.oneWay()).Seconds() + hitCheckpointSlackSeconds
	return math.Sqrt((px-e.x)*(px-e.x)+(py-e.y)*(py-e.y)+(pz-e.z)*(pz-e.z)) <=
		reach+h.opts.Combat.ReachSpeed*slack
}

// hitEnemy relays a member's hit on one of its leader's shared enemies to the leader, with
// session_id the member's.
func (h *Hub) hitEnemy(m *member, hit *pb.Hit, allowed bool, reach float64, now, received time.Time) {
	scope := m.enemyScope
	leader := h.members[h.sessions[scope.leader]]
	var e *sharedEnemy
	if leader != nil && scope.epoch != 0 && leader.enemyEpoch == scope.epoch {
		e = leader.enemies[hit.GetTargetEnemyId()]
	}
	switch {
	case !allowed:
		h.rejectHit(HitRateLimited)
		return
	case scope.epoch == 0 || leader == nil || leader.enemyEpoch != scope.epoch:
		h.rejectHit(HitNotInScope)
		return
	case e == nil:
		h.rejectHit(HitUnknownTarget)
		return
	case !e.placed:
		h.rejectHit(HitEnemyUnplaced)
		return
	case !m.Placed():
		h.rejectHit(HitNotPlaced)
		return
	case !h.enemyReach(m, leader, e, reach):
		h.rejectHit(HitOutOfReach)
		return
	}
	hit.SessionId = m.Session
	h.sendHit(leader, m, hit, now, received)
}

// enemyHit relays a leader's enemy's hit to the member it names, with session_id the leader's.
func (h *Hub) enemyHit(m *member, hit *pb.Hit, now, received time.Time) {
	var e *sharedEnemy
	if m.enemyEpoch != 0 {
		e = m.enemies[hit.GetAttackerEnemyId()]
	}
	target := h.members[h.sessions[hit.GetSessionId()]]
	switch {
	case !m.enemyHits.Allow(now, enemyHitsPerSecond, enemyHitBurst):
		h.rejectHit(HitRateLimited)
		return
	case m.enemyEpoch == 0 || target == nil ||
		target.enemyScope != (enemyScope{leader: m.Session, epoch: m.enemyEpoch}):
		h.rejectHit(HitNotInScope)
		return
	case e == nil:
		h.rejectHit(HitUnknownTarget)
		return
	case !e.placed:
		h.rejectHit(HitEnemyUnplaced)
		return
	case !target.Placed():
		h.rejectHit(HitNotPlaced)
		return
	case !h.enemyReach(target, m, e, h.hitReach(hit.GetKind())):
		h.rejectHit(HitOutOfReach)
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
