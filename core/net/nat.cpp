#include "nat.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace emu {
namespace {

constexpr uint32_t kNetwork = 0x0A000200, kMask = 0xFFFFFF00, kRouter = kNetwork | 2, kDns = kNetwork | 3, kGuest = kNetwork | 15;
constexpr uint8_t kRouterMac[6] = {0x02, 0x38, 0x36, 0x00, 0x00, 0x02};
constexpr uint64_t kSecond = 1000000000, kUdpTime = 60 * kSecond, kResend = 400 * 1000000ull;
constexpr size_t kMtu = 1500, kTcpBuffer = 65535, kMostQueued = 40, kMostFlows = 200;
constexpr int kMostNames = 8;
enum : uint8_t { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) { return uint32_t(get16(p)) << 16 | get16(p + 2); }
void put16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t* p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
void add16(Nat::Bytes& b, uint32_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
void add32(Nat::Bytes& b, uint32_t v) { add16(b, v >> 16); add16(b, v); }

uint32_t sum(const uint8_t* p, size_t size, uint32_t start) {
    for (; size >= 2; p += 2, size -= 2) start += get16(p);
    return size ? start + uint32_t(p[0] << 8) : start;
}
uint16_t finish(uint32_t s) {
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return uint16_t(~s);
}
uint16_t checksum(uint32_t from, uint32_t to, uint8_t protocol, const Nat::Bytes& payload) {
    return finish(sum(payload.data(), payload.size(), (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF) + protocol + uint32_t(payload.size())));
}

int open_socket(int type, int protocol, uint32_t address, uint16_t port, bool& failed) {
    const int fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, protocol);
    failed = fd < 0;
    if (failed) return -1;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(address);
    to.sin_port = htons(port);
    failed = connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) != 0 && errno != EINPROGRESS;
    if (failed) { close(fd); return -1; }
    return fd;
}

}  // namespace

// The system looks up names, because only it knows the servers. That can take many seconds, so each lookup has a thread. The
// threads only share this, and may outlive the network.
struct Nat::Names {
    struct Answer { uint16_t port; uint32_t server; Bytes query; std::vector<uint32_t> addresses; int error; };
    std::mutex mutex;
    std::vector<Answer> done;
};

Nat::Nat(Options options, std::function<bool(const uint8_t*, size_t)> deliver) : options_(options), deliver_(std::move(deliver)), names_(std::make_shared<Names>()) {
    std::memset(guest_mac_, 0xFF, sizeof guest_mac_);
}

Nat::~Nat() { reset(); }

void Nat::reset() {
    for (auto& [f, t] : tcp_) close(t.fd);
    for (auto& [f, u] : udp_) close(u.fd);
    tcp_.clear();
    udp_.clear();
    queue_.clear();
    names_ = std::make_shared<Names>();  // lookups still running write to the old one
    names_waiting_ = 0;
}

// --- to the guest

void Nat::send(uint16_t type, const Bytes& payload) {
    Bytes f(14);
    std::memcpy(&f[0], guest_mac_, 6);
    std::memcpy(&f[6], kRouterMac, 6);
    put16(&f[12], type);
    f.insert(f.end(), payload.begin(), payload.end());
    queue_.push_back(std::move(f));
}

void Nat::flush() {
    while (!queue_.empty() && deliver_(queue_.front().data(), queue_.front().size())) queue_.pop_front();
}

void Nat::send_ip(uint32_t from, uint32_t to, uint8_t protocol, const Bytes& payload) {
    const uint16_t id = identification_++;
    constexpr size_t kPart = (kMtu - 20) & ~size_t(7);
    for (size_t at = 0; at == 0 || at < payload.size(); at += kPart) {  // in several packets if it is too long for one
        const size_t size = std::min(payload.size() - at, payload.size() <= kMtu - 20 ? kMtu - 20 : kPart);
        Bytes p(20);
        p[0] = 0x45;
        put16(&p[2], uint32_t(20 + size));
        put16(&p[4], id);
        put16(&p[6], uint32_t(at / 8) | (at + size < payload.size() ? 0x2000 : 0));
        p[8] = 64;
        p[9] = protocol;
        put32(&p[12], from);
        put32(&p[16], to);
        put16(&p[10], finish(sum(p.data(), 20, 0)));
        p.insert(p.end(), payload.begin() + std::ptrdiff_t(at), payload.begin() + std::ptrdiff_t(at + size));
        send(0x0800, p);
        if (payload.size() <= kMtu - 20) break;
    }
}

void Nat::send_udp(uint32_t from, uint16_t from_port, uint16_t to_port, const uint8_t* data, size_t size, uint32_t to) {
    if (!to) to = kGuest;
    Bytes p(8);
    put16(&p[0], from_port);
    put16(&p[2], to_port);
    put16(&p[4], uint32_t(8 + size));
    p.insert(p.end(), data, data + size);
    const uint16_t c = checksum(from, to, 17, p);
    put16(&p[6], c ? c : 0xFFFF);
    send_ip(from, to, 17, p);
}

void Nat::send_tcp(const Flow& f, const Tcp& t, uint8_t flags, uint32_t sequence, const uint8_t* data, size_t size, bool options) {
    Bytes p(20);
    put16(&p[0], f.remote);
    put16(&p[2], f.port);
    put32(&p[4], sequence);
    put32(&p[8], flags & ACK ? t.received : 0);
    p[13] = flags;
    put16(&p[14], uint32_t(kTcpBuffer - std::min(t.to_host.size(), kTcpBuffer)));
    if (options) { p.push_back(2); p.push_back(4); add16(p, kMtu - 40); }  // largest segment
    p[12] = uint8_t(p.size() / 4 << 4);
    p.insert(p.end(), data, data + size);
    put16(&p[16], checksum(f.address, kGuest, 6, p));
    send_ip(f.address, kGuest, 6, p);
}

void Nat::refuse(const Flow& f, uint32_t sequence, uint32_t acknowledge) {
    Tcp t;
    t.received = acknowledge;
    send_tcp(f, t, RST | ACK, sequence, nullptr, 0);
}

// --- from the guest

uint32_t Nat::host_address(uint32_t address) const {
    if (options_.closed) return 0;
    if ((address & kMask) == kNetwork) return options_.local && address == kRouter ? INADDR_LOOPBACK : 0;
    const uint32_t first = address >> 24;
    return first == 0 || first == 127 || first >= 224 ? 0 : address;  // this device itself, groups and broadcasts
}

// Something like this is always to be heard in a real network. Windows 2000 takes one where nothing arrives for a dead one, and
// then Internet Explorer doesn't even try to open a page.
void Nat::announce() {
    if (busy()) return;
    static constexpr uint8_t kNothing[18] = {};
    send_udp(kRouter, 9, 9, kNothing, sizeof kNothing, 0xFFFFFFFF);  // port 9: "discard"
    flush();
    queue_.clear();  // it is not important enough to wait
}

void Nat::frame(const uint8_t* data, size_t size, uint64_t now) {
    now_ = now;
    if (size < 14) return;
    std::memcpy(guest_mac_, data + 6, 6);
    const uint16_t type = get16(data + 12);
    if (type == 0x0806) arp(data + 14, size - 14);
    if (type == 0x0800) ip(data + 14, size - 14);
    flush();
}

void Nat::arp(const uint8_t* p, size_t size) {
    if (size < 28 || get16(p + 6) != 1) return;
    const uint32_t asked = get32(p + 24), by = get32(p + 14);
    if ((asked & kMask) != kNetwork || (asked != kRouter && asked != kDns) || asked == by) return;
    Bytes a(p, p + 8);
    put16(&a[6], 2);
    a.insert(a.end(), kRouterMac, kRouterMac + 6);
    add32(a, asked);
    a.insert(a.end(), p + 8, p + 18);
    send(0x0806, a);
}

void Nat::ip(const uint8_t* p, size_t size) {
    if (size < 20 || p[0] >> 4 != 4) return;
    const size_t head = (p[0] & 15) * 4u, total = get16(p + 2);
    if (head < 20 || total < head || total > size || get16(p + 6) & 0x3FFF) return;  // also parts of packets: nothing on this network makes them
    const uint32_t to = get32(p + 16);
    const uint8_t protocol = p[9];
    p += head;
    size = total - head;
    switch (protocol) {
        case 1: icmp(to, p, size); break;
        case 6: tcp(to, p, size); break;
        case 17: udp(to, p, size); break;
    }
}

void Nat::icmp(uint32_t to, const uint8_t* p, size_t size) {
    if (size < 8 || p[0] != 8) return;  // only ping
    if (to == kRouter || to == kDns) {
        Bytes answer(p, p + size);
        answer[0] = 0;
        put16(&answer[2], 0);
        put16(&answer[2], finish(sum(answer.data(), answer.size(), 0)));
        send_ip(to, kGuest, 1, answer);
        return;
    }
    const uint32_t address = host_address(to);
    const Flow f{get16(p + 4), to, 0};
    Udp& u = udp_[f];
    if (u.fd < 0) {
        bool failed = true;
        if (address && udp_.size() <= kMostFlows) u.fd = open_socket(SOCK_DGRAM, IPPROTO_ICMP, address, 0, failed);
        if (failed) { udp_.erase(f); return; }
        u.ping = true;
    }
    u.until = now_ + 10 * kSecond;
    (void)!::send(u.fd, p, size, MSG_NOSIGNAL);
}

void Nat::udp(uint32_t to, const uint8_t* p, size_t size) {
    if (size < 8 || get16(p + 4) < 8 || get16(p + 4) > size) return;
    const uint16_t from_port = get16(p), port = get16(p + 2);
    size = get16(p + 4) - 8u;
    p += 8;
    if (port == 67) return dhcp(p, size);
    if (to == kDns || to == kRouter) { if (port == 53) return dns(from_port, to, p, size); }
    const uint32_t address = host_address(to);
    if (!address) return;
    const Flow f{from_port, to, port};
    Udp& u = udp_[f];
    if (u.fd < 0) {
        bool failed = true;
        if (udp_.size() <= kMostFlows) u.fd = open_socket(SOCK_DGRAM, 0, address, port, failed);
        if (failed) { udp_.erase(f); return; }
    }
    u.until = now_ + kUdpTime;
    (void)!::send(u.fd, p, size, MSG_NOSIGNAL);
}

void Nat::dhcp(const uint8_t* p, size_t size) {
    if (size < 240 || p[0] != 1 || get32(p + 236) != 0x63825363) return;
    int kind = 0;
    uint32_t wanted = get32(p + 12);
    for (size_t at = 240; at + 1 < size && p[at] != 255;) {
        if (p[at] == 0) { at++; continue; }
        const size_t n = p[at + 1];
        if (at + 2 + n > size) break;
        if (p[at] == 53 && n == 1) kind = p[at + 2];
        if (p[at] == 50 && n == 4) wanted = get32(p + at + 2);
        at += 2 + n;
    }
    if (kind != 1 && kind != 3 && kind != 8) return;  // discover, request, inform
    Bytes a(240);
    a[0] = 2;
    a[1] = 1;
    a[2] = 6;
    std::memcpy(&a[4], p + 4, 4);    // number of the request
    std::memcpy(&a[10], p + 10, 2);  // flags
    std::memcpy(&a[28], p + 28, 16);
    put32(&a[236], 0x63825363);
    const auto option = [&](uint8_t n, uint32_t v) { a.push_back(n); a.push_back(4); add32(a, v); };
    const bool refused = kind == 3 && wanted && wanted != kGuest;
    a.insert(a.end(), {53, 1, uint8_t(refused ? 6 : kind == 1 ? 2 : 5)});
    option(54, kRouter);
    if (!refused) {
        if (kind == 8) std::memcpy(&a[12], p + 12, 4);
        else { put32(&a[16], kGuest); option(51, 86400); }
        put32(&a[20], kRouter);
        option(1, kMask);
        option(3, kRouter);
        option(6, kDns);
    }
    a.push_back(255);
    a.resize(std::max<size_t>(a.size(), 300));
    std::memset(guest_mac_, 0xFF, 6);  // it does not know its address yet
    send_udp(kRouter, 67, 68, a.data(), a.size(), 0xFFFFFFFF);
}

// Answers questions for IPv4 addresses. Everything else gets "no such data".
void Nat::dns(uint16_t port, uint32_t server, const uint8_t* p, size_t size) {
    if (size < 17 || p[2] & 0x80 || get16(p + 4) != 1) return;
    std::string name;
    size_t at = 12;
    while (at < size && p[at]) {
        const size_t n = p[at];
        if (n > 63 || at + 1 + n >= size) return;
        if (!name.empty()) name += '.';
        name.append(reinterpret_cast<const char*>(p + at + 1), n);
        at += 1 + n;
    }
    if (at + 5 > size || name.find('\0') != std::string::npos) return;
    const uint16_t type = get16(p + at + 1);
    Names::Answer a{port, server, Bytes(p, p + at + 5), {}, 0};
    if (type != 1 || name.empty() || options_.closed) {
        if (options_.closed) a.error = EAI_NONAME;
        std::lock_guard lock(names_->mutex);
        names_->done.push_back(std::move(a));
        names_waiting_++;
        return;
    }
    if (names_waiting_ >= kMostNames) return;  // the guest asks again
    names_waiting_++;
    std::thread([names = names_, name, a = std::move(a)]() mutable {
        addrinfo hints{}, *list = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        a.error = getaddrinfo(name.c_str(), nullptr, &hints, &list);
        for (addrinfo* i = list; i && a.addresses.size() < 8; i = i->ai_next) a.addresses.push_back(ntohl(reinterpret_cast<sockaddr_in*>(i->ai_addr)->sin_addr.s_addr));
        if (list) freeaddrinfo(list);
        std::lock_guard lock(names->mutex);
        names->done.push_back(std::move(a));
    }).detach();
}

// --- TCP. The path to the guest loses nothing, so this can be simple: no clever resending, no measuring

void Nat::connect_tcp(const Flow& f, const uint8_t* p, size_t size) {
    const uint32_t sequence = get32(p + 4), address = host_address(f.address);
    bool failed = true;
    Tcp t;
    if (address && tcp_.size() < kMostFlows) t.fd = open_socket(SOCK_STREAM, 0, address, f.remote, failed);
    if (failed) return refuse(f, 0, sequence + 1);
    const int on = 1;
    setsockopt(t.fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    t.received = t.first = sequence + 1;
    t.acked = t.sent = t.resent_to = next_sequence_;
    next_sequence_ += 0x10000;
    t.window = get16(p + 14);
    for (size_t at = 20, end = std::min<size_t>(size, (p[12] >> 4) * 4u); at + 1 < end && p[at];) {
        if (p[at] == 1) { at++; continue; }
        if (p[at] == 2 && at + 4 <= end) t.segment = uint16_t(std::clamp<int>(get16(p + at + 2), 64, int(kMtu) - 40));
        if (p[at + 1] < 2) break;
        at += p[at + 1];
    }
    tcp_.emplace(f, std::move(t));
}

void Nat::tcp(uint32_t to, const uint8_t* p, size_t size) {
    if (size < 20) return;
    const size_t head = (p[12] >> 4) * 4u;
    if (head < 20 || head > size) return;
    const Flow f{get16(p), to, get16(p + 2)};
    const uint8_t flags = p[13];
    const uint32_t sequence = get32(p + 4), ack = get32(p + 8);
    size -= head;
    const auto it = tcp_.find(f);
    if (it == tcp_.end()) {
        if (flags & RST) return;
        if ((flags & (SYN | ACK)) == SYN) return connect_tcp(f, p, size + head);
        return refuse(f, flags & ACK ? ack : 0, sequence + uint32_t(size) + bool(flags & FIN));  // for example from before a save state
    }
    Tcp& t = it->second;
    const bool again = flags & SYN && sequence + 1 != t.first;  // the guest has forgotten the old connection
    if (flags & RST || again) {
        close(t.fd);
        tcp_.erase(it);
        return again && !(flags & RST) ? connect_tcp(f, p, size + head) : void();
    }
    if (!t.open) return;  // the same request again
    if (flags & SYN) return send_tcp(f, t, SYN | ACK, t.acked - 1, nullptr, 0, true);
    if (flags & ACK) {
        const uint32_t more = ack - t.acked, outstanding = t.sent - t.acked;
        if (more && more <= outstanding) {
            const size_t bytes = std::min<size_t>(more, t.to_guest.size());  // the last number can be that of the end
            t.to_guest.erase(t.to_guest.begin(), t.to_guest.begin() + std::ptrdiff_t(bytes));
            t.acked = ack;
            t.resend_at = now_ + kResend;
            t.repeated = 0;
        } else if (!more && outstanding && !size && get16(p + 14) == t.window && int32_t(t.acked - t.resent_to) >= 0 && ++t.repeated == 3) {
            t.repeated = 0;
            t.resent_to = t.sent;
            t.sent = t.acked;  // from there again
            t.fin_sent = false;
        }
        t.window = get16(p + 14);
        t.attempts = 0;  // somebody is there
    }
    const uint8_t* data = p + head;
    const uint32_t old = t.received - sequence;  // this many bytes are already here
    const bool answer = size || flags & FIN || sequence != t.received;  // the last one: is the connection still alive?
    if (old <= size) {
        const size_t fresh = size - old, room = kTcpBuffer - t.to_host.size(), take = std::min(fresh, room);
        t.to_host.insert(t.to_host.end(), data + old, data + old + take);
        t.received += uint32_t(take);
        if (take == fresh && flags & FIN && !t.guest_done) { t.guest_done = true; t.received++; }
    }
    const bool going = poll_tcp(f, t, POLLOUT);
    if (answer) send_tcp(f, t, ACK, t.sent, nullptr, 0);
    if (going) return;
    close(t.fd);
    tcp_.erase(it);
}

bool Nat::poll_tcp(const Flow& f, Tcp& t, short ready) {
    if (!t.open) {
        if (!(ready & (POLLOUT | POLLERR | POLLHUP))) return true;
        int problem = 0;
        socklen_t size = sizeof problem;
        getsockopt(t.fd, SOL_SOCKET, SO_ERROR, &problem, &size);
        if (problem) { refuse(f, 0, t.received); return false; }
        t.open = true;
        send_tcp(f, t, SYN | ACK, t.sent, nullptr, 0, true);
        t.acked = ++t.sent;
        t.resend_at = now_ + kResend;
        return true;
    }
    // To the network
    while (!t.to_host.empty()) {
        const ssize_t n = ::send(t.fd, t.to_host.data(), t.to_host.size(), MSG_NOSIGNAL);
        if (n < 0 && errno != EAGAIN && errno != EINTR) { refuse(f, t.sent, t.received); return false; }
        if (n <= 0) break;
        t.to_host.erase(t.to_host.begin(), t.to_host.begin() + n);
    }
    if (t.was_full && t.to_host.size() < kTcpBuffer / 2) { t.was_full = false; send_tcp(f, t, ACK, t.sent, nullptr, 0); }
    if (kTcpBuffer - t.to_host.size() < kMtu) t.was_full = true;
    if (t.guest_done && !t.shut && t.to_host.empty()) { shutdown(t.fd, SHUT_WR); t.shut = true; }
    // From the network
    while (ready & (POLLIN | POLLHUP | POLLERR) && !t.host_done && t.to_guest.size() < kTcpBuffer) {
        uint8_t data[8192];
        const ssize_t n = recv(t.fd, data, std::min(sizeof data, kTcpBuffer - t.to_guest.size()), 0);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if (n < 0) { refuse(f, t.sent, t.received); return false; }
        if (n == 0) { t.host_done = true; break; }
        t.to_guest.insert(t.to_guest.end(), data, data + n);
    }
    // Nothing confirmed for some time: from there again
    const uint32_t end = t.acked + uint32_t(t.to_guest.size());
    const bool all_confirmed = t.fin_sent && t.acked == end && t.sent == t.acked && t.to_guest.empty();
    if (now_ >= t.resend_at && (t.sent != t.acked || (!t.window && !t.to_guest.empty()))) {
        if (++t.attempts > 12) { refuse(f, t.sent, t.received); return false; }
        t.sent = t.acked;
        t.fin_sent = false;
        t.resend_at = now_ + kResend * std::min(1u << std::min(t.attempts, 5), 32u);
        if (!t.window) {  // asks whether there is room now
            const uint8_t one = t.to_guest.empty() ? 0 : t.to_guest.front();
            send_tcp(f, t, ACK, t.sent, &one, t.to_guest.empty() ? 0 : 1);
            if (!t.to_guest.empty()) t.sent++;
        }
    }
    while (queue_.size() < kMostQueued) {
        const uint32_t out = t.sent - t.acked;
        if (out >= t.to_guest.size() || out >= t.window) break;
        uint8_t data[kMtu];
        const size_t size = std::min({t.to_guest.size() - out, size_t(t.window - out), size_t(t.segment)});
        if (out && size < t.segment && size < t.to_guest.size() - out) break;  // no small pieces while answers are still to come
        std::copy_n(t.to_guest.begin() + std::ptrdiff_t(out), size, data);
        if (t.sent == t.acked) t.resend_at = now_ + kResend;
        send_tcp(f, t, uint8_t(ACK | (out + size == t.to_guest.size() ? PSH : 0)), t.sent, data, size);
        t.sent += uint32_t(size);
    }
    if (t.host_done && !t.fin_sent && t.sent == end) {
        send_tcp(f, t, FIN | ACK, t.sent, nullptr, 0);
        t.sent++;
        t.fin_sent = true;
        t.resend_at = now_ + kResend;
    }
    return !(all_confirmed && t.guest_done && t.to_host.empty());
}

void Nat::poll(uint64_t now) {
    now_ = now;
    flush();
    if (names_waiting_) {
        std::vector<Names::Answer> done;
        {
            std::lock_guard lock(names_->mutex);
            done.swap(names_->done);
        }
        for (Names::Answer& a : done) {
            names_waiting_--;
            Bytes& r = a.query;  // becomes the answer
            r[2] = uint8_t(0x80 | (r[2] & 1));
            r[3] = uint8_t(0x80 | (a.error == EAI_NONAME ? 3 : a.error ? 2 : 0));
            put16(&r[6], uint32_t(a.addresses.size()));
            put16(&r[8], 0);
            put16(&r[10], 0);
            for (uint32_t address : a.addresses) {
                add16(r, 0xC00C);  // the name in the question
                add16(r, 1);
                add16(r, 1);
                add32(r, 60);
                add16(r, 4);
                add32(r, address);
            }
            send_udp(a.server, 53, a.port, r.data(), r.size());
        }
    }
    if (tcp_.empty() && udp_.empty()) return flush();

    std::vector<pollfd> all;
    all.reserve(tcp_.size() + udp_.size());
    for (auto& [f, t] : tcp_) all.push_back({t.fd, short(t.open ? (t.host_done || t.to_guest.size() >= kTcpBuffer ? 0 : POLLIN) | (t.to_host.empty() ? 0 : POLLOUT) : POLLOUT), 0});
    for (auto& [f, u] : udp_) all.push_back({u.fd, POLLIN, 0});
    ::poll(all.data(), nfds_t(all.size()), 0);
    size_t n = 0;
    for (auto it = tcp_.begin(); it != tcp_.end();) {
        if (poll_tcp(it->first, it->second, all[n++].revents)) { ++it; continue; }
        close(it->second.fd);
        it = tcp_.erase(it);
    }
    for (auto it = udp_.begin(); it != udp_.end();) {
        const Flow& f = it->first;
        Udp& u = it->second;
        uint8_t data[65536];
        while (all[n].revents && queue_.size() < kMostQueued) {
            const ssize_t size = recv(u.fd, data, sizeof data, 0);
            if (size < 0) break;
            if (!u.ping) { u.until = now_ + kUdpTime; send_udp(f.address, f.remote, f.port, data, size_t(size)); continue; }
            if (size < 8) continue;
            put16(data + 4, f.port);  // the system uses a number of its own
            put16(data + 2, 0);
            put16(data + 2, finish(sum(data, size_t(size), 0)));
            send_ip(f.address, kGuest, 1, Bytes(data, data + size));
        }
        n++;
        if (now_ < u.until) { ++it; continue; }
        close(u.fd);
        it = udp_.erase(it);
    }
    flush();
}

}  // namespace emu
