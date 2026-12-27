package validate

import (
	"encoding/binary"
	"fmt"
	"math"
	"strings"
	"testing"
	"unicode/utf8"

	"google.golang.org/protobuf/proto"

	"playerhub/server/internal/wire/pb"
)

func ref(plugin string, formID uint32) *pb.FormRef {
	return &pb.FormRef{Plugin: plugin, FormId: formID}
}

func TestCheckpoint(t *testing.T) {
	valid := &pb.Checkpoint{Sequence: 1, X: -100, Heading: 4095, Pitch: -1609, Speed: 100000, Direction: 255, LookPitch: 1609,
		Flags: 6 | uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SWIMMING|pb.CheckpointFlag_CHECKPOINT_FLAG_GROUNDED), Time: 16383}
	cases := map[string]func(*pb.Checkpoint){
		"heading above 4095":    func(c *pb.Checkpoint) { c.Heading = 4096 },
		"pitch above π/2":       func(c *pb.Checkpoint) { c.Pitch = 1610 },
		"pitch below -π/2":      func(c *pb.Checkpoint) { c.Pitch = -1610 },
		"look pitch above π/2":  func(c *pb.Checkpoint) { c.LookPitch = 1610 },
		"look pitch below -π/2": func(c *pb.Checkpoint) { c.LookPitch = -1610 },
		"speed above bound":     func(c *pb.Checkpoint) { c.Speed = 100001 },
		"direction above 255":   func(c *pb.Checkpoint) { c.Direction = 256 },
		"time above 16383":      func(c *pb.Checkpoint) { c.Time = 16384 },
		"unknown movement":      func(c *pb.Checkpoint) { c.Flags = 7 },
		"unknown flag bit":      func(c *pb.Checkpoint) { c.Flags = 1 << 30 },
		"flying mount without mount": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_FLYING_MOUNT)
		},
		"fly state without flying mount": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_MOUNTED) | uint32(pb.FlyState_FLY_STATE_CRUISING)<<FlyStateShift
		},
		"wing state without flying mount": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_MOUNTED) | uint32(pb.WingState_WING_STATE_GLIDING)<<WingStateShift
		},
		"fly state above action": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_MOUNTED|pb.CheckpointFlag_CHECKPOINT_FLAG_FLYING_MOUNT) |
				7<<FlyStateShift
		},
		"left release without cast": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_LEFT | pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_RIGHT)
		},
		"right release without cast": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_RIGHT | pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_LEFT)
		},
		"dual cast without left cast": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_DUAL_CASTING | pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_RIGHT)
		},
		"shout release without shout": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_RELEASED)
		},
		"shout words without shout": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_TWO_WORDS)
		},
		"shout failure without release": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUTING | pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_FAILED)
		},
		"two and three words": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUTING | pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_TWO_WORDS |
				pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_THREE_WORDS)
		},
		"cast target without cast": func(c *pb.Checkpoint) { c.CastTarget = 7 },
		"skeleton layout":          func(c *pb.Checkpoint) { c.Skeleton[0] = 1 },
		"skeleton bone 63":         func(c *pb.Checkpoint) { c.Skeleton = skeleton(1<<63|allSkeletonBones, 0) },
		"skeleton long mask":       func(c *pb.Checkpoint) { c.Skeleton = append([]byte{SkeletonLayoutHuman, 0x80, 0}, c.Skeleton[2:]...) },
		"skeleton too short":       func(c *pb.Checkpoint) { c.Skeleton = c.Skeleton[:len(c.Skeleton)-1] },
		"skeleton too long":        func(c *pb.Checkpoint) { c.Skeleton = append(c.Skeleton, 0) },
		"skeleton no header":       func(c *pb.Checkpoint) { c.Skeleton = []byte{SkeletonLayoutHuman} },
		"face without skeleton":    func(c *pb.Checkpoint) { c.Skeleton = nil },
		"face change":              func(c *pb.Checkpoint) { c.Face[0] = FaceLayoutChange },
		"face zero weight":         func(c *pb.Checkpoint) { c.Face[len(c.Face)-1] = 0 },
		"face too short":           func(c *pb.Checkpoint) { c.Face = c.Face[:len(c.Face)-1] },
		"face too long":            func(c *pb.Checkpoint) { c.Face = append(c.Face, 1) },
		"face weight 50": func(c *pb.Checkpoint) {
			c.Face = []byte{FaceLayoutWhole, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x02, 1}
		},
		"face long mask":   func(c *pb.Checkpoint) { c.Face = []byte{FaceLayoutWhole, 0x80, 0} },
		"aim without cast": func(c *pb.Checkpoint) { c.AimZ = -1 },
		"aim too far": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUTING)
			c.AimX = MaximumAimOffset + 1
		},
		"aim too low": func(c *pb.Checkpoint) {
			c.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_LEFT)
			c.AimZ = -MaximumAimOffset - 1
		},
	}
	// Bones 0 and 62 present: 29 and 26 bits of rotations.
	valid.Skeleton = skeleton(allSkeletonBones&^(1|1<<62), 7)
	// Weights 0 and 47.
	valid.Face = []byte{FaceLayoutWhole, 0x81, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01, 4, 255}
	if err := Checkpoint(valid); err != nil {
		t.Fatalf("valid checkpoint rejected: %v", err)
	}
	casting := proto.Clone(valid).(*pb.Checkpoint)
	casting.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_LEFT | pb.CheckpointFlag_CHECKPOINT_FLAG_CASTING_RIGHT |
		pb.CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_LEFT | pb.CheckpointFlag_CHECKPOINT_FLAG_CAST_RELEASED_RIGHT |
		pb.CheckpointFlag_CHECKPOINT_FLAG_DUAL_CASTING)
	casting.CastTarget = 7
	casting.AimX, casting.AimY, casting.AimZ = MaximumAimOffset, -MaximumAimOffset, 96
	if err := Checkpoint(casting); err != nil {
		t.Fatalf("released dual cast rejected: %v", err)
	}
	shouting := proto.Clone(valid).(*pb.Checkpoint)
	shouting.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUTING | pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_RELEASED |
		pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_THREE_WORDS)
	shouting.AimY = 500
	if err := Checkpoint(shouting); err != nil {
		t.Fatalf("released three-word shout rejected: %v", err)
	}
	shouting.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_SHOUT_FAILED)
	if err := Checkpoint(shouting); err != nil {
		t.Fatalf("failed released shout rejected: %v", err)
	}
	flying := proto.Clone(valid).(*pb.Checkpoint)
	flying.Flags |= uint32(pb.CheckpointFlag_CHECKPOINT_FLAG_MOUNTED|pb.CheckpointFlag_CHECKPOINT_FLAG_FLYING_MOUNT) |
		uint32(pb.FlyState_FLY_STATE_ACTION)<<FlyStateShift | uint32(pb.WingState_WING_STATE_FEATHERING)<<WingStateShift
	if err := Checkpoint(flying); err != nil {
		t.Fatalf("flying mount in its last fly and wing states rejected: %v", err)
	}
	full := proto.Clone(valid).(*pb.Checkpoint)
	// 23 bones of 29 bits, 30 of 23, and 10 of 26.
	full.Skeleton = skeleton(0, 203)
	if err := Checkpoint(full); err != nil {
		t.Fatalf("full skeleton of %d bytes rejected: %v", len(full.Skeleton), err)
	}
	// The longest mask with the fewest bits missing: one finger bone at bit 56 or above.
	longest := proto.Clone(valid).(*pb.Checkpoint)
	longest.Skeleton = skeleton(1<<56, 200)
	if err := Checkpoint(longest); err != nil || len(longest.Skeleton) > MaximumSkeletonPoseSize {
		t.Fatalf("skeleton of %d bytes rejected: %v", len(longest.Skeleton), err)
	}
	for name, mutate := range cases {
		c := proto.Clone(valid).(*pb.Checkpoint)
		mutate(c)
		if Checkpoint(c) == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func skeleton(missing uint64, rotationBytes int) []byte {
	b := binary.AppendUvarint([]byte{SkeletonLayoutHuman}, missing)
	b = append(b, 1, 2, 3, 4, 5, 6)
	return append(b, make([]byte, rotationBytes)...)
}

func TestContext(t *testing.T) {
	if err := Context(&pb.Context{InteriorCell: ref("Skyrim.esm", 0xFFFFFF), GraphEpoch: 1}); err != nil {
		t.Fatal(err)
	}
	if err := Context(&pb.Context{Worldspace: ref("Skyrim.esm", 0x3C), GraphEpoch: 1}); err != nil {
		t.Fatal(err)
	}
	if err := Context(&pb.Context{Worldspace: ref("Skyrim.esm", 0x3C), Location: ref("Skyrim.esm", 0x13163), GraphEpoch: 1}); err != nil {
		t.Fatal(err)
	}
	if err := Context(&pb.Context{GraphEpoch: 1, Furniture: ref("Skyrim.esm", 0xFFFFFF)}); err != nil {
		t.Fatal(err)
	}
	if err := Context(&pb.Context{GraphEpoch: 1, Shapeshift: pb.Shapeshift_SHAPESHIFT_WEREBEAR}); err != nil {
		t.Fatal(err)
	}
	if err := Context(&pb.Context{GraphEpoch: 1, Idle: "idleLooseSweepingStart"}); err != nil {
		t.Fatal(err)
	}
	for name, c := range map[string]*pb.Context{
		"zero graph epoch":       {},
		"cell in a worldspace":   {InteriorCell: ref("Skyrim.esm", 5), Worldspace: ref("Skyrim.esm", 0x3C), GraphEpoch: 1},
		"empty cell plugin":      {GraphEpoch: 1, InteriorCell: ref("", 5)},
		"long worldspace":        {GraphEpoch: 1, Worldspace: ref(strings.Repeat("a", 261), 0x3C)},
		"cell above 24 bits":     {GraphEpoch: 1, InteriorCell: ref("Skyrim.esm", 0x1000000)},
		"empty location":         {GraphEpoch: 1, Location: ref("", 0x13163)},
		"location above 24 bits": {GraphEpoch: 1, Location: ref("Skyrim.esm", 0x1000000)},
		"empty furniture":        {GraphEpoch: 1, Furniture: ref("", 1)},
		"long plugin":            {GraphEpoch: 1, Furniture: ref(strings.Repeat("a", 261), 1)},
		"form ID above 24 bits":  {GraphEpoch: 1, Furniture: ref("Skyrim.esm", 0x1000000)},
		"unknown shapeshift":     {GraphEpoch: 1, Shapeshift: 4},
		"negative shapeshift":    {GraphEpoch: 1, Shapeshift: -1},
		"idle exit event":        {GraphEpoch: 1, Idle: "OffsetStop"},
		"idle without suffix":    {GraphEpoch: 1, Idle: "Idle"},
		"idle in furniture":      {GraphEpoch: 1, Idle: "IdleLaugh", Furniture: ref("Skyrim.esm", 1)},
		"idle in a beast form":   {GraphEpoch: 1, Idle: "IdleLaugh", Shapeshift: pb.Shapeshift_SHAPESHIFT_WEREWOLF},
	} {
		if Context(c) == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func TestAction(t *testing.T) {
	attack := func(action pb.AttackAction, direction pb.PowerDirection) *pb.Action {
		return &pb.Action{ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1,
			Kind: &pb.Action_Attack{Attack: &pb.Attack{Action: action, Direction: direction}}}
	}
	beast := func(action pb.BeastAction) *pb.Action {
		return &pb.Action{ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1, Kind: &pb.Action_Beast{Beast: action}}
	}
	idle := func(name string) *pb.Action {
		return &pb.Action{ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1, Kind: &pb.Action_Idle{Idle: name}}
	}
	power := func(ref *pb.FormRef) *pb.Action {
		return &pb.Action{ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1, Kind: &pb.Action_Power{Power: ref}}
	}
	shot := func(pitch int32, heading, power uint32) *pb.Action {
		return &pb.Action{ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1,
			Kind: &pb.Action_Shot{Shot: &pb.Shot{Pitch: pitch, Heading: heading, Power: power}}}
	}
	for name, a := range map[string]*pb.Action{
		"normal":        attack(pb.AttackAction_ATTACK_ACTION_NORMAL, pb.PowerDirection_POWER_DIRECTION_NONE),
		"bash":          attack(pb.AttackAction_ATTACK_ACTION_BASH, pb.PowerDirection_POWER_DIRECTION_NONE),
		"power right":   attack(pb.AttackAction_ATTACK_ACTION_DUAL, pb.PowerDirection_POWER_DIRECTION_RIGHT),
		"power stands":  attack(pb.AttackAction_ATTACK_ACTION_LEFT, pb.PowerDirection_POWER_DIRECTION_STANDING),
		"howl":          beast(pb.BeastAction_BEAST_ACTION_WEREWOLF_HOWL_START),
		"last beast":    beast(pb.BeastAction_BEAST_ACTION_VAMPIRE_LORD_CAST_INTERRUPT_RIGHT),
		"idle":          idle("IdleLaugh"),
		"idle any case": idle("idleLooseSweepingStart"),
		"idle digits":   idle("IdlePointFar_02"),
		"longest idle":  idle("Idle" + strings.Repeat("a", MaximumIdleEventBytes-4)),
		"offset stop":   idle("OffsetStop"),
		"power":         power(&pb.FormRef{Plugin: "Skyrim.esm", FormId: 0x0E40DF}),
		"shot up":       shot(-MaximumPitch, 0, 1),
		"shot down":     shot(MaximumPitch, MaximumHeading, MaximumShotPower),
	} {
		if err := Action(a); err != nil {
			t.Errorf("%s rejected", name)
		}
	}
	shotFrom := func(x, y, z int32) *pb.Action {
		a := shot(0, 0, 1)
		a.GetShot().OriginX, a.GetShot().OriginY, a.GetShot().OriginZ = x, y, z
		return a
	}
	if err := Action(shotFrom(MaximumShotOrigin, -MaximumShotOrigin, 110)); err != nil {
		t.Error("shot origin rejected")
	}
	zeroAction, zeroEpoch, zeroCheckpoint := attack(1, 0), attack(1, 0), attack(1, 0)
	zeroAction.ActionSequence, zeroEpoch.GraphEpoch, zeroCheckpoint.CheckpointSequence = 0, 0, 0
	for name, a := range map[string]*pb.Action{
		"no kind":              {ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1},
		"empty shot":           {ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1, Kind: &pb.Action_Shot{}},
		"shot too high":        shot(-MaximumPitch-1, 0, 1),
		"shot too low":         shot(MaximumPitch+1, 0, 1),
		"shot heading":         shot(0, MaximumHeading+1, 1),
		"shot without power":   shot(0, 0, 0),
		"shot over power":      shot(0, 0, MaximumShotPower+1),
		"shot from too far":    shotFrom(0, MaximumShotOrigin+1, 0),
		"shot from too low":    shotFrom(0, 0, -MaximumShotOrigin-1),
		"empty attack":         {ActionSequence: 1, GraphEpoch: 1, CheckpointSequence: 1, Kind: &pb.Action_Attack{}},
		"unspecified attack":   attack(pb.AttackAction_ATTACK_ACTION_UNSPECIFIED, pb.PowerDirection_POWER_DIRECTION_NONE),
		"unknown action":       attack(5, pb.PowerDirection_POWER_DIRECTION_NONE),
		"zero action sequence": zeroAction,
		"zero graph epoch":     zeroEpoch,
		"zero checkpoint":      zeroCheckpoint,
		"unknown direction":    attack(1, 6),
		"negative direction":   attack(1, -1),
		"unspecified beast":    beast(pb.BeastAction_BEAST_ACTION_UNSPECIFIED),
		"beast gap value":      beast(20),
		"beast past the last":  beast(52),
		"empty idle":           idle(""),
		"idle prefix only":     idle("Idle"),
		"not an idle":          idle("attackStart"),
		"idle with a space":    idle("Idle Laugh"),
		"idle with a dot":      idle("Idle.Laugh"),
		"idle not ASCII":       idle("IdleLaugh\u00e9"),
		"long idle":            idle("Idle" + strings.Repeat("a", MaximumIdleEventBytes-3)),
		"offset start":         idle("OffsetStart"),
		"empty power":          power(nil),
		"power without plugin": power(&pb.FormRef{FormId: 0x0E40DF}),
		"power form too large": power(&pb.FormRef{Plugin: "Skyrim.esm", FormId: MaximumLocalFormID + 1}),
	} {
		if Action(a) == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func TestBeastActionForm(t *testing.T) {
	for _, c := range []struct {
		action   pb.BeastAction
		form     pb.Shapeshift
		werebear bool
	}{
		{pb.BeastAction_BEAST_ACTION_WEREWOLF_ATTACK_RIGHT, pb.Shapeshift_SHAPESHIFT_WEREWOLF, true},
		{pb.BeastAction_BEAST_ACTION_WEREWOLF_FEED_PAIRED, pb.Shapeshift_SHAPESHIFT_WEREWOLF, true},
		{pb.BeastAction_BEAST_ACTION_VAMPIRE_LORD_ATTACK_RIGHT, pb.Shapeshift_SHAPESHIFT_VAMPIRE_LORD, false},
		{pb.BeastAction_BEAST_ACTION_VAMPIRE_LORD_CAST_INTERRUPT_RIGHT, pb.Shapeshift_SHAPESHIFT_VAMPIRE_LORD, false},
		{pb.BeastAction_BEAST_ACTION_UNSPECIFIED, pb.Shapeshift_SHAPESHIFT_NONE, false},
		{20, pb.Shapeshift_SHAPESHIFT_NONE, false},
	} {
		if got := BeastActionForm(c.action); got != c.form {
			t.Errorf("%v: form %v, want %v", c.action, got, c.form)
		}
		if got := SameBeastGraph(pb.Shapeshift_SHAPESHIFT_WEREBEAR, BeastActionForm(c.action)); got != c.werebear {
			t.Errorf("%v: werebear plays it %v, want %v", c.action, got, c.werebear)
		}
	}
	if SameBeastGraph(pb.Shapeshift_SHAPESHIFT_NONE, pb.Shapeshift_SHAPESHIFT_NONE) {
		t.Error("human form plays beast actions")
	}
}

func validAppearance() *pb.Appearance {
	return &pb.Appearance{
		Revision: 3,
		Name:     "Lydia Stormblade",
		Level:    12,
		Race:     ref("Skyrim.esm", 79686),
		Weight:   50,
		Height:   1,
		HeadParts: []*pb.HeadPart{{Form: ref("Skyrim.esm", 324286), Type: 1},
			// A RaceMenu add-on type outside the vanilla 0..6.
			{Form: ref("Racemenu Handnails.esp", 0x934), Type: 41}},
		HairColor:  &pb.Color{R: 59, G: 42, B: 30},
		BodyTint:   &pb.Color{R: 222, G: 188, B: 170},
		FaceMorphs: make([]float32, FaceMorphCount),
		FaceParts:  []int32{0, -1, 255, 3},
		Tints: []*pb.Tint{
			{Index: 44, Type: 6, Color: &pb.Color{R: 1}, Alpha: 1,
				Texture: `Actors\Character\Character Assets\TintMasks\SkinTone.dds`},
			{Index: 7, Type: 7, Color: &pb.Color{}, Alpha: 0.5,
				Texture: `Actors\Character\Character Assets\TintMasks\BeautyMark_01.DDS`},
		},
		Overlays: []*pb.Overlay{{Area: pb.OverlayArea_OVERLAY_AREA_HANDS, Texture: "Actors/Character/Overlays/Ink.dds",
			Color: &pb.Color{R: 255}, Alpha: 1, GlowColor: &pb.Color{}, GlowStrength: 25.5}},
		DefaultRace: ref("skyrim.ESM", 1),
		DefaultFace: &pb.DefaultFace{
			Female:      true,
			HeadParts:   []*pb.HeadPart{{Form: ref("Skyrim.esm", 0x05162F), Type: 1}, {Form: ref("Dawnguard.esm", 2), Type: 3}},
			HairColor:   &pb.Color{R: 56, G: 59, B: 44},
			FaceDetails: ref("Skyrim.esm", 0x03B521),
			BodyTint:    &pb.Color{R: 200},
			FaceMorphs:  make([]float32, FaceMorphCount),
			FaceParts:   []int32{1, -1, 1, 19},
			Tints:       []*pb.Tint{{Index: 44, Type: 6, Color: &pb.Color{R: 1}, Alpha: 1}},
		},
		BodyMorphs: []*pb.BodyMorph{{Name: "Breasts", Value: 750}, {Name: "Butt", Value: -10000},
			{Name: "Waist", Value: MaximumBodyMorphValue}},
		FaceSliders: []*pb.FaceSlider{{Name: "CME_EarUpDown", Value: -400}, {Name: "ECE_EarShape", Value: 3000},
			{Name: "NSK_LipThickness", Value: MaximumFaceSliderValue}},
	}
}

func TestAppearance(t *testing.T) {
	valid := validAppearance()
	valid.FaceMorphs[0] = math.MaxFloat32
	if err := Appearance(valid); err != nil {
		t.Fatal(err)
	}
	full := validAppearance()
	for len(full.HeadParts) < MaximumHeadParts {
		full.HeadParts = append(full.HeadParts,
			&pb.HeadPart{Form: ref("Mod.esp", uint32(len(full.HeadParts))), Type: 0xFFFFFFFF})
	}
	if err := Appearance(full); err != nil {
		t.Fatalf("%d head parts: %v", MaximumHeadParts, err)
	}
	full.BodyMorphs = nil
	for i := range MaximumBodyMorphs {
		name := fmt.Sprintf("%03d%s", i, strings.Repeat("~", MaximumBodyMorphNameBytes-3))
		full.BodyMorphs = append(full.BodyMorphs, &pb.BodyMorph{Name: name, Value: -MaximumBodyMorphValue})
	}
	if err := Appearance(full); err != nil {
		t.Fatalf("%d body morphs: %v", MaximumBodyMorphs, err)
	}
	full.BodyMorphs = nil
	if err := Appearance(full); err != nil {
		t.Fatalf("no body morphs: %v", err)
	}
	full.FaceSliders = nil
	for i := range MaximumFaceSliders {
		name := fmt.Sprintf("%03d%s", i, strings.Repeat("~", MaximumFaceSliderNameBytes-3))
		full.FaceSliders = append(full.FaceSliders, &pb.FaceSlider{Name: name, Value: -MaximumFaceSliderValue})
	}
	if err := Appearance(full); err != nil {
		t.Fatalf("%d face sliders: %v", MaximumFaceSliders, err)
	}
	full.FaceSliders = nil
	if err := Appearance(full); err != nil {
		t.Fatalf("no face sliders: %v", err)
	}
	cases := map[string]func(*pb.Appearance){
		"zero revision":          func(a *pb.Appearance) { a.Revision = 0 },
		"long name":              func(a *pb.Appearance) { a.Name = strings.Repeat("é", 65) },
		"control in name":        func(a *pb.Appearance) { a.Name = "a\x7f" },
		"level above 65535":      func(a *pb.Appearance) { a.Level = 65536 },
		"missing race":           func(a *pb.Appearance) { a.Race = nil },
		"weight above 100":       func(a *pb.Appearance) { a.Weight = 100.5 },
		"height below 0.25":      func(a *pb.Appearance) { a.Height = 0.2 },
		"NaN height":             func(a *pb.Appearance) { a.Height = float32(math.NaN()) },
		"too many head parts":    func(a *pb.Appearance) { a.HeadParts = make([]*pb.HeadPart, MaximumHeadParts+1) },
		"head part no form":      func(a *pb.Appearance) { a.HeadParts[0].Form = nil },
		"added part no form":     func(a *pb.Appearance) { a.HeadParts[1].Form = nil },
		"hair channel":           func(a *pb.Appearance) { a.HairColor.G = 256 },
		"missing body tint":      func(a *pb.Appearance) { a.BodyTint = nil },
		"18 face morphs":         func(a *pb.Appearance) { a.FaceMorphs = a.FaceMorphs[:18] },
		"infinite face morph":    func(a *pb.Appearance) { a.FaceMorphs[3] = float32(math.Inf(1)) },
		"3 face parts":           func(a *pb.Appearance) { a.FaceParts = a.FaceParts[:3] },
		"face part above 255":    func(a *pb.Appearance) { a.FaceParts[2] = 256 },
		"face part below -1":     func(a *pb.Appearance) { a.FaceParts[1] = math.MinInt32 },
		"too many tints":         func(a *pb.Appearance) { a.Tints = make([]*pb.Tint, 65) },
		"tint type":              func(a *pb.Appearance) { a.Tints[0].Type = 15 },
		"tint alpha":             func(a *pb.Appearance) { a.Tints[0].Alpha = 1.01 },
		"tint without color":     func(a *pb.Appearance) { a.Tints[0].Color = nil },
		"tint no texture":        func(a *pb.Appearance) { a.Tints[0].Texture = "" },
		"tint texture not dds":   func(a *pb.Appearance) { a.Tints[1].Texture = "Actors\\a.png" },
		"tint texture parent":    func(a *pb.Appearance) { a.Tints[1].Texture = `Actors\..\..\a.dds` },
		"tint texture drive":     func(a *pb.Appearance) { a.Tints[1].Texture = `C:\a.dds` },
		"tint texture rooted":    func(a *pb.Appearance) { a.Tints[1].Texture = "/a.dds" },
		"tint texture control":   func(a *pb.Appearance) { a.Tints[1].Texture = "a\x01.dds" },
		"tint texture long":      func(a *pb.Appearance) { a.Tints[1].Texture = strings.Repeat("a", 257) + ".dds" },
		"too many overlays":      func(a *pb.Appearance) { a.Overlays = make([]*pb.Overlay, MaximumOverlays+1) },
		"overlay area":           func(a *pb.Appearance) { a.Overlays[0].Area = 5 },
		"overlay no area":        func(a *pb.Appearance) { a.Overlays[0].Area = pb.OverlayArea_OVERLAY_AREA_UNSPECIFIED },
		"overlay no texture":     func(a *pb.Appearance) { a.Overlays[0].Texture = "" },
		"overlay texture":        func(a *pb.Appearance) { a.Overlays[0].Texture = "../a.dds" },
		"overlay no color":       func(a *pb.Appearance) { a.Overlays[0].Color = nil },
		"overlay alpha":          func(a *pb.Appearance) { a.Overlays[0].Alpha = float32(math.NaN()) },
		"overlay no glow":        func(a *pb.Appearance) { a.Overlays[0].GlowColor = nil },
		"overlay glow":           func(a *pb.Appearance) { a.Overlays[0].GlowStrength = 100.5 },
		"modded default race":    func(a *pb.Appearance) { a.DefaultRace = ref("Mod.esp", 1) },
		"default race no plugin": func(a *pb.Appearance) { a.DefaultRace.Plugin = "" },
		"face without race":      func(a *pb.Appearance) { a.DefaultRace = nil },
		"face too many parts": func(a *pb.Appearance) {
			a.DefaultFace.HeadParts = make([]*pb.HeadPart, MaximumDefaultFaceHeadParts+1)
		},
		"face part type":         func(a *pb.Appearance) { a.DefaultFace.HeadParts[1].Type = 7 },
		"face part repeats type": func(a *pb.Appearance) { a.DefaultFace.HeadParts[1].Type = 1 },
		"face part modded":       func(a *pb.Appearance) { a.DefaultFace.HeadParts[1].Form = ref("Mod.esp", 2) },
		"face part no form":      func(a *pb.Appearance) { a.DefaultFace.HeadParts[0].Form = nil },
		"face hair channel":      func(a *pb.Appearance) { a.DefaultFace.HairColor.B = 256 },
		"face details modded":    func(a *pb.Appearance) { a.DefaultFace.FaceDetails = ref("Mod.esp", 1) },
		"face no body tint":      func(a *pb.Appearance) { a.DefaultFace.BodyTint = nil },
		"face 20 morphs":         func(a *pb.Appearance) { a.DefaultFace.FaceMorphs = make([]float32, 20) },
		"face NaN morph":         func(a *pb.Appearance) { a.DefaultFace.FaceMorphs[0] = float32(math.NaN()) },
		"face 5 parts":           func(a *pb.Appearance) { a.DefaultFace.FaceParts = append(a.DefaultFace.FaceParts, 0) },
		"face preset above 255":  func(a *pb.Appearance) { a.DefaultFace.FaceParts[0] = 256 },
		"face too many tints":    func(a *pb.Appearance) { a.DefaultFace.Tints = make([]*pb.Tint, 17) },
		"face tint texture": func(a *pb.Appearance) {
			a.DefaultFace.Tints[0].Texture = `Actors\Character\Character Assets\TintMasks\SkinTone.dds`
		},
		"too many morphs": func(a *pb.Appearance) {
			a.BodyMorphs = nil
			for i := range MaximumBodyMorphs + 1 {
				a.BodyMorphs = append(a.BodyMorphs, &pb.BodyMorph{Name: fmt.Sprintf("Morph%03d", i), Value: 1})
			}
		},
		"empty morph name":    func(a *pb.Appearance) { a.BodyMorphs[0].Name = "" },
		"long morph name":     func(a *pb.Appearance) { a.BodyMorphs[0].Name = strings.Repeat("A", 65) },
		"control in morph":    func(a *pb.Appearance) { a.BodyMorphs[0].Name = "Breasts\n" },
		"non-ASCII in morph":  func(a *pb.Appearance) { a.BodyMorphs[0].Name = "Brüste" },
		"morphs out of order": func(a *pb.Appearance) { a.BodyMorphs[0].Name = "Zeta" },
		"morph repeated":      func(a *pb.Appearance) { a.BodyMorphs[1].Name = "Breasts" },
		"zero morph":          func(a *pb.Appearance) { a.BodyMorphs[1].Value = 0 },
		"morph above range":   func(a *pb.Appearance) { a.BodyMorphs[2].Value = MaximumBodyMorphValue + 1 },
		"morph below range":   func(a *pb.Appearance) { a.BodyMorphs[1].Value = -MaximumBodyMorphValue - 1 },
		"too many sliders": func(a *pb.Appearance) {
			a.FaceSliders = nil
			for i := range MaximumFaceSliders + 1 {
				a.FaceSliders = append(a.FaceSliders, &pb.FaceSlider{Name: fmt.Sprintf("Slider%03d", i), Value: 1})
			}
		},
		"empty slider name":    func(a *pb.Appearance) { a.FaceSliders[0].Name = "" },
		"long slider name":     func(a *pb.Appearance) { a.FaceSliders[0].Name = strings.Repeat("A", 65) },
		"control in slider":    func(a *pb.Appearance) { a.FaceSliders[0].Name = "CME_EarUpDown\t" },
		"sliders out of order": func(a *pb.Appearance) { a.FaceSliders[0].Name = "Zeta" },
		"slider repeated":      func(a *pb.Appearance) { a.FaceSliders[1].Name = "CME_EarUpDown" },
		"zero slider":          func(a *pb.Appearance) { a.FaceSliders[1].Value = 0 },
		"slider above range":   func(a *pb.Appearance) { a.FaceSliders[2].Value = MaximumFaceSliderValue + 1 },
		"slider below range":   func(a *pb.Appearance) { a.FaceSliders[0].Value = -MaximumFaceSliderValue - 1 },
		"face tint type":       func(a *pb.Appearance) { a.DefaultFace.Tints[0].Type = 15 },
		"face tint alpha":      func(a *pb.Appearance) { a.DefaultFace.Tints[0].Alpha = -0.1 },
	}
	for name, mutate := range cases {
		a := validAppearance()
		mutate(a)
		if Appearance(a) == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func weapon(weaponType uint32) *pb.Hand {
	return &pb.Hand{Kind: pb.HandKind_HAND_KIND_WEAPON, Form: ref("Skyrim.esm", 77936), WeaponType: weaponType}
}

func validEquipment() *pb.Equipment {
	return &pb.Equipment{
		Revision:  7,
		Armor:     []*pb.Armor{{Form: ref("Skyrim.esm", 77385), SlotMask: 4}, {Form: ref("Mod.esp", 1), SlotMask: 0xFFFFFFFF}},
		RightHand: weapon(1),
		LeftHand:  &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL},
		Ammo:      ref("Skyrim.esm", 118996),
		Shout:     ref("Skyrim.esm", 0x013E07),
		DefaultOutfit: &pb.DefaultOutfit{
			Armor: []*pb.Armor{{Form: ref("Dawnguard.esm", 1), SlotMask: 1}},
			Hands: []*pb.Hand{weapon(5), {Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 2)}},
			Ammo:  ref("Skyrim.esm", 3),
		},
	}
}

func TestEffects(t *testing.T) {
	valid := func() *pb.Effects {
		return &pb.Effects{Revision: 1, Effects: []*pb.ActiveEffect{
			{Effect: ref("Skyrim.esm", 0x1EA6A)}, {Effect: ref("Mod.esp", 0x801), Magnitude: 40}}}
	}
	if err := Effects(valid()); err != nil {
		t.Fatal(err)
	}
	if err := Effects(&pb.Effects{Revision: 1}); err != nil {
		t.Fatal("no effects rejected")
	}
	rejected := map[string]func(*pb.Effects){
		"zero revision":      func(e *pb.Effects) { e.Revision = 0 },
		"too many effects":   func(e *pb.Effects) { e.Effects = make([]*pb.ActiveEffect, MaximumEffects+1) },
		"missing effect":     func(e *pb.Effects) { e.Effects[0].Effect = nil },
		"invalid reference":  func(e *pb.Effects) { e.Effects[0].Effect = ref("", 1) },
		"duplicate effect":   func(e *pb.Effects) { e.Effects[1].Effect = ref("Skyrim.esm", 0x1EA6A) },
		"infinite magnitude": func(e *pb.Effects) { e.Effects[0].Magnitude = float32(math.Inf(1)) },
		"NaN magnitude":      func(e *pb.Effects) { e.Effects[0].Magnitude = float32(math.NaN()) },
		"huge magnitude":     func(e *pb.Effects) { e.Effects[0].Magnitude = -2e6 },
	}
	for name, mutate := range rejected {
		e := valid()
		mutate(e)
		if err := Effects(e); err == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func TestEquipment(t *testing.T) {
	if err := Equipment(validEquipment()); err != nil {
		t.Fatal(err)
	}
	accepted := map[string]func(*pb.Equipment){
		"empty hands":      func(e *pb.Equipment) { e.RightHand, e.LeftHand = nil, nil },
		"two-handed alone": func(e *pb.Equipment) { e.RightHand, e.LeftHand = weapon(7), nil },
		"left torch": func(e *pb.Equipment) {
			e.LeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 1)}
		},
		"no default outfit": func(e *pb.Equipment) { e.DefaultOutfit = nil },
		"spell with look": func(e *pb.Equipment) {
			e.LeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL, Form: ref("Mod.esp", 1),
				CastingArt: ref("Skyrim.esm", 2), CastingLight: ref("Skyrim.esm", 3)}
		},
		"right spell": func(e *pb.Equipment) { e.RightHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL} },
		"staff with enchantment and look": func(e *pb.Equipment) {
			e.LeftHand = weapon(StaffWeaponType)
			e.LeftHand.Enchantment = ref("Skyrim.esm", 0x10FCF6)
			e.LeftHand.CastingArt, e.LeftHand.CastingLight = ref("Skyrim.esm", 2), ref("Skyrim.esm", 3)
		},
		"staff with look only": func(e *pb.Equipment) {
			e.RightHand = weapon(StaffWeaponType)
			e.RightHand.CastingArt = ref("Mod.esp", 2)
		},
		"beast spells": func(e *pb.Equipment) {
			e.BeastRightHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL, Form: ref("Dawnguard.esm", 0x2DE)}
			e.BeastLeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL, CastingArt: ref("Skyrim.esm", 2)}
		},
		"beast armor": func(e *pb.Equipment) {
			e.BeastArmor = []*pb.Armor{{Form: ref("Dawnguard.esm", 0x11A84), SlotMask: 0x40}, {Form: ref("Mod.esp", 1), SlotMask: 1}}
		},
	}
	for name, mutate := range accepted {
		e := validEquipment()
		mutate(e)
		if err := Equipment(e); err != nil {
			t.Errorf("%s rejected", name)
		}
	}
	rejected := map[string]func(*pb.Equipment){
		"zero revision":   func(e *pb.Equipment) { e.Revision = 0 },
		"too much armor":  func(e *pb.Equipment) { e.Armor = make([]*pb.Armor, 33) },
		"zero slot mask":  func(e *pb.Equipment) { e.Armor[0].SlotMask = 0 },
		"duplicate armor": func(e *pb.Equipment) { e.Armor[1].Form = ref("Skyrim.esm", 77385) },
		"right torch": func(e *pb.Equipment) {
			e.RightHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 1)}
		},
		"spell with weapon type":  func(e *pb.Equipment) { e.LeftHand.WeaponType = 1 },
		"invalid spell":           func(e *pb.Equipment) { e.LeftHand.Form = ref("", 1) },
		"invalid casting art":     func(e *pb.Equipment) { e.LeftHand.CastingArt = ref("Skyrim.esm", 0x1000000) },
		"invalid casting light":   func(e *pb.Equipment) { e.LeftHand.CastingLight = ref("", 1) },
		"weapon with casting art": func(e *pb.Equipment) { e.RightHand.CastingArt = ref("Skyrim.esm", 1) },
		"weapon with enchantment": func(e *pb.Equipment) { e.RightHand.Enchantment = ref("Skyrim.esm", 1) },
		"spell with enchantment":  func(e *pb.Equipment) { e.LeftHand.Enchantment = ref("Skyrim.esm", 1) },
		"invalid staff enchantment": func(e *pb.Equipment) {
			e.RightHand = weapon(StaffWeaponType)
			e.RightHand.Enchantment = ref("", 1)
		},
		"invalid staff casting art": func(e *pb.Equipment) {
			e.RightHand = weapon(StaffWeaponType)
			e.RightHand.CastingArt = ref("Skyrim.esm", 0x1000000)
		},
		"torch with enchantment": func(e *pb.Equipment) {
			e.LeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 1),
				Enchantment: ref("Skyrim.esm", 2)}
		},
		"outfit staff with enchantment": func(e *pb.Equipment) {
			e.DefaultOutfit.Hands[0] = weapon(StaffWeaponType)
			e.DefaultOutfit.Hands[0].Enchantment = ref("Skyrim.esm", 1)
		},
		"torch with casting light": func(e *pb.Equipment) {
			e.LeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 1),
				CastingLight: ref("Skyrim.esm", 2)}
		},
		"outfit hand with casting art": func(e *pb.Equipment) { e.DefaultOutfit.Hands[0].CastingArt = ref("Skyrim.esm", 1) },
		"weapon without type":          func(e *pb.Equipment) { e.RightHand.WeaponType = 0 },
		"weapon type 10":               func(e *pb.Equipment) { e.RightHand.WeaponType = 10 },
		"left two-handed":              func(e *pb.Equipment) { e.LeftHand = weapon(6) },
		"two-handed with left":         func(e *pb.Equipment) { e.RightHand = weapon(9) },
		"unspecified hand":             func(e *pb.Equipment) { e.LeftHand = &pb.Hand{} },
		"modded outfit armor":          func(e *pb.Equipment) { e.DefaultOutfit.Armor[0].Form = ref("Mod.esp", 1) },
		"creation club outfit armor": func(e *pb.Equipment) {
			e.DefaultOutfit.Armor[0].Form = ref("ccBGSSSE052-BA_Iron.esl", 0x801)
		},
		"too much outfit armor":   func(e *pb.Equipment) { e.DefaultOutfit.Armor = make([]*pb.Armor, 9) },
		"duplicate outfit hand":   func(e *pb.Equipment) { e.DefaultOutfit.Hands[1] = weapon(5) },
		"outfit spell":            func(e *pb.Equipment) { e.DefaultOutfit.Hands[1] = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL} },
		"modded outfit ammo":      func(e *pb.Equipment) { e.DefaultOutfit.Ammo = ref("Mod.esp", 1) },
		"invalid ammo reference":  func(e *pb.Equipment) { e.Ammo = ref("", 1) },
		"invalid shout reference": func(e *pb.Equipment) { e.Shout = ref("", 1) },
		"beast weapon":            func(e *pb.Equipment) { e.BeastRightHand = weapon(1) },
		"beast torch": func(e *pb.Equipment) {
			e.BeastLeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_TORCH, Form: ref("Skyrim.esm", 1)}
		},
		"invalid beast spell": func(e *pb.Equipment) {
			e.BeastLeftHand = &pb.Hand{Kind: pb.HandKind_HAND_KIND_SPELL, Form: ref("", 1)}
		},
		"beast armor without slots": func(e *pb.Equipment) {
			e.BeastArmor = []*pb.Armor{{Form: ref("Dawnguard.esm", 0x11A84)}}
		},
		"duplicate beast armor": func(e *pb.Equipment) {
			piece := &pb.Armor{Form: ref("Dawnguard.esm", 0x11A84), SlotMask: 0x40}
			e.BeastArmor = []*pb.Armor{piece, piece}
		},
		"too much beast armor": func(e *pb.Equipment) {
			for i := range MaximumBeastArmor + 1 {
				e.BeastArmor = append(e.BeastArmor, &pb.Armor{Form: ref("Mod.esp", uint32(i+1)), SlotMask: 1})
			}
		},
	}
	for name, mutate := range rejected {
		e := validEquipment()
		mutate(e)
		if Equipment(e) == nil {
			t.Errorf("%s accepted", name)
		}
	}
}

func TestChat(t *testing.T) {
	send := func(text string, channel pb.ChatChannel) *pb.ChatSend {
		return &pb.ChatSend{Text: text, Channel: channel}
	}
	if text, err := Chat(send("  hello there ", pb.ChatChannel_CHAT_CHANNEL_NEARBY)); err != nil || text != "hello there" {
		t.Fatalf("got %q, %v", text, err)
	}
	for _, text := range []string{strings.Repeat("a", 512), strings.Repeat("é", 512), strings.Repeat("😀", 512)} {
		if _, err := Chat(send(text, pb.ChatChannel_CHAT_CHANNEL_GLOBAL)); err != nil {
			t.Errorf("text of %d characters, %d bytes rejected", utf8.RuneCountInString(text), len(text))
		}
	}
	for _, text := range []string{"", "   ", "tab\there", "line\nbreak", "bell\x07", strings.Repeat("a", 513),
		strings.Repeat("é", 513), "\xff"} {
		if _, err := Chat(send(text, pb.ChatChannel_CHAT_CHANNEL_GLOBAL)); err == nil {
			t.Errorf("%q accepted", text)
		}
	}
	if _, err := Chat(send("hi", pb.ChatChannel(4))); err == nil {
		t.Error("unknown channel accepted")
	}
	whisper := send("hi", pb.ChatChannel_CHAT_CHANNEL_WHISPER)
	if _, err := Chat(whisper); err == nil {
		t.Error("whisper without a recipient accepted")
	}
	whisper.Recipient = 7
	if text, err := Chat(whisper); err != nil || text != "hi" {
		t.Errorf("whisper: got %q, %v", text, err)
	}
	for _, channel := range []pb.ChatChannel{pb.ChatChannel_CHAT_CHANNEL_GLOBAL, pb.ChatChannel_CHAT_CHANNEL_NEARBY} {
		line := send("hi", channel)
		line.Recipient = 7
		if _, err := Chat(line); err == nil {
			t.Errorf("%v with a recipient accepted", channel)
		}
	}
}

func TestHello(t *testing.T) {
	token := make([]byte, SessionTokenBytes)
	for name, h := range map[string]*pb.Hello{
		"a new session":     {DisplayName: "Lydia"},
		"a resumed session": {DisplayName: "Lydia", SessionToken: token},
		"every class":       {DisplayName: "Ulfric_Storm_99"},
		"at the limit":      {DisplayName: strings.Repeat("a", MaximumDisplayNameBytes)},
		"at the minimum":    {DisplayName: "_a1"},
		"vanished players":  {DisplayName: "Lydia", Vanished: []uint64{2, 3}},
		"vanished at limit": {DisplayName: "Lydia", Vanished: sessions(MaximumVanished)},
	} {
		if err := Hello(h); err != nil {
			t.Errorf("%s rejected: %v", name, err)
		}
	}
	for name, h := range map[string]*pb.Hello{
		"no display name": {SessionToken: token},
		"a space":         {DisplayName: "Ulfric Stormclk"},
		"only a space":    {DisplayName: " "},
		"under the limit": {DisplayName: "Ly"},
		"punctuation":     {DisplayName: "Lydia-2"},
		"non-Latin":       {DisplayName: "Lydiä"},
		"control":         {DisplayName: "Ly\tdia"},
		"over the limit":  {DisplayName: strings.Repeat("a", MaximumDisplayNameBytes+1)},
		"invalid UTF-8":   {DisplayName: "\xff"},
		"short token":     {DisplayName: "Lydia", SessionToken: token[:31]},
		"long token":      {DisplayName: "Lydia", SessionToken: make([]byte, 33)},
		"vanished zero":   {DisplayName: "Lydia", Vanished: []uint64{2, 0}},
		"vanished many":   {DisplayName: "Lydia", Vanished: sessions(MaximumVanished + 1)},
	} {
		if Hello(h) == nil {
			t.Errorf("%s accepted", name)
		}
	}
	if DisplayNameKey("LyDia") != DisplayNameKey("lydia") || DisplayNameKey("Lydia") == DisplayNameKey("Lydia2") {
		t.Error("display name keys do not compare without case")
	}
}

func sessions(count int) []uint64 {
	result := make([]uint64, count)
	for i := range result {
		result[i] = uint64(i + 1)
	}
	return result
}

func TestVanish(t *testing.T) {
	vanish := func(session uint64) *pb.ClientMessage {
		return &pb.ClientMessage{Message: &pb.ClientMessage_Vanish{Vanish: &pb.Vanish{SessionId: session, Vanished: true}}}
	}
	if err := Message(vanish(7)); err != nil {
		t.Errorf("vanish rejected: %v", err)
	}
	if Message(vanish(0)) != ErrVanish {
		t.Error("vanish without a session accepted")
	}
}

func TestInspect(t *testing.T) {
	inspect := func(slot uint32) *pb.ClientMessage {
		return &pb.ClientMessage{Message: &pb.ClientMessage_Inspect{Inspect: &pb.Inspect{Slot: slot}}}
	}
	if err := Message(inspect(3)); err != nil {
		t.Errorf("inspect rejected: %v", err)
	}
	if Message(inspect(0)) != ErrInspect {
		t.Error("inspect without a slot accepted")
	}
}
