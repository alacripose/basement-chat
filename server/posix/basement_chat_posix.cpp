// basement-chat on the family's Debian side: the same surface as the Windows reference
// (server/basement_chat.cpp), carried by the stack that host already uses.
//
// What is the same, deliberately, byte for byte: every route, every refusal code, every refusal message,
// the history file's row shape, the upstream request body, the response headers (HSTS, nosniff,
// Referrer-Policy, the CSP that forbids third-party script) and the certificate identity. The certificate
// and its key are the files the Windows server exported (data/basement-chat-cert.pem, data/basement-chat-key.pem),
// so the phone that trusted 2e267a54… keeps trusting the same bytes.
//
// What is different, and only this: the transport is OpenSSL instead of Schannel, the outbound call is an
// OpenSSL client instead of WinHTTP, and there is no OS key container, no CurrentUser\My import and no
// root-store trust step, because a service never needs to install its own certificate into a store.
//
// The Windows binary stays as the reference implementation. It is not the service.
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <dirent.h>
#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <thread>

static const char* kName = "basement-chat";
static const char* kIdentitySchema = "basement-chat.identity/1";
static const char* kModel = "deepseek/deepseek-v4.1-flash-1017-free";
static const char* kUpstreamHost = "api.tokenrouter.com";
static const char* kUpstreamPath = "/v1/chat/completions";
static int g_upstream_port = 443;

static std::string g_web, g_data, g_secret, g_origin, g_address;
// The civilian contract the assistant is given, carried whole from the family registers (see
// deploy/build-contract.sh). It is sent as the system message on every request, and its digest is what
// /health reports, so the contract in force is a measured value rather than a claim.
static std::string g_contract;      // the path the service was started with
static std::string g_contract_text; // its bytes, carried whole as the system message
static std::string g_contract_sha256 = "absent";
static std::string g_fingerprint = "unavailable", g_blake3 = "unavailable", g_cert_file;
static bool g_selftest = false;
static SSL_CTX* g_tls = nullptr;
// Every POST to the chat endpoint, counted at the door: one submit that produces two requests is visible here
// whether or not the page shows it, and a refused request still counts because it was still a request.
static std::atomic<long> g_chats{0};

// The answer being produced right now, for the page to read while the turn is still open. It carries text
// only: the store still keeps one final assistant row, so nothing here can become a second source of truth.
static std::mutex g_live_mutex;
static std::string g_live_text;
static bool g_live_open = false;
static unsigned long long g_live_seq = 0;

static void live_begin() {
    std::lock_guard<std::mutex> held(g_live_mutex);
    g_live_text.clear();
    g_live_open = true;
    ++g_live_seq;
}

static void live_append(const std::string& delta) {
    if (delta.empty()) return;
    std::lock_guard<std::mutex> held(g_live_mutex);
    if (g_live_text.size() < 200000) g_live_text += delta;
    ++g_live_seq;
}

static void live_end() {
    std::lock_guard<std::mutex> held(g_live_mutex);
    g_live_open = false;
    ++g_live_seq;
}

// ---------------------------------------------------------------- small utilities
static bool read_file(const std::string& path, std::string& into) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream bytes;
    bytes << in.rdbuf();
    into = bytes.str();
    return true;
}

static bool write_file(const std::string& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

static void append_file(const std::string& path, const std::string& line) {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (out) out.write(line.data(), static_cast<std::streamsize>(line.size()));
}

static bool file_present(const std::string& path) {
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

static std::string trim(const std::string& text) {
    size_t first = 0, last = text.size();
    while (first < last && isspace(static_cast<unsigned char>(text[first]))) ++first;
    while (last > first && isspace(static_cast<unsigned char>(text[last - 1]))) --last;
    return text.substr(first, last - first);
}

static std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

static std::string utc_iso() {
    time_t now = time(nullptr);
    struct tm parts {};
    gmtime_r(&now, &parts);
    char buffer[32];
    strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return buffer;
}

static std::string json_error(const char* code, const std::string& detail) {
    return "{\"refused\":\"" + std::string(code) + "\",\"detail\":\"" + json_escape(detail) + "\"}";
}

// ---------------------------------------------------------------- json reading
// The same reader the reference uses: enough for the fields this surface reads, and it never invents a
// value. A field that is absent answers false rather than empty.
static size_t key_position(const std::string& document, const char* key, size_t from) {
    std::string needle = std::string("\"") + key + "\"";
    size_t at = document.find(needle, from);
    return at;
}

static bool read_json_string(const std::string& document, size_t at, std::string& out) {
    size_t colon = document.find(':', at);
    if (colon == std::string::npos) return false;
    size_t quote = document.find('"', colon + 1);
    if (quote == std::string::npos) return false;
    out.clear();
    for (size_t i = quote + 1; i < document.size(); ++i) {
        char c = document[i];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }
        if (i + 1 >= document.size()) return false;
        char next = document[++i];
        switch (next) {
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (i + 4 >= document.size()) return false;
                unsigned code = static_cast<unsigned>(strtoul(document.substr(i + 1, 4).c_str(), nullptr, 16));
                i += 4;
                if (code < 0x80) {
                    out += static_cast<char>(code);
                } else if (code < 0x800) {
                    out += static_cast<char>(0xC0 | (code >> 6));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                } else {
                    out += static_cast<char>(0xE0 | (code >> 12));
                    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                }
                break;
            }
            default: out += next;
        }
    }
    return false;
}

static bool json_field(const std::string& document, const char* key, std::string& out, size_t from = 0) {
    size_t at = key_position(document, key, from);
    if (at == std::string::npos) return false;
    return read_json_string(document, at, out);
}

// ---------------------------------------------------------------- identity
static std::string sha256_hex(const std::string& bytes) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), digest);
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (unsigned char byte : digest) {
        out += digits[byte >> 4];
        out += digits[byte & 0x0F];
    }
    return out;
}

// The certificate this process serves, read from the PEM the Windows side exported. Returns the DER bytes
// and fills the fingerprint, so the page and the banner name the same identity the reference printed.
static bool load_identity(std::string& der, std::string& error) {
    std::string pem;
    if (!read_file(g_data + "/basement-chat-cert.pem", pem)) {
        error = "certificate-file-absent: " + g_data + "/basement-chat-cert.pem";
        return false;
    }
    BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    X509* certificate = bio ? PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio) BIO_free(bio);
    if (!certificate) { error = "certificate-unreadable"; return false; }
    int length = i2d_X509(certificate, nullptr);
    if (length <= 0) { X509_free(certificate); error = "certificate-encode"; return false; }
    std::string bytes(static_cast<size_t>(length), '\0');
    unsigned char* cursor = reinterpret_cast<unsigned char*>(&bytes[0]);
    i2d_X509(certificate, &cursor);
    X509_free(certificate);
    der = bytes;
    g_fingerprint = sha256_hex(bytes);
    return true;
}

static std::string subject_alt_name(const std::string& pem) {
    // A readback of the SAN as the certificate states it, not a sentence this server composes.
    BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    X509* certificate = bio ? PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio) BIO_free(bio);
    if (!certificate) return "unavailable";
    std::string san;
    GENERAL_NAMES* names = static_cast<GENERAL_NAMES*>(
        X509_get_ext_d2i(certificate, NID_subject_alt_name, nullptr, nullptr));
    for (int i = 0; names && i < sk_GENERAL_NAME_num(names); ++i) {
        const GENERAL_NAME* name = sk_GENERAL_NAME_value(names, i);
        if (name->type == GEN_DNS && name->d.dNSName) {
            std::string value(reinterpret_cast<const char*>(ASN1_STRING_get0_data(name->d.dNSName)),
                              static_cast<size_t>(ASN1_STRING_length(name->d.dNSName)));
            if (!san.empty()) san += ", ";
            san += "DNS:" + value;
        } else if (name->type == GEN_IPADD && name->d.iPAddress) {
            char text[64] = {0};
            const unsigned char* raw = ASN1_STRING_get0_data(name->d.iPAddress);
            if (ASN1_STRING_length(name->d.iPAddress) == 4 && inet_ntop(AF_INET, raw, text, sizeof(text))) {
                if (!san.empty()) san += ", ";
                san += std::string("IP:") + text;
            }
        }
    }
    if (names) GENERAL_NAMES_free(names);
    X509_free(certificate);
    return san.empty() ? std::string("unavailable") : san;
}

// ---------------------------------------------------------------- tls
static bool make_tls(std::string& error) {
    SSL_library_init();
    SSL_load_error_strings();
    g_tls = SSL_CTX_new(TLS_server_method());
    if (!g_tls) { error = "tls-context"; return false; }
    SSL_CTX_set_min_proto_version(g_tls, TLS1_2_VERSION);
    if (SSL_CTX_use_certificate_chain_file(g_tls, (g_data + "/basement-chat-cert.pem").c_str()) != 1) {
        error = "tls-certificate";
        return false;
    }
    if (SSL_CTX_use_PrivateKey_file(g_tls, (g_data + "/basement-chat-key.pem").c_str(), SSL_FILETYPE_PEM) != 1) {
        error = "tls-key";
        return false;
    }
    if (SSL_CTX_check_private_key(g_tls) != 1) { error = "tls-key-mismatch"; return false; }
    return true;
}

// ---------------------------------------------------------------- request/response
struct Request { std::string method, path, body; };
struct Reply { int status = 200; std::string type = "application/json; charset=utf-8"; std::string body; bool no_store = true; std::string extra; };

static const char* reason_for(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default: return "OK";
    }
}

static bool parse_request(const std::string& head, Request& request) {
    size_t space = head.find(' ');
    if (space == std::string::npos) return false;
    request.method = head.substr(0, space);
    size_t second = head.find(' ', space + 1);
    if (second == std::string::npos) return false;
    request.path = head.substr(space + 1, second - space - 1);
    size_t query = request.path.find('?');
    if (query != std::string::npos) request.path.resize(query);
    return true;
}

static std::string key_path() { return g_secret + "/tokenrouter.key"; }

// ---------------------------------------------------------------- the store
// The history lives in SQLite on this host. An append-only file is a log, not a store: it cannot answer
// "the last N rows" without reading every byte, and clearing it deletes evidence instead of a table.
// The database sits beside the certificate in the same data directory, and the old log is imported once.
static std::string db_path() { return g_data + "/chat.db"; }

static sqlite3* db_open() {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path().c_str(), &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return nullptr;
    }
    sqlite3_busy_timeout(db, 4000);
    return db;
}

// The acceptance contract (secure_shell_v2 SECURE-SHELL-V2-CUA-CIVILIAN-ACCEPTANCE.md §2) requires a stable
// AgentId on every action record and an artifact digest per event. A message is this assistant's event, so the
// row carries both: the identity outlives the process, and the digest is what an auditor recomputes.
static const char* kSchema =
    "CREATE TABLE IF NOT EXISTS identity (agent_id TEXT PRIMARY KEY, created_at TEXT NOT NULL,"
    "origin TEXT, model TEXT);"
    "CREATE TABLE IF NOT EXISTS messages ("
    "id INTEGER PRIMARY KEY AUTOINCREMENT, at TEXT NOT NULL, role TEXT NOT NULL,"
    "content TEXT NOT NULL, model TEXT, request_id TEXT, agent_id TEXT, digest TEXT);"
    "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);";

// The agent id is derived from the certificate this service already serves, so it is one identity across
// restarts, model changes and store rebuilds rather than a name invented per run.
static std::string agent_id() {
    std::string id = "basement-chat:";
    if (g_fingerprint.size() >= 16) id += g_fingerprint.substr(0, 16);
    else id += "unavailable";
    return id;
}

static void ensure_identity(sqlite3* db) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO identity(agent_id, created_at, origin, model)"
                               " VALUES(?,?,?,?)", -1, &stmt, nullptr) != SQLITE_OK) return;
    std::string id = agent_id(), at = utc_iso();
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, g_origin.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, kModel, -1, SQLITE_TRANSIENT);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
}

static bool exec(sqlite3* db, const char* sql) {
    return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

// The old chat.jsonl is evidence of what was written before the store existed, so it is copied in once
// and then set aside under a name the door never touches again.
static void import_legacy_log(sqlite3* db) {
    sqlite3_stmt* check = nullptr;
    bool done = false;
    if (sqlite3_prepare_v2(db, "SELECT value FROM meta WHERE key='legacy_imported'", -1, &check, nullptr) == SQLITE_OK) {
        done = sqlite3_step(check) == SQLITE_ROW;
        sqlite3_finalize(check);
    }
    if (done) return;
    std::string bytes;
    std::string legacy = g_data + "/chat.jsonl";
    if (read_file(legacy, bytes)) {
        sqlite3_stmt* insert = nullptr;
        if (sqlite3_prepare_v2(db, "INSERT INTO messages(at, role, content, model, request_id)"
                                   " VALUES(?,?,?,?,?)", -1, &insert, nullptr) == SQLITE_OK) {
            size_t start = 0;
            while (start < bytes.size()) {
                size_t end = bytes.find('\n', start);
                if (end == std::string::npos) end = bytes.size();
                std::string line = trim(bytes.substr(start, end - start));
                start = end + 1;
                if (line.empty() || line.front() != '{') continue;
                std::string at, role, content, model, request_id;
                if (!json_field(line, "role", role) || !json_field(line, "content", content)) continue;
                json_field(line, "at", at);
                json_field(line, "model", model);
                json_field(line, "request_id", request_id);
                if (at.empty()) at = utc_iso();
                sqlite3_bind_text(insert, 1, at.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insert, 2, role.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insert, 3, content.c_str(), -1, SQLITE_TRANSIENT);
                if (model.empty()) sqlite3_bind_null(insert, 4);
                else sqlite3_bind_text(insert, 4, model.c_str(), -1, SQLITE_TRANSIENT);
                if (request_id.empty()) sqlite3_bind_null(insert, 5);
                else sqlite3_bind_text(insert, 5, request_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(insert);
                sqlite3_reset(insert);
            }
            sqlite3_finalize(insert);
        }
        std::rename(legacy.c_str(), (legacy + ".imported").c_str());
    }
    exec(db, "INSERT OR REPLACE INTO meta(key, value) VALUES('legacy_imported', datetime('now'))");
}

static void refuse_record(const std::string& code, const std::string& surface) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO refusals(at, code, surface) VALUES(?,?,?)", -1, &stmt, nullptr) ==
        SQLITE_OK) {
        std::string at = utc_iso();
        sqlite3_bind_text(stmt, 1, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, code.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, surface.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
}

static std::string refuse_rows(int limit) {
    std::string body = "{\"refusals\":[";
    bool first = true;
    sqlite3* db = db_open();
    if (db) {
        std::string sql = "SELECT at, code, surface FROM refusals ORDER BY id DESC LIMIT " +
                          std::to_string(limit);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char* at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                const char* code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                const char* surface = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
                if (!first) body += ",";
                first = false;
                body += "{\"at\":\"" + json_escape(at ? at : "") + "\",\"code\":\"" +
                        json_escape(code ? code : "") + "\",\"surface\":\"" +
                        json_escape(surface ? surface : "") + "\"}";
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(db);
    }
    body += "]}";
    return body;
}

static bool store_init() {
    sqlite3* db = db_open();
    if (!db) {
        std::fprintf(stderr, "store: cannot open %s\n", db_path().c_str());
        return false;
    }
    bool held = exec(db, kSchema);
    if (held) {
        // An older store predates these two columns; adding them keeps its rows.
        exec(db, "ALTER TABLE messages ADD COLUMN agent_id TEXT");
        exec(db, "ALTER TABLE messages ADD COLUMN digest TEXT");
        ensure_identity(db);
        import_legacy_log(db);
        // R12: the six memory planes the contract names, each its own table with its own key space, so a
        // plane can be read, written and refused by name instead of all memory being one message list.
        // Episodic carries an outcome column because the contract's own question is what happened, with
        // whom, and how it turned out.
        exec(db,
             "CREATE TABLE IF NOT EXISTS plane_working(key TEXT PRIMARY KEY, body TEXT, at TEXT, digest TEXT);"
             "CREATE TABLE IF NOT EXISTS plane_episodic(id INTEGER PRIMARY KEY AUTOINCREMENT, subject TEXT,"
             " body TEXT, outcome TEXT, at TEXT, digest TEXT);"
             "CREATE TABLE IF NOT EXISTS plane_semantic(key TEXT PRIMARY KEY, body TEXT, at TEXT, digest TEXT);"
             "CREATE TABLE IF NOT EXISTS plane_procedural(key TEXT PRIMARY KEY, body TEXT, at TEXT, digest TEXT);"
             "CREATE TABLE IF NOT EXISTS plane_social(key TEXT PRIMARY KEY, body TEXT, at TEXT, digest TEXT);"
             "CREATE TABLE IF NOT EXISTS plane_autobiographical(key TEXT PRIMARY KEY, body TEXT, at TEXT, digest TEXT);"
             // The page's contour audit refuses a painted surface by name. Until this table existed the browser
             // POSTed into a route the door did not have, so every refusal answered 405 and was lost: the
             // evidence path named in the family rule led nowhere. A refusal is now a stored row.
             "CREATE TABLE IF NOT EXISTS refusals(id INTEGER PRIMARY KEY AUTOINCREMENT, at TEXT NOT NULL,"
             " code TEXT NOT NULL, surface TEXT NOT NULL);");
    }
    sqlite3_close(db);
    return held;
}

static const char* kPlaneNames[] = {"working", "episodic", "semantic", "procedural", "social",
                                    "autobiographical"};

static bool plane_known(const std::string& plane) {
    for (const char* name : kPlaneNames) {
        if (plane == name) return true;
    }
    return false;
}

static std::string plane_names_json() {
    std::string out = "[";
    for (size_t i = 0; i < sizeof(kPlaneNames) / sizeof(kPlaneNames[0]); ++i) {
        if (i) out += ",";
        out += "\"" + std::string(kPlaneNames[i]) + "\"";
    }
    return out + "]";
}

// One write path, one row, one digest per plane. The digest covers the plane name and the row, so a row
// that was moved between planes cannot keep its identity.
static bool plane_write(const std::string& plane, const std::string& key, const std::string& body,
                        const std::string& outcome, std::string& digest) {
    if (!plane_known(plane)) return false;
    sqlite3* db = db_open();
    if (!db) return false;
    const std::string at = utc_iso();
    digest = "sha256:" +
             sha256_hex(at + "|" + plane + "|" + key + "|" + body + "|" + outcome + "|" + agent_id());
    const bool episodic = plane == "episodic";
    const std::string sql = "INSERT OR REPLACE INTO plane_" + plane +
                            (episodic ? "(subject, body, outcome, at, digest) VALUES(?,?,?,?,?)"
                                      : "(key, body, at, digest) VALUES(?,?,?,?)");
    sqlite3_stmt* stmt = nullptr;
    bool ok = sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK;
    if (ok) {
        int column = 1;
        sqlite3_bind_text(stmt, column++, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, column++, body.c_str(), -1, SQLITE_TRANSIENT);
        if (episodic) sqlite3_bind_text(stmt, column++, outcome.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, column++, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, column++, digest.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return ok;
}

static std::string plane_read(const std::string& plane, size_t limit) {
    sqlite3* db = db_open();
    if (!db) return "[]";
    const bool episodic = plane == "episodic";
    const std::string sql = std::string("SELECT ") +
                            (episodic ? "subject, body, outcome, at, digest" : "key, body, at, digest") +
                            " FROM plane_" + plane + " ORDER BY rowid DESC LIMIT ?";
    sqlite3_stmt* stmt = nullptr;
    std::string out = "[";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
        bool first = true;
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            auto text = [&](int column) -> std::string {
                const unsigned char* value = sqlite3_column_text(stmt, column);
                return value ? reinterpret_cast<const char*>(value) : "";
            };
            const std::string key = text(0), body = text(1);
            const std::string outcome = episodic ? text(2) : "";
            const std::string at = text(episodic ? 3 : 2), digest = text(episodic ? 4 : 3);
            if (!first) out += ",";
            out += "{\"key\":\"" + json_escape(key) + "\",\"body\":\"" + json_escape(body) + "\"" +
                   (episodic ? ",\"outcome\":\"" + json_escape(outcome) + "\"" : "") +
                   ",\"at\":\"" + json_escape(at) + "\",\"digest\":\"" + json_escape(digest) + "\"}";
            first = false;
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return out + "]";
}

static std::vector<std::string> history_rows(size_t limit) {
    std::vector<std::string> rows;
    sqlite3* db = db_open();
    if (!db) return rows;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT at, role, content, model, request_id FROM messages"
                               " ORDER BY id DESC LIMIT ?", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            auto text = [&](int column) -> std::string {
                const unsigned char* value = sqlite3_column_text(stmt, column);
                return value ? std::string(reinterpret_cast<const char*>(value)) : std::string();
            };
            std::string row = "{\"at\":\"" + json_escape(text(0)) + "\",\"role\":\"" +
                              json_escape(text(1)) + "\",\"content\":\"" + json_escape(text(2)) + "\"";
            std::string model = text(3), request_id = text(4);
            if (!model.empty()) row += ",\"model\":\"" + json_escape(model) + "\"";
            if (!request_id.empty()) row += ",\"request_id\":\"" + json_escape(request_id) + "\"";
            row += "}";
            rows.push_back(row);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    std::reverse(rows.begin(), rows.end());
    return rows;
}

static void store_row(const char* role, const std::string& content,
                      const std::string& model = std::string(),
                      const std::string& request_id = std::string()) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO messages(at, role, content, model, request_id, agent_id, digest)"
                               " VALUES(?,?,?,?,?,?,?)", -1, &stmt, nullptr) == SQLITE_OK) {
        std::string at = utc_iso();
        std::string id = agent_id();
        std::string digest = "sha256:" + sha256_hex(at + "|" + role + "|" + content + "|" + model + "|" +
                                                    request_id + "|" + id);
        sqlite3_bind_text(stmt, 1, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, role, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, content.c_str(), -1, SQLITE_TRANSIENT);
        if (model.empty()) sqlite3_bind_null(stmt, 4);
        else sqlite3_bind_text(stmt, 4, model.c_str(), -1, SQLITE_TRANSIENT);
        if (request_id.empty()) sqlite3_bind_null(stmt, 5);
        else sqlite3_bind_text(stmt, 5, request_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 6, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 7, digest.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
}

static void store_clear() {
    sqlite3* db = db_open();
    if (!db) return;
    exec(db, "DELETE FROM messages");
    sqlite3_close(db);
}

static std::string read_key() {
    std::string key;
    if (!read_file(key_path(), key)) return "";
    return trim(key);
}

// ---------------------------------------------------------------- upstream, over OpenSSL
static bool deepseek_call(const std::string& key, const std::string& request_json,
                          std::string& body, int& status, std::string& error) {
    SSL_CTX* context = SSL_CTX_new(TLS_client_method());
    if (!context) { error = "tls-client-context"; return false; }
    SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(context);
    SSL_CTX_set_verify(context, SSL_VERIFY_PEER, nullptr);

    int raw = socket(AF_INET, SOCK_STREAM, 0);
    if (raw < 0) { SSL_CTX_free(context); error = "upstream-socket"; return false; }
    struct addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* found = nullptr;
    std::string port_text = std::to_string(g_upstream_port);
    if (getaddrinfo(kUpstreamHost, port_text.c_str(), &hints, &found) != 0 || !found) {
        close(raw);
        SSL_CTX_free(context);
        error = "upstream-resolve";
        return false;
    }
    bool connected = connect(raw, found->ai_addr, found->ai_addrlen) == 0;
    freeaddrinfo(found);
    if (!connected) { close(raw); SSL_CTX_free(context); error = "upstream-connect"; return false; }

    struct timeval timeout {};
    timeout.tv_sec = 240;
    setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    timeout.tv_sec = 15;
    setsockopt(raw, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    SSL* tls = SSL_new(context);
    SSL_set_tlsext_host_name(tls, kUpstreamHost);
    SSL_set1_host(tls, kUpstreamHost);
    SSL_set_fd(tls, raw);
    if (SSL_connect(tls) != 1) {
        SSL_free(tls);
        close(raw);
        SSL_CTX_free(context);
        error = "upstream-tls";
        return false;
    }
    // The key was trimmed when read, so it cannot carry a header break into this block.
    std::string head = "POST " + std::string(kUpstreamPath) + " HTTP/1.1\r\nHost: " +
                       std::string(kUpstreamHost) + "\r\nContent-Type: application/json\r\n" +
                       "Authorization: Bearer " + key + "\r\nContent-Length: " +
                       std::to_string(request_json.size()) + "\r\nConnection: close\r\n\r\n";
    std::string wire = head + request_json;
    size_t sent = 0;
    while (sent < wire.size()) {
        int written = SSL_write(tls, wire.data() + sent, static_cast<int>(wire.size() - sent));
        if (written <= 0) {
            SSL_free(tls);
            close(raw);
            SSL_CTX_free(context);
            error = "upstream-send";
            return false;
        }
        sent += static_cast<size_t>(written);
    }
    std::string answer;
    char buffer[16384];
    for (;;) {
        int read = SSL_read(tls, buffer, sizeof(buffer));
        if (read <= 0) break;
        answer.append(buffer, static_cast<size_t>(read));
        if (answer.size() > 4 * 1024 * 1024) break;
    }
    SSL_shutdown(tls);
    SSL_free(tls);
    close(raw);
    SSL_CTX_free(context);

    size_t header_end = answer.find("\r\n\r\n");
    if (header_end == std::string::npos) { error = "upstream-response"; return false; }
    status = atoi(answer.substr(answer.find(' ') + 1).c_str());
    size_t chunked = answer.find("Transfer-Encoding: chunked");
    size_t payload_at = header_end + 4;
    if (chunked != std::string::npos && chunked < header_end) {
        // Dechunk: the length is hex, then the bytes, then a CRLF.
        std::string decoded;
        size_t at = payload_at;
        while (at < answer.size()) {
            size_t line_end = answer.find("\r\n", at);
            if (line_end == std::string::npos) break;
            unsigned long length = strtoul(answer.substr(at, line_end - at).c_str(), nullptr, 16);
            if (length == 0) break;
            if (line_end + 2 + length > answer.size()) break;
            decoded.append(answer, line_end + 2, length);
            at = line_end + 2 + length + 2;
        }
        body = decoded;
        return true;
    }
    body = answer.substr(payload_at);
    return true;
}

// The same call, read as it arrives. The upstream request is identical except for `stream:true`; the difference
// is the read discipline: headers are parsed as soon as they land, chunked transfer is decoded incrementally,
// and each complete `data:` line is handed to the caller before the next byte is read. Every byte still comes
// over the same verified TLS socket to the same host, and the assembled result is handed back in the same shape
// the non-streaming path produces, so the tool executor and its guards are untouched.
static bool deepseek_stream_call(const std::string& key, const std::string& request_json,
                                 std::string& body, int& status, std::string& error,
                                 const std::function<void(const std::string&)>& on_event) {
    SSL_CTX* context = SSL_CTX_new(TLS_client_method());
    if (!context) { error = "tls-client-context"; return false; }
    SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(context);
    SSL_CTX_set_verify(context, SSL_VERIFY_PEER, nullptr);

    int raw = socket(AF_INET, SOCK_STREAM, 0);
    if (raw < 0) { SSL_CTX_free(context); error = "upstream-socket"; return false; }
    struct addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* found = nullptr;
    std::string port_text = std::to_string(g_upstream_port);
    if (getaddrinfo(kUpstreamHost, port_text.c_str(), &hints, &found) != 0 || !found) {
        close(raw);
        SSL_CTX_free(context);
        error = "upstream-resolve";
        return false;
    }
    bool connected = connect(raw, found->ai_addr, found->ai_addrlen) == 0;
    freeaddrinfo(found);
    if (!connected) { close(raw); SSL_CTX_free(context); error = "upstream-connect"; return false; }

    struct timeval timeout {};
    timeout.tv_sec = 240;
    setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    timeout.tv_sec = 15;
    setsockopt(raw, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    SSL* tls = SSL_new(context);
    SSL_set_tlsext_host_name(tls, kUpstreamHost);
    SSL_set1_host(tls, kUpstreamHost);
    SSL_set_fd(tls, raw);
    if (SSL_connect(tls) != 1) {
        SSL_free(tls);
        close(raw);
        SSL_CTX_free(context);
        error = "upstream-tls";
        return false;
    }
    std::string head = "POST " + std::string(kUpstreamPath) + " HTTP/1.1\r\nHost: " +
                       std::string(kUpstreamHost) + "\r\nContent-Type: application/json\r\n" +
                       "Accept: text/event-stream\r\n" +
                       "Authorization: Bearer " + key + "\r\nContent-Length: " +
                       std::to_string(request_json.size()) + "\r\nConnection: close\r\n\r\n";
    std::string wire = head + request_json;
    size_t sent = 0;
    while (sent < wire.size()) {
        int written = SSL_write(tls, wire.data() + sent, static_cast<int>(wire.size() - sent));
        if (written <= 0) {
            SSL_free(tls);
            close(raw);
            SSL_CTX_free(context);
            error = "upstream-send";
            return false;
        }
        sent += static_cast<size_t>(written);
    }

    std::string raw_bytes;   // headers and body as they arrive, for the status line
    bool have_head = false, chunked = false;
    std::string pending;     // undecoded body bytes
    std::string decoded;     // decoded bytes not yet split into lines
    size_t remaining = 0;    // bytes left in the current chunk
    bool skip_crlf = false;

    char buffer[16384];
    for (;;) {
        int read = SSL_read(tls, buffer, sizeof(buffer));
        if (read <= 0) break;
        raw_bytes.append(buffer, static_cast<size_t>(read));
        if (!have_head) {
            size_t header_end = raw_bytes.find("\r\n\r\n");
            if (header_end == std::string::npos) {
                if (raw_bytes.size() > 1024 * 1024) break;
                continue;
            }
            status = atoi(raw_bytes.substr(raw_bytes.find(' ') + 1).c_str());
            size_t at = raw_bytes.find("Transfer-Encoding: chunked");
            chunked = at != std::string::npos && at < header_end;
            have_head = true;
            pending = raw_bytes.substr(header_end + 4);
        } else {
            pending.append(buffer, static_cast<size_t>(read));
        }
        if (status != 200) continue;
        if (chunked) {
            size_t at = 0;
            for (;;) {
                if (skip_crlf) {
                    if (pending.size() < at + 2) break;
                    at += 2;
                    skip_crlf = false;
                }
                if (remaining == 0) {
                    size_t line_end = pending.find("\r\n", at);
                    if (line_end == std::string::npos) break;
                    remaining = strtoul(pending.substr(at, line_end - at).c_str(), nullptr, 16);
                    at = line_end + 2;
                    if (remaining == 0) break;
                }
                size_t have = pending.size() - at;
                if (have == 0) break;
                size_t take = std::min(have, remaining);
                decoded.append(pending, at, take);
                at += take;
                remaining -= take;
                if (remaining == 0) skip_crlf = true;
            }
            pending.erase(0, at);
        } else {
            decoded.append(pending);
            pending.clear();
        }
        for (;;) {
            size_t newline = decoded.find('\n');
            if (newline == std::string::npos) break;
            std::string line = decoded.substr(0, newline);
            decoded.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("data:", 0) != 0) continue;
            std::string payload = line.substr(5);
            while (!payload.empty() && payload[0] == ' ') payload.erase(0, 1);
            if (payload.empty() || payload == "[DONE]") continue;
            on_event(payload);
        }
    }
    SSL_shutdown(tls);
    SSL_free(tls);
    close(raw);
    SSL_CTX_free(context);

    if (!have_head) { error = "upstream-response"; return false; }
    if (status != 200) {
        // A refusal is never streamed: it arrives as one JSON body, and the caller's admission retry reads it.
        std::string answer = raw_bytes;
        size_t header_end = answer.find("\r\n\r\n");
        if (header_end == std::string::npos) { error = "upstream-response"; return false; }
        size_t at = answer.find("Transfer-Encoding: chunked");
        std::string payload = answer.substr(header_end + 4);
        if (at != std::string::npos && at < header_end) {
            std::string plain;
            size_t cursor = 0;
            while (cursor < payload.size()) {
                size_t line_end = payload.find("\r\n", cursor);
                if (line_end == std::string::npos) break;
                unsigned long length = strtoul(payload.substr(cursor, line_end - cursor).c_str(), nullptr, 16);
                if (length == 0 || line_end + 2 + length > payload.size()) break;
                plain.append(payload, line_end + 2, length);
                cursor = line_end + 2 + length + 2;
            }
            body = plain;
        } else {
            body = payload;
        }
    }
    return true;
}

// The harness acts on the machine it runs on. These are the tool definitions sent upstream; the
// server executes them as root on the Debian host, so the assistant can read, write and run anything
// there — including this server's own source, its unit file and its binary — instead of telling the
// owner it has no access. Every call is stored as a row with its own digest.
static const char* kToolsJson =
    "[{\"type\":\"function\",\"function\":{\"name\":\"sh\",\"description\":\"Run a shell command "
    "on the Debian host as root through bash (60s limit, stdout and stderr together). Use it for the "
    "machine: packages, services, files, logs, git, builds, the CUA display.\",\"parameters\":{\"type\":\"object\","
    "\"properties\":{\"command\":{\"type\":\"string\"}},\"required\":[\"command\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"description\":\"Read a text file on "
    "the Debian host.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},"
    "\"limit\":{\"type\":\"number\"}},\"required\":[\"path\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"write_file\",\"description\":\"Write a text file "
    "on the Debian host, creating its parent directory.\",\"parameters\":{\"type\":\"object\","
    "\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},"
    "\"required\":[\"path\",\"content\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"desktop\",\"description\":\"Run a shell command "
    "on the owner's Windows machine. That shell is the desktop's own WSL, so the drives are at /mnt/c, "
    "/mnt/d and /mnt/f, and Windows programs run from it (cmd.exe /c, powershell.exe -NoProfile -Command). "
    "Reaches the desktop through the reverse tunnel on 127.0.0.1:2222.\",\"parameters\":{\"type\":\"object\","
    "\"properties\":{\"command\":{\"type\":\"string\"}},\"required\":[\"command\"]}}}]" ;

static const char* kToolPreamble =
    "You can act on this machine through the tools in this request: sh, read_file, write_file, list_dir, "
    "edit_file and desktop. The "
    "host is Debian, you are root, and the whole machine is yours to inspect and change, including "
    "this harness's own source under /srv/basement-chat/server/posix, its unit file and its binary. "
    "Every call is recorded. Use the tools instead of asking the owner to run something for you. The "
    "desktop tool runs commands on the owner's Windows machine, where the drives are /mnt/c, /mnt/d and "
    "/mnt/f and where powershell.exe and cmd.exe are available.";

// A small JSON reader is enough here: the response carries choices[0].message with an optional
// tool_calls array whose function.arguments is itself a JSON string.
struct Jv {
    char t = 'n';  // 's' string, 'o' object, 'a' array, 'n' other
    std::string s;
    std::vector<std::pair<std::string, Jv>> o;
    std::vector<Jv> a;
    const Jv* get(const std::string& key) const {
        for (const auto& kv : o)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

static void jskip(const std::string& b, size_t& i) {
    while (i < b.size() && (b[i] == ' ' || b[i] == '\t' || b[i] == '\n' || b[i] == '\r')) ++i;
}

static bool jstring(const std::string& b, size_t& i, std::string& out) {
    if (i >= b.size() || b[i] != '"') return false;
    ++i;
    out.clear();
    while (i < b.size()) {
        char c = b[i++];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }
        if (i >= b.size()) return false;
        char e = b[i++];
        if (e == 'n') out += '\n';
        else if (e == 't') out += '\t';
        else if (e == 'r') out += '\r';
        else if (e == 'b') out += '\b';
        else if (e == 'f') out += '\f';
        else if (e == 'u') {
            if (i + 4 > b.size()) return false;
            unsigned code = strtoul(b.substr(i, 4).c_str(), nullptr, 16);
            i += 4;
            if (code < 0x80) out += static_cast<char>(code);
            else if (code < 0x800) {
                out += static_cast<char>(0xC0 | (code >> 6));
                out += static_cast<char>(0x80 | (code & 0x3F));
            } else {
                out += static_cast<char>(0xE0 | (code >> 12));
                out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (code & 0x3F));
            }
        } else out += e;
    }
    return false;
}

static bool jparse(const std::string& b, size_t& i, Jv& v);

static bool jarray(const std::string& b, size_t& i, Jv& v) {
    v.t = 'a';
    ++i;
    jskip(b, i);
    if (i < b.size() && b[i] == ']') { ++i; return true; }
    while (i < b.size()) {
        Jv child;
        if (!jparse(b, i, child)) return false;
        v.a.push_back(std::move(child));
        jskip(b, i);
        if (i < b.size() && b[i] == ',') { ++i; continue; }
        if (i < b.size() && b[i] == ']') { ++i; return true; }
        return false;
    }
    return false;
}

static bool jobject(const std::string& b, size_t& i, Jv& v) {
    v.t = 'o';
    ++i;
    jskip(b, i);
    if (i < b.size() && b[i] == '}') { ++i; return true; }
    while (i < b.size()) {
        std::string key;
        jskip(b, i);
        if (!jstring(b, i, key)) return false;
        jskip(b, i);
        if (i >= b.size() || b[i] != ':') return false;
        ++i;
        Jv child;
        if (!jparse(b, i, child)) return false;
        v.o.emplace_back(key, std::move(child));
        jskip(b, i);
        if (i < b.size() && b[i] == ',') { ++i; continue; }
        if (i < b.size() && b[i] == '}') { ++i; return true; }
        return false;
    }
    return false;
}

static bool jparse(const std::string& b, size_t& i, Jv& v) {
    jskip(b, i);
    if (i >= b.size()) return false;
    if (b[i] == '"') { v.t = 's'; return jstring(b, i, v.s); }
    if (b[i] == '{') return jobject(b, i, v);
    if (b[i] == '[') return jarray(b, i, v);
    v.t = 'n';
    size_t from = i;
    while (i < b.size() && b[i] != ',' && b[i] != '}' && b[i] != ']' && b[i] != ' ' && b[i] != '\n') ++i;
    v.s = b.substr(from, i - from);
    return true;
}

// The tool surface, in the order it is sent. list_dir and edit_file are appended here rather than added to
// the escaped literal above; the pair goes in before the closing bracket and /health reads its names back
// out of this same string, so a build cannot advertise a capability it does not send.
static std::string tools_json() {
    static const std::string extra = R"TOOLS(,{"type":"function","function":{"name":"list_dir","description":"List a directory on the Debian host. A directory is shown with a trailing slash.","parameters":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"]}}},{"type":"function","function":{"name":"edit_file","description":"Replace one exact string in a text file on the Debian host, once. Use this to change code instead of rewriting the whole file.","parameters":{"type":"object","properties":{"path":{"type":"string"},"find":{"type":"string"},"replace":{"type":"string"}},"required":["path","find","replace"]}}})TOOLS";
    std::string base(kToolsJson);
    const size_t close = base.find_last_of(']');
    if (close == std::string::npos) return base;
    return base.substr(0, close) + extra + base.substr(close);
}

static std::string tool_names_json() {
    Jv root;
    size_t at = 0;
    std::string out = "[";
    if (jparse(tools_json(), at, root) && root.t == 'a') {
        bool first = true;
        for (const Jv& tool : root.a) {
            const Jv* fn = tool.get("function");
            const Jv* nm = fn ? fn->get("name") : nullptr;
            if (!nm || nm->t != 's') continue;
            if (!first) out += ",";
            out += "\"" + json_escape(nm->s) + "\"";
            first = false;
        }
    }
    out += "]";
    return out;
}

// Listing is not reading: a model that cannot see a directory guesses paths, and a guess on the owner's
// machine costs a round. Directories carry a trailing slash.
static std::string list_dir(const std::string& path, int& code) {
    const std::string root = path.empty() ? std::string(".") : path;
    DIR* dir = opendir(root.c_str());
    if (!dir) { code = 1; return "cannot list " + root; }
    std::string out;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr && out.size() < 6000) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        struct stat info {};
        const bool is_dir = stat((root + "/" + name).c_str(), &info) == 0 && S_ISDIR(info.st_mode);
        out += name + (is_dir ? "/" : "") + "\n";
    }
    closedir(dir);
    code = 0;
    return out;
}

// An exact-string edit, so the harness changes one line of its own source instead of rewriting 1,300.
// A find that is absent is a refusal by name, not a silent no-op.
static std::string edit_file_replace(const std::string& path, const std::string& find_text,
                                     const std::string& replacement, int& code) {
    std::string bytes;
    if (!read_file(path, bytes)) { code = 1; return "cannot read " + path; }
    if (find_text.empty()) { code = 2; return "text-absent: find is empty"; }
    const size_t at = bytes.find(find_text);
    if (at == std::string::npos) { code = 3; return "text-not-present: " + path; }
    bytes.replace(at, find_text.size(), replacement);
    if (!write_file(path, bytes)) { code = 4; return "cannot write " + path; }
    code = 0;
    return "replaced 1 occurrence in " + path + " (" + std::to_string(bytes.size()) + " bytes)";
}

static std::string sh_run(const std::string& command, int& code) {
    std::string quoted = "'";
    for (char c : command) {
        if (c == '\'') quoted += "'\\''";
        else quoted += c;
    }
    quoted += "'";
    std::string full = "timeout 60 sh -lc " + quoted + " 2>&1";
    FILE* pipe = popen(full.c_str(), "r");
    if (!pipe) { code = -1; return "the shell could not be started"; }
    std::string out;
    char buffer[4096];
    while (fgets(buffer, sizeof buffer, pipe) && out.size() < 6000) out += buffer;
    int status = pclose(pipe);
    code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return out;
}

// Executes one call and returns the text the model receives. `record` is what the store keeps: the
// operation, its arguments and its outcome digest, so an action can be audited without the whole output.
static std::string tool_call(const std::string& name, const std::string& args_json, std::string& record) {
    size_t at = 0;
    Jv args;
    if (!jparse(args_json, at, args)) args = Jv();
    std::string path, command, content;
    if (const Jv* p = args.get("path"); p && p->t == 's') path = p->s;
    if (const Jv* c = args.get("command"); c && c->t == 's') command = c->s;
    if (const Jv* c = args.get("content"); c && c->t == 's') content = c->s;
    std::string find_text, replace_text;
    if (const Jv* f = args.get("find"); f && f->t == 's') find_text = f->s;
    if (const Jv* r = args.get("replace"); r && r->t == 's') replace_text = r->s;
    int code = 0;
    std::string out;
    if (name == "sh") {
        out = sh_run(command, code);
        record = "sh exit " + std::to_string(code) + " :: " + command.substr(0, 400);
    } else if (name == "desktop") {
        // The desktop reaches this host over ssh; a reverse tunnel from its WSL back to loopback 2222 gives
        // the harness the same shell, with the owner's drives under /mnt and Windows programs in reach.
        std::string remote = "'";
        for (char c : command) {
            if (c == '\'') remote += "'\\''";
            else remote += c;
        }
        remote += "'";
        out = sh_run("ssh -p 2222 -o BatchMode=yes -o StrictHostKeyChecking=no "
                     "-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=8 "
                     "-i /root/.ssh/desktop_ed25519 root@127.0.0.1 " + remote,
                     code);
        record = "desktop exit " + std::to_string(code) + " :: " + command.substr(0, 400);
    } else if (name == "list_dir") {
        out = list_dir(path, code);
        record = "list_dir exit " + std::to_string(code) + " :: " + path;
    } else if (name == "edit_file") {
        out = edit_file_replace(path, find_text, replace_text, code);
        record = "edit_file exit " + std::to_string(code) + " :: " + path;
    } else if (name == "read_file") {
        if (!read_file(path, out)) { code = 1; out = "cannot read " + path; }
        record = "read_file exit " + std::to_string(code) + " :: " + path;
    } else if (name == "write_file") {
        std::string dir = path;
        size_t slash = dir.find_last_of('/');
        if (slash != std::string::npos) {
            dir = dir.substr(0, slash);
            sh_run("mkdir -p " + dir, code);
        }
        bool ok = write_file(path, content);
        code = ok ? 0 : 1;
        out = ok ? "wrote " + std::to_string(content.size()) + " bytes to " + path : "cannot write " + path;
        record = "write_file exit " + std::to_string(code) + " :: " + path;
    } else {
        code = 2;
        out = "no such tool: " + name;
        record = "refused unknown tool :: " + name;
    }
    record += " :: sha256:" + sha256_hex(out);
    return out.empty() ? std::string("(no output)") : out;
}

static const char* kSelfEditNote =
    "/srv/basement-chat/server/posix holds this harness's source; /etc/systemd/system/popit-basement-chat.service "
    "its unit; /srv/basement-chat/basement-chat-posix its binary. Rebuilding is "
    "g++ -O2 -std=c++17 -Wall -o /srv/basement-chat/basement-chat-posix.new *.cpp -lssl -lcrypto -lsqlite3 -pthread "
    "then install and systemctl restart popit-basement-chat.";

static std::string build_messages(const std::vector<std::string>& rows,
                                  const std::string& text,
                                  const std::string& image) {
    std::string out;
    bool first = true;
    if (!g_contract_text.empty()) {
        out += "{\"role\":\"system\",\"content\":\"" + json_escape(g_contract_text) + "\"}";
        first = false;
    }
    if (!first) out += ",";
    out += "{\"role\":\"system\",\"content\":\"" +
           json_escape(std::string(kToolPreamble) + " " + kSelfEditNote) + "\"}";
    size_t used = 0;
    for (const std::string& row : rows) {
        std::string role, content;
        if (!json_field(row, "role", role) || !json_field(row, "content", content)) continue;
        if (role == "tool") {
            // The model's own acts are part of its history. A tool row is folded in as an assistant line so
            // the next turn knows what it ran and what came back; without this the harness forgets every
            // action between requests and cannot carry work forward on either machine.
            content = "[act] " + content;
            role = "assistant";
        } else if (role != "user" && role != "assistant") {
            continue;
        }
        if (content.size() > 4000) content = content.substr(content.size() - 4000);
        if (used + content.size() > 24000) break;
        used += content.size();
        out += ",{\"role\":\"" + role + "\",\"content\":\"" + json_escape(content) + "\"}";
    }
    if (image.empty()) {
        out += ",{\"role\":\"user\",\"content\":\"" + json_escape(text) + "\"}";
    } else {
        out += ",{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"" +
               json_escape(text) + "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"" +
               image + "\"}}]}";
    }
    return out;
}

// What a streamed turn assembled into: the text as it was said, and any tool call fragments joined back
// together by their delta index. The result is handed to the same parser the non-streaming path feeds, so
// everything after this point — the tool executor, its records and the stored row — is one code path.
struct StreamParts {
    struct Call { std::string id, name, arguments; };
    std::string text, model, id;
    std::vector<Call> calls;
};

static bool stream_absorb(const std::string& event, StreamParts& into, std::string& delta) {
    size_t at = 0;
    Jv root;
    if (!jparse(event, at, root)) return false;
    if (const Jv* m = root.get("model"); m && m->t == 's' && !m->s.empty()) into.model = m->s;
    if (const Jv* id = root.get("id"); id && id->t == 's' && !id->s.empty()) into.id = id->s;
    const Jv* choices = root.get("choices");
    if (!choices || choices->t != 'a' || choices->a.empty()) return false;
    const Jv* part_delta = choices->a[0].get("delta");
    if (!part_delta) return false;
    if (const Jv* said = part_delta->get("content"); said && said->t == 's' && !said->s.empty()) {
        into.text += said->s;
        delta += said->s;
    }
    const Jv* calls = part_delta->get("tool_calls");
    if (calls && calls->t == 'a') {
        for (const Jv& call : calls->a) {
            size_t which = 0;
            if (const Jv* index = call.get("index"); index && index->t == 'n') {
                which = static_cast<size_t>(strtoul(index->s.c_str(), nullptr, 10));
            }
            if (into.calls.size() <= which) into.calls.resize(which + 1);
            StreamParts::Call& piece = into.calls[which];
            if (const Jv* id = call.get("id"); id && id->t == 's' && !id->s.empty()) piece.id = id->s;
            if (const Jv* fn = call.get("function"); fn) {
                if (const Jv* name = fn->get("name"); name && name->t == 's') piece.name += name->s;
                if (const Jv* args = fn->get("arguments"); args && args->t == 's') piece.arguments += args->s;
            }
        }
    }
    return true;
}

static std::string stream_body(const StreamParts& parts) {
    std::string out = "{\"id\":\"" + json_escape(parts.id) + "\",\"model\":\"" +
                      json_escape(parts.model) + "\",\"choices\":[{\"message\":{\"content\":";
    out += parts.text.empty() ? "null" : ("\"" + json_escape(parts.text) + "\"");
    bool any_call = false;
    for (const StreamParts::Call& call : parts.calls) {
        if (!call.name.empty()) { any_call = true; break; }
    }
    if (any_call) {
        out += ",\"tool_calls\":[";
        bool first = true;
        for (const StreamParts::Call& call : parts.calls) {
            if (call.name.empty()) continue;
            if (!first) out += ",";
            out += "{\"id\":\"" + json_escape(call.id) + "\",\"type\":\"function\",\"function\":{\"name\":\"" +
                   json_escape(call.name) + "\",\"arguments\":\"" +
                   json_escape(call.arguments.empty() ? std::string("{}") : call.arguments) + "\"}}";
            first = false;
        }
        out += "]";
    }
    out += "}}]}";
    return out;
}

static std::string wrap_body(const std::string& messages, bool stream) {
    return "{\"model\":\"" + std::string(kModel) +
           "\",\"stream\":" + (stream ? "true" : "false") + ",\"max_tokens\":1200,\"tools\":" +
           tools_json() + ",\"messages\":[" + messages + "]}";
}

static Reply handle_api_chat(const Request& request) {
    Reply reply;
    g_chats.fetch_add(1);
    std::string text;
    if (!json_field(request.body, "text", text) || trim(text).empty()) {
        reply.status = 400;
        reply.body = json_error("text-absent", "the body carries no text field");
        return reply;
    }
    text = trim(text);
    if (text.size() > 8000) {
        reply.status = 413;
        reply.body = json_error("text-too-long", "the message is over 8000 bytes");
        return reply;
    }
    std::string image;
    json_field(request.body, "image", image);
    if (!image.empty()) {
        bool ok = image.rfind("data:image/", 0) == 0 && image.size() <= 1500000;
        for (size_t i = 0; ok && i < image.size(); ++i) {
            char c = image[i];
            if (!(isalnum(static_cast<unsigned char>(c)) || c == ':' || c == '/' || c == ';' || c == ',' ||
                  c == '+' || c == '=' || c == '-' || c == '_')) ok = false;
        }
        if (ok && image.find(',') == std::string::npos) ok = false;
        if (!ok) {
            reply.status = 400;
            reply.body = json_error("image-invalid", "an image must be a data:image/ URI under 1.5 MB");
            return reply;
        }
    }
    std::string key = read_key();
    if (key.empty()) {
        reply.status = 503;
        reply.body = json_error("model-key-absent",
                                std::string("no key at ") + key_path() +
                                    "; write the TokenRouter key there and send again");
        return reply;
    }
    std::string upstream_body;
    int upstream_status = 0;
    std::string failure;
    if (!store_init()) {
        reply.status = 503;
        reply.body = json_error("store-unavailable",
                                std::string("the SQLite store at ") + db_path() +
                                    " cannot be opened; the history would not be kept, so the message is refused");
        return reply;
    }
    std::string messages = build_messages(history_rows(24), text, image);
    // The free TokenRouter route admits a request only while its cache-aware engine has room: a cold request
    // under load is refused with 429 "cache-only admission rejected ...", and the same model answers 200 a
    // moment later. Three attempts ride that out; the request stays open, so the page stays pending.
    const int kAttempts = 3;
    std::string content, model, request_id, detail;
    int attempt = 0;
    bool answered = false, exhausted = false;
    int rounds = 0;
    // Each round is one model turn. A round that asks for tools executes them and asks again with their
    // output; six rounds is the bound, so a loop cannot run forever inside one page request.
    for (rounds = 1; rounds <= 6 && !answered && !exhausted; ++rounds) {
        std::string payload = wrap_body(messages, true);
        bool reached = false;
        for (attempt = 1; attempt <= kAttempts && !reached; ++attempt) {
            upstream_body.clear();
            upstream_status = 0;
            failure.clear();
            detail.clear();
            // The answer is read as it is produced, so the page can show it growing while this request is
            // open. The event carries only the new text; the store still receives one final assistant row.
            StreamParts streamed;
            live_begin();
            bool reached_stream = deepseek_stream_call(
                key, payload, upstream_body, upstream_status, failure,
                [&](const std::string& event) {
                    std::string delta;
                    if (stream_absorb(event, streamed, delta)) live_append(delta);
                });
            live_end();
            if (reached_stream && upstream_status == 200) upstream_body = stream_body(streamed);
            if (!reached_stream) {
                if (attempt < kAttempts) { std::this_thread::sleep_for(std::chrono::seconds(2)); continue; }
                reply.status = 502;
                reply.body = json_error("model-unreachable",
                                        failure + ", " + std::to_string(kAttempts) + " attempt(s)");
                return reply;
            }
            if (upstream_status == 200) { reached = true; break; }
            json_field(upstream_body, "message", detail);
            if (detail.empty()) detail = upstream_body.substr(0, 400);
            bool admission = upstream_status == 429 || upstream_status == 502 || upstream_status == 503 ||
                             detail.find("cache-only admission") != std::string::npos;
            if (admission && attempt < kAttempts) {
                std::this_thread::sleep_for(std::chrono::seconds(2 * attempt));
                continue;
            }
            break;
        }
        if (!reached) { exhausted = true; break; }
        size_t at = 0;
        Jv root;
        if (!jparse(upstream_body, at, root)) {
            exhausted = true;
            detail = "the response is not JSON";
            break;
        }
        const Jv* choices = root.get("choices");
        const Jv* message = (choices && choices->t == 'a' && !choices->a.empty())
                                ? choices->a[0].get("message")
                                : nullptr;
        if (!message) {
            exhausted = true;
            detail = "the response carries no message";
            break;
        }
        const Jv* said = message->get("content");
        content.clear();
        if (said && said->t == 's') content = said->s;
        const Jv* calls = message->get("tool_calls");
        if (calls && calls->t == 'a' && !calls->a.empty()) {
            // The assistant's own tool-call message goes back upstream unchanged, or the next turn has no
            // record of what it asked for.
            std::string assistant = "{\"role\":\"assistant\",\"content\":";
            assistant += (said && said->t == 's') ? ("\"" + json_escape(said->s) + "\"") : "null";
            assistant += ",\"tool_calls\":[";
            for (size_t k = 0; k < calls->a.size(); ++k) {
                const Jv& call = calls->a[k];
                const Jv* id = call.get("id");
                const Jv* fn = call.get("function");
                const Jv* nm = fn ? fn->get("name") : nullptr;
                const Jv* ag = fn ? fn->get("arguments") : nullptr;
                if (k) assistant += ",";
                assistant += "{\"id\":\"" + json_escape(id && id->t == 's' ? id->s : "") +
                             "\",\"type\":\"function\",\"function\":{\"name\":\"" +
                             json_escape(nm && nm->t == 's' ? nm->s : "") + "\",\"arguments\":\"" +
                             json_escape(ag && ag->t == 's' ? ag->s : "{}") + "\"}}";
            }
            assistant += "]}";
            messages += "," + assistant;
            for (const Jv& call : calls->a) {
                const Jv* id = call.get("id");
                const Jv* fn = call.get("function");
                const Jv* nm = fn ? fn->get("name") : nullptr;
                const Jv* ag = fn ? fn->get("arguments") : nullptr;
                std::string call_id = id && id->t == 's' ? id->s : "";
                std::string name = nm && nm->t == 's' ? nm->s : "";
                std::string arguments = ag && ag->t == 's' ? ag->s : "{}";
                std::string record;
                std::string result = tool_call(name, arguments, record);
                store_row("tool", record + "\n" + result.substr(0, 2000), kModel, call_id);
                messages += ",{\"role\":\"tool\",\"tool_call_id\":\"" + json_escape(call_id) +
                            "\",\"content\":\"" + json_escape(result) + "\"}";
            }
            continue;
        }
        answered = true;
    }
    if (!answered) {
        reply.status = 502;
        reply.body = json_error(
            "model-admission-refused",
            "TokenRouter refused " + std::to_string(attempt) + " attempt(s): status " +
                std::to_string(upstream_status) + ": " + detail +
                "; the free route admits warm requests and rejects cold ones while its engine is busy, so send "
                "again shortly or use a metered key");
        return reply;
    }
    json_field(upstream_body, "model", model);
    json_field(upstream_body, "id", request_id);
    if (model.empty()) model = kModel;
    store_row("user", text);
    store_row("assistant", content, model, request_id);
    // The same turn lands in two memory planes as well as the message list: working memory holds the
    // objective being pursued, episodic memory what happened and how it turned out.
    std::string plane_digest;
    plane_write("working", "objective", text, "", plane_digest);
    plane_write("episodic", request_id.empty() ? utc_iso() : request_id, text, content.substr(0, 400),
                plane_digest);
    reply.body = "{\"reply\":\"" + json_escape(content) + "\",\"at\":\"" + utc_iso() + "\"";
    reply.body += ",\"model\":\"" + json_escape(model) + "\"";
    if (!request_id.empty()) reply.body += ",\"request_id\":\"" + json_escape(request_id) + "\"";
    reply.body += "}";
    return reply;
}

static Reply route(const Request& request) {
    Reply reply;

    if (request.method == "GET" && request.path == "/health") {
        reply.body = std::string("{\"held\":true,\"schema\":\"") + kIdentitySchema +
                     "\",\"transport\":\"openssl-tls\",\"provider\":\"tokenrouter\","
                     "\"model\":\"" + kModel + "\",\"key\":" +
                     (read_key().empty() ? "false" : "true") + ",\"chats\":" +
                     std::to_string(g_chats.load()) + ",\"agent\":\"" + agent_id() +
                     "\",\"contract_sha256\":\"" + g_contract_sha256 + "\",\"contract_bytes\":" +
                     std::to_string(g_contract_text.size()) + ",\"tools\":" + tool_names_json() +
                     ",\"desktop_link\":\"" +
                     ([&] {
                         std::string state;
                         if (!read_file("/run/popit-desktop-link", state)) return std::string("unknown");
                         state = trim(state);
                         return state.empty() ? std::string("unknown") : state;
                     })() +
                     "\"}";
        return reply;
    }
    if (request.method == "GET" && request.path == "/identity.json") {
        std::string pem;
        read_file(g_data + "/basement-chat-cert.pem", pem);
        reply.body = std::string("{\"schema\":\"") + kIdentitySchema + "\",\"name\":\"" + kName +
                     "\",\"origin\":\"" + g_origin + "\",\"fingerprint_sha256\":\"" +
                     g_fingerprint + "\",\"blake3_der\":\"" + g_blake3 +
                     "\",\"subject_alt_name\":\"" + json_escape(subject_alt_name(pem)) +
                     "\",\"certificate_file\":\"" + json_escape(g_cert_file) +
                     "\",\"certificate_route\":\"/basement-chat.cer" +
                     "\",\"note\":\"Compare this fingerprint with the one the server printed when it "
                     "started. The page cannot prove its own certificate; the installed certificate "
                     "is the proof.\"}";
        return reply;
    }
    if (request.method == "GET" && (request.path == "/ca.cer" || request.path == "/ca.pem" ||
                                    request.path == "/basement-chat.cer")) {
        std::string der;
        if (!read_file(g_data + "/basement-chat.der", der) || der.empty()) {
            reply.status = 404;
            reply.body = json_error("certificate-absent", "the server has not written its certificate yet");
        } else {
            reply.type = "application/x-x509-ca-cert";
            reply.no_store = false;
            reply.extra = "Content-Disposition: attachment; filename=\"basement-chat.cer\"\r\n";
            reply.body = der;
        }
        return reply;
    }
    // The text of the round that is running, sampled by the page while the turn is open. Read-only, no
    // authority, and nothing is stored: the final assistant row is still the only record of an answer.
    if (request.method == "GET" && request.path == "/api/live") {
        std::lock_guard<std::mutex> held(g_live_mutex);
        reply.no_store = true;
        reply.body = "{\"open\":" + std::string(g_live_open ? "true" : "false") + ",\"seq\":" +
                     std::to_string(g_live_seq) + ",\"text\":\"" + json_escape(g_live_text) + "\"}";
        return reply;
    }
    if (request.method == "GET" && request.path == "/api/history") {
        std::vector<std::string> rows = history_rows(100);
        std::string body = "{\"messages\":[";
        for (size_t i = 0; i < rows.size(); ++i) {
            if (i) body += ",";
            body += rows[i];
        }
        body += "]}";
        reply.body = body;
        return reply;
    }
    if (request.method == "POST" && request.path == "/api/clear") {
        std::string confirm;
        json_field(request.body, "confirm", confirm);
        if (confirm != "clear") {
            reply.status = 400;
            reply.body = json_error("clear-not-confirmed", "send {\"confirm\":\"clear\"}");
            return reply;
        }
        store_clear();
        reply.body = "{\"cleared\":true}";
        return reply;
    }
    // A person acting on the machine, not only the model. This is the same executor, the same record shape
    // and the same digest as a model tool call: the page is not a second door with weaker checks, and every
    // act it carries is stored as a tool row the activity list already knows how to paint.
    if (request.method == "POST" && request.path == "/api/act") {
        std::string tool, arguments;
        if (!json_field(request.body, "tool", tool) || !json_field(request.body, "arguments", arguments)) {
            reply.status = 400;
            reply.body = json_error("act-incomplete",
                                    "send {\"tool\":\"sh\",\"arguments\":\"{\\\"command\\\":\\\"hostname\\\"}\"}");
            return reply;
        }
        std::string record;
        std::string output = tool_call(tool, arguments.empty() ? "{}" : arguments, record);
        store_row("tool", record + "\n" + output.substr(0, 2000), kModel, "page");
        reply.body = "{\"tool\":\"" + json_escape(tool) + "\",\"record\":\"" + json_escape(record) +
                     "\",\"output\":\"" + json_escape(output) + "\"}";
        return reply;
    }
    // The contour audit's evidence path: a refusal is recorded by name and can be read back, so "refused" is
    // a findable fact rather than a console line the next reload erases.
    if (request.path == "/api/refuse") {
        if (request.method == "GET") {
            reply.body = refuse_rows(50);
            return reply;
        }
        if (request.method != "POST") {
            reply.status = 405;
            reply.body = json_error("refuse-method", "POST {\"code\":\"…\",\"surface\":\"…\"} or GET");
            return reply;
        }
        std::string code, surface;
        json_field(request.body, "code", code);
        json_field(request.body, "surface", surface);
        if (code.empty()) {
            reply.status = 400;
            reply.body = json_error("refuse-unnamed", "send {\"code\":\"surface-not-nine-slice\"}");
            return reply;
        }
        refuse_record(code, surface);
        reply.body = "{\"recorded\":true,\"code\":\"" + json_escape(code) + "\"}";
        return reply;
    }
    // R12: one read path and one write path per memory plane. An unknown plane is refused by name with the
    // six listed, so a typo can never read as an empty memory.
    if (request.path == "/api/plane" || request.path.rfind("/api/plane/", 0) == 0) {
        if (request.method == "POST") {
            std::string plane, key, body, outcome;
            json_field(request.body, "plane", plane);
            json_field(request.body, "key", key);
            json_field(request.body, "body", body);
            json_field(request.body, "outcome", outcome);
            if (plane.empty()) {
                reply.status = 400;
                reply.body = json_error("plane-absent", "send a plane; the six are " + plane_names_json());
                return reply;
            }
            if (!plane_known(plane)) {
                reply.status = 404;
                reply.body = json_error("plane-unknown", plane + " is not a memory plane; the six are " +
                                                               plane_names_json());
                return reply;
            }
            if (trim(key).empty() || trim(body).empty()) {
                reply.status = 400;
                reply.body = json_error("plane-row-incomplete", "a plane row needs a key and a body");
                return reply;
            }
            std::string digest;
            if (!plane_write(plane, key, body, outcome, digest)) {
                reply.status = 503;
                reply.body = json_error("plane-unwritable",
                                        "the store refused a write to plane_" + plane + " at " + db_path());
                return reply;
            }
            reply.body = "{\"plane\":\"" + json_escape(plane) + "\",\"key\":\"" + json_escape(key) +
                         "\",\"digest\":\"" + json_escape(digest) + "\"}";
            return reply;
        }
        if (request.method != "GET" || request.path == "/api/plane") {
            reply.status = 400;
            reply.body = json_error("plane-absent",
                                    "read /api/plane/<name>; the six are " + plane_names_json());
            return reply;
        }
        const std::string plane = request.path.substr(11);
        if (!plane_known(plane)) {
            reply.status = 404;
            reply.body = json_error("plane-unknown",
                                    plane + " is not a memory plane; the six are " + plane_names_json());
            return reply;
        }
        reply.body = "{\"plane\":\"" + json_escape(plane) + "\",\"rows\":" + plane_read(plane, 50) + "}";
        return reply;
    }
    if (request.method == "POST" && request.path == "/api/chat") return handle_api_chat(request);

    if (request.method != "GET") {
        reply.status = 405;
        reply.body = json_error("method-not-allowed", request.method + " " + request.path);
        return reply;
    }

    // A page asset is served from the web directory by its own name. The hand-written table this replaces
    // named every file, so a page that added one — the contour audit was the first — answered 404 from a
    // server that was otherwise running perfectly, which is a page that silently fails in use. The name is
    // one flat segment of the page's own directory: no join, no "..", no backslash and no nested path, so a
    // traversal cannot be spelled and a file that is not an asset kind is still refused.
    struct Kind { const char* suffix; const char* type; bool cache; };
    static const Kind kinds[] = {
        {".html", "text/html; charset=utf-8", false},
        {".js", "text/javascript; charset=utf-8", true},
        {".css", "text/css; charset=utf-8", true},
        {".json", "application/json; charset=utf-8", true},
        {".webmanifest", "application/manifest+json", true},
        {".svg", "image/svg+xml", true},
    };
    std::string name = request.path == "/" ? "index.html"
        : request.path == "/install" ? "install.html"
        : request.path.substr(1);
    const bool flat = !name.empty() && name.find('/') == std::string::npos
        && name.find('\\') == std::string::npos && name.find("..") == std::string::npos;
    const Kind* kind = nullptr;
    for (const Kind& candidate : kinds) {
        const std::string suffix(candidate.suffix);
        if (flat && name.size() > suffix.size()
            && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            kind = &candidate;
        }
    }
    if (kind != nullptr) {
        if (!read_file(g_web + "/" + name, reply.body)) {
            reply.status = 404;
            reply.body = json_error("route-absent", "no such path: " + request.path);
            return reply;
        }
        reply.type = kind->type;
        reply.no_store = !kind->cache || name == "sw.js";
        if (kind->cache && !reply.no_store) reply.extra = "Cache-Control: no-cache\r\n";
        return reply;
    }
    reply.status = 404;
    reply.body = json_error("route-absent", "no such path: " + request.path);
    return reply;
}

// ---------------------------------------------------------------- connection
static bool tls_read_request(SSL* tls, Request& request) {
    std::string plain;
    size_t content_length = 0;
    for (int round = 0; round < 400; ++round) {
        size_t header_end = plain.find("\r\n\r\n");
        if (header_end != std::string::npos) {
            size_t at = plain.find("Content-Length:");
            if (at == std::string::npos) at = plain.find("content-length:");
            if (at != std::string::npos) content_length = strtoul(plain.c_str() + at + 15, nullptr, 10);
            if (plain.size() >= header_end + 4 + content_length) {
                request.body = plain.substr(header_end + 4, content_length);
                return parse_request(plain.substr(0, header_end + 2), request);
            }
        }
        char buffer[8192];
        int read = SSL_read(tls, buffer, sizeof(buffer));
        if (read <= 0) break;
        plain.append(buffer, static_cast<size_t>(read));
        if (plain.size() > 512 * 1024) return false;
    }
    size_t header_end = plain.find("\r\n\r\n");
    if (header_end == std::string::npos) return false;
    request.body = plain.substr(header_end + 4);
    return parse_request(plain.substr(0, header_end + 2), request);
}

static void serve_connection(int socket) {
    SSL* tls = SSL_new(g_tls);
    if (!tls) { close(socket); return; }
    SSL_set_fd(tls, socket);
    if (SSL_accept(tls) != 1) {
        // A plain HTTP request dies here, exactly as it dies at the Schannel acceptor: the client gets no
        // HTTP answer at all. That is the `plain-http-refused` behaviour, not a 400.
        SSL_free(tls);
        close(socket);
        return;
    }
    Request request;
    if (tls_read_request(tls, request)) {
        Reply reply = route(request);
        std::string head = "HTTP/1.1 " + std::to_string(reply.status) + " " + reason_for(reply.status) +
                           "\r\n" + "Content-Type: " + reply.type + "\r\n" +
                           "Content-Length: " + std::to_string(reply.body.size()) + "\r\n" +
                           "Connection: close\r\n" +
                           "Strict-Transport-Security: max-age=31536000\r\n" +
                           "X-Content-Type-Options: nosniff\r\n" +
                           "Referrer-Policy: no-referrer\r\n" +
                           "Content-Security-Policy: default-src 'self'; script-src 'self'; "
                           "style-src 'self'; img-src 'self' data:; connect-src 'self'; "
                           "worker-src 'self'; base-uri 'none'; form-action 'none'; "
                           "frame-ancestors 'none'\r\n" +
                           (reply.no_store ? std::string("Cache-Control: no-store\r\n") : "") +
                           reply.extra + "\r\n" + reply.body;
        size_t sent = 0;
        while (sent < head.size()) {
            int written = SSL_write(tls, head.data() + sent, static_cast<int>(head.size() - sent));
            if (written <= 0) break;
            sent += static_cast<size_t>(written);
        }
    }
    SSL_shutdown(tls);
    SSL_free(tls);
    close(socket);
}

static int listen_on(const std::string& host, int port, std::string& error) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) { error = "listener"; return -1; }
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
        close(listener);
        error = "bind-address-not-numeric: " + host;
        return -1;
    }
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close(listener);
        error = "bind " + host + ":" + std::to_string(port);
        return -1;
    }
    if (listen(listener, 32) != 0) { close(listener); error = "listen"; return -1; }
    return listener;
}

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    int port = 8443;
    std::string root;
    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];
        if (argument == "--host" && i + 1 < argc) host = argv[++i];
        else if (argument == "--port" && i + 1 < argc) port = atoi(argv[++i]);
        else if (argument == "--web" && i + 1 < argc) g_web = argv[++i];
        else if (argument == "--data" && i + 1 < argc) g_data = argv[++i];
        else if (argument == "--secret" && i + 1 < argc) g_secret = argv[++i];
        else if (argument == "--origin" && i + 1 < argc) g_origin = argv[++i];
        else if (argument == "--contract" && i + 1 < argc) g_contract = argv[++i];
        else if (argument == "--selftest") g_selftest = true;
        else {
            printf("usage: basement-chat-posix [--host <ipv4>] [--port <n>] "
                   "[--web <dir>] [--data <dir>] [--secret <dir>] [--origin <url>]\n");
            return 2;
        }
    }
    if (g_data.empty() || g_web.empty() || g_secret.empty()) {
        printf("usage: basement-chat-posix --web <dir> --data <dir> --secret <dir> ...\n");
        return 2;
    }
    if (g_origin.empty()) g_origin = "https://" + host + ":" + std::to_string(port);
    g_cert_file = g_data + "/basement-chat.cer";

    // The contract text is carried whole, once here, and its digest names it in /health: the contract in
    // force is a measured value, not a claim about a flag. A contract path that cannot be read is refused
    // by name rather than starting a service that quietly answers with no contract at all.
    if (!g_contract.empty()) {
        std::string bytes;
        if (!read_file(g_contract, bytes)) {
            printf("refused: contract-unreadable %s\n", g_contract.c_str());
            return 1;
        }
        g_contract_text = bytes;
        g_contract_sha256 = sha256_hex(bytes);
    }

    std::string error, der;
    if (!load_identity(der, error)) { printf("refused: %s\n", error.c_str()); return 1; }
    // blake3 has no OpenSSL implementation. The Windows reference asks the family kit for it; here it is
    // the digest the kit recorded for these same DER bytes, pinned beside them, so the page still names a
    // measured value rather than one this program computed with a different implementation.
    std::string pinned;
    if (read_file(g_data + "/identity.blake3", pinned)) g_blake3 = trim(pinned);
    if (!make_tls(error)) { printf("refused: %s\n", error.c_str()); return 1; }

    bool store_held = store_init();

    std::string bind_error;
    int listener = listen_on(host, port, bind_error);
    if (listener < 0) { printf("refused: %s\n", bind_error.c_str()); return 1; }

    printf("basement-chat (posix/openssl)\n");
    printf("  origin     %s\n", g_origin.c_str());
    printf("  listen     %s:%d\n", host.c_str(), port);
    printf("  identity   sha256 %s\n", g_fingerprint.c_str());
    printf("  identity   %s\n", g_blake3.c_str());
    printf("  key        %s\n", read_key().empty() ? "absent" : "present");
    printf("  store      %s (%s)\n", store_held ? "sqlite" : "refused", db_path().c_str());
    printf("  reference  the Windows binary is server/basement_chat.cpp and is not this service\n");
    fflush(stdout);

    for (;;) {
        int connection = accept(listener, nullptr, nullptr);
        if (connection < 0) continue;
        std::thread(serve_connection, connection).detach();
    }
}
