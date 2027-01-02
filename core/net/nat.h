// The network behind the emulated network card: a router with DHCP and DNS at 10.0.2.2 and 10.0.2.3. It ends the connections
// of the guest itself and opens ordinary sockets for them, so Android needs no special rights. Nobody can connect to the guest.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace emu {

class Nat {
public:
    struct Options {
        bool local = false;  // 10.0.2.2 leads to this device itself (127.0.0.1). Only for tests
        bool closed = false; // only the router itself answers, and always in the same way: nothing leaves this device
    };
    using Bytes = std::vector<uint8_t>;
    // `deliver` gives a frame to the card, and returns false if there is no room at the moment.
    Nat(Options options, std::function<bool(const uint8_t*, size_t)> deliver);
    ~Nat();
    Nat(const Nat&) = delete;
    void reset();  // forgets all connections

    void frame(const uint8_t* data, size_t size, uint64_t now);  // from the guest. `now`: in ns
    void poll(uint64_t now);                                     // looks at the sockets and sends what has arrived
    void announce();                                             // a packet to everybody that nobody waits for
    bool busy() const { return !tcp_.empty() || !udp_.empty() || !queue_.empty() || names_waiting_; }

private:
    struct Flow {                       // seen from the guest
        uint16_t port; uint32_t address; uint16_t remote;
        bool operator<(const Flow& o) const { return std::tie(port, address, remote) < std::tie(o.port, o.address, o.remote); }
    };
    struct Tcp {
        int fd = -1;
        bool open = false;              // false: still connecting
        uint32_t first = 0, received = 0;  // sequence numbers of the guest: of its first byte, and the next we expect
        uint32_t acked = 0, sent = 0;   // ours: confirmed by the guest, and next to send
        uint32_t window = 0;            // what the guest can take
        uint32_t resent_to = 0;         // after a loss: up to here it was sent again
        int repeated = 0;               // the same confirmation again and again: something was lost
        uint16_t segment = 536;
        std::deque<uint8_t> to_guest;   // from `acked` on
        Bytes to_host;
        bool guest_done = false, shut = false, host_done = false, fin_sent = false, was_full = false;
        int attempts = 0;
        uint64_t resend_at = 0;
    };
    struct Udp { int fd = -1; uint64_t until = 0; bool ping = false; };
    struct Names;                       // lookups that run on threads of their own

    void arp(const uint8_t* p, size_t size);
    void ip(const uint8_t* p, size_t size);
    void icmp(uint32_t to, const uint8_t* p, size_t size);
    void udp(uint32_t to, const uint8_t* p, size_t size);
    void dhcp(const uint8_t* p, size_t size);
    void dns(uint16_t port, uint32_t server, const uint8_t* p, size_t size);
    void tcp(uint32_t to, const uint8_t* p, size_t size);

    void connect_tcp(const Flow& f, const uint8_t* p, size_t size);
    bool poll_tcp(const Flow& f, Tcp& t, short ready);  // false: the connection is over
    void send_tcp(const Flow& f, const Tcp& t, uint8_t flags, uint32_t sequence, const uint8_t* data, size_t size, bool options = false);
    void refuse(const Flow& f, uint32_t sequence, uint32_t acknowledge);
    void send_udp(uint32_t from, uint16_t from_port, uint16_t to_port, const uint8_t* data, size_t size, uint32_t to = 0);
    void send_ip(uint32_t from, uint32_t to, uint8_t protocol, const Bytes& payload);
    void send(uint16_t type, const Bytes& payload);
    void flush();
    uint32_t host_address(uint32_t address) const;  // 0: not reachable

    const Options options_;
    const std::function<bool(const uint8_t*, size_t)> deliver_;
    uint64_t now_ = 0;
    uint8_t guest_mac_[6];
    uint16_t identification_ = 1;
    uint32_t next_sequence_ = 0x386;
    std::deque<Bytes> queue_;
    std::map<Flow, Tcp> tcp_;
    std::map<Flow, Udp> udp_;
    std::shared_ptr<Names> names_;
    int names_waiting_ = 0;
};

}  // namespace emu
