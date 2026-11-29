package main

import (
	"context"
	"errors"
	"net"
	"testing"
	"time"
)

func TestIsLocalName(t *testing.T) {
	for h, want := range map[string]bool{
		"pix68k.local": true, "PIX68K.Local.": true, "a.b.local": true,
		"pix68k": false, "pix68k.lan": false, ".local": false, "local": false, "192.168.1.5": false,
	} {
		if got := isLocalName(h); got != want {
			t.Errorf("isLocalName(%q) = %v", h, got)
		}
	}
}

// 答える側の代わり: 問い合わせを受け、ID と質問を写して、圧縮した名前の A を返す
func fakeResponder(t *testing.T, ip net.IP, drop int) (*net.UDPConn, func()) {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	done := make(chan struct{})
	go func() {
		defer close(done)
		buf := make([]byte, 1500)
		for i := 0; ; i++ {
			n, from, err := c.ReadFromUDP(buf)
			if err != nil {
				return
			}
			if i < drop {
				continue
			}
			q := buf[:n]
			// ほかの名前の答え (無視されるはず)
			other := []byte{0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 5, 'o', 't', 'h', 'e', 'r', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 1, 0x80, 1, 0, 0, 0, 10, 0, 4, 10, 0, 0, 9}
			c.WriteToUDP(other, from)
			// ID の違う答え (無視されるはず)
			bad := append([]byte{q[0] ^ 0xFF, q[1]}, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0)
			bad = append(bad, q[12:len(q)-4]...)
			bad = append(bad, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4, 6, 6, 6, 6)
			c.WriteToUDP(bad, from)
			r := append([]byte{}, q[:2]...)
			r = append(r, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0)
			r = append(r, q[12:]...)                               // 質問
			r = append(r, 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4) // 名前は質問を指す
			r = append(r, ip.To4()...)
			c.WriteToUDP(r, from)
		}
	}()
	return c, func() { c.Close(); <-done }
}

func TestLookupMDNS(t *testing.T) {
	c, stop := fakeResponder(t, net.IPv4(192, 168, 1, 50), 1) // 1 回目は答えない (送り直す)
	defer stop()
	old, oldAccept := mdnsGroup, mdnsAccept
	mdnsGroup = c.LocalAddr().(*net.UDPAddr)
	mdnsAccept = func(from *net.UDPAddr) bool { return from.Port == mdnsGroup.Port }
	defer func() { mdnsGroup, mdnsAccept = old, oldAccept }()
	ip, err := lookupMDNS(context.Background(), "Pix68k.local", 3, 200*time.Millisecond)
	if err != nil || !ip.Equal(net.IPv4(192, 168, 1, 50)) {
		t.Fatalf("got %v %v", ip, err)
	}
	// 答えがなければ errMDNSNoAnswer
	c2, stop2 := fakeResponder(t, net.IPv4(1, 2, 3, 4), 100)
	defer stop2()
	mdnsGroup = c2.LocalAddr().(*net.UDPAddr)
	if _, err := lookupMDNS(context.Background(), "pix68k.local", 2, 50*time.Millisecond); err != errMDNSNoAnswer {
		t.Fatalf("got %v", err)
	}
}

func TestParseMDNSAnswer(t *testing.T) {
	// 壊れたもの、問い合わせ (QR=0)、RCODE があるものは読まない
	for _, m := range [][]byte{nil, {0, 0, 0x84}, {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0}, {0, 0, 0x84, 3, 0, 0, 0, 1, 0, 0, 0, 0}} {
		if parseMDNSAnswer(m, "pix68k.local") != nil {
			t.Errorf("parsed %v", m)
		}
	}
	// 圧縮の輪
	loop := []byte{0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0xC0, 12}
	if parseMDNSAnswer(loop, "pix68k.local") != nil {
		t.Error("loop")
	}
	if _, err := encodeName("a..local"); err == nil {
		t.Error("empty label")
	}
}

func TestMDNSAccept(t *testing.T) {
	if mdnsAccept(&net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 1234}) {
		t.Error("port other than 5353")
	}
	if mdnsAccept(&net.UDPAddr{IP: net.IPv4(203, 0, 113, 9), Port: 5353}) {
		t.Error("address outside the local networks")
	}
	if !mdnsAccept(&net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 5353}) {
		t.Error("loopback (local) from 5353")
	}
}

// .local は mDNS を先に引き、だめなら OS の答えのうち網の中のアドレスだけを使う
func TestResolveLocal(t *testing.T) {
	oldM, oldO, oldL, oldT := mdnsLookup, osLookup, onLink, osLookupTimeout
	defer func() { mdnsLookup, osLookup, onLink, osLookupTimeout = oldM, oldO, oldL, oldT }()
	defer resetLocalCache()
	onLink = func(ip net.IP) bool { return ip.To4() != nil && ip.To4()[0] == 192 }
	osCalled := false
	osLookup = func(ctx context.Context, host string) ([]net.IPAddr, error) {
		osCalled = true
		return []net.IPAddr{{IP: net.ParseIP("fe80::1")}, {IP: net.IPv4(10, 0, 0, 9)}, {IP: net.IPv4(192, 168, 1, 7)}}, nil
	}
	// mDNS で引ければ OS には尋ねない
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { return net.IPv4(192, 168, 1, 50), nil }
	if ip, err := resolveLocalFresh("pix68k.local"); err != nil || !ip.Equal(net.IPv4(192, 168, 1, 50)) || osCalled {
		t.Fatalf("mDNS: got %v %v (os called %v)", ip, err, osCalled)
	}
	// mDNS の答えが網の外なら使わず、OS に尋ねる
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { return net.IPv4(10, 0, 0, 5), nil }
	if ip, err := resolveLocalFresh("pix68k.local"); err != nil || !ip.Equal(net.IPv4(192, 168, 1, 7)) {
		t.Fatalf("mDNS off-link: got %v %v", ip, err)
	}
	// mDNS がだめなら OS。網の外 (10.0.0.9) と IPv6 は飛ばす
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { return nil, errMDNSNoAnswer }
	if ip, err := resolveLocalFresh("pix68k.local"); err != nil || !ip.Equal(net.IPv4(192, 168, 1, 7)) {
		t.Fatalf("OS: got %v %v", ip, err)
	}
	// OS の答えが網の外だけなら引けない
	osLookup = func(ctx context.Context, host string) ([]net.IPAddr, error) {
		return []net.IPAddr{{IP: net.IPv4(203, 0, 113, 5)}}, nil
	}
	if ip, err := resolveLocalFresh("pix68k.local"); err == nil {
		t.Fatalf("off-link: got %v", ip)
	}
	// OS が答えなければ osLookupTimeout で諦める
	osLookupTimeout = 50 * time.Millisecond
	osLookup = func(ctx context.Context, host string) ([]net.IPAddr, error) {
		<-ctx.Done()
		return nil, ctx.Err()
	}
	start := time.Now()
	_, err := resolveLocalFresh("pix68k.local")
	if !errors.Is(err, context.DeadlineExceeded) || time.Since(start) > 2*time.Second {
		t.Fatalf("timeout: got %v after %v", err, time.Since(start))
	}
	// dialContext も時間切れとして返す
	if _, err := dialContext(&net.Dialer{})(context.Background(), "tcp", "pix68k.local:80"); !errors.Is(err, context.DeadlineExceeded) {
		t.Fatalf("dial timeout: got %v", err)
	}
}

// dialContext は引いて確かめたアドレスへつなぐ (名前のまま OS に渡さない)
func TestDialContextLocal(t *testing.T) {
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go func() {
		if c, err := ln.Accept(); err == nil {
			c.Close()
		}
	}()
	oldM, oldO := mdnsLookup, osLookup
	defer func() { mdnsLookup, osLookup = oldM, oldO }()
	resetLocalCache()
	defer resetLocalCache()
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { return net.IPv4(127, 0, 0, 1), nil }
	osLookup = func(ctx context.Context, host string) ([]net.IPAddr, error) {
		t.Error("OS lookup must not be used")
		return nil, errMDNSNoAnswer
	}
	_, port, _ := net.SplitHostPort(ln.Addr().String())
	c, err := dialContext(&net.Dialer{Timeout: time.Second})(context.Background(), "tcp", net.JoinHostPort("pix68k.local", port))
	if err != nil {
		t.Fatal(err)
	}
	if got := c.RemoteAddr().String(); got != ln.Addr().String() {
		t.Errorf("dialed %s", got)
	}
	c.Close()

	resetLocalCache()
	// 取り消したら context.Canceled、時間切れなら context.DeadlineExceeded のまま返す (client.go が見分ける)
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) {
		<-ctx.Done()
		return nil, ctx.Err()
	}
	cctx, cancel := context.WithCancel(context.Background())
	cancel()
	if _, err := dialContext(&net.Dialer{})(cctx, "tcp", "pix68k.local:80"); !errors.Is(err, context.Canceled) {
		t.Errorf("canceled: got %v", err)
	}
	tctx, cancel2 := context.WithTimeout(context.Background(), 20*time.Millisecond)
	defer cancel2()
	if _, err := dialContext(&net.Dialer{})(tctx, "tcp", "pix68k.local:80"); !errors.Is(err, context.DeadlineExceeded) {
		t.Errorf("timeout: got %v", err)
	}
}

func resolveLocalFresh(host string) (net.IP, error) {
	resetLocalCache()
	return resolveLocal(context.Background(), host)
}

// 引けたアドレスは覚え、自前の mDNS で引けず OS で引けたら、以後は mDNS に尋ねない
func TestResolveLocalCache(t *testing.T) {
	oldM, oldO, oldL := mdnsLookup, osLookup, onLink
	defer func() { mdnsLookup, osLookup, onLink = oldM, oldO, oldL }()
	resetLocalCache()
	defer resetLocalCache()
	onLink = func(ip net.IP) bool { return ip.To4() != nil && ip.To4()[0] == 192 }
	nm, no := 0, 0
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { nm++; return nil, errMDNSNoAnswer }
	osLookup = func(ctx context.Context, host string) ([]net.IPAddr, error) {
		no++
		return []net.IPAddr{{IP: net.IPv4(192, 168, 1, 7)}}, nil
	}
	for i := 0; i < 3; i++ {
		if ip, err := resolveLocal(context.Background(), "Pix68k.local."); err != nil || !ip.Equal(net.IPv4(192, 168, 1, 7)) {
			t.Fatalf("got %v %v", ip, err)
		}
	}
	if nm != 1 || no != 1 {
		t.Fatalf("mDNS %d, OS %d (want 1, 1)", nm, no)
	}
	if _, err := resolveLocal(context.Background(), "other.local"); err != nil || nm != 1 || no != 2 {
		t.Fatalf("other: %v, mDNS %d, OS %d (want 1, 2)", err, nm, no)
	}
}

// つながらなければ覚えたアドレスを捨て、次の要求で引き直す (再起動でアドレスが変わったとき)
func TestDialContextForgetsOnFailure(t *testing.T) {
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	go func() {
		for {
			c, err := ln.Accept()
			if err != nil {
				return
			}
			c.Close()
		}
	}()
	_, port, _ := net.SplitHostPort(ln.Addr().String())
	oldM, oldL := mdnsLookup, onLink
	defer func() { mdnsLookup, onLink = oldM, oldL }()
	resetLocalCache()
	defer resetLocalCache()
	onLink = func(ip net.IP) bool { return ip.IsLoopback() }
	answer := net.IPv4(127, 0, 0, 2) // 誰も待っていないアドレス (古いアドレスの代わり)
	n := 0
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) { n++; return answer, nil }
	dial := dialContext(&net.Dialer{Timeout: time.Second})
	addr := net.JoinHostPort("pix68k.local", port)
	if c, err := dial(context.Background(), "tcp", addr); err == nil {
		c.Close()
		t.Skip("127.0.0.2 accepted a connection")
	}
	answer = net.IPv4(127, 0, 0, 1) // 再起動してアドレスが変わった
	c, err := dial(context.Background(), "tcp", addr)
	if err != nil {
		t.Fatalf("after forget: %v", err)
	}
	c.Close()
	// つながったアドレスは覚えている
	if c, err := dial(context.Background(), "tcp", addr); err != nil || n != 2 {
		t.Fatalf("cached: %v, lookups %d (want 2)", err, n)
	} else {
		c.Close()
	}
}
