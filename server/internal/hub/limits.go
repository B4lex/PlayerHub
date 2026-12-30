package hub

import "time"

const (
	chatMessagesPerWindow = 5
	chatWindowSeconds     = 5.0

	inspectsPerSecond = 2.0
	inspectBurst      = 5.0

	tradeRequestsPerSecond = 0.5
	tradeRequestBurst      = 3.0
	tradeOffersPerSecond   = 10.0
	tradeOfferBurst        = 20.0
	// Plugin queries share the offers' rate.
	tradePendingPluginQueries = 8

	partyRequestsPerSecond  = 0.5
	partyRequestBurst       = 3.0
	partyVitalsPerSecond    = 5.0
	partyVitalsBurst        = 10.0
	partySettingsPerSecond  = 5.0 // Above a client's most: each switch every 3 s, and the slider by hand.
	partySettingsBurst      = 10.0
	partyTeleportsPerSecond = 1.0
	partyTeleportBurst      = 3.0
	// The leader sends its environment every 5 s and on a change, at most once a second.
	partyEnvironmentPerSecond = 2.0
	partyEnvironmentBurst     = 5.0
	// One explosion can move several objects to a new stage at once.
	objectDestructionsPerSecond = 8.0
	objectDestructionBurst      = 16.0
	// A leader sends a member it meets every door and mechanism around it, at most 30 per second.
	mechanismStatesPerSecond = 50.0
	mechanismStateBurst      = 100.0
)

type chatThrottle struct {
	accepted []time.Time
}

func (c *chatThrottle) allow(now time.Time) bool {
	cutoff := now.Add(-time.Duration(chatWindowSeconds * float64(time.Second)))
	kept := c.accepted[:0]
	for _, t := range c.accepted {
		if t.After(cutoff) {
			kept = append(kept, t)
		}
	}
	c.accepted = kept
	if len(c.accepted) >= chatMessagesPerWindow {
		return false
	}
	c.accepted = append(c.accepted, now)
	return true
}
