package main

import (
	"context"
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"net"
	"strings"
	"sync"
	"time"
)

// <名前>.local を引く (#421)。まず mDNS の 1 回だけの問い合わせ (RFC 6762 の 5.1) を自分で送り、答えがなければ
// (送れないときも。macOS はローカルネットワークの許可がないと送れない) OS に頼む。OS を先にしないのは、CGO なしで
// ビルドした Linux 版が OS の mDNS (nss-mdns、avahi) を使えず、.local を DNS サーバに尋ねてしまうため (RFC 6762 の 3 章)。
// OS の答えも、自分のインタフェースの網の中の IPv4 アドレスだけを受ける。DNS サーバが .local に別の答えを返したときに、
// token を網の外の機械へ送らないため

var errMDNSNoAnswer = errors.New("mDNS: no answer")

// mdnsGroup は mDNS のマルチキャストの宛先。テストでは差し替える
var mdnsGroup = &net.UDPAddr{IP: net.IPv4(224, 0, 0, 251), Port: 5353}

// onLink は、ip が自分のインタフェースの網の中の IPv4 アドレスか。テストでは差し替える
var onLink = func(ip net.IP) bool {
	if ip.To4() == nil {
		return false
	}
	addrs, err := net.InterfaceAddrs()
	if err != nil {
		return false
	}
	for _, a := range addrs {
		if n, ok := a.(*net.IPNet); ok && n.IP.To4() != nil && n.Contains(ip) {
			return true
		}
	}
	return false
}

// mdnsAccept は、応答の送り元を受けてよいか。mDNS の応答は 5353 から送られ (RFC 6762 の 6 章)、unicast で届いた応答は
// 同じ網からのものだけを受ける (11 章)。ほかの網から偽の答えを送られて、token を別の機械に送らないため。テストでは差し替える
var mdnsAccept = func(from *net.UDPAddr) bool {
	return from != nil && from.Port == 5353 && onLink(from.IP)
}

// mdnsLookup と osLookup は名前を引く関数。テストでは差し替える
var (
	mdnsLookup = func(ctx context.Context, host string) (net.IP, error) {
		return lookupMDNS(ctx, host, 3, 700*time.Millisecond)
	}
	osLookup        = net.DefaultResolver.LookupIPAddr
	osLookupTimeout = time.Second // DNS サーバに届かないときに、長く待たないため
)

// dialContext は http.Transport の DialContext。.local の名前だけ、mDNS か OS で引いた網の中のアドレスへつなぐ
func dialContext(d *net.Dialer) func(ctx context.Context, network, addr string) (net.Conn, error) {
	return func(ctx context.Context, network, addr string) (net.Conn, error) {
		host, port, err := net.SplitHostPort(addr)
		if err != nil || !isLocalName(host) {
			return d.DialContext(ctx, network, addr)
		}
		ip, err := resolveLocal(ctx, host)
		if err != nil {
			// 取り消しと時間切れは種類を残して返す (client.go が見分ける)
			if errors.Is(err, context.Canceled) || errors.Is(err, context.DeadlineExceeded) {
				return nil, &net.OpError{Op: "dial", Net: network, Err: err}
			}
			return nil, &net.OpError{Op: "dial", Net: network, Err: &net.DNSError{Err: err.Error(), Name: host, IsNotFound: true}}
		}
		// 確かめたアドレスへつなぐ (名前のままにすると、もう一度引かれて確かめていないアドレスになりうる)
		c, err := d.DialContext(ctx, network, net.JoinHostPort(ip.String(), port))
		if err != nil {
			// つながらなければ覚えたアドレスを捨てる (再起動して DHCP でアドレスが変わったときに、次の要求で引き直す)
			forgetLocal(host)
		}
		return c, err
	}
}

// localCache は、1 つのコマンドの中で引いた .local のアドレスを覚える。口は要求ごとに接続を切るので、
// 覚えないと要求のたびに引き直し、自前の mDNS に答えが来ない環境 (firewall など) では毎回約 2 秒待つ。
// noMDNS は、自前の mDNS で引けず OS で引けたこと (以後は OS だけに尋ねる)
var localCache struct {
	sync.Mutex
	ip     map[string]net.IP
	noMDNS bool
}

func localKey(host string) string { return strings.TrimSuffix(strings.ToLower(host), ".") }

// forgetLocal は host の覚えたアドレスを捨てる (noMDNS は残す)
func forgetLocal(host string) {
	localCache.Lock()
	delete(localCache.ip, localKey(host))
	localCache.Unlock()
}

func resetLocalCache() {
	localCache.Lock()
	localCache.ip, localCache.noMDNS = nil, false
	localCache.Unlock()
}

// resolveLocal は .local の名前を mDNS で、だめなら OS で引く。どちらの答えも網の中の IPv4 アドレスだけ。
// 引けたアドレスはプロセスの中で覚える
func resolveLocal(ctx context.Context, host string) (net.IP, error) {
	key := localKey(host)
	localCache.Lock()
	cached, noMDNS := localCache.ip[key], localCache.noMDNS
	localCache.Unlock()
	if cached != nil {
		return cached, nil
	}
	ip, fromMDNS, err := resolveLocalOnce(ctx, host, noMDNS)
	if err != nil {
		return nil, err
	}
	localCache.Lock()
	if localCache.ip == nil {
		localCache.ip = map[string]net.IP{}
	}
	localCache.ip[key] = ip
	if !fromMDNS {
		localCache.noMDNS = true
	}
	localCache.Unlock()
	return ip, nil
}

func resolveLocalOnce(ctx context.Context, host string, skipMDNS bool) (net.IP, bool, error) {
	mErr := errors.New("mDNS: skipped (no answer earlier)")
	if !skipMDNS {
		var ip net.IP
		ip, mErr = mdnsLookup(ctx, host)
		if mErr == nil && !onLink(ip) {
			mErr = fmt.Errorf("mDNS: %v is not on this machine's networks", ip)
		}
		if mErr == nil {
			return ip, true, nil
		}
	}
	if ctx.Err() != nil {
		return nil, false, ctx.Err()
	}
	octx, cancel := context.WithTimeout(ctx, osLookupTimeout)
	defer cancel()
	ips, err := osLookup(octx, host)
	if err != nil {
		if octx.Err() != nil {
			// OS が osLookupTimeout までに答えなかった (DNS サーバに届かないなど)。時間切れとして返す
			return nil, false, fmt.Errorf("%v; OS lookup: %w", mErr, octx.Err())
		}
		return nil, false, fmt.Errorf("%v; OS lookup: %v", mErr, err)
	}
	for _, a := range ips {
		if onLink(a.IP) {
			return a.IP, false, nil
		}
	}
	return nil, false, fmt.Errorf("%v; OS lookup: no address on this machine's networks (got %v)", mErr, ips)
}

func isLocalName(host string) bool {
	h := strings.TrimSuffix(strings.ToLower(host), ".")
	return strings.HasSuffix(h, ".local") && len(h) > len(".local") && net.ParseIP(h) == nil
}

// lookupMDNS は name の A を 224.0.0.251:5353 に尋ねる (送り元の口は 5353 でないので、答える側は送り元へ unicast で返す)。
// tries 回、wait ずつ待つ
func lookupMDNS(ctx context.Context, name string, tries int, wait time.Duration) (net.IP, error) {
	var idb [2]byte
	if _, err := rand.Read(idb[:]); err != nil {
		return nil, err
	}
	id := binary.BigEndian.Uint16(idb[:]) | 1 // 0 でない値 (legacy の答えに写される)
	q, err := buildMDNSQuery(name, id)
	if err != nil {
		return nil, err
	}
	conn, err := net.ListenUDP("udp4", nil)
	if err != nil {
		return nil, err
	}
	defer conn.Close()
	buf := make([]byte, 9000)
	for i := 0; i < tries; i++ {
		if _, err := conn.WriteToUDP(q, mdnsGroup); err != nil {
			return nil, err
		}
		deadline := time.Now().Add(wait)
		if d, ok := ctx.Deadline(); ok && d.Before(deadline) {
			deadline = d
		}
		conn.SetReadDeadline(deadline)
		for {
			n, from, err := conn.ReadFromUDP(buf)
			if err != nil {
				break // 時間切れ: 送り直す
			}
			if !mdnsAccept(from) || n < 2 || binary.BigEndian.Uint16(buf) != id {
				continue
			}
			if ip := parseMDNSAnswer(buf[:n], name); ip != nil {
				return ip, nil
			}
		}
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
	}
	return nil, errMDNSNoAnswer
}

// 問い合わせ: ID は id (legacy の答えに写されるので、答えを見分けるのに使う)、質問 1 つ (name の A、IN)
func buildMDNSQuery(name string, id uint16) ([]byte, error) {
	b := []byte{byte(id >> 8), byte(id), 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}
	w, err := encodeName(name)
	if err != nil {
		return nil, err
	}
	b = append(b, w...)
	return append(b, 0, 1, 0, 1), nil
}

func encodeName(name string) ([]byte, error) {
	name = strings.TrimSuffix(name, ".")
	var b []byte
	for _, l := range strings.Split(name, ".") {
		if len(l) == 0 || len(l) > 63 {
			return nil, errors.New("mDNS: bad name " + name)
		}
		b = append(b, byte(len(l)))
		b = append(b, l...)
	}
	if len(b)+1 > 255 {
		return nil, errors.New("mDNS: name too long")
	}
	return append(b, 0), nil
}

// 応答の Answer と Additional から name の A を探す (なければ nil)
func parseMDNSAnswer(m []byte, name string) net.IP {
	if len(m) < 12 || m[2]&0x80 == 0 || m[3]&0x0F != 0 {
		return nil
	}
	want := strings.ToLower(strings.TrimSuffix(name, "."))
	qd := int(binary.BigEndian.Uint16(m[4:]))
	rr := int(binary.BigEndian.Uint16(m[6:])) + int(binary.BigEndian.Uint16(m[8:])) + int(binary.BigEndian.Uint16(m[10:]))
	pos := 12
	for i := 0; i < qd; i++ {
		_, p, ok := readDNSName(m, pos)
		if !ok || p+4 > len(m) {
			return nil
		}
		pos = p + 4
	}
	for i := 0; i < rr; i++ {
		n, p, ok := readDNSName(m, pos)
		if !ok || p+10 > len(m) {
			return nil
		}
		typ := binary.BigEndian.Uint16(m[p:])
		cls := binary.BigEndian.Uint16(m[p+2:]) & 0x7FFF
		rdlen := int(binary.BigEndian.Uint16(m[p+8:]))
		rd := p + 10
		if rd+rdlen > len(m) {
			return nil
		}
		if typ == 1 && cls == 1 && rdlen == 4 && strings.ToLower(n) == want {
			return net.IPv4(m[rd], m[rd+1], m[rd+2], m[rd+3])
		}
		pos = rd + rdlen
	}
	return nil
}

// 名前を "a.b.local" の形で読む (圧縮を戻す)。次の位置を返す
func readDNSName(m []byte, pos int) (string, int, bool) {
	var labels []string
	next := -1
	for hops := 0; hops < 128; hops++ {
		if pos >= len(m) {
			return "", 0, false
		}
		c := int(m[pos])
		switch {
		case c == 0:
			if next < 0 {
				next = pos + 1
			}
			return strings.Join(labels, "."), next, true
		case c&0xC0 == 0xC0:
			if pos+1 >= len(m) {
				return "", 0, false
			}
			to := (c&0x3F)<<8 | int(m[pos+1])
			if to >= pos {
				return "", 0, false
			}
			if next < 0 {
				next = pos + 2
			}
			pos = to
		case c&0xC0 != 0:
			return "", 0, false
		default:
			if pos+1+c > len(m) {
				return "", 0, false
			}
			labels = append(labels, string(m[pos+1:pos+1+c]))
			pos += 1 + c
		}
	}
	return "", 0, false
}
