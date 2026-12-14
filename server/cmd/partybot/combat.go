package main

import (
	"fmt"
	"math"
	"strconv"
	"strings"

	"playerhub/server/internal/validate"
	"playerhub/server/internal/wire/pb"
)

var hitKinds = map[string]pb.HitKind{
	"melee": pb.HitKind_HIT_KIND_MELEE,
	"bash":  pb.HitKind_HIT_KIND_BASH,
	"arrow": pb.HitKind_HIT_KIND_ARROW,
	"spell": pb.HitKind_HIT_KIND_SPELL,
	"heal":  pb.HitKind_HIT_KIND_HEAL,
}

// hitCommand parses "hit [name|enemy] <share> [melee|bash|arrow|spell|heal] [power] [poison]", the
// share in reference healths, or with enemy in the health of the leader's nearest live enemy. A
// spell's share is instant fire damage and a heal's instant health
// restored. A poison is a player-made one that paralyzes and damages stamina, which the victim
// casts natively.
func (b *bot) hitCommand(args []string) {
	usage := func() {
		b.say("usage: hit [name|enemy] <share, e.g. 0.2> [melee|bash|arrow|spell|heal] [power] [poison]")
	}
	var name string
	if len(args) > 0 {
		if _, err := strconv.ParseFloat(args[0], 64); err != nil {
			name, args = args[0], args[1:]
		}
	}
	if len(args) == 0 {
		usage()
		return
	}
	share, err := strconv.ParseFloat(args[0], 64)
	if err != nil || share < 0 || share*validate.HitShareScale > validate.MaximumHitShare {
		usage()
		return
	}
	hit := &pb.Hit{Kind: pb.HitKind_HIT_KIND_MELEE, Basis: pb.HitBasis_HIT_BASIS_REFERENCE_HEALTH,
		Physical: uint32(math.Round(share * validate.HitShareScale))}
	for _, arg := range args[1:] {
		if kind, ok := hitKinds[arg]; ok {
			hit.Kind = kind
		} else if arg == "power" {
			hit.Flags |= uint32(pb.HitFlag_HIT_FLAG_POWER_ATTACK)
		} else if arg == "poison" {
			hit.Items = []*pb.HitItem{botPoison()}
		} else {
			usage()
			return
		}
	}
	if len(hit.Items) != 0 && hit.Kind != pb.HitKind_HIT_KIND_MELEE && hit.Kind != pb.HitKind_HIT_KIND_ARROW {
		usage()
		return
	}
	if hit.Kind == pb.HitKind_HIT_KIND_SPELL || hit.Kind == pb.HitKind_HIT_KIND_HEAL {
		if hit.Flags != 0 || hit.Physical == 0 {
			usage()
			return
		}
		effect := pb.HitEffectType_HIT_EFFECT_TYPE_FIRE
		if hit.Kind == pb.HitKind_HIT_KIND_HEAL {
			effect = pb.HitEffectType_HIT_EFFECT_TYPE_HEALTH
		}
		hit.Effects = []*pb.HitEffect{{Type: effect, Amount: hit.Physical}}
		hit.Physical = 0
	}
	if name == "enemy" {
		b.hitEnemy(hit, share)
		return
	}
	var target uint64
	if p := b.players[b.target.slot]; p != nil {
		target = p.GetSessionId()
	}
	if name != "" {
		member := b.party.memberByName(name)
		if member == nil {
			b.say("%s is not in the bot's party", name)
			return
		}
		target = member.GetPlayer().GetSessionId()
	}
	if target == 0 {
		b.say("no target to hit; name a party member")
		return
	}
	if hit.Kind != pb.HitKind_HIT_KIND_HEAL && b.party.friendlyFire != pb.FriendlyFire_FRIENDLY_FIRE_ON {
		b.say("friendly fire is %s; the server drops the hit", friendlyFireName(b.party.friendlyFire))
	}
	b.hitSequence++
	hit.Sequence = b.hitSequence
	hit.SessionId = target
	b.post(&pb.ClientMessage{Message: &pb.ClientMessage_Hit{Hit: hit}})
	b.say("hit %s for %.4f of a reference health", b.sessionName(target, &b.party), share)
}

// botPoison paralyzes for 5 seconds (AlchParalysis) and damages 50 stamina (AlchDamageStaminaRavage).
func botPoison() *pb.HitItem {
	return &pb.HitItem{Poison: true, Effects: []*pb.ItemEffect{
		{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x73F30}, Duration: 5},
		{Effect: &pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x73F23}, Magnitude: 50}}}
}

func (b *bot) setFriendlyFire(on bool) {
	if b.party.id == 0 {
		b.say("not in a party")
		return
	}
	if b.party.leader != b.session {
		b.say("the bot does not lead its party; the server ignores the setting")
	}
	settings := b.party.settings()
	settings.FriendlyFire = on
	b.postSettings(settings)
}

func (b *bot) receiveHit(h *pb.Hit) {
	parts := []string{fmt.Sprintf("%s %.4f", enumName(h.GetKind().String(), "HIT_KIND_"),
		float64(h.GetPhysical())/validate.HitShareScale)}
	for _, e := range h.GetEffects() {
		parts = append(parts, fmt.Sprintf("%s %.4f over %d ms", enumName(e.GetType().String(), "HIT_EFFECT_TYPE_"),
			float64(e.GetAmount())/validate.HitShareScale, e.GetDurationMs()))
	}
	var flags []string
	for bit := pb.HitFlag_HIT_FLAG_POWER_ATTACK; bit <= pb.HitFlag_HIT_FLAG_SNEAK; bit <<= 1 {
		if h.GetFlags()&uint32(bit) != 0 {
			flags = append(flags, enumName(bit.String(), "HIT_FLAG_"))
		}
	}
	if len(flags) > 0 {
		parts = append(parts, strings.Join(flags, " "))
	}
	for _, i := range h.GetItems() {
		kind := "enchantment"
		if i.GetPoison() {
			kind = "poison"
		}
		if i.Item != nil {
			parts = append(parts, fmt.Sprintf("%s %s|%06X", kind, i.Item.GetPlugin(), i.Item.GetFormId()))
		} else {
			parts = append(parts, fmt.Sprintf("%s of %d effects", kind, len(i.GetEffects())))
		}
	}
	attacker := b.sessionName(h.GetSessionId(), &b.party)
	if id := h.GetAttackerEnemyId(); id != 0 {
		attacker = fmt.Sprintf("%s's enemy %08X", attacker, id)
	}
	b.say("hit by %s: %s, stagger %.3f, age %d ms", attacker, strings.Join(parts, ", "),
		float64(h.GetStagger())/validate.HitStaggerScale, h.GetAgeMs())
}

func friendlyFireName(f pb.FriendlyFire) string {
	return enumName(f.String(), "FRIENDLY_FIRE_")
}
