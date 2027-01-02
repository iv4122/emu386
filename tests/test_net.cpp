// Plays a guest against the router in core/net/nat.cpp: address, names, ping, UDP and TCP, with real servers in this program.
// Some frames are lost on purpose, and every checksum is looked at. No Internet needed.
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <netinet/in.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "net/nat.h"

using namespace emu;
using Bytes = std::vector<uint8_t>;

namespace {

constexpr uint32_t kRouter = 0x0A000202, kDns = 0x0A000203, kMe = 0x0A00020F;
constexpr uint8_t kMac[6] = {2, 0x38, 0x36, 0, 0, 15};
enum : uint8_t { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

int failed = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok   " : "FAIL ", what.c_str());
    failed += !ok;
}

uint32_t get16(const uint8_t* p) { return uint32_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) { return get16(p) << 16 | get16(p + 2); }
void add16(Bytes& b, uint32_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
void add32(Bytes& b, uint32_t v) { add16(b, v >> 16); add16(b, v); }
uint32_t ones(const uint8_t* p, size_t n, uint32_t s = 0) {
    for (size_t k = 0; k < n; k++) s += uint32_t(p[k]) << (k & 1 ? 0 : 8);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return s;
}
uint32_t pseudo(uint32_t from, uint32_t to, uint32_t protocol, size_t size) {
    Bytes b;
    add32(b, from); add32(b, to); add32(b, protocol); add32(b, uint32_t(size));
    return ones(b.data(), b.size());
}
uint8_t pattern(size_t n) { return uint8_t((n * 2654435761u) >> 13); }

// --- the servers

int listen_on(int type, uint16_t& port) {
    const int fd = socket(AF_INET, type, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof a;
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) || (type == SOCK_STREAM && listen(fd, 64)) || getsockname(fd, reinterpret_cast<sockaddr*>(&a), &size)) { std::perror("server"); std::exit(2); }
    port = ntohs(a.sin_port);
    return fd;
}

// The first byte says what to do: E echo until the end, G give 300000 bytes and close, S swallow all slowly and give the number, R reset.
void serve(int fd) {
    char what = 0;
    if (recv(fd, &what, 1, 0) != 1) { close(fd); return; }
    uint8_t data[4096];
    ssize_t n;
    if (what == 'E') {
        while ((n = recv(fd, data, sizeof data, 0)) > 0) if (send(fd, data, size_t(n), MSG_NOSIGNAL) != n) break;
    } else if (what == 'G') {
        for (size_t at = 0; at < 300000;) {
            const size_t part = std::min<size_t>(sizeof data, 300000 - at);
            for (size_t k = 0; k < part; k++) data[k] = pattern(at + k);
            if (send(fd, data, part, MSG_NOSIGNAL) <= 0) break;
            at += part;
        }
    } else if (what == 'S') {
        uint32_t total = 0, wrong = 0;
        while ((n = recv(fd, data, sizeof data, 0)) > 0) {
            for (ssize_t k = 0; k < n; k++) wrong += data[k] != pattern(total + size_t(k));
            total += uint32_t(n);
            if (total % 7 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const std::string answer = std::to_string(total) + " " + std::to_string(wrong);
        send(fd, answer.data(), answer.size(), MSG_NOSIGNAL);
    } else if (what == 'R') {
        const linger now{1, 0};
        setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
    }
    close(fd);
}

// --- the guest

struct Connection {
    uint16_t port = 0, remote = 0;
    uint32_t next = 0, acked = 0, start = 0, expected = 0, peer_window = 0;
    bool open = false, reset = false, ended = false, closed = false;  // ended: the other side is done. closed: our end was confirmed
    uint16_t window = 8192;
    Bytes out, in;
    bool finish = false;  // close after everything was sent
    uint64_t again = 0;
};

struct Guest {
    explicit Guest(Nat::Options o = {true}) : options(o) {}
    std::mt19937 rng{7};
    uint32_t loss = 0;  // of 1000 frames, in both directions
    bool full = false;
    uint64_t now = 0;
    size_t frames = 0, bad = 0;
    uint8_t router_mac[6] = {};
    std::map<uint16_t, Connection> connections;
    std::vector<Bytes> icmp, arp;
    std::vector<std::pair<uint16_t, Bytes>> udp;  // from which port
    std::map<uint32_t, Bytes> parts;
    const Nat::Options options;
    Nat nat{options, [this](const uint8_t* f, size_t n) { return receive(f, n); }};

    bool lost() { return rng() % 1000 < loss; }
    void transmit(uint16_t type, const Bytes& payload, bool everybody = false) {
        Bytes f(14);
        std::memset(&f[0], 0xFF, 6);
        if (!everybody) std::memcpy(&f[0], router_mac, 6);
        std::memcpy(&f[6], kMac, 6);
        f[12] = uint8_t(type >> 8); f[13] = uint8_t(type);
        f.insert(f.end(), payload.begin(), payload.end());
        f.resize(std::max<size_t>(f.size(), 60));
        if (!lost()) nat.frame(f.data(), f.size(), now);
    }
    void send_ip(uint32_t to, uint8_t protocol, const Bytes& payload, uint32_t from = kMe) {
        Bytes p{0x45, 0};
        add16(p, uint32_t(20 + payload.size()));
        add32(p, 0);
        p.push_back(64); p.push_back(protocol);
        add16(p, 0);
        add32(p, from); add32(p, to);
        const uint32_t c = ~ones(p.data(), 20);
        p[10] = uint8_t(c >> 8); p[11] = uint8_t(c);
        p.insert(p.end(), payload.begin(), payload.end());
        transmit(0x0800, p);
    }
    void send_udp(uint32_t to, uint16_t from_port, uint16_t port, const Bytes& data, uint32_t from = kMe) {
        Bytes p;
        add16(p, from_port); add16(p, port); add16(p, uint32_t(8 + data.size())); add16(p, 0);
        p.insert(p.end(), data.begin(), data.end());
        send_ip(to, 17, p, from);
    }
    void send_tcp(Connection& c, uint8_t flags, uint32_t sequence, const Bytes& data = {}) {
        Bytes p;
        add16(p, c.port); add16(p, c.remote); add32(p, sequence); add32(p, flags & ACK ? c.expected : 0);
        p.push_back(flags & SYN ? 0x60 : 0x50); p.push_back(flags);
        add16(p, c.window); add32(p, 0);
        if (flags & SYN) { add16(p, 0x0204); add16(p, 1460); }
        p.insert(p.end(), data.begin(), data.end());
        const uint32_t s = ~ones(p.data(), p.size(), pseudo(kMe, kRouter, 6, p.size()));
        p[16] = uint8_t(s >> 8); p[17] = uint8_t(s);
        send_ip(kRouter, 6, p);
    }

    bool receive(const uint8_t* f, size_t n) {
        if (full) return false;
        if (lost()) return true;
        frames++;
        const Bytes p(f + 14, f + n);
        if (n > 1514) bad++;
        std::memcpy(router_mac, f + 6, 6);
        if (get16(f + 12) == 0x0806) { arp.push_back(p); return true; }
        if (get16(f + 12) != 0x0800 || p.size() < 20 || p[0] != 0x45 || get16(&p[2]) != p.size() || ones(p.data(), 20) != 0xFFFF) { bad++; return true; }
        const uint32_t from = get32(&p[12]), to = get32(&p[16]), place = get16(&p[6]);
        if (to != kMe && to != 0xFFFFFFFF) bad++;
        Bytes all(p.begin() + 20, p.end());
        if (place & 0x3FFF) {  // a part. They arrive in order here
            Bytes& b = parts[get16(&p[4])];
            if (b.size() != (place & 0x1FFF) * 8) { bad++; return true; }
            b.insert(b.end(), all.begin(), all.end());
            if (place & 0x2000) return true;
            all = b;
            parts.erase(get16(&p[4]));
        }
        if (p[9] == 1) { if (ones(all.data(), all.size()) != 0xFFFF) bad++; icmp.push_back(all); return true; }
        if (ones(all.data(), all.size(), pseudo(from, to, p[9], all.size())) != 0xFFFF) { bad++; return true; }
        if (p[9] == 17) udp.emplace_back(uint16_t(get16(&all[0])), Bytes(all.begin() + 8, all.end()));
        if (p[9] == 6) tcp(all);
        return true;
    }

    std::vector<std::function<void()>> later;  // the card does not answer inside of a delivery either
    void tcp(const Bytes& p) {
        const auto it = connections.find(uint16_t(get16(&p[2])));
        if (it == connections.end() || it->second.remote != get16(&p[0])) { bad++; return; }
        Connection& c = it->second;
        const uint8_t flags = p[13];
        const uint32_t sequence = get32(&p[4]), ack = get32(&p[8]);
        const size_t head = (p[12] >> 4) * 4u;
        if (flags & RST) {  // after the end it has no meaning. If only the confirmation of our end was lost, the router has forgotten all by now
            if (c.ended && c.finish && c.out.empty()) c.closed = true;
            c.reset = !(c.ended && c.closed);
            return;
        }
        if (flags & SYN) {
            if (ack != c.start + 1) { bad++; return; }
            if (!c.open) { c.expected = sequence + 1; c.acked = c.next = ack; c.open = true; }
        } else if (!c.open) return;  // its first answer was lost
        c.peer_window = get16(&p[14]);
        if (ack - c.acked <= c.out.size() + 1) {
            const size_t bytes = std::min<size_t>(ack - c.acked, c.out.size());
            if (ack - c.acked > c.out.size()) c.closed = true;
            c.out.erase(c.out.begin(), c.out.begin() + std::ptrdiff_t(bytes));
            c.acked += uint32_t(bytes);
            if (int32_t(c.next - c.acked) < 0) c.next = c.acked;
        }
        const size_t size = p.size() - head;
        if (size > c.window && c.window) bad++;
        if (sequence == c.expected && !(flags & SYN) && size <= c.window) {
            c.in.insert(c.in.end(), p.begin() + std::ptrdiff_t(head), p.end());
            c.expected += uint32_t(size);
            if (flags & FIN) { c.expected++; c.ended = true; }
        }
        if (size || flags & (SYN | FIN)) later.push_back([this, &c] { send_tcp(c, ACK, c.next + c.closed); });
    }

    Connection& connect(uint16_t port, uint16_t remote, const Bytes& data, bool finish, uint16_t window = 8192) {
        Connection& c = connections[port];
        c = Connection{};
        c.port = port; c.remote = remote; c.out = data; c.finish = finish; c.window = window;
        c.start = rng();
        send_tcp(c, SYN, c.start);
        c.again = now + 300000000;
        return c;
    }
    void step() {
        now += 1000000;
        nat.poll(now);
        for (auto& [port, c] : connections) {
            if (c.reset) continue;
            if (now > c.again) {  // once more from the last confirmed byte
                c.again = now + 300000000;
                if (!c.open) { send_tcp(c, SYN, c.start); continue; }
                c.next = c.acked;
            }
            if (!c.open || c.closed) continue;
            for (;;) {
                const size_t at = c.next - c.acked;
                if (at >= c.out.size() || at >= c.peer_window) break;
                const size_t size = std::min<size_t>({c.out.size() - at, c.peer_window - at, 1 + rng() % 1460});
                const uint32_t sequence = c.next;
                send_tcp(c, ACK | PSH, sequence, Bytes(c.out.begin() + std::ptrdiff_t(at), c.out.begin() + std::ptrdiff_t(at + size)));
                if (c.reset) break;
                if (c.next == sequence) c.next += uint32_t(size);  // else the answer was here at once
            }
            if (c.finish && c.next - c.acked == c.out.size() && (c.out.empty() || now + 1000000 > c.again)) send_tcp(c, FIN | ACK, c.next);
        }
        auto work = std::move(later);
        later.clear();
        for (auto& w : work) w();
    }
    bool until(const std::function<bool()>& done, int steps = 60000) {
        // The guest's time runs faster than the real one. Not so much while nothing comes: on a busy computer the servers take a while
        size_t seen = frames;
        for (int n = 0, quiet = 0; n < steps; n++) {
            if (done()) return true;
            step();
            quiet = frames == seen ? quiet + 1 : 0;
            seen = frames;
            if (quiet > 100 || n % 4 == 0) std::this_thread::sleep_for(std::chrono::microseconds(quiet > 100 ? 250 : 100));
        }
        return done();
    }
};

Bytes question(const std::string& name, uint16_t type) {
    Bytes q{0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    for (size_t at = 0; at < name.size();) {
        const size_t end = std::min(name.find('.', at), name.size());
        q.push_back(uint8_t(end - at));
        q.insert(q.end(), name.begin() + std::ptrdiff_t(at), name.begin() + std::ptrdiff_t(end));
        at = end + 1;
    }
    q.push_back(0);
    add16(q, type); add16(q, 1);
    return q;
}
Bytes dhcp(uint8_t kind, uint32_t wanted) {
    Bytes d(236);
    d[0] = 1; d[1] = 1; d[2] = 6; d[4] = 0x77;
    std::memcpy(&d[28], kMac, 6);
    add32(d, 0x63825363);
    d.insert(d.end(), {53, 1, kind});
    if (wanted) { d.insert(d.end(), {50, 4}); add32(d, wanted); }
    d.push_back(255);
    return d;
}
Bytes numbers(char what, size_t size) {
    Bytes b{uint8_t(what)};
    for (size_t n = 0; n < size; n++) b.push_back(pattern(n));
    return b;
}
bool same(const Bytes& b, size_t size) {
    if (b.size() != size) return false;
    for (size_t n = 0; n < size; n++) if (b[n] != pattern(n)) return false;
    return true;
}

}  // namespace

int main() {
    uint16_t tcp_port, udp_port, no_port;
    const int server = listen_on(SOCK_STREAM, tcp_port), echo = listen_on(SOCK_DGRAM, udp_port);
    close(listen_on(SOCK_STREAM, no_port));
    std::thread([server] { for (;;) if (const int fd = accept(server, nullptr, nullptr); fd >= 0) std::thread(serve, fd).detach(); }).detach();
    std::thread([echo] {  // sends everything back twice as long
        for (static uint8_t data[65536];;) {
            sockaddr_in from{};
            socklen_t size = sizeof from;
            const ssize_t n = recvfrom(echo, data, 30000, 0, reinterpret_cast<sockaddr*>(&from), &size);
            if (n < 0) return;
            std::memcpy(data + n, data, size_t(n));
            sendto(echo, data, size_t(2 * n), 0, reinterpret_cast<sockaddr*>(&from), size);
        }
    }).detach();

    Guest g;
    // address
    g.send_udp(0xFFFFFFFF, 68, 67, dhcp(1, 0), 0);
    check(g.udp.size() == 1 && g.udp[0].first == 67 && get32(&g.udp[0].second[16]) == kMe && g.udp[0].second[242] == 2 && g.udp[0].second[4] == 0x77, "DHCP offers 10.0.2.15");
    g.send_udp(0xFFFFFFFF, 68, 67, dhcp(3, kMe), 0);
    check(g.udp.size() == 2 && get32(&g.udp[1].second[16]) == kMe && g.udp[1].second[242] == 5, "DHCP gives it");
    g.send_udp(0xFFFFFFFF, 68, 67, dhcp(3, 0xC0A80005), 0);
    check(g.udp.size() == 3 && get32(&g.udp[2].second[16]) == 0 && g.udp[2].second[242] == 6, "DHCP refuses an address of another network");

    const auto ask_mac = [&](uint32_t whose) {
        g.arp.clear();
        Bytes a{0, 1, 8, 0, 6, 4, 0, 1};
        a.insert(a.end(), kMac, kMac + 6);
        add32(a, kMe); add16(a, 0); add32(a, 0); add32(a, whose);
        g.transmit(0x0806, a, true);
        return g.arp.size();
    };
    check(ask_mac(kRouter) == 1 && get32(&g.arp[0][14]) == kRouter && std::memcmp(&g.arp[0][8], g.router_mac, 6) == 0 && std::memcmp(&g.arp[0][18], kMac, 6) == 0, "ARP knows the router");
    check(ask_mac(kDns) == 1 && ask_mac(kMe) == 0 && ask_mac(0x0A000263) == 0, "ARP is silent for our own address and for nobody");
    const size_t heard = g.udp.size();
    g.nat.announce();
    check(g.udp.size() == heard + 1 && g.udp.back().first == 9 && !g.nat.busy(), "the network is not silent while nothing happens");

    Bytes ping{8, 0, 0, 0, 0x55, 0x66, 0, 1, 'h', 'e', 'l', 'l', 'o'};
    const uint32_t c = ~ones(ping.data(), ping.size());
    ping[2] = uint8_t(c >> 8); ping[3] = uint8_t(c);
    g.send_ip(kRouter, 1, ping);
    check(g.icmp.size() == 1 && g.icmp[0][0] == 0 && std::equal(ping.begin() + 4, ping.end(), g.icmp[0].begin() + 4, g.icmp[0].end()), "the router answers a ping");

    // names
    const auto ask = [&](const std::string& name, uint16_t type) {
        g.udp.clear();
        g.send_udp(kDns, 1030, 53, question(name, type));
        g.until([&] { return !g.udp.empty(); });
        return g.udp.empty() ? Bytes(12) : g.udp[0].second;
    };
    Bytes a = ask("localhost", 1);
    check(a[0] == 0x12 && a[1] == 0x34 && a[2] & 0x80 && (a[3] & 15) == 0 && get16(&a[6]) >= 1 && get32(&a[a.size() - 4]) == 0x7F000001, "DNS finds localhost");
    a = ask("localhost", 28);
    check(a[2] & 0x80 && (a[3] & 15) == 0 && get16(&a[6]) == 0, "DNS has no IPv6 addresses");
    a = ask("no-such-name.invalid", 1);
    check(a[2] & 0x80 && (a[3] & 15) >= 2 && get16(&a[6]) == 0, "DNS reports an unknown name");
    for (size_t cut = 0; cut < 40; cut++) {  // broken questions must do nothing bad
        Bytes q = question("www.example.invalid", 28);
        q.resize(std::min(cut, q.size()));
        g.send_udp(kDns, 1031, 53, q);
        q = question("www.example.invalid", 28);
        q[std::min<size_t>(12 + cut, q.size() - 1)] ^= 0xFF;
        g.send_udp(kDns, 1031, 53, q);
    }

    g.until([&] { return !g.nat.busy(); });

    // UDP
    for (size_t size : {1, 700, 1400}) {
        g.udp.clear();
        Bytes data(size);
        for (size_t n = 0; n < size; n++) data[n] = pattern(n);
        g.send_udp(kRouter, 2000, udp_port, data);
        g.until([&] { return !g.udp.empty(); });
        Bytes twice = data;
        twice.insert(twice.end(), data.begin(), data.end());
        check(g.udp.size() == 1 && g.udp[0].first == udp_port && g.udp[0].second == twice, "UDP: " + std::to_string(size) + " bytes there, " + std::to_string(2 * size) + " back");
    }
    g.udp.clear();
    g.send_udp(0x7F000001, 2001, udp_port, Bytes(4));
    g.send_udp(0xE0000001, 2001, udp_port, Bytes(4));
    g.send_udp(0xFFFFFFFF, 2001, udp_port, Bytes(4));
    g.until([&] { return !g.udp.empty(); }, 200);
    check(g.udp.empty(), "no way to 127.0.0.1, groups and broadcasts");

    // TCP
    const auto tcp_tests = [&](const std::string& how) {
        static uint16_t port = 1100;
        Connection* k = &g.connect(port++, tcp_port, numbers('E', 100000), true);
        g.until([&] { return k->reset || (k->ended && k->closed); });
        check(!k->reset && k->ended && k->closed && same(k->in, 100000), "TCP echo, we close first" + how);
        k = &g.connect(port++, tcp_port, numbers('G', 0), false);
        g.until([&] { return k->reset || k->ended; });
        k->finish = true;
        g.until([&] { return k->reset || k->closed; });
        check(!k->reset && k->closed && same(k->in, 300000), "TCP download, the server closes first" + how);
        k = &g.connect(port++, tcp_port, numbers('S', 200000), true);
        g.until([&] { return k->reset || (k->ended && k->closed); });
        check(std::string(k->in.begin(), k->in.end()) == "200000 0", "TCP upload to a slow server" + how);
        k = &g.connect(port++, tcp_port, numbers('G', 0), false, 900);
        g.until([&] { return k->reset || k->in.size() > 50000; });
        k->window = 0;  // the program in the guest is busy
        g.until([&] { return false; }, 3000);
        const size_t before = k->in.size();
        g.until([&] { return false; }, 9000);
        check(!k->reset && k->in.size() == before, "TCP waits while the guest has no room" + how);
        k->window = 5000;
        send_window: g.send_tcp(*k, ACK, k->next);
        if (g.until([&] { return k->reset || k->ended; }, 20000); !k->ended && !k->reset && g.loss && k->in.size() == before) goto send_window;
        check(!k->reset && same(k->in, 300000), "TCP goes on later" + how);
        k->finish = true;
        g.until([&] { return k->reset || k->closed; });
        std::vector<Connection*> many;
        for (int n = 0; n < 30; n++) many.push_back(&g.connect(port++, tcp_port, numbers('E', size_t(1000 * n + 1)), true));
        g.until([&] { return std::all_of(many.begin(), many.end(), [](Connection* m) { return m->reset || (m->ended && m->closed); }); });
        int good = 0;
        for (int n = 0; n < 30; n++) good += !many[size_t(n)]->reset && same(many[size_t(n)]->in, size_t(1000 * n + 1));
        check(good == 30, "TCP: 30 connections at once" + how);
        g.until([&] { return !g.nat.busy(); }, 100000);
        g.connections.clear();
    };
    tcp_tests("");
    check(!g.nat.busy(), "nothing left over");
    check(g.bad == 0, std::to_string(g.bad) + " bad frames of " + std::to_string(g.frames));

    Connection* k = &g.connect(5000, no_port, numbers('E', 10), false);
    g.until([&] { return k->reset; }, 2000);
    check(k->reset && !k->open, "TCP: nobody listens there");
    k = &g.connect(5001, tcp_port, numbers('R', 0), false);
    g.until([&] { return k->reset; }, 5000);
    check(k->reset && k->open, "TCP: the server resets the connection");
    k = &g.connect(5002, tcp_port, numbers('E', 10), false);
    g.until([&] { return k->in.size() == 10; });
    k = &g.connect(5002, tcp_port, numbers('E', 20), true);  // restarted without closing
    g.until([&] { return k->reset || k->ended; });
    check(!k->reset && same(k->in, 20), "TCP: the same port again after a restart");
    k = &g.connect(5003, tcp_port, numbers('E', 10), false);
    g.until([&] { return k->in.size() == 10; });
    g.nat.reset();
    k->out = numbers('E', 5);
    g.until([&] { return k->reset; }, 2000);
    check(k->reset, "TCP: after a save state the guest learns that the connection is gone");
    k = &g.connect(5004, tcp_port, numbers('G', 0), false);
    g.until([&] { return k->in.size() > 20000; });
    g.full = true;  // the card has no room
    g.until([&] { return false; }, 2000);
    g.full = false;
    g.until([&] { return k->reset || k->ended; });
    check(!k->reset && same(k->in, 300000), "TCP: the card was full for two seconds, " + std::to_string(k->in.size()) + " bytes" + (k->reset ? ", reset" : "") + (k->ended ? "" : ", not ended"));
    k->finish = true;
    g.until([&] { return k->closed; });
    g.connections.clear();
    g.nat.reset();

    g.loss = 20;
    g.bad = 0;
    tcp_tests(", 2% of the frames lost");
    g.loss = 0;

    // Random frames must not do anything bad
    std::mt19937 rng(3);
    for (int n = 0; n < 200000; n++) {
        Bytes f(14 + rng() % 90);
        for (uint8_t& b : f) b = uint8_t(rng() % 3 ? rng() : 0);
        f[12] = 8; f[13] = rng() % 8 ? 0 : 6;
        if (f.size() >= 34 && rng() % 8) {
            f[14] = rng() % 8 ? 0x45 : uint8_t(0x40 | rng() % 16);
            f[16] = 0; f[17] = uint8_t(rng() % 8 ? f.size() - 14 : rng());
            f[20] = f[21] = 0;
            f[23] = std::initializer_list<uint8_t>{1, 6, 17}.begin()[rng() % 3];
            f[30] = 10; f[31] = 0; f[32] = 2; f[33] = uint8_t(rng() % 4);
            if (f.size() >= 38 && f[23] == 17) { f[36] = 0; f[37] = rng() % 2 ? 53 : 67; }
            if (f[23] == 6 && f.size() > 47) f[47] &= uint8_t(~SYN);  // no real connections
            if (f[23] == 17 && f.size() > 54) f[54] = 200;             // and no real questions
        }
        g.nat.frame(f.data(), f.size(), g.now += 1000);
        if (n % 64 == 0) g.nat.poll(g.now);
    }
    check(true, "200000 random frames");

    // without the Internet: the router, and nothing else. Not even this PC
    Guest alone({true, true});
    alone.send_udp(0xFFFFFFFF, 68, 67, dhcp(3, kMe), 0);
    check(alone.udp.size() == 1 && get32(&alone.udp[0].second[16]) == kMe, "closed: DHCP gives the address");
    alone.udp.clear();
    alone.send_udp(kDns, 1030, 53, question("localhost", 1));
    alone.nat.poll(alone.now);  // at once, no thread has to be waited for
    check(alone.udp.size() == 1 && (alone.udp[0].second[3] & 15) == 3 && get16(&alone.udp[0].second[6]) == 0, "closed: DNS knows no name");
    alone.udp.clear();
    alone.send_udp(kRouter, 2000, udp_port, {1, 2, 3});
    Connection& refused = alone.connect(3000, tcp_port, {'E'}, true);
    for (int n = 0; n < 20; n++) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); alone.nat.poll(alone.now += 1000000); }
    check(refused.reset && !refused.open && alone.udp.empty() && !alone.nat.busy(), "closed: nothing else answers");
    std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    std::fflush(stdout);
    _exit(failed != 0);  // the servers still run
}
