package admission

import (
	"net"
	"net/netip"
	"time"

	"github.com/pires/go-proxyproto"
)

// ProxyListener reads a PROXY protocol header (v1 or v2) from peers in trusted, so a TCP tunnel
// that cannot add X-Forwarded-For still names the player. The header is optional there, so an
// HTTP proxy on the same address keeps working; other peers sending one are refused.
func ProxyListener(inner net.Listener, trusted []netip.Prefix) net.Listener {
	return &proxyproto.Listener{
		Listener:          inner,
		ReadHeaderTimeout: 10 * time.Second,
		ConnPolicy: func(o proxyproto.ConnPolicyOptions) (proxyproto.Policy, error) {
			if peer, ok := o.Upstream.(*net.TCPAddr); ok && contains(trusted, peer.AddrPort().Addr().Unmap()) {
				// An HTTP request cannot begin with either header's signature, so an optional
				// header is unambiguous.
				return proxyproto.USE, nil
			}
			return proxyproto.REJECT, nil
		},
	}
}
