// The line between the two games: UDP, one friend. Small messages that must arrive (send_sure) and states of which only
// the newest counts (send_now). Every packet carries the session's 64-bit key from the join code.
#pragma once
#include "mem.h"
#include <functional>
struct Addr { u32 ip; u16 port; };                               // as the network has them (big-endian)
struct Net {
    bool host = false, open = false, linked = false;             // linked: the friend answers
    u64 key = 0;
    int ping = 0;
    std::function<void(const u8*, int)> on_sure, on_now;
    std::function<void(bool)> on_link;
    bool begin_host(u64 again = 0);             // again: the key of an earlier session, so that its code stays good
    bool other_version = false;                // the friend has another version of the mod                                           // the code is ready when code() is not empty
    bool begin_join(const std::string& code);                    // host: takes the friend's reply code
    std::string code();
    void send_sure(const std::string& m);                        // up to 1100 bytes
    void send_now(const u8* p, int n);                           // up to 1150 bytes
    size_t waiting() const { return out.size(); }
    void tick();
    void close();
 
    struct Out { u16 seq; u64 sent; std::string m; };
    std::vector<Out> out;
    std::unordered_map<u16, std::string> early;
    std::vector<Addr> try_at;
    Addr peer = {}, lan = {}, pub = {};
    u16 next_out = 1, next_in = 1;
    u64 heard = 0, spoke = 0, asked = 0, started = 0;
    u32 run = 0, peer_run = 0;                                   // this line's number and the friend's: a new one after every break
    void new_run();
    u32 echo = 0; u64 echo_at = 0;
    SOCKET s = INVALID_SOCKET;
    bool open_socket();
    void packet(const Addr& to, const std::string* sure, u16 seq, const u8* now, int n);
    void take(const u8* p, int n, const Addr& from);
    void ask_public();
};
std::string code_make(u64 key, Addr pub, Addr lan);
bool code_read(const std::string& s, u64* key, Addr* pub, Addr* lan);
