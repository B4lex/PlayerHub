package main

import (
	"math"
	"time"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

const (
	// A dragon circles the bot this far out and up.
	dragonRingRadius  = 2500.0
	dragonHeight      = 1200.0
	dragonCruiseSpeed = 1000.0
	// Skyrim.esm's landing and takeoff clips play for about this long.
	dragonLandingSeconds = 4.0
	dragonTakeOffSeconds = 4.0
	dragonCircleSeconds  = 15.0
	dragonGroundSeconds  = 12.0
	// It lands this far from the player it fights, within its bite.
	dragonLandingDistance = 350.0
	dragonAttackSeconds   = 2.5
	dragonHitDelaySeconds = 0.8
	// While it cruises, its wings flap this long out of every two such spans.
	dragonFlapSeconds = 2.0
)

// dragonPoint is a dragon's point on its circle the given seconds from now, which it follows at
// cruise speed.
func (e *botEnemies) dragonPoint(slot int, ahead float64) vec {
	angle := float64(slot) + (e.clock+ahead)*dragonCruiseSpeed/dragonRingRadius
	return vec{e.anchor.x + math.Sin(angle)*dragonRingRadius, e.anchor.y + math.Cos(angle)*dragonRingRadius,
		e.anchor.z + dragonHeight}
}

func (enemy *scriptedEnemy) setFly(state pb.FlyState, event string) {
	enemy.fly = state
	enemy.event(event)
}

// glide moves a dragon along a straight path that ends in the given seconds, pitched along it.
func (enemy *scriptedEnemy) glide(p vec, left, dt float64) {
	dx, dy, dz := p.x-enemy.pos.x, p.y-enemy.pos.y, p.z-enemy.pos.z
	step := 1.0
	if left > dt {
		step = dt / left
	}
	enemy.pos = vec{enemy.pos.x + dx*step, enemy.pos.y + dy*step, enemy.pos.z + dz*step}
	enemy.pitch = 0
	if d := math.Hypot(dx, dy); d > 1 {
		enemy.heading = math.Atan2(dx, dy)
		enemy.pitch = -math.Atan2(dz, d)
	}
}

// advanceDragon circles, lands beside the player it fights or else beside the bot, bites, and takes
// off again, with the graph events of Skyrim.esm's dragon flight idles.
func (b *bot) advanceDragon(enemy *scriptedEnemy, dt float64) {
	e := &b.enemies
	enemy.elapsed += dt
	target, ok := b.attackTarget()
	switch enemy.phase {
	case enemyPatrol:
		enemy.fly = pb.FlyState_FLY_STATE_CRUISING
		enemy.glide(e.dragonPoint(enemy.slot, 0), dt, dt)
		if enemy.elapsed >= enemy.patrolFor {
			center := e.anchor
			if ok && e.attack {
				center = b.target.pos
				enemy.target = target
			}
			dx, dy := enemy.pos.x-center.x, enemy.pos.y-center.y
			d := max(math.Hypot(dx, dy), 1)
			enemy.landing = vec{center.x + dx/d*dragonLandingDistance, center.y + dy/d*dragonLandingDistance, center.z}
			enemy.setFly(pb.FlyState_FLY_STATE_LANDING, "FlyStopDefault")
			enemy.enter(enemyLanding)
		}
	case enemyLanding:
		enemy.glide(enemy.landing, dragonLandingSeconds-enemy.elapsed, dt)
		if enemy.elapsed >= dragonLandingSeconds {
			enemy.setFly(pb.FlyState_FLY_STATE_NONE, "")
			enemy.pitch = 0
			enemy.attacks = 0
			enemy.enter(enemyGrounded)
		}
	case enemyGrounded:
		b.fightGrounded(enemy, target, ok)
		if enemy.elapsed >= dragonGroundSeconds {
			enemy.target = 0
			enemy.setFly(pb.FlyState_FLY_STATE_TAKE_OFF, "TakeOff")
			enemy.enter(enemyTakingOff)
		}
	case enemyTakingOff:
		left := max(dragonTakeOffSeconds-enemy.elapsed, 0)
		enemy.glide(e.dragonPoint(enemy.slot, left), left, dt)
		if enemy.elapsed >= dragonTakeOffSeconds {
			b.patrol(enemy)
		}
	}
}

func (b *bot) fightGrounded(enemy *scriptedEnemy, target uint64, ok bool) {
	if enemy.target == 0 || !ok || !b.enemies.attack {
		return
	}
	t := b.target.pos
	enemy.face(t)
	k := enemy.kind
	since := enemy.elapsed - float64(enemy.attacks)*dragonAttackSeconds
	if since >= 0 && enemy.elapsed+dragonAttackSeconds <= dragonGroundSeconds {
		enemy.event(k.attacks[enemy.attacks%len(k.attacks)].event)
		enemy.attacks++
		enemy.hitSent = false
		return
	}
	if enemy.attacks != 0 && !enemy.hitSent && since+dragonAttackSeconds >= dragonHitDelaySeconds {
		enemy.hitSent = true
		if math.Hypot(t.x-enemy.pos.x, t.y-enemy.pos.y) <= k.reach {
			b.enemyHits(enemy, target, false)
		}
	}
}

// flightFlags is the enemy's fly and wing state as SharedActorState.flags bits.
func (enemy *scriptedEnemy) flightFlags(now time.Time) uint32 {
	wing := pb.WingState_WING_STATE_NONE
	if enemy.fly == pb.FlyState_FLY_STATE_CRUISING {
		wing = pb.WingState_WING_STATE_GLIDING
		if math.Mod(float64(now.UnixMilli())/1000, 2*dragonFlapSeconds) < dragonFlapSeconds {
			wing = pb.WingState_WING_STATE_FLAPPING
		}
	}
	return uint32(enemy.fly)<<validate.SharedActorFlyStateShift | uint32(wing)<<validate.SharedActorWingStateShift
}
