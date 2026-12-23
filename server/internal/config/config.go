package config

import (
	"errors"
	"fmt"
	"net/netip"
	"os"
	"strings"

	"github.com/BurntSushi/toml"

	"playerhub/server/internal/adminauth"
)

type Config struct {
	Listen              string   `toml:"listen"`
	AdminListen         string   `toml:"admin_listen"`
	AdminHosts          []string `toml:"admin_hosts"`
	AdminPasswordHash   string   `toml:"admin_password_hash"`
	TrustedProxies      []string `toml:"trusted_proxies"`
	RecordingsDirectory string   `toml:"recordings_directory"`
	AdminUIDirectory    string   `toml:"admin_ui_directory"`
	SendRateHz          float64  `toml:"send_rate_hz"`
	Limits              Limits   `toml:"limits"`
	Liveness            Liveness `toml:"liveness"`
	Interest            Interest `toml:"interest"`
	Budget              Budget   `toml:"budget"`
	Chat                Chat     `toml:"chat"`
	Trade               Trade    `toml:"trade"`
	Party               Party    `toml:"party"`
	Combat              Combat   `toml:"combat"`
	Enemies             Enemies  `toml:"enemies"`
	Sessions            Sessions `toml:"sessions"`
	Voice               Voice    `toml:"voice"`
	Metrics             Metrics  `toml:"metrics"`
}

type Metrics struct {
	Database      string  `toml:"database"`
	RetentionDays float64 `toml:"retention_days"`
}

type Voice struct {
	Enabled          bool    `toml:"enabled"`
	Listen           string  `toml:"listen"`
	PublicHost       string  `toml:"public_host"`
	PublicPort       int     `toml:"public_port"`
	Radius           float64 `toml:"radius"`
	PacketsPerSecond float64 `toml:"packets_per_second"`
	PacketBurst      float64 `toml:"packet_burst"`
}

type Sessions struct {
	Database     string  `toml:"database"`
	LifetimeDays float64 `toml:"lifetime_days"`
}

type Trade struct {
	RequestRadius float64 `toml:"request_radius"`
	KeepRadius    float64 `toml:"keep_radius"`
	InviteSeconds float64 `toml:"invite_seconds"`
}

type Party struct {
	InviteSeconds    float64 `toml:"invite_seconds"`
	ReconnectSeconds float64 `toml:"reconnect_seconds"`
}

// Combat is the hits players deal each other. A hit's shares are unitless, measured against a
// reference enemy's health in the attacker's world (specs/damage.md).
type Combat struct {
	// Whether party leaders may turn friendly fire on.
	PartyDamage bool `toml:"party_damage"`
	// The PvP curve: min(hit_cap, scale × pivot × (share / pivot)^exponent).
	PvPScale    float64 `toml:"pvp_scale"`
	PvPExponent float64 `toml:"pvp_exponent"`
	PvPPivot    float64 `toml:"pvp_pivot"`
	PvPHitCap   float64 `toml:"pvp_hit_cap"`
	// Game units between the players' last checkpoints, plus reach_speed × their latency.
	MeleeReach float64 `toml:"melee_reach"`
	ArrowReach float64 `toml:"arrow_reach"`
	SpellReach float64 `toml:"spell_reach"`
	ReachSpeed float64 `toml:"reach_speed"`
	// Melee covers swings and bashes.
	MeleeHitsPerSecond float64 `toml:"melee_hits_per_second"`
	MeleeHitBurst      float64 `toml:"melee_hit_burst"`
	ArrowHitsPerSecond float64 `toml:"arrow_hits_per_second"`
	ArrowHitBurst      float64 `toml:"arrow_hit_burst"`
	// Spells cover staves and shouts; a concentration spell sends a hit every half second.
	SpellHitsPerSecond float64 `toml:"spell_hits_per_second"`
	SpellHitBurst      float64 `toml:"spell_hit_burst"`
}

// Enemies is a party leader's enemies shared with the members near it (specs/shared-enemies.md). Its
// distance also bounds who sees a member's companions (specs/companions.md).
type Enemies struct {
	Enabled bool `toml:"enabled"`
	// Game units between two members in one worldspace; any distance in one interior.
	ShareDistance float64 `toml:"share_distance"`
}

type Chat struct {
	NearbyRadius float64 `toml:"nearby_radius"`
}

type Budget struct {
	Enabled                    bool    `toml:"enabled"`
	UplinkBytesPerSecond       float64 `toml:"uplink_bytes_per_second"`
	PerRecipientBytesPerSecond float64 `toml:"per_recipient_bytes_per_second"`
	EntersPerSecond            float64 `toml:"enters_per_second"`
}

type Interest struct {
	EnterRadius       float64 `toml:"enter_radius"`
	LeaveRadius       float64 `toml:"leave_radius"`
	MinDwellSeconds   float64 `toml:"min_dwell_seconds"`
	UpdateHz          float64 `toml:"update_hz"`
	MaxVisible        int     `toml:"max_visible"`
	MaxPosed          int     `toml:"max_posed"`
	CapHysteresis     float64 `toml:"cap_hysteresis"`
	NearDistance      float64 `toml:"near_distance"`
	FarRateHz         float64 `toml:"far_rate_hz"`
	MinimumViewRadius float64 `toml:"minimum_view_radius"`
}

type Limits struct {
	MessagesPerSecond             float64 `toml:"messages_per_second"`
	MessageBurst                  float64 `toml:"message_burst"`
	ActionsPerSecond              float64 `toml:"actions_per_second"`
	ActionBurst                   float64 `toml:"action_burst"`
	OrderedBacklog                int     `toml:"ordered_backlog"`
	HelloTimeoutSeconds           float64 `toml:"hello_timeout_seconds"`
	MaxPlayers                    int     `toml:"max_players"`
	MaxPlayersPerAddress          int     `toml:"max_players_per_address"`
	MaxPendingHellos              int     `toml:"max_pending_hellos"`
	MaxPendingHellosPerAddress    int     `toml:"max_pending_hellos_per_address"`
	NewSessionsPerAddressPerMonth float64 `toml:"new_sessions_per_address_per_month"`
}

type Liveness struct {
	PingIntervalSeconds float64 `toml:"ping_interval_seconds"`
	TimeoutSeconds      float64 `toml:"timeout_seconds"`
}

func Default() Config {
	return Config{
		Listen:              "0.0.0.0:14201",
		AdminListen:         "127.0.0.1:3001",
		RecordingsDirectory: "recordings",
		AdminUIDirectory:    "../admin-ui/dist",
		SendRateHz:          20,
		Limits: Limits{
			MessagesPerSecond:             120,
			MessageBurst:                  240,
			ActionsPerSecond:              10,
			ActionBurst:                   10,
			OrderedBacklog:                4096,
			HelloTimeoutSeconds:           5,
			MaxPlayers:                    100,
			MaxPlayersPerAddress:          3,
			MaxPendingHellos:              64,
			MaxPendingHellosPerAddress:    8,
			NewSessionsPerAddressPerMonth: 10,
		},
		Liveness: Liveness{PingIntervalSeconds: 5, TimeoutSeconds: 10},
		Interest: Interest{EnterRadius: 8192, LeaveRadius: 9830, MinDwellSeconds: 1, UpdateHz: 5, MaxVisible: 64,
			MaxPosed: 32, CapHysteresis: 1024, NearDistance: 4096, FarRateHz: 10, MinimumViewRadius: 1024},
		Budget:   Budget{UplinkBytesPerSecond: 6_250_000, EntersPerSecond: 20},
		Chat:     Chat{NearbyRadius: 8192},
		Trade:    Trade{RequestRadius: 400, KeepRadius: 1000, InviteSeconds: 30},
		Party:    Party{InviteSeconds: 30, ReconnectSeconds: 60},
		Sessions: Sessions{Database: "sessions.db", LifetimeDays: 30},
		Metrics:  Metrics{Database: "metrics.db", RetentionDays: 365},
		Voice: Voice{Enabled: true, Listen: "0.0.0.0:14201", Radius: 3072, PacketsPerSecond: 60,
			PacketBurst: 25},
		Combat: Combat{PartyDamage: true, PvPScale: 1, PvPExponent: 1, PvPPivot: 0.1, PvPHitCap: 1,
			MeleeReach: 400, ArrowReach: 10000, SpellReach: 10000, ReachSpeed: 800, MeleeHitsPerSecond: 4,
			MeleeHitBurst: 6, ArrowHitsPerSecond: 2, ArrowHitBurst: 3, SpellHitsPerSecond: 6, SpellHitBurst: 10},
		Enemies: Enemies{Enabled: true, ShareDistance: 12288},
	}
}

func Load(path string) (Config, error) {
	c := Default()
	if path != "" {
		data, err := os.ReadFile(path)
		if err != nil {
			return c, err
		}
		meta, err := toml.Decode(string(data), &c)
		if err != nil {
			return c, err
		}
		if undecoded := meta.Undecoded(); len(undecoded) > 0 {
			return c, fmt.Errorf("unknown configuration keys: %v", undecoded)
		}
	}
	return c, c.Validate()
}

func (c Config) Validate() error {
	switch {
	case c.AdminListen != "" && c.AdminListen == c.Listen:
		return errors.New("admin_listen must differ from listen")
	case c.SendRateHz < 1 || c.SendRateHz > 240:
		return errors.New("send_rate_hz must be within 1..240")
	case c.Limits.MessagesPerSecond <= 0 || c.Limits.MessageBurst < 1:
		return errors.New("limits.messages_per_second and message_burst must be positive")
	case c.Limits.ActionsPerSecond <= 0 || c.Limits.ActionBurst < 1:
		return errors.New("limits.actions_per_second and action_burst must be positive")
	case c.Limits.OrderedBacklog < 64:
		return errors.New("limits.ordered_backlog must be at least 64")
	case c.Limits.HelloTimeoutSeconds <= 0:
		return errors.New("limits.hello_timeout_seconds must be positive")
	case c.Limits.MaxPlayers < 0 || c.Limits.MaxPlayersPerAddress < 0 || c.Limits.MaxPendingHellosPerAddress < 0 ||
		c.Limits.NewSessionsPerAddressPerMonth < 0:
		return errors.New("limits.max_players, max_players_per_address, max_pending_hellos_per_address, and new_sessions_per_address_per_month must be >= 0")
	case c.Limits.MaxPendingHellos < 1:
		return errors.New("limits.max_pending_hellos must be at least 1")
	case c.Liveness.PingIntervalSeconds <= 0 || c.Liveness.TimeoutSeconds <= 0:
		return errors.New("liveness intervals must be positive")
	case c.Interest.EnterRadius <= 0 || c.Interest.LeaveRadius < c.Interest.EnterRadius:
		return errors.New("interest.enter_radius must be positive and at most interest.leave_radius")
	case c.Interest.MinDwellSeconds < 0 || c.Interest.UpdateHz < 0.5 || c.Interest.UpdateHz > 60:
		return errors.New("interest.min_dwell_seconds must be >= 0 and interest.update_hz within 0.5..60")
	case c.Interest.MaxVisible < 0 || c.Interest.MaxPosed < 0 || c.Interest.CapHysteresis < 0 ||
		c.Interest.NearDistance < 0 || c.Interest.FarRateHz < 0 || c.Interest.MinimumViewRadius < 0:
		return errors.New("interest.max_visible, max_posed, cap_hysteresis, near_distance, far_rate_hz, and minimum_view_radius must be >= 0")
	case c.Budget.Enabled && c.Budget.UplinkBytesPerSecond < 10_000:
		return errors.New("budget.uplink_bytes_per_second must be at least 10000 when the budget is enabled")
	case c.Budget.PerRecipientBytesPerSecond < 0 || c.Budget.EntersPerSecond < 0:
		return errors.New("budget.per_recipient_bytes_per_second and enters_per_second must be >= 0")
	case c.Chat.NearbyRadius <= 0:
		return errors.New("chat.nearby_radius must be positive")
	case c.Trade.RequestRadius <= 0 || c.Trade.KeepRadius < c.Trade.RequestRadius:
		return errors.New("trade.request_radius must be positive and at most trade.keep_radius")
	case c.Trade.InviteSeconds <= 0:
		return errors.New("trade.invite_seconds must be positive")
	case c.Party.InviteSeconds <= 0 || c.Party.ReconnectSeconds <= 0:
		return errors.New("party.invite_seconds and party.reconnect_seconds must be positive")
	case c.Combat.PvPScale <= 0 || c.Combat.PvPExponent <= 0 || c.Combat.PvPPivot <= 0 || c.Combat.PvPHitCap <= 0:
		return errors.New("combat.pvp_scale, pvp_exponent, pvp_pivot, and pvp_hit_cap must be positive")
	case c.Combat.PvPHitCap > 10:
		return errors.New("combat.pvp_hit_cap must be at most 10, the largest share a hit carries")
	case c.Combat.MeleeReach <= 0 || c.Combat.ArrowReach <= 0 || c.Combat.SpellReach <= 0 || c.Combat.ReachSpeed < 0:
		return errors.New("combat.melee_reach, arrow_reach, and spell_reach must be positive and combat.reach_speed >= 0")
	case c.Combat.MeleeHitsPerSecond <= 0 || c.Combat.MeleeHitBurst < 1 || c.Combat.ArrowHitsPerSecond <= 0 ||
		c.Combat.ArrowHitBurst < 1 || c.Combat.SpellHitsPerSecond <= 0 || c.Combat.SpellHitBurst < 1:
		return errors.New("combat hit rates must be positive and their bursts at least 1")
	case c.Enemies.ShareDistance <= 0:
		return errors.New("enemies.share_distance must be positive")
	case c.Sessions.LifetimeDays <= 0:
		return errors.New("sessions.lifetime_days must be positive")
	case c.Metrics.RetentionDays < 1:
		return errors.New("metrics.retention_days must be at least 1")
	case c.Voice.Enabled && c.Voice.Listen == "":
		return errors.New("voice.listen must name a UDP address when voice is enabled")
	case c.Voice.PublicPort < 0 || c.Voice.PublicPort > 65535:
		return errors.New("voice.public_port must be within 0..65535")
	case len(c.Voice.PublicHost) > 253 || strings.ContainsAny(c.Voice.PublicHost, "/ \t"):
		return errors.New("voice.public_host must be a host name or address without a port")
	case c.Voice.Radius < 100 || c.Voice.Radius > 65535:
		return errors.New("voice.radius must be within 100..65535")
	case c.Voice.PacketsPerSecond < 50 || c.Voice.PacketBurst < 1:
		return errors.New("voice.packets_per_second must be at least 50, a speaker's frame rate, and voice.packet_burst positive")
	}
	for _, host := range c.AdminHosts {
		if host == "" || strings.ContainsAny(host, ":/[] \t") {
			return fmt.Errorf("admin_hosts: %q is not a host name without a port", host)
		}
	}
	if c.AdminPasswordHash != "" {
		if _, err := adminauth.ParsePassword(c.AdminPasswordHash); err != nil {
			return fmt.Errorf("admin_password_hash: %w", err)
		}
	}
	_, err := c.TrustedProxyPrefixes()
	return err
}

func (c Config) AdminPassword() adminauth.Password {
	password, _ := adminauth.ParsePassword(c.AdminPasswordHash)
	return password
}

func (c Config) TrustedProxyPrefixes() ([]netip.Prefix, error) {
	prefixes := make([]netip.Prefix, 0, len(c.TrustedProxies))
	for _, proxy := range c.TrustedProxies {
		if address, err := netip.ParseAddr(proxy); err == nil {
			address = address.Unmap()
			prefixes = append(prefixes, netip.PrefixFrom(address, address.BitLen()))
			continue
		}
		prefix, err := netip.ParsePrefix(proxy)
		if err != nil {
			return nil, fmt.Errorf("trusted_proxies: %q is not an address or a CIDR prefix", proxy)
		}
		prefixes = append(prefixes, prefix.Masked())
	}
	return prefixes, nil
}
