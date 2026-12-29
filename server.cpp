#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <set>
#include <sqlite3.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

// ---------- Minimal RFC 3174 SHA-1 & Base64 for WebSocket Handshake ----------
static inline uint32_t rol32(uint32_t v, int bits) {
    return (v << bits) | (v >> (32 - bits));
}

static std::vector<uint8_t> sha1_bytes(const std::string& input) {
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0x00);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));

    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(msg[off + i * 4]) << 24) |
                   (uint32_t(msg[off + i * 4 + 1]) << 16) |
                   (uint32_t(msg[off + i * 4 + 2]) << 8) |
                   uint32_t(msg[off + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t temp = rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol32(b, 30); b = a; a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }

    std::vector<uint8_t> out(20);
    uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = (hs[i] >> 24) & 0xFF;
        out[i * 4 + 1] = (hs[i] >> 16) & 0xFF;
        out[i * 4 + 2] = (hs[i] >> 8) & 0xFF;
        out[i * 4 + 3] = hs[i] & 0xFF;
    }
    return out;
}

static std::string base64_encode(const std::vector<uint8_t>& data) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i < data.size()) {
        uint32_t a = i < data.size() ? data[i++] : 0;
        uint32_t b = i < data.size() ? data[i++] : 0;
        uint32_t c = i < data.size() ? data[i++] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(tbl[(triple >> 18) & 0x3F]);
        out.push_back(tbl[(triple >> 12) & 0x3F]);
        out.push_back(tbl[(triple >> 6) & 0x3F]);
        out.push_back(tbl[triple & 0x3F]);
    }
    size_t mod = data.size() % 3;
    if (mod == 1) { out[out.size() - 1] = '='; out[out.size() - 2] = '='; }
    else if (mod == 2) { out[out.size() - 1] = '='; }
    return out;
}

// ---------- Helpers ----------
static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) continue;
        else out += static_cast<char>(c);
    }
    return out;
}

static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

static std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool send_all(int fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

static bool recv_exact(int fd, void* data, size_t len) {
    char* p = static_cast<char*>(data);
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

// ---------- Admin & Vault Auth + Rate Limiting + SQLite ----------
static const char* kSecretFile = "/home/cyber/.portfolio-admin-secret";
static const char* kVaultSecretFile = "/home/cyber/.portfolio-vault-secret";
static const char* kControlSecretFile = "/home/cyber/.portfolio-control-secret";
static const char* kAppsSecretFile = "/home/cyber/.portfolio-apps-secret";
static const char* kVaultRoot = "/home/cyber/portfolio-cpp/vault";
static const char* kVaultNotesFile = "/home/cyber/portfolio-cpp/vault-data/notes.txt";
static const char* kVaultVideosDir = "/home/cyber/portfolio-cpp/vault-data/videos";
static const char* kVaultFilesDir = "/home/cyber/portfolio-cpp/vault-data/files";
static const char* kVaultDbPath = "/home/cyber/portfolio-cpp/vault-data/vault.db";
static const char* kAppsOtaDir = "/home/cyber/portfolio-cpp/apps-ota";

static sqlite3* g_db = nullptr;
static std::mutex g_db_mtx;
static std::atomic<uint64_t> g_unlock_denied{0};
static std::atomic<uint64_t> g_unlock_blocked{0};
static std::mutex g_contact_mtx;
static std::chrono::steady_clock::time_point g_last_contact{};

static std::string read_file(const fs::path& p, bool& ok);

static void init_db() {
    std::error_code ec;
    fs::create_directories("/home/cyber/portfolio-cpp/vault-data", ec);
    fs::create_directories(kVaultVideosDir, ec);
    fs::create_directories(kVaultFilesDir, ec);
    fs::create_directories(kAppsOtaDir, ec);
    fs::create_directories(fs::path(kAppsOtaDir) / "metro", ec);
    if (sqlite3_open(kVaultDbPath, &g_db) != SQLITE_OK) {
        std::cerr << "SQLite open failed\n";
        return;
    }
    fs::permissions(kVaultDbPath, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    const char* ddl =
        "PRAGMA journal_mode=WAL;"
        "CREATE TABLE IF NOT EXISTS messages (id INTEGER PRIMARY KEY AUTOINCREMENT, body TEXT NOT NULL, created_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS burn_notes (token TEXT PRIMARY KEY, body TEXT NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS inbox (id INTEGER PRIMARY KEY AUTOINCREMENT, sender TEXT NOT NULL, contact TEXT NOT NULL, message TEXT NOT NULL, created_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS threat_log (id INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER NOT NULL, ip TEXT NOT NULL, method TEXT NOT NULL, path TEXT NOT NULL, code INTEGER NOT NULL, rule TEXT NOT NULL);";
    sqlite3_exec(g_db, ddl, nullptr, nullptr, nullptr);
    sqlite3_exec(g_db, "DELETE FROM burn_notes WHERE expires_at <= strftime('%s','now');", nullptr, nullptr, nullptr);

    // Migrate old notes.txt once if messages table is empty
    sqlite3_stmt* st = nullptr;
    long cnt = 0;
    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM messages;", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) cnt = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    if (cnt == 0) {
        bool ok = false;
        std::string old_notes = read_file(kVaultNotesFile, ok);
        if (ok && !old_notes.empty()) {
            sqlite3_stmt* ins = nullptr;
            if (sqlite3_prepare_v2(g_db, "INSERT INTO messages(body, created_at) VALUES (?, strftime('%s','now'));", -1, &ins, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(ins, 1, old_notes.c_str(), static_cast<int>(old_notes.size()), SQLITE_TRANSIENT);
                sqlite3_step(ins);
                sqlite3_finalize(ins);
            }
        }
    }
}

static std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c == '\'') out += "&#39;";
        else out.push_back(c);
    }
    return out;
}

struct IpLimitState {
    int failed_attempts = 0;
    std::chrono::steady_clock::time_point lockout_until{};
    std::chrono::steady_clock::time_point last_seen{};
};

struct AuthGateState {
    std::mutex mtx;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> sessions;
    std::unordered_map<std::string, IpLimitState> ip_limits;
};

static std::atomic<int> g_http_workers{0};
static constexpr int kMaxHttpWorkers = 192;
static constexpr int kMaxWsClients = 64;

static void set_socket_timeout(int fd, int recv_sec, int send_sec) {
    struct timeval tv_r{recv_sec, 0};
    struct timeval tv_s{send_sec, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv_r, sizeof(tv_r));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv_s, sizeof(tv_s));
}

struct WorkerGuard {
    std::atomic<int>& counter;
    bool active = true;
    explicit WorkerGuard(std::atomic<int>& c) : counter(c) {}
    void release() {
        if (active) { counter.fetch_sub(1); active = false; }
    }
    ~WorkerGuard() { release(); }
};

static AuthGateState g_admin_gate;
static AuthGateState g_vault_gate;
static AuthGateState g_control_gate;
static AuthGateState g_apps_gate;

static bool constant_time_eq(const std::string& a, const std::string& b) {
    size_t max_len = std::max(a.size(), b.size());
    unsigned char diff = static_cast<unsigned char>(a.size() ^ b.size());
    for (size_t i = 0; i < max_len; ++i) {
        unsigned char ca = (i < a.size()) ? static_cast<unsigned char>(a[i]) : 0;
        unsigned char cb = (i < b.size()) ? static_cast<unsigned char>(b[i]) : 0;
        diff |= static_cast<unsigned char>(ca ^ cb);
    }
    return diff == 0 && !a.empty();
}

static std::string read_secret_file(const char* path) {
    std::ifstream ifs(path);
    std::string line;
    if (std::getline(ifs, line)) return trim(line);
    return "";
}

static std::string gen_random_hex_token() {
    uint8_t buf[32]{};
    std::ifstream ur("/dev/urandom", std::ios::binary);
    ur.read(reinterpret_cast<char*>(buf), sizeof(buf));
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t b : buf) {
        out.push_back(hex[(b >> 4) & 0xF]);
        out.push_back(hex[b & 0xF]);
    }
    return out;
}

static std::string extract_cookie(const std::string& cookie_hdr, const std::string& name) {
    std::istringstream iss(cookie_hdr);
    std::string item;
    while (std::getline(iss, item, ';')) {
        auto eq = item.find('=');
        if (eq != std::string::npos) {
            if (trim(item.substr(0, eq)) == name) return trim(item.substr(eq + 1));
        }
    }
    return "";
}

static long get_session_remaining_sec(AuthGateState& gate, const std::string& token) {
    if (token.empty()) return 0;
    std::lock_guard<std::mutex> lk(gate.mtx);
    auto now = std::chrono::steady_clock::now();
    for (auto it = gate.sessions.begin(); it != gate.sessions.end(); ) {
        if (it->second <= now) it = gate.sessions.erase(it);
        else ++it;
    }
    auto it = gate.sessions.find(token);
    if (it == gate.sessions.end() || it->second <= now) return 0;
    return static_cast<long>(std::chrono::duration_cast<std::chrono::seconds>(it->second - now).count());
}

static std::string parse_json_str(const std::string& body, const std::string& key, bool fallback_raw = false) {
    auto read_json_quoted = [&](size_t& idx, std::string& out) -> bool {
        if (idx >= body.size() || body[idx] != '"') return false;
        ++idx;
        out.clear();
        while (idx < body.size()) {
            char c = body[idx++];
            if (c == '\\' && idx < body.size()) {
                char nxt = body[idx++];
                if (nxt == 'n') out.push_back('\n');
                else if (nxt == 'r') out.push_back('\r');
                else if (nxt == 't') out.push_back('\t');
                else if (nxt == 'b') out.push_back('\b');
                else if (nxt == 'f') out.push_back('\f');
                else out.push_back(nxt);
            } else if (c == '"') {
                return true;
            } else {
                out.push_back(c);
            }
        }
        return false;
    };

    size_t i = 0;
    int depth = 0;
    bool found_obj = false;
    while (i < body.size()) {
        char c = body[i];
        if (c == '{') { found_obj = true; depth++; i++; continue; }
        if (c == '}') { if (depth > 0) depth--; i++; continue; }
        if (c == '"' && depth == 1) {
            std::string tok;
            if (!read_json_quoted(i, tok)) break;
            size_t j = i;
            while (j < body.size() && (body[j] == ' ' || body[j] == '\t' || body[j] == '\r' || body[j] == '\n')) j++;
            if (j < body.size() && body[j] == ':') {
                j++;
                while (j < body.size() && (body[j] == ' ' || body[j] == '\t' || body[j] == '\r' || body[j] == '\n')) j++;
                if (tok == key) {
                    if (j < body.size() && body[j] == '"') {
                        std::string val;
                        if (read_json_quoted(j, val)) return trim(val);
                    }
                    return "";
                }
                i = j;
                continue;
            }
            continue;
        }
        if (c == '"') {
            std::string skip;
            if (!read_json_quoted(i, skip)) break;
            continue;
        }
        i++;
    }
    return (!found_obj && fallback_raw) ? trim(body) : "";
}

// ---------- Real Linux Telemetry Sampler ----------
struct CpuTimes { uint64_t user=0, nice=0, sys=0, idle=0, iowait=0, irq=0, softirq=0, steal=0; };
struct NetDevSample { std::string name; uint64_t rx_bytes=0, tx_bytes=0; double rx_kbps=0, tx_kbps=0; };
struct ProcInfo { int pid=0; std::string name; std::string state; double rss_mb=0; int threads=1; };

struct TelemetrySnapshot { std::string json; uint64_t seq = 0; };

struct ThreatEvent {
    uint64_t ts_sec = 0;
    std::string ip;
    std::string method;
    std::string path;
    int code = 0;
    std::string rule;
};

static std::mutex g_telem_mtx;
static std::condition_variable g_telem_cv;
static TelemetrySnapshot g_telem;
static std::mutex g_threat_mtx;
static std::deque<ThreatEvent> g_threats;
static std::atomic<uint64_t> g_threats_total{0};
static std::atomic<uint64_t> g_req_count{0};
static std::atomic<int> g_ws_clients{0};
static std::atomic<int> g_telem_ws_clients{0};
static std::chrono::steady_clock::time_point g_start_time;

static std::string mask_ip_addr(const std::string& ip) {
    if (ip.empty()) return "0.0.0.x";
    if (ip.find(':') != std::string::npos) {
        auto p1 = ip.find(':');
        auto p2 = (p1 != std::string::npos) ? ip.find(':', p1 + 1) : std::string::npos;
        return (p2 != std::string::npos ? ip.substr(0, p2) : ip) + "::/32";
    }
    auto last_dot = ip.rfind('.');
    if (last_dot != std::string::npos) return ip.substr(0, last_dot) + ".x";
    return ip;
}

static void load_threat_history_from_db() {
    std::lock_guard<std::mutex> dlk(g_db_mtx);
    if (!g_db) return;
    sqlite3_stmt* cst = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM threat_log;", -1, &cst, nullptr) == SQLITE_OK) {
        if (sqlite3_step(cst) == SQLITE_ROW) g_threats_total.store(static_cast<uint64_t>(sqlite3_column_int64(cst, 0)));
        sqlite3_finalize(cst);
    }
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT ts, ip, method, path, code, rule FROM threat_log ORDER BY id DESC LIMIT 40;", -1, &st, nullptr) == SQLITE_OK) {
        std::lock_guard<std::mutex> tlk(g_threat_mtx);
        g_threats.clear();
        while (sqlite3_step(st) == SQLITE_ROW) {
            ThreatEvent ev;
            ev.ts_sec = static_cast<uint64_t>(sqlite3_column_int64(st, 0));
            const char* s_ip = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
            const char* s_m  = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
            const char* s_p  = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
            ev.code = sqlite3_column_int(st, 4);
            const char* s_r  = reinterpret_cast<const char*>(sqlite3_column_text(st, 5));
            ev.ip = s_ip ? s_ip : "";
            ev.method = s_m ? s_m : "";
            ev.path = s_p ? s_p : "";
            ev.rule = s_r ? s_r : "";
            g_threats.push_back(std::move(ev));
        }
        sqlite3_finalize(st);
    }
}

static void record_threat_event(const std::string& ip, const std::string& method,
                                const std::string& path, int code, const std::string& rule) {
    if (path == "/favicon.ico" || path == "/robots.txt" || path == "/.well-known/security.txt" || path.rfind("/apple-touch-icon", 0) == 0) return;
    ThreatEvent ev;
    ev.ts_sec = static_cast<uint64_t>(std::time(nullptr));
    ev.ip = mask_ip_addr(ip);
    ev.method = method.size() > 8 ? method.substr(0, 8) : method;
    ev.path = path.size() > 56 ? (path.substr(0, 53) + "...") : path;
    ev.code = code;
    ev.rule = rule;
    g_threats_total.fetch_add(1);
    {
        std::lock_guard<std::mutex> lk(g_threat_mtx);
        g_threats.push_front(ev);
        while (g_threats.size() > 40) g_threats.pop_back();
    }
    std::lock_guard<std::mutex> dlk(g_db_mtx);
    if (g_db) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(g_db, "INSERT INTO threat_log(ts, ip, method, path, code, rule) VALUES (?, ?, ?, ?, ?, ?);", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, static_cast<sqlite3_int64>(ev.ts_sec));
            sqlite3_bind_text(st, 2, ev.ip.c_str(), static_cast<int>(ev.ip.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, ev.method.c_str(), static_cast<int>(ev.method.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, ev.path.c_str(), static_cast<int>(ev.path.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 5, ev.code);
            sqlite3_bind_text(st, 6, ev.rule.c_str(), static_cast<int>(ev.rule.size()), SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        sqlite3_exec(g_db, "DELETE FROM threat_log WHERE id NOT IN (SELECT id FROM threat_log ORDER BY id DESC LIMIT 250);", nullptr, nullptr, nullptr);
    }
}

static bool parse_cpu_line(const std::string& line, std::string& label, CpuTimes& t) {
    std::istringstream iss(line);
    if (!(iss >> label)) return false;
    if (label.rfind("cpu", 0) != 0) return false;
    iss >> t.user >> t.nice >> t.sys >> t.idle >> t.iowait >> t.irq >> t.softirq >> t.steal;
    return true;
}

static double calc_cpu_pct(const CpuTimes& prev, const CpuTimes& curr) {
    uint64_t prev_idle = prev.idle + prev.iowait;
    uint64_t curr_idle = curr.idle + curr.iowait;
    uint64_t prev_busy = prev.user + prev.nice + prev.sys + prev.irq + prev.softirq + prev.steal;
    uint64_t curr_busy = curr.user + curr.nice + curr.sys + curr.irq + curr.softirq + curr.steal;
    uint64_t d_idle = curr_idle >= prev_idle ? (curr_idle - prev_idle) : 0;
    uint64_t d_busy = curr_busy >= prev_busy ? (curr_busy - prev_busy) : 0;
    uint64_t total = d_idle + d_busy;
    if (total == 0) return 0.0;
    return (100.0 * d_busy) / static_cast<double>(total);
}

static std::string read_cpu_model() {
    std::ifstream ifs("/proc/cpuinfo");
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("model name", 0) == 0) {
            auto pos = line.find(':');
            if (pos != std::string::npos) return trim(line.substr(pos + 1));
        }
    }
    return "x86_64 CPU";
}

static std::string read_os_pretty() {
    std::ifstream ifs("/etc/os-release");
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string val = line.substr(12);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
                val = val.substr(1, val.size() - 2);
            return val;
        }
    }
    return "Ubuntu Linux";
}

static std::vector<int> read_listening_ports() {
    std::set<int> ports;
    for (const char* path : {"/proc/net/tcp", "/proc/net/tcp6"}) {
        std::ifstream ifs(path);
        std::string line;
        std::getline(ifs, line);
        while (std::getline(ifs, line)) {
            std::istringstream iss(line);
            std::string sl, local_addr, rem_addr, st;
            if (!(iss >> sl >> local_addr >> rem_addr >> st)) continue;
            if (st == "0A") {
                auto colon = local_addr.rfind(':');
                if (colon != std::string::npos) {
                    int p = std::stoi(local_addr.substr(colon + 1), nullptr, 16);
                    if (p > 0) ports.insert(p);
                }
            }
        }
    }
    return std::vector<int>(ports.begin(), ports.end());
}

static std::vector<ProcInfo> read_top_processes(std::set<std::string>& seen_comms) {
    std::vector<ProcInfo> procs;
    seen_comms.clear();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        if (!entry.is_directory(ec)) continue;
        std::string pid_str = entry.path().filename().string();
        if (pid_str.empty() || !std::all_of(pid_str.begin(), pid_str.end(), ::isdigit)) continue;

        ProcInfo pi;
        pi.pid = std::stoi(pid_str);

        std::ifstream comm_f(entry.path() / "comm");
        if (!std::getline(comm_f, pi.name)) continue;
        pi.name = trim(pi.name);
        seen_comms.insert(pi.name);

        std::ifstream stat_f(entry.path() / "stat");
        std::string sline;
        if (std::getline(stat_f, sline)) {
            auto rparen = sline.rfind(')');
            if (rparen != std::string::npos && rparen + 2 < sline.size()) {
                std::istringstream iss(sline.substr(rparen + 2));
                std::string st;
                iss >> st;
                pi.state = st;
                std::string dummy;
                for (int i = 0; i < 16; ++i) iss >> dummy;
                long threads = 1;
                if (iss >> threads) pi.threads = static_cast<int>(threads);
            }
        }

        std::ifstream status_f(entry.path() / "status");
        std::string stline;
        while (std::getline(status_f, stline)) {
            if (stline.rfind("VmRSS:", 0) == 0) {
                std::istringstream iss(stline.substr(6));
                long kb = 0;
                if (iss >> kb) pi.rss_mb = kb / 1024.0;
                break;
            }
        }
        if (pi.rss_mb > 0.1) procs.push_back(std::move(pi));
    }

    std::sort(procs.begin(), procs.end(), [](const ProcInfo& a, const ProcInfo& b) {
        return a.rss_mb > b.rss_mb;
    });
    if (procs.size() > 14) procs.resize(14);
    return procs;
}

static void telemetry_loop(int port) {
    const std::string cpu_model = read_cpu_model();
    const std::string os_pretty = read_os_pretty();
    struct utsname uts{};
    uname(&uts);

    std::unordered_map<std::string, CpuTimes> prev_cpus;
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> prev_net;
    uint64_t prev_disk_rd = 0, prev_disk_wr = 0, prev_disk_io = 0;
    uint64_t prev_intr = 0, prev_ctxt = 0, prev_reqs = 0, prev_tcp_segs = 0;
    bool first = true;

    while (true) {
        std::unordered_map<std::string, CpuTimes> curr_cpus;
        std::vector<std::string> cpu_keys;
        uint64_t curr_intr = 0, curr_ctxt = 0;
        {
            std::ifstream ifs("/proc/stat");
            std::string line;
            while (std::getline(ifs, line)) {
                if (line.rfind("intr ", 0) == 0) {
                    std::istringstream iss(line.substr(5));
                    iss >> curr_intr;
                    continue;
                }
                if (line.rfind("ctxt ", 0) == 0) {
                    std::istringstream iss(line.substr(5));
                    iss >> curr_ctxt;
                    continue;
                }
                std::string lbl; CpuTimes t;
                if (parse_cpu_line(line, lbl, t)) {
                    curr_cpus[lbl] = t;
                    cpu_keys.push_back(lbl);
                }
            }
        }
        uint64_t intr_per_sec = (!first && curr_intr >= prev_intr) ? (curr_intr - prev_intr) : 0;
        uint64_t ctxt_per_sec = (!first && curr_ctxt >= prev_ctxt) ? (curr_ctxt - prev_ctxt) : 0;
        prev_intr = curr_intr;
        prev_ctxt = curr_ctxt;
        double total_cpu_pct = 0.0;
        std::vector<std::pair<std::string, double>> core_pcts;
        if (!first) {
            for (const auto& k : cpu_keys) {
                double pct = calc_cpu_pct(prev_cpus[k], curr_cpus[k]);
                if (k == "cpu") total_cpu_pct = pct;
                else core_pcts.push_back({k, pct});
            }
        }
        prev_cpus = std::move(curr_cpus);

        uint64_t mem_total_kb = 0, mem_avail_kb = 0, cached_kb = 0, buffers_kb = 0, swap_total_kb = 0, swap_free_kb = 0;
        {
            std::ifstream ifs("/proc/meminfo");
            std::string key, unit; uint64_t val = 0;
            while (ifs >> key >> val >> unit) {
                if (key == "MemTotal:") mem_total_kb = val;
                else if (key == "MemAvailable:") mem_avail_kb = val;
                else if (key == "Cached:") cached_kb = val;
                else if (key == "Buffers:") buffers_kb = val;
                else if (key == "SwapTotal:") swap_total_kb = val;
                else if (key == "SwapFree:") swap_free_kb = val;
            }
        }
        uint64_t mem_used_kb = mem_total_kb > mem_avail_kb ? (mem_total_kb - mem_avail_kb) : 0;
        uint64_t swap_used_kb = swap_total_kb > swap_free_kb ? (swap_total_kb - swap_free_kb) : 0;

        struct statvfs svfs{};
        double disk_total_gb = 0, disk_used_gb = 0, disk_free_gb = 0, disk_pct = 0;
        if (statvfs("/", &svfs) == 0 && svfs.f_blocks > 0) {
            double total_b = static_cast<double>(svfs.f_blocks) * svfs.f_frsize;
            double free_b  = static_cast<double>(svfs.f_bavail) * svfs.f_frsize;
            double avail_root_b = static_cast<double>(svfs.f_bfree) * svfs.f_frsize;
            double used_b = total_b - avail_root_b;
            disk_total_gb = total_b / (1024.0 * 1024.0 * 1024.0);
            disk_used_gb  = used_b / (1024.0 * 1024.0 * 1024.0);
            disk_free_gb  = free_b / (1024.0 * 1024.0 * 1024.0);
            disk_pct      = (used_b / total_b) * 100.0;
        }

        uint64_t rd_sec = 0, wr_sec = 0, tot_io = 0;
        {
            std::ifstream ifs("/proc/diskstats");
            std::string line;
            while (std::getline(ifs, line)) {
                std::istringstream iss(line);
                int maj, min; std::string dev;
                uint64_t r_io, r_mrg, r_sec, r_ms, w_io, w_mrg, w_sec;
                if (iss >> maj >> min >> dev >> r_io >> r_mrg >> r_sec >> r_ms >> w_io >> w_mrg >> w_sec) {
                    if (dev == "nvme0n1" || dev == "sda" || dev == "xvda") {
                        rd_sec = r_sec; wr_sec = w_sec; tot_io = r_io + w_io; break;
                    }
                }
            }
        }
        double disk_read_kbps = (!first && rd_sec >= prev_disk_rd) ? ((rd_sec - prev_disk_rd) * 512.0 / 1024.0) : 0.0;
        double disk_write_kbps = (!first && wr_sec >= prev_disk_wr) ? ((wr_sec - prev_disk_wr) * 512.0 / 1024.0) : 0.0;
        uint64_t disk_iops = (!first && tot_io >= prev_disk_io) ? (tot_io - prev_disk_io) : 0;
        prev_disk_rd = rd_sec; prev_disk_wr = wr_sec; prev_disk_io = tot_io;

        std::vector<NetDevSample> nets;
        {
            std::ifstream ifs("/proc/net/dev");
            std::string line;
            std::getline(ifs, line); std::getline(ifs, line);
            while (std::getline(ifs, line)) {
                auto colon = line.find(':');
                if (colon == std::string::npos) continue;
                std::string ifname = trim(line.substr(0, colon));
                if (ifname == "lo") continue;
                std::istringstream iss(line.substr(colon + 1));
                uint64_t rx_b=0, r_p=0, r_e=0, r_d=0, r_f=0, r_fr=0, r_c=0, r_m=0, tx_b=0;
                if (iss >> rx_b >> r_p >> r_e >> r_d >> r_f >> r_fr >> r_c >> r_m >> tx_b) {
                    NetDevSample nd;
                    nd.name = ifname;
                    nd.rx_bytes = rx_b;
                    nd.tx_bytes = tx_b;
                    auto it = prev_net.find(ifname);
                    if (!first && it != prev_net.end()) {
                        nd.rx_kbps = rx_b >= it->second.first ? (rx_b - it->second.first) / 1024.0 : 0.0;
                        nd.tx_kbps = tx_b >= it->second.second ? (tx_b - it->second.second) / 1024.0 : 0.0;
                    }
                    prev_net[ifname] = {rx_b, tx_b};
                    nets.push_back(std::move(nd));
                }
            }
        }

        struct sysinfo si{};
        sysinfo(&si);
        double load1 = si.loads[0] / 65536.0;
        double load5 = si.loads[1] / 65536.0;
        double load15 = si.loads[2] / 65536.0;
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);

        std::set<std::string> seen_comms;
        auto procs = read_top_processes(seen_comms);
        auto ports = read_listening_ports();

        double ram_pct = mem_total_kb > 0 ? (100.0 * mem_used_kb / mem_total_kb) : 0.0;
        double swap_pct = swap_total_kb > 0 ? (100.0 * swap_used_kb / swap_total_kb) : 0.0;
        std::string health = "HEALTHY";
        if (total_cpu_pct > 90.0 || ram_pct > 92.0 || disk_pct > 92.0) health = "CRITICAL";
        else if (total_cpu_pct > 70.0 || ram_pct > 80.0 || disk_pct > 80.0) health = "ELEVATED";

        auto srv_up = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - g_start_time).count();

        bool desktop_up = (seen_comms.count("Xvfb") > 0 && seen_comms.count("x11vnc") > 0);
        bool docker_up = (seen_comms.count("dockerd") > 0);
        bool prized_up = (seen_comms.count("prized-agent") > 0);
        bool sshd_up = (seen_comms.count("sshd") > 0);

        uint64_t cur_reqs = g_req_count.load();
        uint64_t req_per_min = (!first && cur_reqs >= prev_reqs) ? ((cur_reqs - prev_reqs) * 60) : 0;
        prev_reqs = cur_reqs;

        uint64_t tcp_estab = 0, curr_tcp_segs = 0;
        {
            std::ifstream sfs("/proc/net/snmp");
            std::string hline, vline;
            while (std::getline(sfs, hline)) {
                if (hline.rfind("Tcp:", 0) == 0 && std::getline(sfs, vline) && vline.rfind("Tcp:", 0) == 0) {
                    std::istringstream hs(hline), vs(vline);
                    std::string hk, vk;
                    uint64_t in_segs = 0, out_segs = 0;
                    while (hs >> hk && vs >> vk) {
                        if (hk == "CurrEstab") { try { tcp_estab = std::stoull(vk); } catch (...) {} }
                        else if (hk == "InSegs") { try { in_segs = std::stoull(vk); } catch (...) {} }
                        else if (hk == "OutSegs") { try { out_segs = std::stoull(vk); } catch (...) {} }
                    }
                    curr_tcp_segs = in_segs + out_segs;
                    break;
                }
            }
        }
        uint64_t tcp_seg_per_sec = (!first && curr_tcp_segs >= prev_tcp_segs) ? (curr_tcp_segs - prev_tcp_segs) : 0;
        prev_tcp_segs = curr_tcp_segs;

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2);
        oss << "{"
            << "\"engine\":\"C++17 POSIX + WebSocket VNC Engine\","
            << "\"health\":\"" << health << "\","
            << "\"host\":\"" << json_escape(uts.nodename) << "\","
            << "\"os\":\"" << json_escape(os_pretty) << "\","
            << "\"arch\":\"" << json_escape(uts.machine) << "\","
            << "\"kernel\":\"" << json_escape(uts.release) << "\","
            << "\"cpu_model\":\"" << json_escape(cpu_model) << "\","
            << "\"port\":" << port << ","
            << "\"cpus\":" << cpus << ","
            << "\"cpu_pct\":" << total_cpu_pct << ","
            << "\"intr_per_sec\":" << intr_per_sec << ","
            << "\"ctxt_per_sec\":" << ctxt_per_sec << ","
            << "\"cores\":[";
        for (size_t i = 0; i < core_pcts.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"name\":\"" << core_pcts[i].first << "\",\"pct\":" << core_pcts[i].second << "}";
        }
        oss << "],"
            << "\"load_1m\":" << load1 << ","
            << "\"load_5m\":" << load5 << ","
            << "\"load_15m\":" << load15 << ","
            << "\"uptime_sec\":" << si.uptime << ","
            << "\"server_uptime_sec\":" << srv_up << ","
            << "\"requests_served\":" << cur_reqs << ","
            << "\"req_per_min\":" << req_per_min << ","
            << "\"vnc_viewers\":" << g_ws_clients.load() << ","
            << "\"security\":{"
                << "\"unlock_denied\":" << g_unlock_denied.load() << ","
                << "\"unlock_blocked\":" << g_unlock_blocked.load()
            << "},"
            << "\"tcp\":{\"estab\":" << tcp_estab << ",\"seg_per_sec\":" << tcp_seg_per_sec << "},"
            << "\"total_ram_mb\":" << (mem_total_kb / 1024) << ","
            << "\"used_ram_mb\":" << (mem_used_kb / 1024) << ","
            << "\"free_ram_mb\":" << (mem_avail_kb / 1024) << ","
            << "\"cached_mb\":" << ((cached_kb + buffers_kb) / 1024) << ","
            << "\"ram_pct\":" << ram_pct << ","
            << "\"swap_total_mb\":" << (swap_total_kb / 1024) << ","
            << "\"swap_used_mb\":" << (swap_used_kb / 1024) << ","
            << "\"swap_pct\":" << swap_pct << ","
            << "\"disk_total_gb\":" << disk_total_gb << ","
            << "\"disk_used_gb\":" << disk_used_gb << ","
            << "\"disk_free_gb\":" << disk_free_gb << ","
            << "\"disk_pct\":" << disk_pct << ","
            << "\"disk_read_kbps\":" << disk_read_kbps << ","
            << "\"disk_write_kbps\":" << disk_write_kbps << ","
            << "\"disk_iops\":" << disk_iops << ","
            << "\"procs_total\":" << si.procs << ","
            << "\"services\":{"
                << "\"cpp_server\":true,"
                << "\"desktop_vnc\":" << (desktop_up ? "true" : "false") << ","
                << "\"docker\":" << (docker_up ? "true" : "false") << ","
                << "\"prized_agent\":" << (prized_up ? "true" : "false") << ","
                << "\"sshd\":" << (sshd_up ? "true" : "false")
            << "},"
            << "\"network\":[";
        for (size_t i = 0; i < nets.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"iface\":\"" << json_escape(nets[i].name) << "\","
                << "\"rx_mb\":" << (nets[i].rx_bytes / (1024.0 * 1024.0)) << ","
                << "\"tx_mb\":" << (nets[i].tx_bytes / (1024.0 * 1024.0)) << ","
                << "\"rx_kbps\":" << nets[i].rx_kbps << ","
                << "\"tx_kbps\":" << nets[i].tx_kbps << "}";
        }
        oss << "],\"ports\":[";
        for (size_t i = 0; i < ports.size(); ++i) {
            if (i) oss << ",";
            oss << ports[i];
        }
        oss << "],\"processes\":[";
        for (size_t i = 0; i < procs.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"pid\":" << procs[i].pid
                << ",\"name\":\"" << json_escape(procs[i].name) << "\""
                << ",\"state\":\"" << json_escape(procs[i].state) << "\""
                << ",\"rss_mb\":" << procs[i].rss_mb
                << ",\"threads\":" << procs[i].threads << "}";
        }
        oss << "],\"threats_total\":" << g_threats_total.load() << ",\"threats\":[";
        {
            std::lock_guard<std::mutex> tlk(g_threat_mtx);
            size_t tcnt = std::min<size_t>(20, g_threats.size());
            for (size_t i = 0; i < tcnt; ++i) {
                if (i) oss << ",";
                const auto& te = g_threats[i];
                oss << "{\"ts\":" << te.ts_sec
                    << ",\"ip\":\"" << json_escape(te.ip) << "\""
                    << ",\"method\":\"" << json_escape(te.method) << "\""
                    << ",\"path\":\"" << json_escape(te.path) << "\""
                    << ",\"code\":" << te.code
                    << ",\"rule\":\"" << json_escape(te.rule) << "\"}";
            }
        }
        oss << "]}";

        {
            std::lock_guard<std::mutex> lk(g_telem_mtx);
            g_telem.json = oss.str();
            g_telem.seq++;
        }
        g_telem_cv.notify_all();
        first = false;
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

// ---------- Static File & HTTP Helpers ----------
static std::string get_mime_type(const std::string& path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = to_lower(path.substr(dot));
    static const std::unordered_map<std::string, std::string> mimes = {
        {".html", "text/html; charset=utf-8"},
        {".htm", "text/html; charset=utf-8"},
        {".css", "text/css; charset=utf-8"},
        {".js", "application/javascript; charset=utf-8"},
        {".mjs", "application/javascript; charset=utf-8"},
        {".json", "application/json; charset=utf-8"},
        {".svg", "image/svg+xml"},
        {".png", "image/png"},
        {".jpg", "image/jpeg"},
        {".jpeg", "image/jpeg"},
        {".gif", "image/gif"},
        {".webp", "image/webp"},
        {".pdf", "application/pdf"},
        {".zip", "application/zip"},
        {".gz", "application/gzip"},
        {".csv", "text/csv; charset=utf-8"},
        {".md", "text/markdown; charset=utf-8"},
        {".ico", "image/x-icon"},
        {".woff", "font/woff"},
        {".woff2", "font/woff2"},
        {".ttf", "font/ttf"},
        {".txt", "text/plain; charset=utf-8"},
        {".py", "text/plain; charset=utf-8"},
        {".sh", "text/plain; charset=utf-8"},
        {".cpp", "text/plain; charset=utf-8"},
        {".h", "text/plain; charset=utf-8"},
        {".mp4", "video/mp4"},
        {".m4v", "video/mp4"},
        {".webm", "video/webm"},
        {".mov", "video/quicktime"},
        {".mkv", "video/x-matroska"},
        {".ogg", "audio/ogg"},
        {".wav", "audio/wav"},
        {".m4a", "audio/mp4"},
        {".mp3", "audio/mpeg"},
        {".apk", "application/vnd.android.package-archive"}
    };
    auto it = mimes.find(ext);
    return it != mimes.end() ? it->second : "application/octet-stream";
}

static bool is_video_ext(const std::string& ext) {
    return ext == ".mp4" || ext == ".webm" || ext == ".mov" || ext == ".mkv" || ext == ".m4v";
}

static bool is_image_ext(const std::string& ext) {
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" || ext == ".webp";
}

static std::string sanitize_vault_filename(const std::string& raw_name, bool allow_general) {
    std::string name;
    for (unsigned char c : raw_name) {
        if (std::isalnum(c) || c == '.' || c == '_' || c == '-') name.push_back(static_cast<char>(c));
        else if (c == ' ') name.push_back('_');
    }
    while (!name.empty() && name.front() == '.') name.erase(name.begin());
    if (name.empty() || name.find("..") != std::string::npos) return "";
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = to_lower(name.substr(dot));
    static const std::set<std::string> allowed = {
        ".mp4", ".webm", ".mov", ".mkv", ".m4v",
        ".ogg", ".wav", ".m4a", ".mp3",
        ".png", ".jpg", ".jpeg", ".gif", ".webp",
        ".pdf", ".txt", ".md", ".json", ".csv", ".apk",
        ".zip", ".tar", ".gz", ".py", ".sh", ".cpp", ".h", ".js", ".html", ".css"
    };
    if (!allow_general && !is_video_ext(ext)) return "";
    if (allow_general && allowed.count(ext) == 0) return "";
    if (name.size() > 120) name = name.substr(0, 110) + ext;
    return name;
}

static std::string extract_query_param(const std::string& full_target, const std::string& key) {
    auto qpos = full_target.find('?');
    if (qpos == std::string::npos) return "";
    std::istringstream iss(full_target.substr(qpos + 1));
    std::string pair;
    while (std::getline(iss, pair, '&')) {
        auto eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            std::string val = pair.substr(eq + 1);
            std::string decoded;
            for (size_t i = 0; i < val.size(); ++i) {
                if (val[i] == '%' && i + 2 < val.size()) {
                    try {
                        decoded.push_back(static_cast<char>(std::stoi(val.substr(i + 1, 2), nullptr, 16)));
                        i += 2;
                        continue;
                    } catch (...) {}
                } else if (val[i] == '+') {
                    decoded.push_back(' ');
                    continue;
                }
                decoded.push_back(val[i]);
            }
            return decoded;
        }
    }
    return "";
}

static void send_http_response(int client_fd, const std::string& status, const std::string& content_type,
                               const std::string& body, bool head_only = false,
                               const std::string& extra_headers = "",
                               const std::string& cache_control = "no-store");

static void stream_video_file(int client_fd, const fs::path& vpath, const std::string& range_hdr, bool head_only,
                              const std::string& extra_headers = "") {
    std::error_code ec;
    uint64_t file_size = fs::file_size(vpath, ec);
    if (ec) {
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        return;
    }

    bool is_partial = false;
    uint64_t start = 0;
    uint64_t end = (file_size > 0) ? (file_size - 1) : 0;

    std::string rl = to_lower(range_hdr);
    if (rl.rfind("bytes=", 0) == 0 && file_size > 0) {
        std::string spec = rl.substr(6);
        auto dash = spec.find('-');
        if (dash != std::string::npos) {
            std::string s_part = trim(spec.substr(0, dash));
            std::string e_part = trim(spec.substr(dash + 1));
            try {
                if (!s_part.empty()) {
                    start = std::stoull(s_part);
                    if (!e_part.empty()) end = std::stoull(e_part);
                } else if (!e_part.empty()) {
                    uint64_t suffix = std::stoull(e_part);
                    start = (suffix >= file_size) ? 0 : (file_size - suffix);
                }
                if (start < file_size) {
                    if (end >= file_size) end = file_size - 1;
                    if (start <= end) is_partial = true;
                } else {
                    send_http_response(client_fd, "416 Range Not Satisfiable", "text/plain", "", head_only,
                                       "Content-Range: bytes */" + std::to_string(file_size) + "\r\n");
                    return;
                }
            } catch (...) {}
        }
    }

    uint64_t content_len = (file_size == 0) ? 0 : (end - start + 1);
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << (is_partial ? "206 Partial Content" : "200 OK") << "\r\n"
        << "Content-Type: " << get_mime_type(vpath.string()) << "\r\n"
        << "Accept-Ranges: bytes\r\n"
        << "Content-Length: " << content_len << "\r\n"
        << "Cache-Control: no-store\r\n"
        << extra_headers;
    if (is_partial) {
        hdr << "Content-Range: bytes " << start << "-" << end << "/" << file_size << "\r\n";
    }
    hdr << "Connection: close\r\n\r\n";
    std::string h = hdr.str();
    if (!send_all(client_fd, h.data(), h.size()) || head_only || content_len == 0) return;

    std::ifstream ifs(vpath, std::ios::binary);
    if (!ifs) return;
    ifs.seekg(static_cast<std::streamoff>(start));
    std::vector<char> buf(65536);
    uint64_t remaining = content_len;
    while (remaining > 0 && ifs) {
        size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, buf.size()));
        ifs.read(buf.data(), static_cast<std::streamsize>(to_read));
        std::streamsize got = ifs.gcount();
        if (got <= 0) break;
        if (!send_all(client_fd, buf.data(), static_cast<size_t>(got))) break;
        remaining -= static_cast<uint64_t>(got);
    }
}

static std::string read_file(const fs::path& p, bool& ok) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) { ok = false; return ""; }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    ok = true;
    return oss.str();
}

static void send_http_response(int client_fd, const std::string& status, const std::string& content_type,
                               const std::string& body, bool head_only,
                               const std::string& extra_headers,
                               const std::string& cache_control) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << status << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Cache-Control: " << cache_control << "\r\n"
        << "X-Content-Type-Options: nosniff\r\n"
        << "X-Frame-Options: SAMEORIGIN\r\n"
        << "Referrer-Policy: no-referrer\r\n"
        << "Permissions-Policy: camera=(), microphone=(), geolocation=()\r\n"
        << extra_headers
        << "Connection: close\r\n\r\n";
    std::string h = hdr.str();
    send_all(client_fd, h.data(), h.size());
    if (!head_only && !body.empty()) send_all(client_fd, body.data(), body.size());
}

// ---------- WebSocket -> VNC (127.0.0.1:5900 or 5901) Bridge ----------
static bool send_ws_frame(int fd, std::mutex& mtx, uint8_t opcode, const uint8_t* payload, size_t len) {
    uint8_t hdr[10];
    size_t hlen = 2;
    hdr[0] = static_cast<uint8_t>(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[1] = static_cast<uint8_t>(len);
    } else if (len <= 65535) {
        hdr[1] = 126;
        hdr[2] = static_cast<uint8_t>((len >> 8) & 0xFF);
        hdr[3] = static_cast<uint8_t>(len & 0xFF);
        hlen = 4;
    } else {
        hdr[1] = 127;
        for (int i = 0; i < 8; ++i) hdr[2 + i] = static_cast<uint8_t>((len >> ((7 - i) * 8)) & 0xFF);
        hlen = 10;
    }
    std::lock_guard<std::mutex> lk(mtx);
    if (!send_all(fd, hdr, hlen)) return false;
    if (len > 0 && !send_all(fd, payload, len)) return false;
    return true;
}

static void handle_websocket_vnc(int client_fd, const std::string& ws_key, const std::string& ws_proto, int vnc_port) {
    int vnc_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (vnc_fd < 0) {
        send_http_response(client_fd, "502 Bad Gateway", "text/plain", "VNC socket error");
        close(client_fd);
        return;
    }

    sockaddr_in vaddr{};
    vaddr.sin_family = AF_INET;
    vaddr.sin_port = htons(static_cast<uint16_t>(vnc_port));
    inet_pton(AF_INET, "127.0.0.1", &vaddr.sin_addr);

    if (connect(vnc_fd, reinterpret_cast<sockaddr*>(&vaddr), sizeof(vaddr)) < 0) {
        close(vnc_fd);
        send_http_response(client_fd, "502 Bad Gateway", "text/plain", "VNC desktop unavailable");
        close(client_fd);
        return;
    }
    int nodelay = 1;
    setsockopt(vnc_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    std::string accept_src = ws_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string accept_b64 = base64_encode(sha1_bytes(accept_src));

    std::ostringstream resp;
    resp << "HTTP/1.1 101 Switching Protocols\r\n"
         << "Upgrade: websocket\r\n"
         << "Connection: Upgrade\r\n"
         << "Sec-WebSocket-Accept: " << accept_b64 << "\r\n";
    if (!ws_proto.empty()) {
        std::string chosen = ws_proto;
        if (chosen.find("binary") != std::string::npos) chosen = "binary";
        else {
            auto comma = chosen.find(',');
            if (comma != std::string::npos) chosen = trim(chosen.substr(0, comma));
        }
        resp << "Sec-WebSocket-Protocol: " << chosen << "\r\n";
    }
    resp << "\r\n";
    std::string rstr = resp.str();
    if (!send_all(client_fd, rstr.data(), rstr.size())) {
        close(vnc_fd);
        close(client_fd);
        return;
    }

    g_ws_clients++;
    std::mutex ws_write_mtx;
    std::atomic<bool> alive{true};

    std::thread vnc_to_ws([&]() {
        uint8_t buf[32768];
        while (alive.load()) {
            ssize_t n = recv(vnc_fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            if (!send_ws_frame(client_fd, ws_write_mtx, 0x2, buf, static_cast<size_t>(n))) break;
        }
        alive.store(false);
        shutdown(client_fd, SHUT_RDWR);
    });

    while (alive.load()) {
        uint8_t hdr2[2];
        if (!recv_exact(client_fd, hdr2, 2)) break;
        uint8_t opcode = hdr2[0] & 0x0F;
        bool masked = (hdr2[1] & 0x80) != 0;
        uint64_t plen = hdr2[1] & 0x7F;

        if (plen == 126) {
            uint8_t ext[2];
            if (!recv_exact(client_fd, ext, 2)) break;
            plen = (uint64_t(ext[0]) << 8) | ext[1];
        } else if (plen == 127) {
            uint8_t ext[8];
            if (!recv_exact(client_fd, ext, 8)) break;
            plen = 0;
            for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
        }
        if (plen > 16ULL * 1024ULL * 1024ULL) break;

        uint8_t mask[4] = {0, 0, 0, 0};
        if (masked && !recv_exact(client_fd, mask, 4)) break;

        std::vector<uint8_t> payload(static_cast<size_t>(plen));
        if (plen > 0 && !recv_exact(client_fd, payload.data(), static_cast<size_t>(plen))) break;
        if (masked) {
            for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
        }

        if (opcode == 0x8) {
            send_ws_frame(client_fd, ws_write_mtx, 0x8, nullptr, 0);
            break;
        } else if (opcode == 0x9) {
            send_ws_frame(client_fd, ws_write_mtx, 0xA, payload.data(), payload.size());
        } else if (opcode == 0x1 || opcode == 0x2 || opcode == 0x0) {
            if (!payload.empty() && !send_all(vnc_fd, payload.data(), payload.size())) break;
        }
    }

    alive.store(false);
    shutdown(vnc_fd, SHUT_RDWR);
    if (vnc_to_ws.joinable()) vnc_to_ws.join();
    close(vnc_fd);
    close(client_fd);
    g_ws_clients--;
}

static void handle_websocket_telemetry(int client_fd, const std::string& ws_key) {
    std::string accept_src = ws_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string accept_b64 = base64_encode(sha1_bytes(accept_src));
    std::ostringstream resp;
    resp << "HTTP/1.1 101 Switching Protocols\r\n"
         << "Upgrade: websocket\r\n"
         << "Connection: Upgrade\r\n"
         << "Sec-WebSocket-Accept: " << accept_b64 << "\r\n\r\n";
    std::string rstr = resp.str();
    if (!send_all(client_fd, rstr.data(), rstr.size())) {
        close(client_fd);
        return;
    }

    g_telem_ws_clients++;
    std::mutex ws_mtx;
    std::atomic<bool> alive{true};

    std::thread reader([&]() {
        while (alive.load()) {
            uint8_t hdr2[2];
            if (!recv_exact(client_fd, hdr2, 2)) break;
            uint8_t opcode = hdr2[0] & 0x0F;
            bool masked = (hdr2[1] & 0x80) != 0;
            uint64_t plen = hdr2[1] & 0x7F;
            if (plen == 126) {
                uint8_t ext[2]; if (!recv_exact(client_fd, ext, 2)) break;
                plen = (uint64_t(ext[0]) << 8) | ext[1];
            } else if (plen == 127) {
                uint8_t ext[8]; if (!recv_exact(client_fd, ext, 8)) break;
                plen = 0; for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
            }
            if (plen > 65536) break;
            uint8_t mask[4] = {0, 0, 0, 0};
            if (masked && !recv_exact(client_fd, mask, 4)) break;
            std::vector<uint8_t> payload(static_cast<size_t>(plen));
            if (plen > 0 && !recv_exact(client_fd, payload.data(), static_cast<size_t>(plen))) break;
            if (masked) for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
            if (opcode == 0x8) { send_ws_frame(client_fd, ws_mtx, 0x8, nullptr, 0); break; }
            if (opcode == 0x9) send_ws_frame(client_fd, ws_mtx, 0xA, payload.data(), payload.size());
        }
        alive.store(false);
        g_telem_cv.notify_all();
    });

    uint64_t last_seq = 0;
    while (alive.load()) {
        std::string payload;
        {
            std::unique_lock<std::mutex> lk(g_telem_mtx);
            g_telem_cv.wait_for(lk, std::chrono::seconds(2), [&]() {
                return !alive.load() || g_telem.seq != last_seq;
            });
            if (!alive.load()) break;
            if (g_telem.seq != last_seq && !g_telem.json.empty()) {
                payload = g_telem.json;
                last_seq = g_telem.seq;
            }
        }
        if (!payload.empty()) {
            if (!send_ws_frame(client_fd, ws_mtx, 0x1, reinterpret_cast<const uint8_t*>(payload.data()), payload.size())) break;
        }
    }

    alive.store(false);
    shutdown(client_fd, SHUT_RDWR);
    if (reader.joinable()) reader.join();
    close(client_fd);
    g_telem_ws_clients--;
}

// ---------- Safe Hardcoded Read-Only Tactical Shell (Zero system()/popen()) ----------
static std::string run_readonly_shell_cmd(const std::string& raw_cmd) {
    std::string cmd = trim(raw_cmd);
    if (cmd == "help") {
        return "Live Read-Only Node Commands (hardcoded kernel readers):\n"
               "  whoami          - active operative & runtime identity\n"
               "  health          - live node health, WS clients & threat counters\n"
               "  uname -a        - live Linux kernel & CPU architecture\n"
               "  uptime          - live system uptime & load averages\n"
               "  free -m         - real /proc/meminfo RAM & swap breakdown\n"
               "  df -h           - real statvfs('/') NVMe storage usage\n"
               "  top             - top running /proc tasks by RSS memory\n"
               "  ss -tuln        - open TCP listening sockets (/proc/net/tcp)\n"
               "  cat /proc/cpuinfo - CPU model, cores & live loadavg\n"
               "  skills          - verified security arsenal\n"
               "  repos           - verified GitHub security repositories\n"
               "  clear           - clear terminal output";
    }
    if (cmd == "health") {
        struct sysinfo si{}; sysinfo(&si);
        auto srv_up = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_start_time).count();
        std::ostringstream o;
        o << std::fixed << std::setprecision(2)
          << "NODE      : guava (Ubuntu 24.04 // C++17 Hardened)\n"
          << "LOAD AVG  : " << (si.loads[0]/65536.0) << " / " << (si.loads[1]/65536.0) << " / " << (si.loads[2]/65536.0) << "\n"
          << "SERVER UP : " << srv_up << "s · HTTP Reqs: " << g_req_count.load() << "\n"
          << "WS LIVE   : " << g_ws_clients.load() << " VNC · " << g_telem_ws_clients.load() << " Telemetry\n"
          << "BLOCKS    : " << g_threats_total.load() << " intercepted · " << g_unlock_blocked.load() << " rate-429";
        return o.str();
    }
    if (cmd == "whoami") {
        struct utsname u{}; uname(&u);
        return "OPERATIVE : Suraj (Cyber Expert) // Age: 18 // Level-5\n"
               "RUNTIME   : cyber@" + std::string(u.nodename) + " (uid=" + std::to_string(getuid()) + ")\n"
               "ENGINE    : C++17 Telemetry + WebSocket Push Server (127.0.0.1)\n"
               "STATUS    : Active Red Teamer // Zero-Trust Guard Enabled";
    }
    if (cmd == "uname" || cmd == "uname -a") {
        struct utsname u{}; uname(&u);
        return std::string(u.sysname) + " " + u.nodename + " " + u.release + " " + u.version + " " + u.machine + " GNU/Linux";
    }
    if (cmd == "uptime") {
        struct sysinfo si{}; sysinfo(&si);
        long d = si.uptime / 86400, h = (si.uptime % 86400) / 3600, m = (si.uptime % 3600) / 60, s = si.uptime % 60;
        std::ostringstream o;
        o << std::fixed << std::setprecision(2)
          << "up " << d << "d " << h << "h " << m << "m " << s << "s,  "
          << g_ws_clients.load() << " VNC viewers,  " << g_telem_ws_clients.load() << " WS telemetry clients,  "
          << "load average: " << (si.loads[0]/65536.0) << ", " << (si.loads[1]/65536.0) << ", " << (si.loads[2]/65536.0);
        return o.str();
    }
    if (cmd == "free" || cmd == "free -m") {
        uint64_t mt=0, ma=0, mf=0, cb=0, st=0, sf=0;
        std::ifstream ifs("/proc/meminfo");
        std::string k, u; uint64_t v=0;
        while (ifs >> k >> v >> u) {
            if (k == "MemTotal:") mt = v;
            else if (k == "MemAvailable:") ma = v;
            else if (k == "MemFree:") mf = v;
            else if (k == "Cached:") cb += v;
            else if (k == "Buffers:") cb += v;
            else if (k == "SwapTotal:") st = v;
            else if (k == "SwapFree:") sf = v;
        }
        uint64_t mu = mt > ma ? (mt - ma) : 0;
        uint64_t su = st > sf ? (st - sf) : 0;
        std::ostringstream o;
        o << "               total        used        free   buff/cache   available\n"
          << "Mem:       " << std::setw(7) << (mt/1024) << " MB  " << std::setw(7) << (mu/1024) << " MB  "
          << std::setw(7) << (mf/1024) << " MB  " << std::setw(8) << (cb/1024) << " MB  " << std::setw(7) << (ma/1024) << " MB\n"
          << "Swap:      " << std::setw(7) << (st/1024) << " MB  " << std::setw(7) << (su/1024) << " MB  "
          << std::setw(7) << (sf/1024) << " MB";
        return o.str();
    }
    if (cmd == "df" || cmd == "df -h") {
        struct statvfs sv{};
        if (statvfs("/", &sv) != 0 || sv.f_blocks == 0) return "df: unavailable";
        double tot = double(sv.f_blocks) * sv.f_frsize / (1024.0*1024.0*1024.0);
        double used = double(sv.f_blocks - sv.f_bfree) * sv.f_frsize / (1024.0*1024.0*1024.0);
        double avail = double(sv.f_bavail) * sv.f_frsize / (1024.0*1024.0*1024.0);
        double pct = (used / tot) * 100.0;
        std::ostringstream o;
        o << std::fixed << std::setprecision(2)
          << "Filesystem      Size      Used     Avail  Use%  Mounted on\n"
          << "/dev/root      " << std::setw(5) << tot << "G   " << std::setw(5) << used << "G   "
          << std::setw(5) << avail << "G   " << std::setprecision(1) << pct << "%   /";
        return o.str();
    }
    if (cmd == "top" || cmd == "ps") {
        std::set<std::string> comms;
        auto procs = read_top_processes(comms);
        std::ostringstream o;
        o << "PID      STATE  THR     RSS_MB  COMMAND\n";
        size_t n = std::min<size_t>(10, procs.size());
        for (size_t i = 0; i < n; ++i) {
            o << std::left << std::setw(9) << procs[i].pid
              << std::setw(7) << procs[i].state
              << std::setw(6) << procs[i].threads
              << std::right << std::setw(7) << std::fixed << std::setprecision(1) << procs[i].rss_mb << "  "
              << std::left << procs[i].name << (i + 1 < n ? "\n" : "");
        }
        return o.str();
    }
    if (cmd == "ss -tuln" || cmd == "ports") {
        auto ports = read_listening_ports();
        std::ostringstream o;
        o << "Open TCP LISTEN sockets on node (" << ports.size() << "):\n";
        for (size_t i = 0; i < ports.size(); ++i) {
            o << "  TCP :" << ports[i] << "  LISTEN\n";
        }
        return o.str();
    }
    if (cmd == "cat /proc/cpuinfo" || cmd == "lscpu") {
        struct utsname u{}; uname(&u);
        std::string loadline;
        std::ifstream la("/proc/loadavg"); std::getline(la, loadline);
        return "Model   : " + read_cpu_model() + "\nArch    : " + std::string(u.machine) +
               "\nvCPUs   : " + std::to_string(sysconf(_SC_NPROCESSORS_ONLN)) +
               "\nLoadAvg : " + loadline;
    }
    if (cmd == "skills") {
        return "{\n  \"offensive\": [\"OWASP Top 10\", \"Burp Suite Pro\", \"Nmap\", \"Wireshark\", \"Metasploit\"],\n"
               "  \"sandboxing\": [\"cyberroot\", \"PRoot\", \"Linux Namespaces\"],\n"
               "  \"crypto\": [\"AES-256-GCM\", \"PBKDF2\", \"Zero-Trust SSH\"]\n}";
    }
    if (cmd == "repos") {
        return "drwxr-xr-x cyberroot/\ndrwxr-xr-x SleepGuard-AI-Browser-Protector/\n"
               "drwxr-xr-x cybervps-space-station/\ndrwxr-xr-x cybercalling-hub/";
    }
    return "bash: " + cmd + ": restricted read-only node shell (type 'help' for live Linux commands)";
}

static int run_fixed_exec(const char* bin, const std::vector<const char*>& args, std::string& out) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]); close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        std::vector<char*> cargs;
        for (const char* a : args) cargs.push_back(const_cast<char*>(a));
        cargs.push_back(nullptr);
        execv(bin, cargs.data());
        _exit(127);
    }
    close(pipefd[1]);
    out.clear();
    char buf[2048];
    ssize_t n;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0 && out.size() < 65536) {
        out.append(buf, static_cast<size_t>(n));
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool is_local_port_open(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    bool ok = false;
    if (rc == 0) {
        ok = true;
    } else if (errno == EINPROGRESS) {
        pollfd pfd{fd, POLLOUT, 0};
        if (poll(&pfd, 1, 150) > 0 && (pfd.revents & POLLOUT)) {
            int err = 0;
            socklen_t len = sizeof(err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) ok = true;
        }
    }
    close(fd);
    return ok;
}

static bool spawn_detached_exec(const char* bin, const std::vector<const char*>& args) {
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        pid_t pid2 = fork();
        if (pid2 < 0) _exit(127);
        if (pid2 > 0) _exit(0);
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        std::vector<char*> cargs;
        for (const char* a : args) cargs.push_back(const_cast<char*>(a));
        cargs.push_back(nullptr);
        execv(bin, cargs.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool is_i3lock_active() {
    std::string out;
    return run_fixed_exec("/usr/bin/pgrep", {"pgrep", "-u", "cyber", "-x", "i3lock"}, out) == 0;
}

static bool execute_control_action(const std::string& act, std::string& msg, std::string& extra_json) {
    msg.clear();
    extra_json.clear();
    if (act == "start-vnc") {
        std::string out;
        int rc = run_fixed_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "start", "guava-desktop.service"}, out);
        if (rc == 0) {
            for (int i = 0; i < 20; ++i) {
                if (is_local_port_open(5901)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
        bool ok = (rc == 0);
        msg = ok ? (is_local_port_open(5901) ? "VNC Desktop started (:99 / ports 5900+5901 ready)" : "VNC service started (initializing display)")
                 : ("Start failed: " + trim(out));
        return ok;
    }
    if (act == "stop-vnc") {
        std::string out;
        int rc = run_fixed_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "stop", "guava-desktop.service"}, out);
        if (rc == 0) {
            for (int i = 0; i < 8; ++i) {
                if (!is_local_port_open(5901)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            }
        }
        bool ok = (rc == 0);
        msg = ok ? "VNC Desktop stopped" : ("Stop failed: " + trim(out));
        return ok;
    }
    if (act == "restart-vnc" || act == "restart-desktop") {
        std::string out;
        int rc = run_fixed_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "restart", "guava-desktop.service"}, out);
        if (rc == 0) {
            for (int i = 0; i < 20; ++i) {
                if (is_local_port_open(5901)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
        bool ok = (rc == 0);
        msg = ok ? "guava-desktop.service restarted" : ("Restart failed: " + trim(out));
        return ok;
    }
    if (act == "screenshot") {
        if (!is_local_port_open(5901)) {
            msg = "VNC Display :99 is stopped. Start VNC first.";
            return false;
        }
        std::error_code ec;
        fs::create_directories(kVaultFilesDir, ec);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::string fname = "shot_" + std::to_string(ms) + ".png";
        fs::path fpath = fs::path(kVaultFilesDir) / fname;
        std::string fpath_str = fpath.string();
        std::string out;
        int rc = run_fixed_exec("/usr/bin/env", {"env", "DISPLAY=:99", "/usr/bin/scrot", "-o", fpath_str.c_str()}, out);
        bool ok = (rc == 0 && fs::is_regular_file(fpath, ec));
        if (ok) {
            uint64_t fsz = fs::file_size(fpath, ec);
            msg = "Screenshot captured: " + fname;
            extra_json = ",\"file\":\"" + json_escape(fname) + "\",\"url\":\"/api/vault/file/" + json_escape(fname) +
                         "\",\"size_bytes\":" + std::to_string(fsz);
        } else {
            msg = "Screenshot failed: " + trim(out);
        }
        return ok;
    }
    if (act == "lock-screen") {
        if (!is_local_port_open(5901)) {
            msg = "VNC Display :99 is stopped.";
            return false;
        }
        if (is_i3lock_active()) {
            msg = "Display :99 is already locked (i3lock active)";
            return true;
        }
        bool ok = spawn_detached_exec("/usr/bin/env", {"env", "DISPLAY=:99", "/usr/bin/i3lock", "-n", "-c", "05070b"});
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        msg = ok ? "Display :99 locked via i3lock" : "Failed to launch screen lock";
        return ok;
    }
    if (act == "unlock-screen") {
        std::string out;
        run_fixed_exec("/usr/bin/pkill", {"pkill", "-u", "cyber", "-x", "i3lock"}, out);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        msg = "Display :99 unlocked";
        return true;
    }
    if (act == "shutdown") {
        bool ok = spawn_detached_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "poweroff", "--no-block"});
        msg = ok ? "System shutdown initiated on guava" : "Failed to initiate shutdown";
        return ok;
    }
    if (act == "restart") {
        bool ok = spawn_detached_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "reboot", "--no-block"});
        msg = ok ? "System reboot initiated on guava" : "Failed to initiate reboot";
        return ok;
    }
    if (act == "sync-uptime") {
        std::string out;
        int rc = run_fixed_exec("/usr/bin/sudo", {"sudo", "-n", "/usr/bin/systemctl", "restart", "guava-uptime.service"}, out);
        bool ok = (rc == 0);
        msg = ok ? "UptimeRobot & GitHub sync triggered" : ("Sync failed: " + trim(out));
        return ok;
    }
    if (act == "purge-burns") {
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        if (g_db) {
            sqlite3_exec(g_db, "DELETE FROM burn_notes WHERE expires_at <= strftime('%s','now');", nullptr, nullptr, nullptr);
            msg = "Expired burn notes purged (" + std::to_string(sqlite3_changes(g_db)) + " removed)";
            return true;
        }
        msg = "Database unavailable";
        return false;
    }
    if (act == "clear-threats") {
        {
            std::lock_guard<std::mutex> dlk(g_db_mtx);
            if (g_db) sqlite3_exec(g_db, "DELETE FROM threat_log;", nullptr, nullptr, nullptr);
        }
        {
            std::lock_guard<std::mutex> tlk(g_threat_mtx);
            g_threats.clear();
        }
        g_threats_total.store(0);
        msg = "Threat audit log cleared";
        return true;
    }
    if (act == "revoke-admin-vnc") {
        std::lock_guard<std::mutex> lk(g_admin_gate.mtx);
        size_t cnt = g_admin_gate.sessions.size();
        g_admin_gate.sessions.clear();
        msg = "Revoked " + std::to_string(cnt) + " active admin VNC session(s)";
        return true;
    }
    if (act == "revoke-rate-limits") {
        std::lock_guard<std::mutex> lk(g_admin_gate.mtx);
        size_t cnt = g_admin_gate.ip_limits.size();
        g_admin_gate.ip_limits.clear();
        msg = "Cleared IP rate-limit table (" + std::to_string(cnt) + " entries)";
        return true;
    }
    msg = "Unknown control action";
    return false;
}

static void send_control_action_reply(int client_fd, bool ok, const std::string& msg, const std::string& extra_json = "") {
    bool vnc_up = is_local_port_open(5901);
    bool locked = vnc_up && is_i3lock_active();
    send_http_response(client_fd, ok ? "200 OK" : "400 Bad Request", "application/json; charset=utf-8",
                       std::string("{\"ok\":") + (ok ? "true" : "false") +
                       ",\"vnc_running\":" + (vnc_up ? "true" : "false") +
                       ",\"screen_locked\":" + (locked ? "true" : "false") +
                       ",\"message\":\"" + json_escape(msg) + "\"" + extra_json + "}");
}

static std::string build_filtered_media_json(const char* dir_path, const char* url_prefix, const std::string& prefix_filter) {
    std::vector<std::pair<std::string, uint64_t>> items;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string fname = entry.path().filename().string();
        if (!prefix_filter.empty() && fname.rfind(prefix_filter, 0) != 0) continue;
        items.emplace_back(std::move(fname), entry.file_size(ec));
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < items.size() && i < 100; ++i) {
        if (i) oss << ",";
        oss << "{\"name\":\"" << json_escape(items[i].first)
            << "\",\"size\":" << items[i].second
            << ",\"url\":\"" << url_prefix << json_escape(items[i].first) << "\"}";
    }
    oss << "]";
    return oss.str();
}

static std::string ext_from_content_type(const std::string& ct_raw, const char* fallback_ext) {
    std::string ct = to_lower(ct_raw);
    if (ct.find("image/png") != std::string::npos) return ".png";
    if (ct.find("image/jpeg") != std::string::npos) return ".jpg";
    if (ct.find("image/webp") != std::string::npos) return ".webp";
    if (ct.find("audio/ogg") != std::string::npos) return ".ogg";
    if (ct.find("audio/wav") != std::string::npos) return ".wav";
    if (ct.find("audio/mp4") != std::string::npos || ct.find("audio/m4a") != std::string::npos) return ".m4a";
    if (ct.find("audio/mpeg") != std::string::npos) return ".mp3";
    if (ct.find("video/mp4") != std::string::npos) return ".mp4";
    if (ct.find("video/webm") != std::string::npos || ct.find("audio/webm") != std::string::npos) return ".webm";
    return fallback_ext;
}

static void handle_stream_upload(int client_fd, const fs::path& dest_dir, const std::string& safe_name,
                                 uint64_t content_len, const std::string& leftover,
                                 const char* kind_label, const char* url_prefix) {
    set_socket_timeout(client_fd, 60, 60);
    if (safe_name.empty()) {
        send_http_response(client_fd, "400 Bad Request", "application/json",
                           "{\"ok\":false,\"error\":\"Unsupported file type or invalid filename\"}");
        return;
    }
    const uint64_t kMaxUpload = 2ULL * 1024ULL * 1024ULL * 1024ULL; // 2 GB
    if (content_len == 0 || content_len > kMaxUpload) {
        send_http_response(client_fd, "413 Payload Too Large", "application/json",
                           "{\"ok\":false,\"error\":\"Upload size must be >0 and <= 2GB\"}");
        return;
    }
    std::error_code ec;
    fs::create_directories(dest_dir, ec);
    fs::path dest = dest_dir / safe_name;
    std::ofstream ofs(dest, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        send_http_response(client_fd, "500 Internal Server Error", "application/json", "{\"ok\":false,\"error\":\"Cannot open file\"}");
        return;
    }
    uint64_t written = 0;
    if (!leftover.empty()) {
        size_t take = static_cast<size_t>(std::min<uint64_t>(leftover.size(), content_len));
        ofs.write(leftover.data(), static_cast<std::streamsize>(take));
        written += take;
    }
    std::vector<char> ubuf(65536);
    while (written < content_len) {
        size_t want = static_cast<size_t>(std::min<uint64_t>(ubuf.size(), content_len - written));
        ssize_t n = recv(client_fd, ubuf.data(), want, 0);
        if (n <= 0) break;
        ofs.write(ubuf.data(), n);
        if (!ofs) break;
        written += static_cast<uint64_t>(n);
    }
    ofs.close();
    if (written != content_len) {
        fs::remove(dest, ec);
        send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Incomplete upload\"}");
    } else {
        send_http_response(client_fd, "200 OK", "application/json",
                           "{\"ok\":true,\"name\":\"" + json_escape(safe_name) + "\",\"kind\":\"" +
                           kind_label + "\",\"url\":\"" + url_prefix + json_escape(safe_name) +
                           "\",\"size_bytes\":" + std::to_string(written) + "}");
    }
}

static void capture_raw_frame_png(int client_fd, bool head_only) {
    if (!is_local_port_open(5901)) {
        send_http_response(client_fd, "503 Service Unavailable", "application/json",
                           "{\"ok\":false,\"error\":\"VNC Display :99 is stopped\"}", head_only);
        return;
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    fs::path tmp = fs::path("/dev/shm") / ("live_frame_" + std::to_string(ms) + ".png");
    std::string tmp_s = tmp.string();
    std::string out;
    int rc = run_fixed_exec("/usr/bin/env", {"env", "DISPLAY=:99", "/usr/bin/scrot", "-o", tmp_s.c_str()}, out);
    bool ok = false;
    std::string png = (rc == 0) ? read_file(tmp, ok) : "";
    std::error_code ec;
    fs::remove(tmp, ec);
    if (!ok || png.empty()) {
        send_http_response(client_fd, "500 Internal Server Error", "application/json",
                           "{\"ok\":false,\"error\":\"Capture failed\"}", head_only);
        return;
    }
    send_http_response(client_fd, "200 OK", "image/png", png, head_only);
}

static std::string sanitize_app_slug(const std::string& raw) {
    std::string slug;
    for (unsigned char c : raw) {
        char lc = static_cast<char>(std::tolower(c));
        if (std::isalnum(static_cast<unsigned char>(lc)) || lc == '-') slug.push_back(lc);
        else if (lc == '_' || lc == ' ') slug.push_back('-');
    }
    while (!slug.empty() && slug.front() == '-') slug.erase(slug.begin());
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    if (slug.size() < 2 || slug.size() > 40 || slug.find("..") != std::string::npos) return "";
    return slug;
}

static long parse_json_long(const std::string& body, const std::string& key) {
    std::string s = trim(parse_json_str(body, key));
    if (s.empty()) {
        std::string needle = "\"" + key + "\"";
        auto p = body.find(needle);
        if (p != std::string::npos) {
            auto col = body.find(':', p + needle.size());
            if (col != std::string::npos) {
                size_t i = col + 1;
                while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) ++i;
                while (i < body.size() && std::isdigit(static_cast<unsigned char>(body[i]))) s.push_back(body[i++]);
            }
        }
    }
    if (s.empty()) return 0;
    try { return std::stol(s); } catch (...) { return 0; }
}

static bool write_app_manifest(const fs::path& app_dir, const std::string& slug,
                               const std::string& app_name, const std::string& pkg_id,
                               const std::string& app_ver, long ver_code,
                               const std::string& ds_ver, const std::string& changelog,
                               const std::string& apk_file_in, const std::string& ds_file_in,
                               bool mandatory, std::string& out_json) {
    std::error_code ec;
    fs::create_directories(app_dir, ec);
    std::string apk_file = sanitize_vault_filename(apk_file_in, true);
    std::string ds_file = sanitize_vault_filename(ds_file_in, true);
    if (!apk_file.empty()) {
        std::string ext = to_lower(apk_file.substr(apk_file.rfind('.')));
        if (ext != ".apk" || !fs::is_regular_file(app_dir / apk_file, ec)) apk_file.clear();
    }
    if (!ds_file.empty()) {
        std::string ext = to_lower(ds_file.substr(ds_file.rfind('.')));
        if (ext != ".json" || !fs::is_regular_file(app_dir / ds_file, ec)) ds_file.clear();
    }
    std::string base_path = (slug == "metro") ? "/metro/" : ("/apps/" + slug + "/");
    std::string apk_url = apk_file.empty() ? "" : ("https://guava.tail5131db.ts.net" + base_path + apk_file);
    std::string ds_url = ds_file.empty() ? "" : ("https://guava.tail5131db.ts.net" + base_path + ds_file);
    std::ostringstream mj;
    mj << "{\n"
       << "  \"slug\": \"" << json_escape(slug) << "\",\n"
       << "  \"appName\": \"" << json_escape(app_name.empty() ? slug : app_name) << "\",\n"
       << "  \"packageId\": \"" << json_escape(pkg_id) << "\",\n"
       << "  \"developer\": \"Suraj (@cyberexpert)\",\n"
       << "  \"appVersion\": \"" << json_escape(app_ver) << "\",\n"
       << "  \"versionCode\": " << ver_code << ",\n"
       << "  \"datasetVersion\": \"" << json_escape(ds_ver) << "\",\n"
       << "  \"changelog\": \"" << json_escape(changelog) << "\",\n"
       << "  \"apkFile\": \"" << json_escape(apk_file) << "\",\n"
       << "  \"apkUrl\": \"" << json_escape(apk_url) << "\",\n"
       << "  \"datasetFile\": \"" << json_escape(ds_file) << "\",\n"
       << "  \"datasetUrl\": \"" << json_escape(ds_url) << "\",\n"
       << "  \"mandatory\": " << (mandatory ? "true" : "false") << ",\n"
       << "  \"publishedAt\": " << static_cast<long>(std::time(nullptr)) << "\n"
       << "}\n";
    out_json = mj.str();
    fs::path tmp_m = app_dir / "ota-manifest.json.tmp";
    std::ofstream ofs(tmp_m, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(out_json.data(), static_cast<std::streamsize>(out_json.size()));
    ofs.close();
    if (!ofs) return false;
    fs::rename(tmp_m, app_dir / "ota-manifest.json", ec);
    return !ec;
}

static void serve_app_ota_resource(int client_fd, const fs::path& app_dir, const std::string& slug,
                                   const std::string& req_file, const std::string& range_hdr, bool head_only) {
    std::error_code ec;
    if (req_file == "ota-manifest.json") {
        bool ok_m = false;
        std::string mjson = read_file(app_dir / "ota-manifest.json", ok_m);
        if (!ok_m || mjson.empty()) {
            if (slug == "metro") {
                mjson = "{\"slug\":\"metro\",\"appName\":\"Metro Finding\",\"developer\":\"Suraj (@cyberexpert)\",\"appVersion\":\"3.2.0\",\"versionCode\":7,\"datasetVersion\":\"2026-12-24\",\"changelog\":\"Metro Finding offline-first release.\",\"apkUrl\":\"\",\"datasetUrl\":\"\",\"mandatory\":false}";
            } else {
                send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
                return;
            }
        }
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", mjson, head_only,
                           "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, HEAD, OPTIONS\r\n");
        return;
    }
    std::string safe_name;
    if (req_file == "latest.apk") {
        bool ok_m = false;
        std::string mj = read_file(app_dir / "ota-manifest.json", ok_m);
        if (ok_m) safe_name = sanitize_vault_filename(parse_json_str(mj, "apkFile"), true);
        if (safe_name.empty()) {
            for (const auto& entry : fs::directory_iterator(app_dir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::string fn = entry.path().filename().string();
                if (fn.size() > 4 && to_lower(fn.substr(fn.size() - 4)) == ".apk" && fn > safe_name) safe_name = fn;
            }
        }
    } else {
        safe_name = sanitize_vault_filename(req_file, true);
    }
    std::string ext = (!safe_name.empty() && safe_name.rfind('.') != std::string::npos) ? to_lower(safe_name.substr(safe_name.rfind('.'))) : "";
    if (safe_name.empty() || (ext != ".apk" && ext != ".json")) {
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        return;
    }
    fs::path fpath = app_dir / safe_name;
    if (!fs::is_regular_file(fpath, ec)) {
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        return;
    }
    set_socket_timeout(client_fd, 30, 60);
    std::string extra = "Access-Control-Allow-Origin: *\r\nContent-Disposition: attachment; filename=\"" + safe_name + "\"\r\n";
    stream_video_file(client_fd, fpath, range_hdr, head_only, extra);
}

// ---------- Request Router ----------
static void handle_client_inner(int client_fd, fs::path web_root, fs::path novnc_root, std::string peer_ip, WorkerGuard& wg) {
    set_socket_timeout(client_fd, 5, 10);
    auto req_start = std::chrono::steady_clock::now();

    std::string raw;
    raw.reserve(2048);
    char chunk[2048];
    while (raw.find("\r\n\r\n") == std::string::npos && raw.size() < 16384) {
        if (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - req_start).count() >= 5) {
            record_threat_event(peer_ip, "HTTP", "/slow-header", 408, "RULE_SLOWLORIS_DROP");
            send_http_response(client_fd, "408 Request Timeout", "text/plain", "Header Timeout");
            close(client_fd);
            return;
        }
        ssize_t n = recv(client_fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            if (!raw.empty()) record_threat_event(peer_ip, "HTTP", "/slow-timeout", 408, "RULE_SLOWLORIS_DROP");
            close(client_fd);
            return;
        }
        raw.append(chunk, static_cast<size_t>(n));
    }

    auto hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) {
        send_http_response(client_fd, "400 Bad Request", "text/plain", "Bad Request");
        close(client_fd);
        return;
    }

    std::istringstream iss(raw.substr(0, hdr_end));
    std::string req_line;
    std::getline(iss, req_line);
    std::istringstream rls(req_line);
    std::string method, target;
    rls >> method >> target;

    if (target.size() > 512) {
        record_threat_event(peer_ip, method, target, 414, "RULE_URI_LIMIT");
        send_http_response(client_fd, "414 URI Too Long", "text/plain", "URI Too Long");
        close(client_fd);
        return;
    }

    std::unordered_map<std::string, std::string> headers;
    std::string hline;
    while (std::getline(iss, hline)) {
        auto col = hline.find(':');
        if (col != std::string::npos) {
            headers[to_lower(trim(hline.substr(0, col)))] = trim(hline.substr(col + 1));
        }
    }

    std::string client_ip = peer_ip;
    if (peer_ip == "127.0.0.1" || peer_ip == "::1") {
        std::string xff = headers["x-forwarded-for"];
        if (!xff.empty()) {
            auto comma = xff.find(',');
            client_ip = trim(comma == std::string::npos ? xff : xff.substr(0, comma));
        } else if (!headers["x-real-ip"].empty()) {
            client_ip = trim(headers["x-real-ip"]);
        }
    }
    if (client_ip.empty() || client_ip.size() > 64) client_ip = peer_ip;

    std::string leftover = raw.substr(hdr_end + 4);
    uint64_t content_len = 0;
    if (!headers["content-length"].empty()) {
        try { content_len = std::stoull(headers["content-length"]); } catch (...) { content_len = 0; }
    }

    std::string full_target = target;
    auto qpos = target.find('?');
    if (qpos != std::string::npos) target = target.substr(0, qpos);

    std::string admin_cookie = extract_cookie(headers["cookie"], "guava_admin");
    std::string vault_cookie = extract_cookie(headers["cookie"], "guava_vault");
    std::string ctrl_cookie  = extract_cookie(headers["cookie"], "guava_control");
    std::string apps_cookie  = extract_cookie(headers["cookie"], "guava_apps");
    std::string bearer_tok;
    {
        const std::string& ah = headers["authorization"];
        if (ah.size() > 7 && to_lower(ah.substr(0, 7)) == "bearer ") bearer_tok = trim(ah.substr(7));
    }
    std::string query_tok = trim(extract_query_param(full_target, "token"));
    std::string eff_admin_tok = !admin_cookie.empty() ? admin_cookie : (!bearer_tok.empty() ? bearer_tok : query_tok);
    std::string eff_vault_tok = !vault_cookie.empty() ? vault_cookie : (!bearer_tok.empty() ? bearer_tok : query_tok);
    std::string eff_ctrl_tok  = !ctrl_cookie.empty()  ? ctrl_cookie  : (!bearer_tok.empty() ? bearer_tok : query_tok);
    std::string eff_apps_tok  = !apps_cookie.empty()  ? apps_cookie  : (!bearer_tok.empty() ? bearer_tok : query_tok);

    auto has_control_access = [&](std::string* scope_out = nullptr) -> long {
        long vrem = get_session_remaining_sec(g_vault_gate, eff_vault_tok);
        if (vrem > 0) { if (scope_out) *scope_out = "vault"; return vrem; }
        long crem = get_session_remaining_sec(g_control_gate, eff_ctrl_tok);
        if (crem > 0) { if (scope_out) *scope_out = "control"; return crem; }
        if (scope_out) *scope_out = "";
        return 0;
    };

    auto has_apps_access = [&](std::string* scope_out = nullptr) -> long {
        long vrem = get_session_remaining_sec(g_vault_gate, eff_vault_tok);
        if (vrem > 0) { if (scope_out) *scope_out = "vault"; return vrem; }
        long arem = get_session_remaining_sec(g_apps_gate, eff_apps_tok);
        if (arem > 0) { if (scope_out) *scope_out = "apps"; return arem; }
        if (scope_out) *scope_out = "";
        return 0;
    };

    if (to_lower(headers["upgrade"]) == "websocket") {
        if (target == "/ws/telemetry") {
            if (g_telem_ws_clients.load() >= kMaxWsClients) {
                send_http_response(client_fd, "503 Service Unavailable", "text/plain", "Too many telemetry clients");
                close(client_fd);
                return;
            }
            wg.release();
            set_socket_timeout(client_fd, 0, 10);
            handle_websocket_telemetry(client_fd, headers["sec-websocket-key"]);
            return;
        }
        if (g_ws_clients.load() >= kMaxWsClients) {
            send_http_response(client_fd, "503 Service Unavailable", "text/plain", "Too many viewers");
            close(client_fd);
            return;
        }
        if (target == "/websockify") {
            wg.release();
            set_socket_timeout(client_fd, 0, 15);
            handle_websocket_vnc(client_fd, headers["sec-websocket-key"], headers["sec-websocket-protocol"], 5900);
            return;
        }
        if (target == "/websockify-admin") {
            if (get_session_remaining_sec(g_admin_gate, eff_admin_tok) <= 0 && has_control_access() <= 0) {
                send_http_response(client_fd, "401 Unauthorized", "application/json", "{\"error\":\"Unauthorized\"}");
                close(client_fd);
                return;
            }
            wg.release();
            set_socket_timeout(client_fd, 0, 15);
            handle_websocket_vnc(client_fd, headers["sec-websocket-key"], headers["sec-websocket-protocol"], 5901);
            return;
        }
    }

    g_req_count++;

    // Stream uploads directly to disk in 64KB chunks (never buffer in RAM)
    if (method == "POST" && (target == "/api/vault/upload" || target == "/api/control/cam" ||
                             target == "/api/control/voice-note" || target == "/api/control/video-cast" ||
                             target == "/api/control/metro-ota/upload" || target == "/api/apps/upload")) {
        bool is_apps_up = (target == "/api/apps/upload");
        if ((is_apps_up ? has_apps_access() : has_control_access()) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string slug = "metro";
        if (is_apps_up) {
            slug = sanitize_app_slug(extract_query_param(full_target, "slug"));
            if (slug.empty()) {
                send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid app slug\"}");
                close(client_fd);
                return;
            }
        }
        std::string raw_name = extract_query_param(full_target, "name");
        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (raw_name.empty()) {
            if (target == "/api/control/cam") raw_name = "cam_" + std::to_string(now_ms) + ext_from_content_type(headers["content-type"], ".png");
            else if (target == "/api/control/voice-note") raw_name = "voice_" + std::to_string(now_ms) + ext_from_content_type(headers["content-type"], ".webm");
            else if (target == "/api/control/video-cast") raw_name = "cast_" + std::to_string(now_ms) + ext_from_content_type(headers["content-type"], ".webm");
            else if (is_apps_up || target == "/api/control/metro-ota/upload") raw_name = slug + "-" + std::to_string(now_ms) + ".apk";
        } else {
            if (target == "/api/control/cam" && raw_name.rfind("cam_", 0) != 0) raw_name = "cam_" + raw_name;
            else if (target == "/api/control/voice-note" && raw_name.rfind("voice_", 0) != 0) raw_name = "voice_" + raw_name;
            else if (target == "/api/control/video-cast" && raw_name.rfind("cast_", 0) != 0) raw_name = "cast_" + raw_name;
        }
        bool vid_only = (target == "/api/control/video-cast");
        bool is_ota = is_apps_up || (target == "/api/control/metro-ota/upload");
        std::string safe_name = sanitize_vault_filename(raw_name, !vid_only);
        std::string ext = (!safe_name.empty() && safe_name.rfind('.') != std::string::npos) ? to_lower(safe_name.substr(safe_name.rfind('.'))) : "";
        if (is_ota && ext != ".apk" && ext != ".json") safe_name.clear();
        bool is_vid = !is_ota && (vid_only || (target == "/api/vault/upload" && extract_query_param(full_target, "kind") != "audio" && is_video_ext(ext)));
        fs::path dest_dir = is_ota ? (fs::path(kAppsOtaDir) / slug) : (is_vid ? fs::path(kVaultVideosDir) : fs::path(kVaultFilesDir));
        const char* kind_lbl = is_ota ? "ota" : (is_vid ? "video" : "file");
        std::string url_pref = is_ota ? (slug == "metro" ? "/metro/" : ("/apps/" + slug + "/"))
                                      : (is_vid ? "/api/vault/video/" : "/api/vault/file/");
        handle_stream_upload(client_fd, dest_dir, safe_name, content_len, leftover, kind_lbl, url_pref.c_str());
        close(client_fd);
        return;
    }

    std::string body = std::move(leftover);
    if (content_len > 65536) content_len = 65536;
    while (body.size() < content_len) {
        if (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - req_start).count() >= 8) {
            send_http_response(client_fd, "408 Request Timeout", "text/plain", "Body Timeout");
            close(client_fd);
            return;
        }
        ssize_t n = recv(client_fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        body.append(chunk, static_cast<size_t>(n));
    }
    if (body.size() > content_len && content_len > 0) body.resize(static_cast<size_t>(content_len));

    if (method == "POST" && (target == "/api/session" || target == "/api/control/auth" || target == "/api/apps/auth")) {
        std::string action = parse_json_str(body, "action");
        if (action == "close") {
            if (!eff_admin_tok.empty()) {
                std::lock_guard<std::mutex> lk(g_admin_gate.mtx);
                g_admin_gate.sessions.erase(eff_admin_tok);
            }
            std::string extra = "Set-Cookie: guava_admin=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n";
            send_http_response(client_fd, "200 OK", "application/json", "{\"ok\":true,\"ws\":\"websockify\"}", false, extra);
            close(client_fd);
            return;
        }

        std::string provided = parse_json_str(body, "code", true);
        std::string adm_sec = read_secret_file(kSecretFile);
        std::string vlt_sec = read_secret_file(kVaultSecretFile);
        std::string ctl_sec = read_secret_file(kControlSecretFile);
        std::string app_sec = read_secret_file(kAppsSecretFile);
        auto now = std::chrono::steady_clock::now();

        std::lock_guard<std::mutex> lk(g_admin_gate.mtx);
        if (g_admin_gate.ip_limits.size() > 2048) {
            for (auto it = g_admin_gate.ip_limits.begin(); it != g_admin_gate.ip_limits.end(); ) {
                if (now - it->second.last_seen > std::chrono::minutes(30)) it = g_admin_gate.ip_limits.erase(it);
                else ++it;
            }
        }
        auto& ipst = g_admin_gate.ip_limits[client_ip];
        ipst.last_seen = now;
        if (now < ipst.lockout_until) {
            g_unlock_blocked++;
            auto rem = std::chrono::duration_cast<std::chrono::seconds>(ipst.lockout_until - now).count();
            send_http_response(client_fd, "429 Too Many Requests", "application/json",
                               "{\"ok\":false,\"error\":\"Blocked for 15m. Retry in " + std::to_string(rem) + "s\"}",
                               false, "Retry-After: " + std::to_string(rem) + "\r\n");
            close(client_fd);
            return;
        }

        if (!adm_sec.empty() && constant_time_eq(provided, adm_sec)) {
            ipst.failed_attempts = 0;
            std::string tok = gen_random_hex_token();
            g_admin_gate.sessions[tok] = now + std::chrono::seconds(3600);
            std::string extra = "Set-Cookie: guava_admin=" + tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=3600\r\n";
            send_http_response(client_fd, "200 OK", "application/json",
                               "{\"ok\":true,\"scope\":\"admin\",\"token\":\"" + tok + "\",\"ws\":\"websockify-admin\",\"expires_in\":3600}", false, extra);
        } else if (!vlt_sec.empty() && constant_time_eq(provided, vlt_sec)) {
            ipst.failed_attempts = 0;
            std::string tok = gen_random_hex_token();
            {
                std::lock_guard<std::mutex> vlk(g_vault_gate.mtx);
                g_vault_gate.sessions[tok] = now + std::chrono::seconds(2400);
            }
            std::string extra = "Set-Cookie: guava_vault=" + tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            send_http_response(client_fd, "200 OK", "application/json",
                               "{\"ok\":true,\"scope\":\"vault\",\"token\":\"" + tok + "\",\"next\":\"/vault/\",\"ws\":\"/websockify-admin?token=" + tok + "\",\"expires_in\":2400}", false, extra);
        } else if (!ctl_sec.empty() && constant_time_eq(provided, ctl_sec)) {
            ipst.failed_attempts = 0;
            std::string tok = gen_random_hex_token();
            {
                std::lock_guard<std::mutex> clk(g_control_gate.mtx);
                g_control_gate.sessions[tok] = now + std::chrono::seconds(2400);
            }
            std::string extra = "Set-Cookie: guava_control=" + tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            send_http_response(client_fd, "200 OK", "application/json",
                               "{\"ok\":true,\"scope\":\"control\",\"token\":\"" + tok + "\",\"next\":\"/vault/control\",\"ws\":\"/websockify-admin?token=" + tok + "\",\"expires_in\":2400}", false, extra);
        } else if (!app_sec.empty() && constant_time_eq(provided, app_sec)) {
            ipst.failed_attempts = 0;
            std::string tok = gen_random_hex_token();
            {
                std::lock_guard<std::mutex> alk(g_apps_gate.mtx);
                g_apps_gate.sessions[tok] = now + std::chrono::seconds(2400);
            }
            std::string extra = "Set-Cookie: guava_apps=" + tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            send_http_response(client_fd, "200 OK", "application/json",
                               "{\"ok\":true,\"scope\":\"apps\",\"token\":\"" + tok + "\",\"next\":\"/vault/apps\",\"expires_in\":2400}", false, extra);
        } else {
            ipst.failed_attempts++;
            if (ipst.failed_attempts >= 5) {
                g_unlock_blocked++;
                ipst.lockout_until = now + std::chrono::minutes(15);
                ipst.failed_attempts = 0;
                record_threat_event(client_ip, method, target, 429, "RULE_AUTH_RATE_429");
                send_http_response(client_fd, "429 Too Many Requests", "application/json",
                                   "{\"ok\":false,\"error\":\"Too many failed attempts. Blocked for 15 minutes (900s).\"}",
                                   false, "Retry-After: 900\r\n");
            } else {
                g_unlock_denied++;
                record_threat_event(client_ip, method, target, 403, "RULE_AUTH_DENIED");
                send_http_response(client_fd, "403 Forbidden", "application/json", "{\"ok\":false,\"error\":\"Invalid code\"}");
            }
        }
        close(client_fd);
        return;
    }

    if (method == "POST" && (target == "/api/vault/lock" || target == "/api/control/logout" || target == "/api/apps/logout")) {
        if (!eff_vault_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_vault_gate.mtx);
            g_vault_gate.sessions.erase(eff_vault_tok);
        }
        if (!eff_ctrl_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_control_gate.mtx);
            g_control_gate.sessions.erase(eff_ctrl_tok);
        }
        if (!eff_apps_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_apps_gate.mtx);
            g_apps_gate.sessions.erase(eff_apps_tok);
        }
        std::string extra = "Set-Cookie: guava_vault=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n"
                            "Set-Cookie: guava_control=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n"
                            "Set-Cookie: guava_apps=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n";
        send_http_response(client_fd, "200 OK", "application/json", "{\"ok\":true}", false, extra);
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/extend") {
        auto now = std::chrono::steady_clock::now();
        bool active_v = false, active_c = false, active_a = false;
        if (!eff_vault_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_vault_gate.mtx);
            auto it = g_vault_gate.sessions.find(eff_vault_tok);
            if (it != g_vault_gate.sessions.end() && it->second > now) {
                it->second = now + std::chrono::seconds(2400);
                active_v = true;
            }
        }
        if (!eff_ctrl_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_control_gate.mtx);
            auto it = g_control_gate.sessions.find(eff_ctrl_tok);
            if (it != g_control_gate.sessions.end() && it->second > now) {
                it->second = now + std::chrono::seconds(2400);
                active_c = true;
            }
        }
        if (!eff_apps_tok.empty()) {
            std::lock_guard<std::mutex> lk(g_apps_gate.mtx);
            auto it = g_apps_gate.sessions.find(eff_apps_tok);
            if (it != g_apps_gate.sessions.end() && it->second > now) {
                it->second = now + std::chrono::seconds(2400);
                active_a = true;
            }
        }
        if (!active_v && !active_c && !active_a) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
        } else {
            std::string extra;
            if (active_v) extra += "Set-Cookie: guava_vault=" + eff_vault_tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            if (active_c) extra += "Set-Cookie: guava_control=" + eff_ctrl_tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            if (active_a) extra += "Set-Cookie: guava_apps=" + eff_apps_tok + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2400\r\n";
            send_http_response(client_fd, "200 OK", "application/json", "{\"ok\":true,\"remaining_sec\":2400}", false, extra);
        }
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/notes") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::ofstream ofs(kVaultNotesFile, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            send_http_response(client_fd, "500 Internal Server Error", "application/json", "{\"ok\":false}");
        } else {
            ofs.write(body.data(), static_cast<std::streamsize>(body.size()));
            send_http_response(client_fd, "200 OK", "application/json", "{\"ok\":true}");
        }
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/contact") {
        std::string sender = parse_json_str(body, "sender");
        std::string contact = parse_json_str(body, "contact");
        std::string msg = parse_json_str(body, "message");
        if (sender.empty() || msg.empty() || msg.size() > 2000 || sender.size() > 100 || contact.size() > 150) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid or empty message\"}");
            close(client_fd);
            return;
        }
        {
            std::lock_guard<std::mutex> clk(g_contact_mtx);
            auto now = std::chrono::steady_clock::now();
            if (g_last_contact.time_since_epoch().count() != 0 &&
                std::chrono::duration_cast<std::chrono::seconds>(now - g_last_contact).count() < 10) {
                send_http_response(client_fd, "429 Too Many Requests", "application/json", "{\"ok\":false,\"error\":\"Slow down, wait 10s\"}");
                close(client_fd);
                return;
            }
            g_last_contact = now;
        }
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        if (g_db && sqlite3_prepare_v2(g_db, "INSERT INTO inbox(sender, contact, message, created_at) VALUES (?, ?, ?, strftime('%s','now'));", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, sender.c_str(), static_cast<int>(sender.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, contact.c_str(), static_cast<int>(contact.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, msg.c_str(), static_cast<int>(msg.size()), SQLITE_TRANSIENT);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
        send_http_response(client_fd, ok ? "200 OK" : "500 Internal Server Error", "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if (method == "POST" && (target == "/api/vault/messages" || target == "/api/control/note")) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string msg = parse_json_str(body, "body", true);
        if (msg.empty() || msg.size() > 32768) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false}");
            close(client_fd);
            return;
        }
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        long long row_id = 0;
        if (g_db && sqlite3_prepare_v2(g_db, "INSERT INTO messages(body, created_at) VALUES (?, strftime('%s','now'));", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, msg.c_str(), static_cast<int>(msg.size()), SQLITE_TRANSIENT);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            if (ok) row_id = sqlite3_last_insert_rowid(g_db);
            sqlite3_finalize(st);
        }
        send_http_response(client_fd, ok ? "200 OK" : "500 Internal Server Error", "application/json",
                           ok ? ("{\"ok\":true,\"id\":" + std::to_string(row_id) + "}") : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if ((method == "POST" && (target == "/api/vault/message-delete" || target == "/api/control/note/delete")) ||
        (method == "DELETE" && target == "/api/control/note")) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        long id = 0;
        try { id = std::stol(extract_query_param(full_target, "id")); } catch (...) { id = 0; }
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        if (g_db && id > 0 && sqlite3_prepare_v2(g_db, "DELETE FROM messages WHERE id=?;", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, id);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
        send_http_response(client_fd, "200 OK", "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/burn") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string msg = parse_json_str(body, "body", true);
        if (msg.empty() || msg.size() > 32768) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false}");
            close(client_fd);
            return;
        }
        std::string tok = gen_random_hex_token().substr(0, 32);
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        if (g_db && sqlite3_prepare_v2(g_db, "INSERT INTO burn_notes(token, body, created_at, expires_at) VALUES (?, ?, strftime('%s','now'), strftime('%s','now') + 86400);", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, tok.c_str(), static_cast<int>(tok.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, msg.c_str(), static_cast<int>(msg.size()), SQLITE_TRANSIENT);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
        send_http_response(client_fd, ok ? "200 OK" : "500 Internal Server Error", "application/json",
                           ok ? ("{\"ok\":true,\"token\":\"" + tok + "\",\"url\":\"/burn/" + tok + "\"}") : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/inbox-delete") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        long id = 0;
        try { id = std::stol(extract_query_param(full_target, "id")); } catch (...) { id = 0; }
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        if (g_db && id > 0 && sqlite3_prepare_v2(g_db, "DELETE FROM inbox WHERE id=?;", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, id);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
        send_http_response(client_fd, "200 OK", "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if ((method == "POST" && (target == "/api/vault/video-delete" || target == "/api/control/video-cast/delete")) ||
        (method == "DELETE" && target == "/api/control/video-cast")) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string safe_name = sanitize_vault_filename(extract_query_param(full_target, "name"), false);
        if (safe_name.empty()) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false}");
        } else {
            std::error_code ec;
            bool removed = fs::remove(fs::path(kVaultVideosDir) / safe_name, ec);
            send_http_response(client_fd, "200 OK", "application/json", removed ? "{\"ok\":true}" : "{\"ok\":false}");
        }
        close(client_fd);
        return;
    }

    if ((method == "POST" && (target == "/api/vault/file-delete" || target == "/api/control/cam/delete" ||
                              target == "/api/control/screenshot/delete" || target == "/api/control/voice-note/delete" ||
                              target == "/api/control/metro-ota/delete")) ||
        (method == "DELETE" && (target == "/api/control/cam" || target == "/api/control/screenshot" ||
                                target == "/api/control/voice-note" || target == "/api/control/metro-ota"))) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        bool is_ota_del = (target == "/api/control/metro-ota" || target == "/api/control/metro-ota/delete");
        std::string safe_name = sanitize_vault_filename(extract_query_param(full_target, "name"), true);
        if (safe_name.empty() || (is_ota_del && safe_name == "ota-manifest.json")) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false}");
        } else {
            std::error_code ec;
            fs::path dir = is_ota_del ? fs::path(kMetroOtaDir) : fs::path(kVaultFilesDir);
            bool removed = fs::remove(dir / safe_name, ec);
            send_http_response(client_fd, "200 OK", "application/json", removed ? "{\"ok\":true}" : "{\"ok\":false}");
        }
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/burn-delete") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string tok = trim(extract_query_param(full_target, "token"));
        bool ok = false;
        if (tok.size() == 32) {
            std::lock_guard<std::mutex> dlk(g_db_mtx);
            sqlite3_stmt* st = nullptr;
            if (g_db && sqlite3_prepare_v2(g_db, "DELETE FROM burn_notes WHERE token=?;", -1, &st, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, tok.c_str(), static_cast<int>(tok.size()), SQLITE_TRANSIENT);
                ok = (sqlite3_step(st) == SQLITE_DONE);
                sqlite3_finalize(st);
            }
        }
        send_http_response(client_fd, "200 OK", "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/threats-clear") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        {
            std::lock_guard<std::mutex> dlk(g_db_mtx);
            if (g_db) sqlite3_exec(g_db, "DELETE FROM threat_log;", nullptr, nullptr, nullptr);
        }
        {
            std::lock_guard<std::mutex> tlk(g_threat_mtx);
            g_threats.clear();
        }
        g_threats_total.store(0);
        send_http_response(client_fd, "200 OK", "application/json", "{\"ok\":true}");
        close(client_fd);
        return;
    }

    if (method == "POST" && target == "/api/vault/control") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string act = parse_json_str(body, "action");
        if (act.empty()) act = extract_query_param(full_target, "action");
        std::string msg, extra_json;
        bool ok = execute_control_action(act, msg, extra_json);
        send_control_action_reply(client_fd, ok, msg, extra_json);
        close(client_fd);
        return;
    }

    // Dedicated REST Action Endpoints for VNC & Buttons 1..9
    if ((method == "POST" && (target == "/api/control/vnc/start" || target == "/api/control/vnc/stop" ||
                              target == "/api/control/vnc/restart" || target == "/api/control/screenshot" ||
                              target == "/api/control/lock-screen" || target == "/api/control/unlock-screen" ||
                              target == "/api/control/shutdown" || target == "/api/control/restart")) ||
        (method == "DELETE" && target == "/api/control/lock-screen")) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string act;
        if (target == "/api/control/vnc/start") act = "start-vnc";
        else if (target == "/api/control/vnc/stop") act = "stop-vnc";
        else if (target == "/api/control/vnc/restart") act = "restart-vnc";
        else if (target == "/api/control/screenshot") act = "screenshot";
        else if (target == "/api/control/lock-screen" && method == "POST") act = "lock-screen";
        else if (target == "/api/control/unlock-screen" || (target == "/api/control/lock-screen" && method == "DELETE")) act = "unlock-screen";
        else if (target == "/api/control/shutdown") act = "shutdown";
        else if (target == "/api/control/restart") act = "restart";
        std::string msg, extra_json;
        bool ok = execute_control_action(act, msg, extra_json);
        send_control_action_reply(client_fd, ok, msg, extra_json);
        close(client_fd);
        return;
    }

    if (method == "POST" && (target == "/api/apps/create" || target == "/api/apps/publish" ||
                             target == "/api/control/metro-ota/publish")) {
        bool is_ctrl_pub = (target == "/api/control/metro-ota/publish");
        if ((is_ctrl_pub ? has_control_access() : has_apps_access()) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string slug = is_ctrl_pub ? "metro" : sanitize_app_slug(parse_json_str(body, "slug"));
        if (slug.empty()) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid app slug (a-z, 0-9, -)\"}");
            close(client_fd);
            return;
        }
        fs::path app_dir = fs::path(kAppsOtaDir) / slug;
        if (target == "/api/apps/create") {
            std::error_code ec;
            if (fs::exists(app_dir / "ota-manifest.json", ec)) {
                send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"App slug already exists\"}");
                close(client_fd);
                return;
            }
            std::string app_name = trim(parse_json_str(body, "appName"));
            std::string pkg_id = trim(parse_json_str(body, "packageId"));
            std::string out_json;
            bool ok = write_app_manifest(app_dir, slug, app_name.empty() ? slug : app_name, pkg_id,
                                         "1.0.0", 1, "2026-12-29", "Initial app release channel.", "", "", false, out_json);
            send_http_response(client_fd, ok ? "200 OK" : "500 Internal Server Error", "application/json; charset=utf-8",
                               ok ? ("{\"ok\":true,\"slug\":\"" + json_escape(slug) + "\",\"manifest\":" + out_json + "}") : "{\"ok\":false}");
            close(client_fd);
            return;
        }
        std::string app_name = trim(parse_json_str(body, "appName"));
        std::string pkg_id = trim(parse_json_str(body, "packageId"));
        std::string app_ver = trim(parse_json_str(body, "appVersion"));
        long ver_code = parse_json_long(body, "versionCode");
        std::string ds_ver = trim(parse_json_str(body, "datasetVersion"));
        std::string changelog = trim(parse_json_str(body, "changelog"));
        std::string apk_file = parse_json_str(body, "apkFile");
        std::string ds_file = parse_json_str(body, "datasetFile");
        bool mandatory = (body.find("\"mandatory\":true") != std::string::npos || body.find("\"mandatory\": true") != std::string::npos);
        if (app_ver.empty() || ver_code <= 0) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"appVersion and positive versionCode required\"}");
            close(client_fd);
            return;
        }
        if (app_name.empty()) {
            bool ok_old = false;
            std::string old_m = read_file(app_dir / "ota-manifest.json", ok_old);
            if (ok_old) {
                app_name = parse_json_str(old_m, "appName");
                if (pkg_id.empty()) pkg_id = parse_json_str(old_m, "packageId");
            }
            if (app_name.empty()) app_name = (slug == "metro") ? "Metro Finding" : slug;
        }
        if (changelog.empty()) changelog = app_name + " v" + app_ver + " update.";
        std::string out_json;
        bool wrote = write_app_manifest(app_dir, slug, app_name, pkg_id, app_ver, ver_code, ds_ver, changelog, apk_file, ds_file, mandatory, out_json);
        send_http_response(client_fd, wrote ? "200 OK" : "500 Internal Server Error", "application/json; charset=utf-8",
                           wrote ? ("{\"ok\":true,\"manifest\":" + out_json + "}") : "{\"ok\":false,\"error\":\"Write manifest failed\"}");
        close(client_fd);
        return;
    }

    if ((method == "DELETE" && (target == "/api/apps/file" || target == "/api/apps/app")) ||
        (method == "POST" && (target == "/api/apps/file-delete" || target == "/api/apps/delete"))) {
        if (has_apps_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found");
            close(client_fd);
            return;
        }
        std::string slug = sanitize_app_slug(extract_query_param(full_target, "slug"));
        if (slug.empty()) {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid slug\"}");
            close(client_fd);
            return;
        }
        std::error_code ec;
        if (target == "/api/apps/app" || target == "/api/apps/delete") {
            if (slug == "metro") {
                send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"Cannot delete primary metro app\"}");
                close(client_fd);
                return;
            }
            fs::remove_all(fs::path(kAppsOtaDir) / slug, ec);
            send_http_response(client_fd, ec ? "500 Internal Server Error" : "200 OK", "application/json", ec ? "{\"ok\":false}" : "{\"ok\":true}");
            close(client_fd);
            return;
        }
        std::string safe_name = sanitize_vault_filename(extract_query_param(full_target, "name"), true);
        if (safe_name.empty() || safe_name == "ota-manifest.json") {
            send_http_response(client_fd, "400 Bad Request", "application/json", "{\"ok\":false}");
        } else {
            bool removed = fs::remove(fs::path(kAppsOtaDir) / slug / safe_name, ec);
            send_http_response(client_fd, "200 OK", "application/json", removed ? "{\"ok\":true}" : "{\"ok\":false}");
        }
        close(client_fd);
        return;
    }

    if (method == "OPTIONS" && (target.rfind("/metro/", 0) == 0 || target.rfind("/apps/", 0) == 0)) {
        send_http_response(client_fd, "204 No Content", "text/plain", "", false,
                           "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, HEAD, OPTIONS\r\nAccess-Control-Allow-Headers: Content-Type\r\n");
        close(client_fd);
        return;
    }

    if (method != "GET" && method != "HEAD") {
        send_http_response(client_fd, "405 Method Not Allowed", "text/plain", "Method Not Allowed");
        close(client_fd);
        return;
    }

    bool head_only = (method == "HEAD");

    // Public Multi-App OTA Endpoints (CORS enabled for Android WebView & browsers)
    if (target.rfind("/metro/", 0) == 0) {
        serve_app_ota_resource(client_fd, fs::path(kAppsOtaDir) / "metro", "metro", target.substr(7), headers["range"], head_only);
        close(client_fd);
        return;
    }

    if (target.rfind("/apps/", 0) == 0) {
        std::string rest = target.substr(6);
        auto slash = rest.find('/');
        if (slash != std::string::npos) {
            std::string slug = sanitize_app_slug(rest.substr(0, slash));
            std::string req_file = rest.substr(slash + 1);
            if (!slug.empty() && !req_file.empty()) {
                serve_app_ota_resource(client_fd, fs::path(kAppsOtaDir) / slug, slug, req_file, headers["range"], head_only);
                close(client_fd);
                return;
            }
        }
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/apps/status") {
        std::string scope;
        long rem = has_apps_access(&scope);
        if (rem <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        } else {
            send_http_response(client_fd, "200 OK", "application/json",
                               "{\"active\":true,\"remaining_sec\":" + std::to_string(rem) +
                               ",\"total_sec\":2400,\"scope\":\"" + scope + "\"}", head_only);
        }
        close(client_fd);
        return;
    }

    if (target == "/api/apps/list") {
        if (has_apps_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::vector<std::string> slugs;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(kAppsOtaDir, ec)) {
            if (entry.is_directory(ec)) {
                std::string s = sanitize_app_slug(entry.path().filename().string());
                if (!s.empty()) slugs.push_back(s);
            }
        }
        std::sort(slugs.begin(), slugs.end(), [](const std::string& a, const std::string& b) {
            if (a == "metro" && b != "metro") return true;
            if (b == "metro" && a != "metro") return false;
            return a < b;
        });
        std::ostringstream oss;
        oss << "{\"ok\":true,\"apps\":[";
        for (size_t i = 0; i < slugs.size(); ++i) {
            if (i) oss << ",";
            const std::string& slug = slugs[i];
            fs::path app_dir = fs::path(kAppsOtaDir) / slug;
            bool ok_m = false;
            std::string mj = read_file(app_dir / "ota-manifest.json", ok_m);
            if (!ok_m || mj.empty()) {
                mj = "{\"slug\":\"" + json_escape(slug) + "\",\"appName\":\"" +
                     json_escape(slug == "metro" ? "Metro Finding" : slug) +
                     "\",\"appVersion\":\"1.0.0\",\"versionCode\":1,\"datasetVersion\":\"\",\"changelog\":\"\",\"apkFile\":\"\",\"apkUrl\":\"\",\"datasetUrl\":\"\",\"mandatory\":false}";
            }
            std::string base_p = (slug == "metro") ? "/metro/" : ("/apps/" + slug + "/");
            std::string man_url = "https://guava.tail5131db.ts.net" + base_p + "ota-manifest.json";
            std::string lat_url = "https://guava.tail5131db.ts.net" + base_p + "latest.apk";
            std::string files_json = build_filtered_media_json(app_dir.string().c_str(), base_p.c_str(), "");
            oss << "{\"slug\":\"" << json_escape(slug) << "\",\"manifestUrl\":\"" << json_escape(man_url)
                << "\",\"latestApkUrl\":\"" << json_escape(lat_url) << "\",\"manifest\":" << mj
                << ",\"files\":" << files_json << "}";
        }
        oss << "]}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/session") {
        bool adm = (get_session_remaining_sec(g_admin_gate, eff_admin_tok) > 0);
        send_http_response(client_fd, "200 OK", "application/json",
                           adm ? "{\"active\":true,\"ws\":\"websockify-admin\"}" : "{\"active\":false}", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/status" || target == "/api/control/status") {
        std::string scope;
        long rem = has_control_access(&scope);
        if (rem <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        } else {
            bool vnc_up = is_local_port_open(5901);
            bool locked = vnc_up && is_i3lock_active();
            std::string body_out = "{\"active\":true,\"remaining_sec\":" + std::to_string(rem) +
                                   ",\"total_sec\":2400,\"scope\":\"" + scope +
                                   "\",\"vnc_running\":" + (vnc_up ? "true" : "false") +
                                   ",\"vnc_view_port\":5900,\"vnc_admin_port\":5901" +
                                   ",\"screen_locked\":" + (locked ? "true" : "false");
            if (target == "/api/control/status") {
                std::string telem_snap;
                {
                    std::lock_guard<std::mutex> tlk(g_telem_mtx);
                    telem_snap = g_telem.json;
                }
                if (!telem_snap.empty()) body_out += ",\"telemetry\":" + telem_snap;
            }
            body_out += "}";
            send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", body_out, head_only);
        }
        close(client_fd);
        return;
    }

    if (target == "/api/control/endpoints") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        const char* docs_json =
            "{"
            "\"auth\":\"POST /api/control/auth {code} -> {token} + cookie; pass Authorization: Bearer <token> or ?token=<token> (WS)\","
            "\"endpoints\":["
            "{\"name\":\"Status\",\"methods\":[\"GET\"],\"path\":\"/api/control/status\"},"
            "{\"name\":\"VNC Info\",\"methods\":[\"GET\"],\"path\":\"/api/control/vnc\"},"
            "{\"name\":\"VNC Start\",\"methods\":[\"POST\"],\"path\":\"/api/control/vnc/start\"},"
            "{\"name\":\"VNC Stop\",\"methods\":[\"POST\"],\"path\":\"/api/control/vnc/stop\"},"
            "{\"name\":\"VNC Restart\",\"methods\":[\"POST\"],\"path\":\"/api/control/vnc/restart\"},"
            "{\"name\":\"VNC WebSocket (Admin)\",\"methods\":[\"WS\"],\"path\":\"/websockify-admin?token=<token>\"},"
            "{\"name\":\"VNC WebSocket (View-Only)\",\"methods\":[\"WS\"],\"path\":\"/websockify\"},"
            "{\"name\":\"01 Cam\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/cam\"},"
            "{\"name\":\"02 Screenshot\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/screenshot\",\"query\":\"?raw=1 for live PNG bytes\"},"
            "{\"name\":\"03 Live Cast\",\"methods\":[\"GET\"],\"path\":\"/api/control/live-cast\",\"frame\":\"/api/control/live-cast/frame.png\"},"
            "{\"name\":\"04 Note\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/note\"},"
            "{\"name\":\"05 Voice Note\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/voice-note\"},"
            "{\"name\":\"06 Video Cast\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/video-cast\"},"
            "{\"name\":\"07 Lock Screen\",\"methods\":[\"GET\",\"POST\",\"DELETE\"],\"path\":\"/api/control/lock-screen\",\"unlock\":\"POST /api/control/unlock-screen\"},"
            "{\"name\":\"08 Shutdown\",\"methods\":[\"POST\"],\"path\":\"/api/control/shutdown\"},"
            "{\"name\":\"09 Restart\",\"methods\":[\"POST\"],\"path\":\"/api/control/restart\"},"
            "{\"name\":\"Metro OTA State\",\"methods\":[\"GET\",\"DELETE\"],\"path\":\"/api/control/metro-ota\"},"
            "{\"name\":\"Metro OTA Upload (.apk/.json)\",\"methods\":[\"POST\"],\"path\":\"/api/control/metro-ota/upload\"},"
            "{\"name\":\"Metro OTA Publish\",\"methods\":[\"POST\"],\"path\":\"/api/control/metro-ota/publish\"},"
            "{\"name\":\"Metro Public OTA Manifest\",\"methods\":[\"GET\"],\"path\":\"/metro/ota-manifest.json\"}"
            "]"
            "}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", docs_json, head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/control/vnc" || target == "/api/control/live-cast") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        bool vnc_up = is_local_port_open(5901);
        bool view_up = is_local_port_open(5900);
        bool locked = vnc_up && is_i3lock_active();
        std::ostringstream oss;
        oss << "{\"running\":" << (vnc_up ? "true" : "false")
            << ",\"view_only_running\":" << (view_up ? "true" : "false")
            << ",\"screen_locked\":" << (locked ? "true" : "false")
            << ",\"ports\":[5900,5901]"
            << ",\"ws_admin\":\"/websockify-admin\""
            << ",\"ws_view\":\"/websockify\""
            << ",\"novnc_admin_url\":\"/novnc/vnc.html?autoconnect=1&resize=scale&path=websockify-admin&reconnect=1\""
            << ",\"novnc_view_url\":\"/novnc/vnc.html?autoconnect=1&resize=scale&path=websockify&reconnect=1\""
            << ",\"live_frame_url\":\"/api/control/live-cast/frame.png\""
            << ",\"screenshot_raw_url\":\"/api/control/screenshot?raw=1\"}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/control/live-cast/frame.png" || target == "/api/control/live-cast/frame") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        capture_raw_frame_png(client_fd, head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/control/lock-screen") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        bool vnc_up = is_local_port_open(5901);
        bool locked = vnc_up && is_i3lock_active();
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                           std::string("{\"ok\":true,\"vnc_running\":") + (vnc_up ? "true" : "false") +
                           ",\"screen_locked\":" + (locked ? "true" : "false") + "}", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/control/cam" || target == "/api/control/screenshot" ||
        target == "/api/control/voice-note" || target == "/api/control/video-cast") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        if (target == "/api/control/screenshot" && extract_query_param(full_target, "raw") == "1") {
            capture_raw_frame_png(client_fd, head_only);
            close(client_fd);
            return;
        }
        if (target == "/api/control/cam") {
            send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                               "{\"items\":" + build_filtered_media_json(kVaultFilesDir, "/api/vault/file/", "cam_") + "}", head_only);
        } else if (target == "/api/control/screenshot") {
            send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                               "{\"items\":" + build_filtered_media_json(kVaultFilesDir, "/api/vault/file/", "shot_") + "}", head_only);
        } else if (target == "/api/control/voice-note") {
            send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                               "{\"items\":" + build_filtered_media_json(kVaultFilesDir, "/api/vault/file/", "voice_") + "}", head_only);
        } else {
            send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                               "{\"items\":" + build_filtered_media_json(kVaultVideosDir, "/api/vault/video/", "") + "}", head_only);
        }
        close(client_fd);
        return;
    }

    if (target == "/api/vault/storage") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::error_code ec;
        uint64_t vid_cnt = 0, vid_bytes = 0, file_cnt = 0, file_bytes = 0;
        for (const auto& entry : fs::directory_iterator(kVaultVideosDir, ec)) {
            if (entry.is_regular_file(ec)) { vid_cnt++; vid_bytes += entry.file_size(ec); }
        }
        for (const auto& entry : fs::directory_iterator(kVaultFilesDir, ec)) {
            if (entry.is_regular_file(ec)) { file_cnt++; file_bytes += entry.file_size(ec); }
        }
        struct statvfs sv{};
        double free_gb = 0.0, total_gb = 0.0;
        if (statvfs("/", &sv) == 0 && sv.f_blocks > 0) {
            total_gb = double(sv.f_blocks) * sv.f_frsize / (1024.0 * 1024.0 * 1024.0);
            free_gb = double(sv.f_bavail) * sv.f_frsize / (1024.0 * 1024.0 * 1024.0);
        }
        auto count_tbl = [&](const char* sql) -> long {
            long c = 0; sqlite3_stmt* st = nullptr;
            if (g_db && sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) == SQLITE_OK) {
                if (sqlite3_step(st) == SQLITE_ROW) c = sqlite3_column_int64(st, 0);
                sqlite3_finalize(st);
            }
            return c;
        };
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        long msg_cnt = count_tbl("SELECT COUNT(*) FROM messages;");
        long inb_cnt = count_tbl("SELECT COUNT(*) FROM inbox;");
        long brn_cnt = count_tbl("SELECT COUNT(*) FROM burn_notes WHERE expires_at > strftime('%s','now');");
        long thr_cnt = count_tbl("SELECT COUNT(*) FROM threat_log;");
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2)
            << "{\"videos_count\":" << vid_cnt << ",\"videos_bytes\":" << vid_bytes
            << ",\"files_count\":" << file_cnt << ",\"files_bytes\":" << file_bytes
            << ",\"messages_count\":" << msg_cnt << ",\"inbox_count\":" << inb_cnt
            << ",\"burns_count\":" << brn_cnt << ",\"threats_count\":" << thr_cnt
            << ",\"disk_free_gb\":" << free_gb << ",\"disk_total_gb\":" << total_gb << "}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/notes") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        bool ok = false;
        std::string notes = read_file(kVaultNotesFile, ok);
        send_http_response(client_fd, "200 OK", "text/plain; charset=utf-8", ok ? notes : "", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/messages" || target == "/api/control/note") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::ostringstream oss;
        oss << "[";
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT id, body, created_at FROM messages ORDER BY id DESC LIMIT 100;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                long id = sqlite3_column_int64(st, 0);
                const unsigned char* txt = sqlite3_column_text(st, 1);
                long ts = sqlite3_column_int64(st, 2);
                oss << "{\"id\":" << id << ",\"body\":\"" << json_escape(txt ? reinterpret_cast<const char*>(txt) : "") << "\",\"created_at\":" << ts << "}";
            }
            sqlite3_finalize(st);
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/burns") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::ostringstream oss;
        oss << "[";
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT token, LENGTH(body), created_at, expires_at FROM burn_notes WHERE expires_at > strftime('%s','now') ORDER BY created_at DESC LIMIT 50;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                const char* tok = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
                long blen = sqlite3_column_int64(st, 1);
                long c_at = sqlite3_column_int64(st, 2);
                long e_at = sqlite3_column_int64(st, 3);
                std::string ts_str = tok ? tok : "";
                oss << "{\"token\":\"" << json_escape(ts_str) << "\",\"url\":\"/burn/" << json_escape(ts_str)
                    << "\",\"len\":" << blen << ",\"created_at\":" << c_at << ",\"expires_at\":" << e_at << "}";
            }
            sqlite3_finalize(st);
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/logs") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::string unit = extract_query_param(full_target, "unit");
        const char* safe_unit = "portfolio-cpp";
        if (unit == "guava-desktop") safe_unit = "guava-desktop";
        else if (unit == "guava-uptime") safe_unit = "guava-uptime";
        std::string out;
        run_fixed_exec("/usr/bin/journalctl", {"journalctl", "-q", "-u", safe_unit, "-n", "35", "--no-pager"}, out);
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                           "{\"ok\":true,\"unit\":\"" + json_escape(safe_unit) + "\",\"logs\":\"" + json_escape(out) + "\"}", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/media-list") {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        auto list_dir_json = [](const char* dir_path, std::ostringstream& oss) {
            std::vector<std::pair<std::string, uint64_t>> items;
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
                if (entry.is_regular_file(ec)) {
                    items.emplace_back(entry.path().filename().string(), entry.file_size(ec));
                }
            }
            std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            oss << "[";
            for (size_t i = 0; i < items.size() && i < 100; ++i) {
                if (i) oss << ",";
                oss << "{\"name\":\"" << json_escape(items[i].first) << "\",\"size\":" << items[i].second << "}";
            }
            oss << "]";
        };
        std::ostringstream oss;
        oss << "{\"files\":";
        list_dir_json(kVaultFilesDir, oss);
        oss << ",\"videos\":";
        list_dir_json(kVaultVideosDir, oss);
        oss << "}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/threats") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::ostringstream oss;
        oss << "[";
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT id, ts, ip, method, path, code, rule FROM threat_log ORDER BY id DESC LIMIT 250;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                long id = sqlite3_column_int64(st, 0);
                long ts = sqlite3_column_int64(st, 1);
                const char* s1 = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
                const char* s2 = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
                const char* s3 = reinterpret_cast<const char*>(sqlite3_column_text(st, 4));
                int code = sqlite3_column_int(st, 5);
                const char* s4 = reinterpret_cast<const char*>(sqlite3_column_text(st, 6));
                oss << "{\"id\":" << id << ",\"ts\":" << ts
                    << ",\"ip\":\"" << json_escape(s1 ? s1 : "") << "\""
                    << ",\"method\":\"" << json_escape(s2 ? s2 : "") << "\""
                    << ",\"path\":\"" << json_escape(s3 ? s3 : "") << "\""
                    << ",\"code\":" << code
                    << ",\"rule\":\"" << json_escape(s4 ? s4 : "") << "\"}";
            }
            sqlite3_finalize(st);
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/export") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::ostringstream oss;
        oss << "{\"exported_at\":" << static_cast<long>(std::time(nullptr)) << ",\"messages\":[";
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT id, body, created_at FROM messages ORDER BY id DESC;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                const char* b = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
                oss << "{\"id\":" << sqlite3_column_int64(st, 0) << ",\"body\":\"" << json_escape(b ? b : "")
                    << "\",\"created_at\":" << sqlite3_column_int64(st, 2) << "}";
            }
            sqlite3_finalize(st);
        }
        oss << "],\"inbox\":[";
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT id, sender, contact, message, created_at FROM inbox ORDER BY id DESC;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                const char* s1 = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
                const char* s2 = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
                const char* s3 = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
                oss << "{\"id\":" << sqlite3_column_int64(st, 0)
                    << ",\"sender\":\"" << json_escape(s1 ? s1 : "") << "\""
                    << ",\"contact\":\"" << json_escape(s2 ? s2 : "") << "\""
                    << ",\"message\":\"" << json_escape(s3 ? s3 : "") << "\""
                    << ",\"created_at\":" << sqlite3_column_int64(st, 4) << "}";
            }
            sqlite3_finalize(st);
        }
        oss << "]}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only,
                           "Content-Disposition: attachment; filename=\"guava-vault-backup.json\"\r\n");
        close(client_fd);
        return;
    }

    if (target == "/api/vault/inbox") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::ostringstream oss;
        oss << "[";
        std::lock_guard<std::mutex> dlk(g_db_mtx);
        sqlite3_stmt* st = nullptr;
        if (g_db && sqlite3_prepare_v2(g_db, "SELECT id, sender, contact, message, created_at FROM inbox ORDER BY id DESC LIMIT 100;", -1, &st, nullptr) == SQLITE_OK) {
            bool first_row = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (!first_row) oss << ",";
                first_row = false;
                long id = sqlite3_column_int64(st, 0);
                const char* s1 = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
                const char* s2 = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
                const char* s3 = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
                long ts = sqlite3_column_int64(st, 4);
                oss << "{\"id\":" << id
                    << ",\"sender\":\"" << json_escape(s1 ? s1 : "") << "\""
                    << ",\"contact\":\"" << json_escape(s2 ? s2 : "") << "\""
                    << ",\"message\":\"" << json_escape(s3 ? s3 : "") << "\""
                    << ",\"created_at\":" << ts << "}";
            }
            sqlite3_finalize(st);
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target.rfind("/burn/", 0) == 0 && !head_only) {
        std::string tok = trim(target.substr(6));
        std::string found_body;
        bool found = false;
        if (tok.size() == 32) {
            std::lock_guard<std::mutex> dlk(g_db_mtx);
            sqlite3_stmt* st = nullptr;
            if (g_db && sqlite3_prepare_v2(g_db, "SELECT body FROM burn_notes WHERE token=? AND expires_at > strftime('%s','now');", -1, &st, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, tok.c_str(), static_cast<int>(tok.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(st) == SQLITE_ROW) {
                    const char* b = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
                    found_body = b ? b : "";
                    found = true;
                }
                sqlite3_finalize(st);
            }
            if (found) {
                sqlite3_stmt* del = nullptr;
                if (sqlite3_prepare_v2(g_db, "DELETE FROM burn_notes WHERE token=?;", -1, &del, nullptr) == SQLITE_OK) {
                    sqlite3_bind_text(del, 1, tok.c_str(), static_cast<int>(tok.size()), SQLITE_TRANSIENT);
                    sqlite3_step(del);
                    sqlite3_finalize(del);
                }
            }
        }
        if (!found) {
            send_http_response(client_fd, "404 Not Found", "text/html; charset=utf-8",
                               "<!doctype html><html><body style='background:#050507;color:#ff3b5c;font-family:monospace;padding:3rem;text-align:center'><h2>404 // NOTE BURNED OR EXPIRED</h2><p style='color:#9b9991'>This one-time secret has already been destroyed.</p></body></html>");
        } else {
            std::string page = "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>One-Time Secret</title></head>"
                               "<body style='background:#050507;color:#f3f1ea;font-family:Consolas,monospace;max-width:720px;margin:3rem auto;padding:1.5rem'>"
                               "<div style='border:1px solid #ff3b5c;background:#0d0e14;border-radius:12px;padding:1.5rem'>"
                               "<div style='color:#ff3b5c;font-weight:bold;margin-bottom:0.8rem'>&#128293; BURNED ON READ — THIS SECRET HAS BEEN DELETED FROM SERVER</div>"
                               "<pre style='white-space:pre-wrap;word-break:break-word;background:#050507;padding:1rem;border-radius:8px;border:1px solid rgba(245,185,66,0.25);color:#f5b942'>" +
                               html_escape(found_body) + "</pre></div></body></html>";
            send_http_response(client_fd, "200 OK", "text/html; charset=utf-8", page);
        }
        close(client_fd);
        return;
    }

    if (target == "/api/vault/videos") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::error_code ec;
        fs::create_directories(kVaultVideosDir, ec);
        std::vector<std::pair<std::string, uint64_t>> vids;
        for (const auto& entry : fs::directory_iterator(kVaultVideosDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string sn = sanitize_vault_filename(entry.path().filename().string(), false);
            if (!sn.empty()) vids.push_back({sn, entry.file_size(ec)});
        }
        std::sort(vids.begin(), vids.end());
        std::ostringstream oss;
        oss << "[";
        for (size_t i = 0; i < vids.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"name\":\"" << json_escape(vids[i].first) << "\",\"size_bytes\":" << vids[i].second << "}";
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/vault/files") {
        if (get_session_remaining_sec(g_vault_gate, vault_cookie) <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::error_code ec;
        fs::create_directories(kVaultFilesDir, ec);
        struct FItem { std::string name; uint64_t size; bool img; };
        std::vector<FItem> items;
        for (const auto& entry : fs::directory_iterator(kVaultFilesDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string sn = sanitize_vault_filename(entry.path().filename().string(), true);
            if (!sn.empty()) {
                std::string ext = to_lower(sn.substr(sn.rfind('.')));
                items.push_back({sn, entry.file_size(ec), is_image_ext(ext)});
            }
        }
        std::sort(items.begin(), items.end(), [](const FItem& a, const FItem& b) { return a.name < b.name; });
        std::ostringstream oss;
        oss << "[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"name\":\"" << json_escape(items[i].name) << "\",\"size_bytes\":" << items[i].size
                << ",\"is_image\":" << (items[i].img ? "true" : "false") << "}";
        }
        oss << "]";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", oss.str(), head_only);
        close(client_fd);
        return;
    }

    if (target.rfind("/api/vault/video/", 0) == 0) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::string safe_name = sanitize_vault_filename(target.substr(17), false);
        if (safe_name.empty()) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::error_code ec;
        fs::path vpath = fs::path(kVaultVideosDir) / safe_name;
        if (!fs::is_regular_file(vpath, ec)) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        set_socket_timeout(client_fd, 30, 60);
        stream_video_file(client_fd, vpath, headers["range"], head_only);
        close(client_fd);
        return;
    }

    if (target.rfind("/api/vault/file/", 0) == 0) {
        if (has_control_access() <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::string safe_name = sanitize_vault_filename(target.substr(16), true);
        if (safe_name.empty()) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        std::error_code ec;
        fs::path fpath = fs::path(kVaultFilesDir) / safe_name;
        if (!fs::is_regular_file(fpath, ec)) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        set_socket_timeout(client_fd, 30, 60);
        stream_video_file(client_fd, fpath, headers["range"], head_only);
        close(client_fd);
        return;
    }

    if (target == "/robots.txt") {
        send_http_response(client_fd, "200 OK", "text/plain; charset=utf-8",
                           "User-agent: *\nDisallow: /api/\n", head_only, "", "public, max-age=3600");
        close(client_fd);
        return;
    }

    if (target == "/.well-known/security.txt") {
        send_http_response(client_fd, "200 OK", "text/plain; charset=utf-8",
                           "Contact: mailto:surajexpert1325@gmail.com\nContact: https://t.me/Cyberexpert_2512\nPreferred-Languages: en, hi\n",
                           head_only, "", "public, max-age=3600");
        close(client_fd);
        return;
    }

    if (target == "/api/github") {
        bool ok = false;
        std::string gjson = read_file("/dev/shm/github.json", ok);
        if (!ok || gjson.empty()) gjson = "{\"top_repos\":[]}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", gjson, head_only, "", "public, max-age=300");
        close(client_fd);
        return;
    }

    if (target == "/api/uptime") {
        bool ok = false;
        std::string ujson = read_file("/dev/shm/uptimerobot.json", ok);
        if (!ok || ujson.empty()) ujson = "{\"monitors\":[]}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", ujson, head_only, "", "public, max-age=30");
        close(client_fd);
        return;
    }

    if (target == "/api/ping") {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                           "{\"ok\":true,\"node\":\"guava\",\"ts_ms\":" + std::to_string(ms) + "}", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/shell") {
        std::string cmd = extract_query_param(full_target, "cmd");
        std::string out = run_readonly_shell_cmd(cmd);
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8",
                           "{\"ok\":true,\"cmd\":\"" + json_escape(cmd) + "\",\"out\":\"" + json_escape(out) + "\"}", head_only);
        close(client_fd);
        return;
    }

    if (target == "/api/status" || target == "/api/telemetry") {
        std::string json;
        {
            std::lock_guard<std::mutex> lk(g_telem_mtx);
            json = g_telem.json;
        }
        if (json.empty()) json = "{\"status\":\"initializing\"}";
        send_http_response(client_fd, "200 OK", "application/json; charset=utf-8", json, head_only);
        close(client_fd);
        return;
    }

    if (target.find("..") != std::string::npos) {
        record_threat_event(client_ip, method, target, 403, "RULE_PATH_TRAVERSAL");
        send_http_response(client_fd, "403 Forbidden", "text/plain", "Forbidden");
        close(client_fd);
        return;
    }

    fs::path base_dir = web_root;
    std::string rel_path = target;
    if (target == "/vault" || target == "/vault/" || target.rfind("/vault/", 0) == 0) {
        bool is_ctrl_asset = (target == "/vault/control" || target == "/vault/control/" ||
                              target == "/vault/control.js");
        bool is_apps_asset = (target == "/vault/apps" || target == "/vault/apps/" ||
                              target == "/vault/apps.js");
        bool is_shared_css = (target == "/vault/vault.css");
        long allowed = is_ctrl_asset ? has_control_access()
                     : (is_apps_asset ? has_apps_access()
                     : (is_shared_css ? (has_control_access() > 0 ? 1 : has_apps_access())
                     : get_session_remaining_sec(g_vault_gate, vault_cookie)));
        if (allowed <= 0) {
            send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
            close(client_fd);
            return;
        }
        base_dir = kVaultRoot;
        if (target == "/vault" || target == "/vault/") rel_path = "/index.html";
        else if (target == "/vault/upload" || target == "/vault/upload/") rel_path = "/upload.html";
        else if (target == "/vault/ops" || target == "/vault/ops/") rel_path = "/ops.html";
        else if (target == "/vault/ghost" || target == "/vault/ghost/") rel_path = "/ghost.html";
        else if (target == "/vault/apps" || target == "/vault/apps/") rel_path = "/apps.html";
        else if (target == "/vault/control" || target == "/vault/control/") rel_path = "/control.html";
        else rel_path = target.substr(6);
    } else if (target == "/novnc" || target == "/novnc/") {
        base_dir = novnc_root;
        rel_path = "/vnc.html";
    } else if (target.rfind("/novnc/", 0) == 0) {
        base_dir = novnc_root;
        rel_path = target.substr(6);
    } else if (target == "/" || target.empty()) {
        rel_path = "/index.html";
    }

    std::error_code ec;
    fs::path full = fs::weakly_canonical(base_dir / rel_path.substr(1), ec);
    if (ec) {
        record_threat_event(client_ip, method, target, 404, "RULE_INVALID_PATH");
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        close(client_fd);
        return;
    }
    fs::path canon_base = fs::weakly_canonical(base_dir, ec);
    std::string fs_str = full.string();
    std::string cb_str = canon_base.string();
    bool inside = (!cb_str.empty()) && (fs_str == cb_str || fs_str.rfind(cb_str + "/", 0) == 0);
    if (ec || !inside || !fs::is_regular_file(full, ec)) {
        record_threat_event(client_ip, method, target, 404, "RULE_PROBE_404");
        send_http_response(client_fd, "404 Not Found", "text/plain", "404 Not Found", head_only);
        close(client_fd);
        return;
    }

    bool ok = false;
    std::string body_file = read_file(full, ok);
    if (!ok) send_http_response(client_fd, "500 Internal Server Error", "text/plain", "Read error");
    else {
        std::string cc = (target.rfind("/novnc/", 0) == 0 || target == "/style.css" || target == "/app.js")
            ? "public, max-age=300" : "no-store";
        send_http_response(client_fd, "200 OK", get_mime_type(full.string()), body_file, head_only, "", cc);
    }
    close(client_fd);
}

static void handle_client(int client_fd, fs::path web_root, fs::path novnc_root, std::string peer_ip) {
    WorkerGuard wg(g_http_workers);
    try {
        handle_client_inner(client_fd, std::move(web_root), std::move(novnc_root), std::move(peer_ip), wg);
    } catch (...) {
        close(client_fd);
    }
}

int main(int argc, char* argv[]) {
    std::signal(SIGPIPE, SIG_IGN);
    g_start_time = std::chrono::steady_clock::now();
    init_db();
    load_threat_history_from_db();

    int port = (argc > 1) ? std::stoi(argv[1]) : 28299;
    fs::path web_root = (argc > 2) ? fs::path(argv[2]) : fs::current_path() / "public";
    fs::path novnc_root = "/usr/share/novnc";

    std::thread(telemetry_loop, port).detach();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) { std::perror("socket"); return 1; }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::perror("bind");
        close(server_fd);
        return 1;
    }
    if (listen(server_fd, 512) < 0) {
        std::perror("listen");
        close(server_fd);
        return 1;
    }

    std::cout << "C++17 Hardened Telemetry + Auth WebSocket VNC Server listening on 127.0.0.1:" << port << std::endl;
    while (true) {
        sockaddr_in cli{};
        socklen_t len = sizeof(cli);
        int client_fd = accept(server_fd, reinterpret_cast<sockaddr*>(&cli), &len);
        if (client_fd < 0) continue;

        if (g_http_workers.load() >= kMaxHttpWorkers) {
            set_socket_timeout(client_fd, 1, 1);
            send_http_response(client_fd, "503 Service Unavailable", "text/plain", "Server busy");
            close(client_fd);
            continue;
        }
        g_http_workers.fetch_add(1);

        int nodelay = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        char ipbuf[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &cli.sin_addr, ipbuf, sizeof(ipbuf));
        std::thread(handle_client, client_fd, web_root, novnc_root, std::string(ipbuf)).detach();
    }
    return 0;
}
