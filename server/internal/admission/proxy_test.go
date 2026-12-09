package admission

import (
	"bytes"
	"io"
	"net"
	"net/http"
	"net/netip"
	"testing"

	"github.com/pires/go-proxyproto"
)

func TestProxyListener(t *testing.T) {
	player := &net.TCPAddr{IP: net.ParseIP("203.0.113.9"), Port: 5000}
	v1 := proxyproto.HeaderProxyFromAddrs(1, player, &net.TCPAddr{IP: net.ParseIP("127.0.0.1"), Port: 14201})
	v2 := proxyproto.HeaderProxyFromAddrs(2, player, &net.TCPAddr{IP: net.ParseIP("127.0.0.1"), Port: 14201})
	loopback := []netip.Prefix{netip.MustParsePrefix("127.0.0.1/32")}
	for _, tc := range []struct {
		name    string
		trusted []netip.Prefix
		header  *proxyproto.Header
		want    string
	}{
		{"v1 from a trusted peer", loopback, v1, "203.0.113.9"},
		{"v2 from a trusted peer", loopback, v2, "203.0.113.9"},
		{"no header from a trusted peer", loopback, nil, "127.0.0.1"},
		{"no header from another peer", nil, nil, "127.0.0.1"},
		{"header from another peer", nil, v2, ""},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if got := serveOne(t, tc.trusted, tc.header); got != tc.want {
				t.Errorf("got %q, want %q", got, tc.want)
			}
		})
	}
}

// serveOne sends one request through ProxyListener and returns the client address the handler
// saw, or "" if the request was refused.
func serveOne(t *testing.T, trusted []netip.Prefix, header *proxyproto.Header) string {
	inner, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	seen := make(chan string, 1)
	server := &http.Server{Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		seen <- ClientAddress(r, trusted).String()
	})}
	go server.Serve(ProxyListener(inner, trusted))
	defer server.Close()

	conn, err := net.Dial("tcp", inner.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	var request bytes.Buffer
	if header != nil {
		if _, err := header.WriteTo(&request); err != nil {
			t.Fatal(err)
		}
	}
	request.WriteString("GET / HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n")
	if _, err := conn.Write(request.Bytes()); err != nil {
		t.Fatal(err)
	}
	io.Copy(io.Discard, conn)
	select {
	case address := <-seen:
		return address
	default:
		return ""
	}
}
