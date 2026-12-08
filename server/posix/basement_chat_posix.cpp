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
#include <atomic>
#include <chrono>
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
// A deploy staged during a turn is installed by the harness itself, after that turn's answer is stored. It is
// not a command a request may run: the service owns its lifecycle, the turn survives the restart, and the page
// follows the turn row rather than the connection (AP-FB-BC-002 Art. 2, 4.5).
static std::atomic<bool> g_redeploy{false};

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
struct Request { std::string method, path, query, body; };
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
    if (query != std::string::npos) {
        request.query = request.path.substr(query + 1);
        request.path.resize(query);
    }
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

// The worker calls the same executor and the same row writer a model tool call uses, so it is declared here
// rather than given a second implementation of either.
static std::string tool_call(const std::string& name, const std::string& args_json, std::string& record);
static void store_row(const char* role, const std::string& content, const std::string& model,
                      const std::string& request_id);

// Declared here because the document store is written before the shell runner and the column reader, and this
// file keeps one implementation of each rather than a local copy to dodge the ordering.
static std::string sh_run(const std::string& command, int& code, int seconds = 60);
static std::string column_text(sqlite3_stmt* stmt, int index);

// ------------------------------------------------------------ documents (AP-FB-BC-001 Art. 5)
// A governing document is ingested as a document, not squeezed into a chat message: the original text is written
// to disk under its own hash and the row records name, length, hash, path and status. A chat may name a document
// and receive its whole text; the stored file stays the authority and the copy in the prompt is a derivative.
static std::string document_dir() { return g_data + "/documents"; }

static bool document_save(const std::string& name, const std::string& text, std::string& id_out) {
    std::string digest = sha256_hex(text);
    std::string id = "doc-" + digest.substr(0, 16);
    int code = 0;
    sh_run("mkdir -p " + document_dir(), code);
    std::string path = document_dir() + "/" + id + ".txt";
    if (!write_file(path, text)) return false;
    sqlite3* db = db_open();
    if (!db) return false;
    sqlite3_stmt* q = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO documents(id, name, media_type, bytes, sha256, path,"
                               " status, note, created_at) VALUES(?,?,?,?,?,?,'complete',?,?)",
                           -1, &q, nullptr) == SQLITE_OK) {
        std::string at = utc_iso();
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, "text/plain", -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(q, 4, static_cast<long long>(text.size()));
        sqlite3_bind_text(q, 5, digest.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 6, path.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 7, "stored whole; nothing truncated", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 8, at.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(q) == SQLITE_DONE;
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    if (ok) id_out = id;
    return ok;
}

// Reads the stored copy back. If the file cannot be read the call refuses by name rather than returning an
// empty document, because an empty string is indistinguishable from a document that legitimately has none.
static bool document_text(const std::string& id, std::string& text, std::string& meta) {
    sqlite3* db = db_open();
    if (!db) return false;
    std::string path, name, sha;
    long long bytes = 0;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT path, name, sha256, bytes FROM documents WHERE id = ?", -1, &q,
                           nullptr) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            path = column_text(q, 0);
            name = column_text(q, 1);
            sha = column_text(q, 2);
            bytes = sqlite3_column_int64(q, 3);
        }
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    if (path.empty()) return false;
    if (!read_file(path, text)) return false;
    meta = name + " [" + id + ", " + std::to_string(bytes) + " bytes, sha256 " + sha.substr(0, 16) + "…]";
    return true;
}

static std::string document_list_json() {
    std::string body = "{\"documents\":[";
    bool first = true;
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT id, name, bytes, sha256, status, created_at FROM documents"
                                   " ORDER BY created_at DESC LIMIT 100", -1, &q, nullptr) == SQLITE_OK) {
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"id\":\"" + json_escape(column_text(q, 0)) + "\",\"name\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"bytes\":" +
                        std::to_string(sqlite3_column_int64(q, 2)) + ",\"sha256\":\"" +
                        json_escape(column_text(q, 3)) + "\",\"status\":\"" +
                        json_escape(column_text(q, 4)) + "\",\"created_at\":\"" +
                        json_escape(column_text(q, 5)) + "\"}";
            }
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    return body + "]}";
}

// ------------------------------------------------------------ assignments (AP-BC-001 Art. 4-6)
// The worker below is the difference between "continues without a new user message" and a paragraph claiming it:
// it performs one authorised step at a time, stores the tool's real record and output, settles the assignment's
// state from its steps, and reports the runtime state when it cannot continue. No progress message is written in
// place of an operation.
static std::atomic<bool> g_worker_running{false};
static std::atomic<long long> g_worker_ticks{0};
static std::atomic<long long> g_worker_ops{0};
static std::mutex g_asg_mutex;

static std::string column_text(sqlite3_stmt* stmt, int index) {
    const char* value = reinterpret_cast<const char*>(sqlite3_column_text(stmt, index));
    return std::string(value ? value : "");
}

static std::string assignment_new_id(const std::string& title) {
    static long long seq = 0;
    return "asg-" + sha256_hex(utc_iso() + "|" + title + "|" + std::to_string(++seq)).substr(0, 12);
}

// The state is computed from the steps, never asserted: a failure blocks the assignment with the tool's own
// record as the reason, an empty queue completes it, anything else is still active.
static void assignment_settle(const std::string& id, const std::string& failure) {
    sqlite3* db = db_open();
    if (!db) return;
    long long pending = 0, failed = 0;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT state, COUNT(*) FROM assignment_steps WHERE assignment_id = ?"
                               " GROUP BY state", -1, &q, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(q) == SQLITE_ROW) {
            std::string state = column_text(q, 0);
            long long count = sqlite3_column_int64(q, 1);
            if (state == "pending") pending += count;
            if (state == "failed") failed += count;
        }
        sqlite3_finalize(q);
    }
    std::string state = failed > 0 ? "blocked" : (pending == 0 ? "completed" : "active");
    sqlite3_stmt* u = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE assignments SET state = ?, blocked_reason = ?, updated_at = ?"
                               " WHERE id = ? AND state NOT IN ('cancelled','suspended')",
                           -1, &u, nullptr) == SQLITE_OK) {
        std::string at = utc_iso();
        if (!failure.empty()) sqlite3_bind_text(u, 2, failure.c_str(), -1, SQLITE_TRANSIENT);
        else if (failed == 0) sqlite3_bind_null(u, 2);
        else sqlite3_bind_text(u, 2, "a step failed", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(u, 1, state.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(u, 3, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(u, 4, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(u);
        sqlite3_finalize(u);
    }
    sqlite3_close(db);
}

static bool assignment_create(const std::string& title, const std::string& objective,
                              const std::string& authority, const std::string& acceptance,
                              const std::vector<std::pair<std::string, std::string>>& steps,
                              std::string& id_out) {
    sqlite3* db = db_open();
    if (!db) return false;
    std::string id = assignment_new_id(title), at = utc_iso();
    bool ok = false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO assignments(id, title, objective, authority, acceptance, state,"
                               " created_at, updated_at) VALUES(?,?,?,?,?,'active',?,?)",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, title.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, objective.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 4, authority.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 5, acceptance.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 6, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 7, at.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
        sqlite3_finalize(stmt);
    }
    long long seq = 1;
    for (const auto& step : steps) {
        if (!ok) break;
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "INSERT INTO assignment_steps(assignment_id, seq, tool, arguments, state)"
                                   " VALUES(?,?,?,?,'pending')", -1, &q, nullptr) != SQLITE_OK) {
            ok = false;
            break;
        }
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(q, 2, seq++);
        sqlite3_bind_text(q, 3, step.first.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, step.second.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(q) == SQLITE_DONE;
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    if (!ok) return false;
    id_out = id;
    return true;
}

// One authorised substantive operation, or a named reason why none ran.
static bool assignment_step_once(std::string& detail) {
    std::string id, tool, args;
    long long seq = 0;
    bool found = false;
    sqlite3* db = db_open();
    if (!db) { detail = "store-absent"; return false; }
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT s.assignment_id, s.seq, s.tool, s.arguments FROM assignment_steps s"
                               " JOIN assignments a ON a.id = s.assignment_id"
                               " WHERE s.state = 'pending' AND a.state = 'active'"
                               " ORDER BY s.assignment_id, s.seq LIMIT 1", -1, &q, nullptr) == SQLITE_OK) {
        if (sqlite3_step(q) == SQLITE_ROW) {
            id = column_text(q, 0);
            seq = sqlite3_column_int64(q, 1);
            tool = column_text(q, 2);
            args = column_text(q, 3);
            found = true;
        }
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    if (!found) { detail = "no-pending-step"; return false; }

    std::string record;
    std::string output = tool_call(tool, args, record);
    bool held = record.find(" exit 0 ") != std::string::npos;

    sqlite3* w = db_open();
    if (!w) { detail = "store-absent"; return false; }
    std::string at = utc_iso();
    sqlite3_stmt* ins = nullptr;
    if (sqlite3_prepare_v2(w, "INSERT INTO assignment_ops(assignment_id, seq, tool, arguments, record,"
                               " output, outcome, at) VALUES(?,?,?,?,?,?,?,?)",
                           -1, &ins, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(ins, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins, 2, seq);
        sqlite3_bind_text(ins, 3, tool.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 4, args.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 5, record.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 6, output.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 7, held ? "held" : "failed", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 8, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(ins);
        sqlite3_finalize(ins);
    }
    sqlite3_stmt* upd = nullptr;
    if (sqlite3_prepare_v2(w, "UPDATE assignment_steps SET state = ?, at = ?"
                              " WHERE assignment_id = ? AND seq = ?", -1, &upd, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(upd, 1, held ? "done" : "failed", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(upd, 2, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(upd, 3, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(upd, 4, seq);
        sqlite3_step(upd);
        sqlite3_finalize(upd);
    }
    sqlite3_close(w);

    // The operation is also an ordinary tool row, so the page's activity list shows what the worker did with the
    // same shape a model tool call has; the request id names the assignment it belongs to.
    store_row("tool", record + "\n" + output.substr(0, 2000), kModel, "assignment:" + id);
    assignment_settle(id, held ? std::string() : record);
    if (held) g_worker_ops.fetch_add(1);
    detail = record;
    return held;
}

static void assignment_worker_loop() {
    g_worker_running.store(true);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        g_worker_ticks.fetch_add(1);
        std::lock_guard<std::mutex> guard(g_asg_mutex);
        std::string detail;
        assignment_step_once(detail);
    }
}

static std::string assignment_runtime_json() {
    std::string body = "{\"worker\":\"" + std::string(g_worker_running.load() ? "running" : "stopped") +
                       "\",\"ticks\":" + std::to_string(g_worker_ticks.load()) +
                       ",\"ops_done\":" + std::to_string(g_worker_ops.load());
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT state, COUNT(*) FROM assignments GROUP BY state", -1, &q, nullptr) ==
            SQLITE_OK) {
            while (sqlite3_step(q) == SQLITE_ROW) {
                body += ",\"" + column_text(q, 0) + "\":" + std::to_string(sqlite3_column_int64(q, 1));
            }
            sqlite3_finalize(q);
        }
        sqlite3_stmt* p = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM assignment_steps WHERE state = 'pending'", -1, &p,
                               nullptr) == SQLITE_OK) {
            if (sqlite3_step(p) == SQLITE_ROW) body += ",\"pending_steps\":" + std::to_string(sqlite3_column_int64(p, 0));
            sqlite3_finalize(p);
        }
        sqlite3_close(db);
    }
    return body + "}";
}

static std::string assignment_one_json(const std::string& id, bool& found) {
    found = false;
    std::string body = "{";
    sqlite3* db = db_open();
    if (!db) return "{}";
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT title, objective, authority, acceptance, state, blocked_reason,"
                               " created_at, updated_at FROM assignments WHERE id = ?", -1, &q, nullptr) ==
        SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            found = true;
            body += "\"id\":\"" + json_escape(id) + "\",\"title\":\"" + json_escape(column_text(q, 0)) +
                    "\",\"objective\":\"" + json_escape(column_text(q, 1)) + "\",\"authority\":\"" +
                    json_escape(column_text(q, 2)) + "\",\"acceptance\":\"" + json_escape(column_text(q, 3)) +
                    "\",\"state\":\"" + json_escape(column_text(q, 4)) + "\",\"blocked_reason\":\"" +
                    json_escape(column_text(q, 5)) + "\",\"created_at\":\"" + json_escape(column_text(q, 6)) +
                    "\",\"updated_at\":\"" + json_escape(column_text(q, 7)) + "\"";
        }
        sqlite3_finalize(q);
    }
    if (found) {
        body += ",\"steps\":[";
        bool first = true;
        if (sqlite3_prepare_v2(db, "SELECT seq, tool, arguments, state FROM assignment_steps"
                                   " WHERE assignment_id = ? ORDER BY seq", -1, &q, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"seq\":" + std::to_string(sqlite3_column_int64(q, 0)) + ",\"tool\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"arguments\":\"" +
                        json_escape(column_text(q, 2)) + "\",\"state\":\"" + json_escape(column_text(q, 3)) +
                        "\"}";
            }
            sqlite3_finalize(q);
        }
        body += "],\"operations\":[";
        first = true;
        if (sqlite3_prepare_v2(db, "SELECT seq, tool, record, outcome, at, substr(output,1,400)"
                                   " FROM assignment_ops WHERE assignment_id = ? ORDER BY id", -1, &q,
                               nullptr) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"seq\":" + std::to_string(sqlite3_column_int64(q, 0)) + ",\"tool\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"record\":\"" + json_escape(column_text(q, 2)) +
                        "\",\"outcome\":\"" + json_escape(column_text(q, 3)) + "\",\"at\":\"" +
                        json_escape(column_text(q, 4)) + "\",\"output\":\"" + json_escape(column_text(q, 5)) +
                        "\"}";
            }
            sqlite3_finalize(q);
        }
        body += "]";
    }
    sqlite3_close(db);
    return body + "}";
}

static std::string assignment_list_json() {
    std::string body = "{\"assignments\":[";
    bool first = true;
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT id, title, state, updated_at FROM assignments"
                                   " ORDER BY created_at DESC LIMIT 50", -1, &q, nullptr) == SQLITE_OK) {
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"id\":\"" + json_escape(column_text(q, 0)) + "\",\"title\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"state\":\"" + json_escape(column_text(q, 2)) +
                        "\",\"updated_at\":\"" + json_escape(column_text(q, 3)) + "\"}";
            }
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    return body + "]}";
}

static bool assignment_set_state(const std::string& id, const std::string& state,
                                 const std::string& reason) {
    sqlite3* db = db_open();
    if (!db) return false;
    bool ok = false;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE assignments SET state = ?, blocked_reason = ?, updated_at = ?"
                               " WHERE id = ?", -1, &q, nullptr) == SQLITE_OK) {
        std::string at = utc_iso();
        sqlite3_bind_text(q, 1, state.c_str(), -1, SQLITE_TRANSIENT);
        if (reason.empty()) sqlite3_bind_null(q, 2);
        else sqlite3_bind_text(q, 2, reason.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, id.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(q) == SQLITE_DONE;
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    return ok;
}

static void assignment_requeue_failed(const std::string& id) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE assignment_steps SET state = 'pending'"
                               " WHERE assignment_id = ? AND state = 'failed'", -1, &q, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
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
             " code TEXT NOT NULL, surface TEXT NOT NULL);"
             // AP-FB-BC-001 Art. 5: a governing document is preserved as a document, under its own hash, with its
             // own length and status. The file on disk is the authority; anything read into a prompt is a copy.
             "CREATE TABLE IF NOT EXISTS documents(id TEXT PRIMARY KEY, name TEXT NOT NULL,"
             " media_type TEXT, bytes INTEGER NOT NULL, sha256 TEXT NOT NULL, path TEXT NOT NULL,"
             " status TEXT NOT NULL, note TEXT, created_at TEXT NOT NULL);"
             // AP-BC-001 Art. 4-6. An assignment is durable state: its objective, its authorised steps and every
             // operation it performed are their own rows, so a restarted process finds the work where it stopped
             // instead of reconstructing it from a transcript.
             "CREATE TABLE IF NOT EXISTS assignments(id TEXT PRIMARY KEY, title TEXT, objective TEXT,"
             " authority TEXT, acceptance TEXT, state TEXT NOT NULL, blocked_reason TEXT,"
             " created_at TEXT NOT NULL, updated_at TEXT NOT NULL);"
             "CREATE TABLE IF NOT EXISTS assignment_steps(id INTEGER PRIMARY KEY AUTOINCREMENT,"
             " assignment_id TEXT NOT NULL, seq INTEGER NOT NULL, tool TEXT NOT NULL, arguments TEXT NOT NULL,"
             " state TEXT NOT NULL, at TEXT);"
             "CREATE TABLE IF NOT EXISTS assignment_ops(id INTEGER PRIMARY KEY AUTOINCREMENT,"
             " assignment_id TEXT NOT NULL, seq INTEGER NOT NULL, tool TEXT NOT NULL, arguments TEXT NOT NULL,"
             " record TEXT NOT NULL, output TEXT, outcome TEXT NOT NULL, at TEXT NOT NULL);"
             // AP-FB-BC-002 Art. 3.3/4.5: a turn is durable state, not an open connection. Its state, its words,
             // its partial answer and its failure are its own row, so a dropped socket, a reload or a restart
             // resumes the same turn instead of asking the owner to send the message again.
             "CREATE TABLE IF NOT EXISTS turns(id TEXT PRIMARY KEY, state TEXT NOT NULL, text TEXT,"
             " image TEXT, reply TEXT, error TEXT, code TEXT, model TEXT, partial TEXT,"
             " attempts INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL, updated_at TEXT NOT NULL);"
             // AP-FB-BC-003 Art. 5 and 7.2: one row per tool invocation, carrying the model's own words before
             // and after it, the arguments, the real result and the audio report. The page, the audit and the
             // chime all read this one record, so a call cannot be visible in one place and silent in another.
             "CREATE TABLE IF NOT EXISTS events(seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE,"
             " turn TEXT, call_id TEXT, agent TEXT NOT NULL, assignment TEXT, tool TEXT NOT NULL,"
             " at TEXT NOT NULL, pre TEXT, args TEXT, status TEXT NOT NULL, result TEXT, post TEXT, audio TEXT,"
             " audio_reason TEXT, recovery TEXT, updated_at TEXT NOT NULL);"
             // AP-FB-BC-003 Art. 4: a collaboration message from an identified agent, with its turn as the one
             // source of the reply. The reply is the DeepSeek model's own row; nothing here writes prose for it.
             "CREATE TABLE IF NOT EXISTS collab(id TEXT PRIMARY KEY, from_agent TEXT NOT NULL,"
             " to_agent TEXT NOT NULL, text TEXT NOT NULL, turn TEXT, at TEXT NOT NULL);");
        // A turn now reports what it is doing, not only whether it is running (Art. 2.6). An older store keeps
        // its rows; the column is added once and stays empty for turns that already finished.
        exec(db, "ALTER TABLE turns ADD COLUMN phase TEXT");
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

// A resend must not store the same turn twice (AP-FB-BC-002 Art. 4.4). The message list carries no client id,
// so identity is the words: if the newest stored row is a user row with exactly this text, the previous attempt
// is still the one that never landed and this send is its retry, not a second message.
static bool repeats_pending_user_row(const std::string& text) {
    std::vector<std::string> newest = history_rows(1);
    if (newest.empty()) return false;
    std::string role, content;
    if (!json_field(newest[0], "role", role) || !json_field(newest[0], "content", content)) return false;
    return role == "user" && content == text;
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
    "/mnt/f and where powershell.exe and cmd.exe are available. "
    "Say what you are doing around each call: before a call, one short sentence that says what you are about "
    "to do and why; after the result returns, one short sentence that says what it means before you call "
    "another tool or answer. Make one tool call per message so that every call has its own sentence. The "
    "harness shows those sentences and plays one chime for each call.";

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
    static const std::string extra = R"TOOLS(,{"type":"function","function":{"name":"list_dir","description":"List a directory on the Debian host. A directory is shown with a trailing slash.","parameters":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"]}}},{"type":"function","function":{"name":"edit_file","description":"Replace one exact string in a text file on the Debian host, once. Use this to change code instead of rewriting the whole file.","parameters":{"type":"object","properties":{"path":{"type":"string"},"find":{"type":"string"},"replace":{"type":"string"}},"required":["path","find","replace"]}}},{"type":"function","function":{"name":"deploy","description":"Build this harness from its own source, stage the binary and let the harness install it and restart itself after the current turn's answer is stored. Use this to repair the harness instead of restarting it by hand.","parameters":{"type":"object","properties":{"reason":{"type":"string"}},"required":[]}}})TOOLS";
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

// ------------------------------------------------------------ the harness's own lifecycle (AP-FB-BC-002 Art. 2)
// Every command the model asks for passes through here, so this is where the boundary is enforced rather than
// merely described. A model turn may read this host, run ordinary work, and edit project files; it may not
// restart, stop, replace or delete the application that is executing it, and it may not power the machine off.
static bool names_harness(const std::string& command) {
    return command.find("popit-basement-chat") != std::string::npos ||
           command.find("basement-chat-posix") != std::string::npos ||
           command.find("basement_chat_posix") != std::string::npos;
}

static bool mutating(const std::string& command) {
    static const char* kVerbs[] = {"systemctl", "service ", "kill", "pkill", "killall", "rm ", "rm -",
                                   "mv ", "install ", "truncate", "dd ", "chmod", "chown", "unlink",
                                   "sed -i", "tee "};
    for (const char* verb : kVerbs) {
        if (command.find(verb) != std::string::npos) return true;
    }
    // A redirection is a write. A `>` inside a quoted program is not: `awk 'NR>=2204' basement_chat_posix.cpp`
    // compares numbers and only reads the file, but the bare "\>" test refused it with the lifecycle sentence
    // (reported by the DeepSeek Civilian in the collaboration turn, 2026-12-08). Only an unquoted `>` that is
    // not the first half of `>=` counts.
    bool single = false, doubleq = false;
    for (size_t i = 0; i < command.size(); ++i) {
        const char c = command[i];
        if (c == '\'' && !doubleq) { single = !single; continue; }
        if (c == '"' && !single) { doubleq = !doubleq; continue; }
        if (single || doubleq) continue;
        if (c == '>' && (i + 1 >= command.size() || command[i + 1] != '=')) return true;
    }
    return false;
}

// Empty means allowed. Non-empty is the sentence the model receives instead of an execution.
static std::string lifecycle_refusal(const std::string& command) {
    static const char* kPower[] = {"reboot", "shutdown", "poweroff", "halt", "init 0", "init 6"};
    for (const char* word : kPower) {
        if (command.find(word) != std::string::npos) {
            return std::string("the machine's power state belongs to its owner, not to a model request");
        }
    }
    if (names_harness(command) && mutating(command)) {
        return std::string("this application owns its own lifecycle; a request inside it may not restart, "
                           "stop, replace or delete it");
    }
    return std::string();
}

static std::string lifecycle_path_refusal(const std::string& path) {
    if (path.find("/etc/systemd/system/") != std::string::npos) {
        return std::string("the service unit is the owner's, not a request's");
    }
    if (path.find("basement-chat-posix") != std::string::npos) {
        return std::string("the installed harness binary is the owner's, not a request's");
    }
    return std::string();
}

static std::string sh_run(const std::string& command, int& code, int seconds) {
    std::string quoted = "'";
    for (char c : command) {
        if (c == '\'') quoted += "'\\''";
        else quoted += c;
    }
    quoted += "'";
    std::string full = "timeout " + std::to_string(seconds) + " sh -lc " + quoted + " 2>&1";
    FILE* pipe = popen(full.c_str(), "r");
    if (!pipe) { code = -1; return "the shell could not be started"; }
    std::string out;
    char buffer[4096];
    while (fgets(buffer, sizeof buffer, pipe) && out.size() < 6000) out += buffer;
    int status = pclose(pipe);
    code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return out;
}

// The harness's own repair path (AP-FB-BC-002 Art. 2 as corrected: it has to be able to fix its own harness).
// A request may not restart, stop or replace this service by hand — that is what turned every deploy into a
// dropped connection — so the harness performs the repair itself: `deploy` builds the source, stages the binary,
// and the swap is installed *after* the current turn's answer is stored. Because a turn is a stored row, the page
// follows the answer across the restart instead of losing it.
static std::string harness_deploy(int& code) {
    code = 0;
    std::string build = sh_run("cd /srv/basement-chat && ./build.sh", code, 300);
    if (code != 0 || !file_present("/srv/basement-chat/bb.new")) {
        if (code == 0) code = 1;
        return ("deploy refused: the build did not produce bb.new (exit " + std::to_string(code) + ")\n" + build)
            .substr(0, 6000);
    }
    std::string staged =
        sh_run("install -m755 /srv/basement-chat/bb.new /srv/basement-chat/basement-chat-posix.next", code, 30);
    if (code != 0) {
        return ("deploy refused: the built binary could not be staged (exit " + std::to_string(code) + ")\n" +
                staged).substr(0, 6000);
    }
    g_redeploy.store(true);
    return "built and staged /srv/basement-chat/basement-chat-posix.next; the harness installs it and restarts "
           "itself once this turn's answer is stored, and this conversation continues across that restart.\n" +
           build.substr(build.size() > 1200 ? build.size() - 1200 : 0);
}

// Called at the end of a turn, after the answer is committed. A transient unit performs the install and the
// restart, so the restart does not depend on the process it is replacing surviving long enough to ask for it.
static void turn_redeploy_if_staged(const std::string& turn_id) {
    if (!g_redeploy.exchange(false)) return;
    int code = 0;
    std::string out = sh_run("systemd-run --collect --unit=basement-chat-swap /bin/sh -c "
                             "\"install -m755 /srv/basement-chat/basement-chat-posix.next "
                             "/srv/basement-chat/basement-chat-posix && systemctl restart popit-basement-chat\"",
                             code, 20);
    store_row("tool", "deploy swap exit " + std::to_string(code) + " :: turn " + turn_id + "\n" + out.substr(0, 400),
              kModel, turn_id);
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
    std::string reason;
    if (const Jv* r = args.get("reason"); r && r->t == 's') reason = r->s;
    int code = 0;
    std::string out;
    // The boundary is checked before anything is executed, and the refusal is stored like any other outcome so
    // an attempt to drop the harness is visible in the record instead of vanishing.
    if (name == "sh" || name == "desktop") {
        std::string refusal = lifecycle_refusal(command);
        if (!refusal.empty()) {
            out = "refused by the harness: " + refusal + "; the command was not executed";
            record = "refused harness-lifecycle :: " + command.substr(0, 300) + " :: sha256:" + sha256_hex(out);
            return out;
        }
    }
    if (name == "write_file" || name == "edit_file") {
        std::string refusal = lifecycle_path_refusal(path);
        if (!refusal.empty()) {
            out = "refused by the harness: " + refusal + "; nothing was written";
            record = "refused harness-lifecycle :: " + path + " :: sha256:" + sha256_hex(out);
            return out;
        }
    }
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
    } else if (name == "deploy") {
        out = harness_deploy(code);
        record = "deploy exit " + std::to_string(code) + " :: " +
                 (reason.empty() ? std::string("no reason given") : reason.substr(0, 200));
    } else {
        code = 2;
        out = "no such tool: " + name;
        record = "refused unknown tool :: " + name;
    }
    record += " :: sha256:" + sha256_hex(out);
    return out.empty() ? std::string("(no output)") : out;
}

// AP-FB-BC-002 Art. 2: the harness owns its own lifecycle. This note used to print the exact rebuild and
// restart incantation into every system prompt, which made the model a second owner of the service hosting it.
// The source stays readable — the work is in the repository — but the unit and the installed binary are the
// owner's to deploy, and the runner refuses commands that would stop, replace or delete the harness.
static const char* kSelfEditNote =
    "The harness owns its own lifecycle. Restarting, stopping, replacing or deleting this service by hand is "
    "refused, because a request is not the owner of the application hosting it. Its source is under "
    "/srv/basement-chat/server and /srv/basement-chat/web and is yours to work on; to change it, edit the "
    "source and call deploy. deploy builds it, stages the binary, and the harness installs it and restarts "
    "itself once the current turn's answer is stored, so this conversation continues across that restart. "
    "A turn is durable: if the connection drops mid-answer the turn keeps running, and if the harness "
    "restarts an unfinished turn is re-run on boot, so the work continues without the owner sending "
    "anything again.";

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

// ---------------------------------------------------------------- durable turns (AP-FB-BC-002 Art. 3.3, 4.5)
// A turn is the unit of work behind one message. It used to exist only as an open HTTP connection: the model
// loop, its tool rounds and the answer all ran inside the request, so a connection that dropped after a minute
// of silence lost the answer while this process was still working on it (measured 2026-12-08: the page said
// "Load failed" while tool rows were still landing three minutes later). A turn is now a stored row with its own
// state, its own thread and its own partial text; the request returns as soon as the turn is accepted, the page
// follows the row, and a dropped socket, a reload or a restart resumes the same turn instead of asking the owner
// to say it again.
struct TurnRow {
    std::string id, state, text, image, reply, error, code, model, partial, phase, updated_at;
    int attempts = 0;
    bool found = false;
};

static std::string turn_new_id() {
    static std::atomic<unsigned long long> counter{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    return "t-" + sha256_hex(std::to_string(now) + "|" + std::to_string(getpid()) + "|" +
                              std::to_string(counter.fetch_add(1)))
                       .substr(0, 24);
}

static bool turn_id_ok(const std::string& id) {
    if (id.size() < 8 || id.size() > 64) return false;
    for (char c : id) {
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return false;
    }
    return true;
}

static bool turn_load(const std::string& id, TurnRow& out) {
    sqlite3* db = db_open();
    if (!db) return false;
    sqlite3_stmt* q = nullptr;
    bool found = false;
    if (sqlite3_prepare_v2(db, "SELECT state, text, image, reply, error, code, model, partial, attempts,"
                               " phase, updated_at FROM turns WHERE id = ?", -1, &q, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            out.id = id;
            out.state = column_text(q, 0);
            out.text = column_text(q, 1);
            out.image = column_text(q, 2);
            out.reply = column_text(q, 3);
            out.error = column_text(q, 4);
            out.code = column_text(q, 5);
            out.model = column_text(q, 6);
            out.partial = column_text(q, 7);
            out.attempts = sqlite3_column_int(q, 8);
            out.phase = column_text(q, 9);
            out.updated_at = column_text(q, 10);
            out.found = true;
            found = true;
        }
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    return found;
}

static void turn_create(const std::string& id, const std::string& text, const std::string& image) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    const std::string at = utc_iso();
    if (sqlite3_prepare_v2(db, "INSERT INTO turns(id, state, text, image, created_at, updated_at)"
                               " VALUES(?, 'running', ?, ?, ?, ?)", -1, &q, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, image.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 5, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

static void turn_write(const std::string& id, const std::string& state, const std::string& partial,
                       const std::string& reply, const std::string& error, const std::string& code,
                       const std::string& model, int attempts) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE turns SET state = ?, partial = ?, reply = ?, error = ?, code = ?,"
                               " model = ?, attempts = ?, updated_at = ? WHERE id = ?", -1, &q, nullptr) ==
        SQLITE_OK) {
        sqlite3_bind_text(q, 1, state.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, partial.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, reply.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, error.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 5, code.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 6, model.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(q, 7, attempts);
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 8, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 9, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

static void turn_partial(const std::string& id, const std::string& text) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE turns SET partial = ?, updated_at = ? WHERE id = ?", -1, &q, nullptr) ==
        SQLITE_OK) {
        sqlite3_bind_text(q, 1, text.c_str(), -1, SQLITE_TRANSIENT);
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 2, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

static int turn_attempt(const std::string& id) {
    TurnRow turn;
    if (!turn_load(id, turn)) return 1;
    return turn.attempts + 1;
}

static void turn_fail(const std::string& id, const std::string& code, const std::string& error) {
    TurnRow turn;
    const int attempts = turn_load(id, turn) ? turn.attempts : 1;
    turn_write(id, "failed", "", "", error, code, turn.model, attempts);
}

static std::string turn_json(const TurnRow& turn) {
    std::string body = "{\"turn\":\"" + json_escape(turn.id) + "\",\"state\":\"" + json_escape(turn.state) + "\"";
    body += ",\"text\":\"" + json_escape(turn.partial) + "\"";
    if (!turn.reply.empty()) body += ",\"reply\":\"" + json_escape(turn.reply) + "\"";
    if (!turn.error.empty()) body += ",\"error\":\"" + json_escape(turn.error) + "\"";
    if (!turn.code.empty()) body += ",\"code\":\"" + json_escape(turn.code) + "\"";
    if (!turn.model.empty()) body += ",\"model\":\"" + json_escape(turn.model) + "\"";
    body += ",\"phase\":\"" + json_escape(turn.phase) + "\"";
    body += ",\"updated_at\":\"" + json_escape(turn.updated_at) + "\"";
    body += ",\"attempts\":" + std::to_string(turn.attempts) + "}";
    return body;
}

static std::string turn_latest_running_json() {
    std::string id;
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT id FROM turns WHERE state = 'running' ORDER BY created_at DESC LIMIT 1",
                               -1, &q, nullptr) == SQLITE_OK) {
            if (sqlite3_step(q) == SQLITE_ROW) id = column_text(q, 0);
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    TurnRow turn;
    if (id.empty() || !turn_load(id, turn)) return "{\"state\":\"none\"}";
    return turn_json(turn);
}

static std::string turn_runtime_json() {
    std::string body = "{\"running\":0";
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT state, COUNT(*) FROM turns GROUP BY state", -1, &q, nullptr) ==
            SQLITE_OK) {
            while (sqlite3_step(q) == SQLITE_ROW) {
                body += ",\"" + column_text(q, 0) + "\":" + std::to_string(sqlite3_column_int64(q, 1));
            }
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    return body + "}";
}

static void turn_body(const std::string& id);

// A restart must not swallow work (Art. 4.5). Every turn still marked running when this process starts was
// interrupted mid-answer, so it is re-run here: its words are stored, its acts are in the history as tool rows,
// and the model continues from what it had already done instead of being asked about it again.
static void turn_resume_all() {
    // AP-FB-BC-003 Art. 7.3 and AT-12: a call that was still running when this process stopped has an outcome
    // this harness cannot establish. It is marked unknown rather than success or failure, and the page shows
    // that word. The turn itself is still re-run below, and its own record says so.
    if (sqlite3* db = db_open()) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, "UPDATE events SET status = 'unknown', recovery = ?, updated_at = ?"
                                   " WHERE status = 'running'", -1, &q, nullptr) == SQLITE_OK) {
            const std::string at = utc_iso();
            sqlite3_bind_text(q, 1, "the harness restarted while this call was running; its outcome is not "
                                    "established, so it is not reported as success or failure", -1,
                              SQLITE_TRANSIENT);
            sqlite3_bind_text(q, 2, at.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(q);
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    std::vector<std::string> ids;
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT id, attempts FROM turns WHERE state = 'running' ORDER BY created_at", -1,
                           &q, nullptr) == SQLITE_OK) {
        while (sqlite3_step(q) == SQLITE_ROW) {
            const std::string id = column_text(q, 0);
            const int attempts = sqlite3_column_int(q, 1);
            if (attempts >= 3) {
                turn_write(id, "failed", "", "",
                           "the harness restarted three times while this turn was running, so it is not retried "
                           "again; the words and the acts are still in the store",
                           "turn-interrupted", "", attempts);
            } else {
                ids.push_back(id);
            }
        }
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    for (const std::string& id : ids) std::thread(turn_body, id).detach();
}

// ------------------------------------------------------------ tool-call events (AP-FB-BC-003 Art. 5, 7)
// The agent named on every event is the one that owns the model connection, not this repair worker. The prose in
// these rows is the model's own text or it is empty; this file never writes a sentence on its behalf.
static const char* kModelAgent = "basement-chat-deepseek";

// AP-FB-BC-003 Art. 7.5: a credential named in the arguments is withheld from the visible record. The tool, the
// path and the outcome stay, so the event still proves which operation ran and whether it succeeded.
static std::string redact_arguments(const std::string& text) {
    static const char* keys[] = {"key", "token", "secret", "password", "authorization", "cookie"};
    std::string out = text;
    for (const char* key : keys) {
        const std::string needle = std::string("\"") + key + "\"";
        size_t at = 0;
        while ((at = out.find(needle, at)) != std::string::npos) {
            size_t colon = out.find(':', at + needle.size());
            if (colon == std::string::npos) break;
            size_t value = colon + 1;
            while (value < out.size() && out[value] == ' ') ++value;
            if (value >= out.size() || out[value] != '"') { at = value; continue; }
            size_t end = out.find('"', value + 1);
            if (end == std::string::npos) break;
            out.replace(value, end - value + 1, "\"[redacted]\"");
            at = value + 12;
        }
    }
    return out;
}

static std::string event_new_id() {
    static std::atomic<unsigned long long> counter{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    return "ev-" + sha256_hex(std::to_string(now) + "|" + std::to_string(getpid()) + "|" +
                               std::to_string(counter.fetch_add(1)))
                       .substr(0, 16);
}

static void turn_phase(const std::string& id, const std::string& phase) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE turns SET phase = ?, updated_at = ? WHERE id = ?", -1, &q, nullptr) ==
        SQLITE_OK) {
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 1, phase.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

// The event exists before the operation runs, so a call that never returns is a recorded invocation with an
// unknown outcome rather than a call the page never saw (Art. 5.3, 7.2).
static std::string event_begin(const std::string& turn, const std::string& call_id, const std::string& tool,
                               const std::string& arguments, const std::string& pre) {
    const std::string id = event_new_id();
    sqlite3* db = db_open();
    if (!db) return id;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO events(id, turn, call_id, agent, assignment, tool, at, pre, args,"
                               " status, audio, updated_at)"
                               " VALUES(?,?,?,?,?,?,?,?,?,'running','pending',?)",
                           -1, &q, nullptr) == SQLITE_OK) {
        const std::string at = utc_iso();
        const std::string safe = redact_arguments(arguments);
        sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, turn.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, call_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, kModelAgent, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 5, turn.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 6, tool.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 7, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 8, pre.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 9, safe.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 10, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    return id;
}

static void event_settle(const std::string& id, const std::string& status, const std::string& result) {
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE events SET status = ?, result = ?, updated_at = ?"
                               " WHERE id = ? AND status = 'running'", -1, &q, nullptr) == SQLITE_OK) {
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 1, status.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, result.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

static void event_prose(const std::string& id, const std::string& which, const std::string& text) {
    const bool before = which == "pre";
    sqlite3* db = db_open();
    if (!db) return;
    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db, before ? "UPDATE events SET pre = ?, updated_at = ? WHERE id = ?"
                                      : "UPDATE events SET post = ?, updated_at = ? WHERE id = ?",
                           -1, &q, nullptr) == SQLITE_OK) {
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 1, text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
}

static bool event_audio(const std::string& id, const std::string& status, const std::string& reason) {
    sqlite3* db = db_open();
    if (!db) return false;
    sqlite3_stmt* q = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db, "UPDATE events SET audio = ?, audio_reason = ?, updated_at = ? WHERE id = ?",
                           -1, &q, nullptr) == SQLITE_OK) {
        const std::string at = utc_iso();
        sqlite3_bind_text(q, 1, status.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, reason.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, at.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 4, id.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(q) == SQLITE_DONE;
        sqlite3_finalize(q);
    }
    sqlite3_close(db);
    return ok;
}

static std::string query_value(const std::string& query, const char* key) {
    const std::string needle = std::string(key) + "=";
    size_t at = 0;
    while ((at = query.find(needle, at)) != std::string::npos) {
        if (at == 0 || query[at - 1] == '&') {
            size_t end = query.find('&', at);
            return query.substr(at + needle.size(),
                                end == std::string::npos ? std::string::npos : end - at - needle.size());
        }
        at += needle.size();
    }
    return std::string();
}

static long long query_number(const std::string& query, const char* key) {
    const std::string value = query_value(query, key);
    return value.empty() ? 0 : strtoll(value.c_str(), nullptr, 10);
}

static std::string events_json(const std::string& turn, long long after, int limit) {
    if (limit < 1 || limit > 200) limit = 60;
    std::string sql = "SELECT seq, id, turn, call_id, agent, tool, at, pre, args, status, result, post, audio,"
                      " audio_reason, recovery, updated_at FROM events WHERE seq > ?";
    if (!turn.empty()) sql += " AND turn = ?";
    sql += " ORDER BY seq LIMIT " + std::to_string(limit);
    std::string body = "{\"events\":[";
    bool first = true;
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &q, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(q, 1, after);
            if (!turn.empty()) sqlite3_bind_text(q, 2, turn.c_str(), -1, SQLITE_TRANSIENT);
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"seq\":" + std::to_string(sqlite3_column_int64(q, 0)) + ",\"id\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"turn\":\"" + json_escape(column_text(q, 2)) +
                        "\",\"call\":\"" + json_escape(column_text(q, 3)) + "\",\"agent\":\"" +
                        json_escape(column_text(q, 4)) + "\",\"tool\":\"" + json_escape(column_text(q, 5)) +
                        "\",\"at\":\"" + json_escape(column_text(q, 6)) + "\",\"pre\":\"" +
                        json_escape(column_text(q, 7)) + "\",\"args\":\"" + json_escape(column_text(q, 8)) +
                        "\",\"status\":\"" + json_escape(column_text(q, 9)) + "\",\"result\":\"" +
                        json_escape(column_text(q, 10)) + "\",\"post\":\"" + json_escape(column_text(q, 11)) +
                        "\",\"audio\":\"" + json_escape(column_text(q, 12)) + "\",\"audio_reason\":\"" +
                        json_escape(column_text(q, 13)) + "\",\"recovery\":\"" + json_escape(column_text(q, 14)) +
                        "\",\"updated_at\":\"" + json_escape(column_text(q, 15)) + "\"}";
            }
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    return body + "]}";
}

// The collaboration record names the author, the turn that carries the reply and the reply as the store holds it.
// The reply is never copied here: it is the model's own assistant row, so there is one author of it.
static std::string collab_json(const std::string& id, size_t limit) {
    std::string sql = "SELECT c.id, c.from_agent, c.to_agent, c.text, c.turn, c.at, t.state, t.reply"
                      " FROM collab c LEFT JOIN turns t ON t.id = c.turn";
    if (!id.empty()) sql += " WHERE c.id = ?";
    sql += " ORDER BY c.at DESC LIMIT " + std::to_string(limit);
    std::string body = "{\"collab\":[";
    bool first = true;
    sqlite3* db = db_open();
    if (db) {
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &q, nullptr) == SQLITE_OK) {
            if (!id.empty()) sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (!first) body += ",";
                first = false;
                body += "{\"id\":\"" + json_escape(column_text(q, 0)) + "\",\"from\":\"" +
                        json_escape(column_text(q, 1)) + "\",\"to\":\"" + json_escape(column_text(q, 2)) +
                        "\",\"text\":\"" + json_escape(column_text(q, 3)) + "\",\"turn\":\"" +
                        json_escape(column_text(q, 4)) + "\",\"at\":\"" + json_escape(column_text(q, 5)) +
                        "\",\"state\":\"" + json_escape(column_text(q, 6)) + "\",\"reply\":\"" +
                        json_escape(column_text(q, 7)) + "\"}";
            }
            sqlite3_finalize(q);
        }
        sqlite3_close(db);
    }
    return body + "]}";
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
    // The 8,000-byte ceiling that used to sit here (“the message is over 8000 bytes”) was an application
    // invention, not a requirement: nothing downstream asked for it and no register authorised it. It is gone.
    // A long message is now stored in full and sent in full; if the provider refuses it, that refusal names the
    // provider and the message stays stored, so a dependency limit is reported rather than pre-empted.
    // A chat may name a registered document instead of pasting it: the whole document is carried in the prompt
    // with its identity, so the model reads the stored source rather than a paraphrase of it.
    std::string document_id;
    json_field(request.body, "document", document_id);
    if (!document_id.empty()) {
        std::string doc_text, meta;
        if (!document_text(document_id, doc_text, meta)) {
            reply.status = 404;
            reply.body = json_error("document-absent",
                                    document_id + " is not a document this harness holds");
            return reply;
        }
        text = "[governing document " + meta + " — full text follows, nothing truncated]\n\n" + doc_text +
               "\n\n[owner message]\n" + text;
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
    if (!store_init()) {
        reply.status = 503;
        reply.body = json_error("store-unavailable",
                                std::string("the SQLite store at ") + db_path() +
                                    " cannot be opened; the history would not be kept, so the message is refused");
        return reply;
    }
    // A message may carry its own turn id, so a resend is the same turn instead of a second message. Without one
    // the harness names it. Either way the words are stored once, before the model is asked.
    std::string turn_id;
    json_field(request.body, "turn", turn_id);
    if (!turn_id_ok(turn_id)) turn_id = turn_new_id();
    TurnRow held_turn;
    if (turn_load(turn_id, held_turn)) {
        if (held_turn.state == "failed") {
            // A failed turn is retried under the same id: the words are not stored again, the work is resent.
            turn_write(turn_id, "running", "", "", "", "", held_turn.model, 0);
        } else {
            reply.body = turn_json(held_turn);
            return reply;
        }
    } else {
        if (!repeats_pending_user_row(text)) store_row("user", text, std::string(), turn_id);
        turn_create(turn_id, text, image);
    }
    // The request ends here; the turn does not. This is the difference between a dropped connection and a lost
    // answer: the page follows /api/turn/<id>, which is a stored row, not this socket.
    std::thread(turn_body, turn_id).detach();
    reply.body = "{\"turn\":\"" + json_escape(turn_id) + "\",\"state\":\"running\",\"at\":\"" + utc_iso() + "\"}";
    return reply;
}

// The model loop of one turn, on its own thread, with no socket attached to it.
static void turn_body(const std::string& turn_id) {
    TurnRow turn;
    if (!turn_load(turn_id, turn) || turn.state != "running") return;
    const std::string text = turn.text, image = turn.image;
    const int attempts = turn_attempt(turn_id);
    turn_write(turn_id, "running", turn.partial, "", "", "", turn.model, attempts);
    std::string key = read_key();
    if (key.empty()) {
        turn_fail(turn_id, "model-key-absent",
                  std::string("no key at ") + key_path() + "; write the TokenRouter key there and send again");
        return;
    }
    // The turn's own user row is carried in `text`, not read back from the history, so it is injected once.
    std::vector<std::string> rows_for_model;
    for (const std::string& row : history_rows(24)) {
        std::string request_id;
        if (json_field(row, "request_id", request_id) && request_id == turn_id) continue;
        rows_for_model.push_back(row);
    }
    std::string messages = build_messages(rows_for_model, text, image);
    std::string upstream_body;
    int upstream_status = 0;
    std::string failure;
    // The free TokenRouter route admits a request only while its cache-aware engine has room: a cold request
    // under load is refused with 429 "cache-only admission rejected ...", and the same model answers 200 a
    // moment later. Three attempts ride that out; the request stays open, so the page stays pending.
    const int kAttempts = 3;
    std::string content, model, request_id, detail, code;
    int attempt = 0;
    bool answered = false, exhausted = false;
    // Calls that have returned but have no post-call statement yet. The model's next words settle them.
    std::vector<std::string> open_events;
    int rounds = 0;
    auto last_partial = std::chrono::steady_clock::now();
    // Each round is one model turn. A round that asks for tools executes them and asks again with their
    // output; six rounds is the bound, so a loop cannot run forever inside one page request.
    for (rounds = 1; rounds <= 6 && !answered && !exhausted; ++rounds) {
        turn_phase(turn_id, "model");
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
                    if (!stream_absorb(event, streamed, delta)) return;
                    live_append(delta);
                    // The page follows the turn row, not this connection: the text it shows growing is read from
                    // the store, so a dropped socket changes nothing about what is being written.
                    auto now = std::chrono::steady_clock::now();
                    if (now - last_partial > std::chrono::milliseconds(500)) {
                        last_partial = now;
                        turn_partial(turn_id, streamed.text);
                    }
                });
            live_end();
            if (reached_stream && upstream_status == 200) upstream_body = stream_body(streamed);
            if (!reached_stream) {
                if (attempt < kAttempts) { std::this_thread::sleep_for(std::chrono::seconds(2)); continue; }
                turn_fail(turn_id, "model-unreachable",
                          failure + ", " + std::to_string(kAttempts) + " attempt(s)");
                return;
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
        // A 200 carrying neither text nor a tool call is an empty completion, not an answer. The provider does
        // return one occasionally; the turn asks again rather than closing on nothing and drawing a blank bubble
        // (measured 2026-12-08: two of four turns were closed with an empty reply).
        if ((!calls || calls->t != 'a' || calls->a.empty()) && trim(content).empty()) {
            code = "model-answer-empty";
            detail = "the provider returned an empty answer";
            continue;
        }
        if (calls && calls->t == 'a' && !calls->a.empty()) {
            // AP-FB-BC-003 Art. 5.2/5.4: the words the model said in this round are its post-call statement for
            // the calls it made last round and its pre-call statement for the calls it makes now. They are stored
            // as the model's own row and attached to the call events. If it said nothing, the field stays empty
            // and the page reports that the agent gave no prose; the harness does not write the sentence for it.
            const std::string said_text = (said && said->t == 's') ? said->s : "";
            if (!trim(said_text).empty()) {
                for (const std::string& event_id : open_events) event_prose(event_id, "post", said_text);
                store_row("assistant", said_text, kModel, turn_id);
                open_events.clear();
            }
            turn_phase(turn_id, "tool");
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
                const std::string event_id = event_begin(turn_id, call_id, name, arguments, said_text);
                std::string result = tool_call(name, arguments, record);
                const bool held = record.find(" exit 0 ") != std::string::npos;
                store_row("tool", record + "\n" + result.substr(0, 2000), kModel, call_id);
                event_settle(event_id, held ? "held" : "failed", result.substr(0, 600));
                open_events.push_back(event_id);
                messages += ",{\"role\":\"tool\",\"tool_call_id\":\"" + json_escape(call_id) +
                            "\",\"content\":\"" + json_escape(result) + "\"}";
            }
            turn_phase(turn_id, "model");
            continue;
        }
        // The final answer follows the last result, so it is also that call's post-call statement.
        for (const std::string& event_id : open_events) event_prose(event_id, "post", content);
        open_events.clear();
        answered = true;
    }
    if (!answered) {
        // A call that ran stays settled with an empty post-call field: the model never spoke after it, and that
        // is the record. Nothing is rewritten as success.
        open_events.clear();
        if (code == "model-answer-empty") {
            turn_fail(turn_id, code,
                      "the provider returned six empty answers in a row, so nothing is stored as an answer and "
                      "the turn reports that instead of drawing an empty reply");
        } else {
            turn_fail(turn_id, "model-admission-refused",
                      "TokenRouter refused " + std::to_string(attempt) + " attempt(s): status " +
                          std::to_string(upstream_status) + ": " + detail +
                          "; the free route admits warm requests and rejects cold ones while its engine is busy, "
                          "so send again shortly or use a metered key");
        }
        return;
    }
    // The model this row is labelled with is the one the token names, because that is what was requested and
    // what the key is entitled to. The provider answers with its own alias for the same route (the free suffix
    // is dropped in the echo), and storing that echo made a stored row claim a model nobody asked for.
    model = kModel;
    json_field(upstream_body, "id", request_id);
    store_row("assistant", content, model, request_id);
    // The same turn lands in two memory planes as well as the message list: working memory holds the
    // objective being pursued, episodic memory what happened and how it turned out.
    std::string plane_digest;
    plane_write("working", "objective", text, "", plane_digest);
    plane_write("episodic", request_id.empty() ? utc_iso() : request_id, text, content.substr(0, 400),
                plane_digest);
    // One model field, naming the model the token asks for. Two were written here by mistake, and a JSON object
    // with a repeated key is exactly the kind of thing a client parses differently.
    // The answer is committed to the turn row before anything else happens: a restart that arrived with the
    // answer still only in this thread's memory would lose it, and the turn row is what the page follows.
    turn_write(turn_id, "done", "", content, "", "", model, attempts);
    turn_redeploy_if_staged(turn_id);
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
                     ",\"turns\":" + turn_runtime_json() + ",\"desktop_link\":\"" +
                     ([&] {
                         std::string state;
                         if (!read_file("/run/popit-desktop-link", state)) return std::string("unknown");
                         state = trim(state);
                         return state.empty() ? std::string("unknown") : state;
                     })() + "\",\"assignments\":" + assignment_runtime_json() + "}";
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
    // A turn is the durable unit behind one message: the page follows this row instead of holding one connection
    // open for the whole model loop, so a dropped socket, a reload or a restart resumes the same answer.
    if (request.method == "GET" && request.path.rfind("/api/turn/", 0) == 0) {
        const std::string id = request.path.substr(std::string("/api/turn/").size());
        TurnRow turn;
        reply.no_store = true;
        if (!turn_load(id, turn)) {
            reply.status = 404;
            reply.body = json_error("turn-absent", id + " is not a turn this harness holds");
            return reply;
        }
        reply.body = turn_json(turn);
        return reply;
    }
    if (request.method == "GET" && request.path == "/api/turn") {
        reply.no_store = true;
        reply.body = turn_latest_running_json();
        return reply;
    }
    // AP-FB-BC-003 Art. 7.4: current activity and its history are the same rows, so a refresh or a reconnect
    // reads what actually happened instead of starting a new account of it. `after` is the last seq the caller
    // holds; `turn` narrows the list to one assignment.
    if (request.method == "GET" && request.path == "/api/events") {
        reply.no_store = true;
        reply.body = events_json(query_value(request.query, "turn"),
                                 query_number(request.query, "after"),
                                 static_cast<int>(query_number(request.query, "limit")));
        return reply;
    }
    // Art. 6.3: the page reports what the browser did with the chime, so the event says whether the sound was
    // heard, was blocked by the browser, or was turned off on purpose. An intentional mute is a preference, not
    // an audio failure (Art. 6.8).
    if (request.method == "POST" && request.path.rfind("/api/event/", 0) == 0) {
        const std::string rest = request.path.substr(std::string("/api/event/").size());
        const size_t slash = rest.find('/');
        const std::string id = rest.substr(0, slash);
        const std::string verb = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
        if (verb != "audio" || id.empty()) {
            reply.status = 404;
            reply.body = json_error("event-route-unknown", "POST /api/event/<id>/audio");
            return reply;
        }
        std::string status, reason;
        json_field(request.body, "status", status);
        json_field(request.body, "reason", reason);
        if (status != "played" && status != "blocked" && status != "off" && status != "unavailable") {
            reply.status = 400;
            reply.body = json_error("audio-status-unknown",
                                    "send {\"status\":\"played|blocked|off|unavailable\",\"reason\":\"…\"}");
            return reply;
        }
        if (!event_audio(id, status, reason)) {
            reply.status = 404;
            reply.body = json_error("event-absent", id + " is not an event this harness holds");
            return reply;
        }
        reply.body = "{\"event\":\"" + json_escape(id) + "\",\"audio\":\"" + json_escape(status) + "\"}";
        return reply;
    }
    // AP-FB-BC-003 Art. 4: a real channel between the repair agent and the DeepSeek Civilian. A coordination
    // message is a turn like any other, marked with its author, so the reply is the model's own answer and the
    // record keeps both identities apart instead of relaying words through the owner's chat.
    if (request.method == "POST" && request.path == "/api/collab") {
        std::string from, text;
        if (!json_field(request.body, "from", from) || !json_field(request.body, "text", text) ||
            trim(text).empty()) {
            reply.status = 400;
            reply.body = json_error("collab-incomplete", "send {\"from\":\"freebuff\",\"text\":\"…\"}");
            return reply;
        }
        if (from != "freebuff") {
            reply.status = 403;
            reply.body = json_error("collab-agent-unknown",
                                    from + " is not a participating agent on this interface");
            return reply;
        }
        const std::string coordinated =
            "[coordination from Freebuff Desktop Civilian - not the owner]\n" + trim(text);
        const std::string turn = turn_new_id();
        store_row("user", coordinated, std::string(), turn);
        turn_create(turn, coordinated, "");
        std::thread(turn_body, turn).detach();
        const std::string id = "col-" + sha256_hex(turn + "|" + from).substr(0, 12);
        sqlite3* db = db_open();
        if (db) {
            sqlite3_stmt* q = nullptr;
            if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO collab(id, from_agent, to_agent, text, turn, at)"
                                       " VALUES(?,?,?,?,?,?)", -1, &q, nullptr) == SQLITE_OK) {
                const std::string at = utc_iso();
                sqlite3_bind_text(q, 1, id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(q, 2, from.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(q, 3, kModelAgent, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(q, 4, trim(text).c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(q, 5, turn.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(q, 6, at.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(q);
                sqlite3_finalize(q);
            }
            sqlite3_close(db);
        }
        reply.body = "{\"collab\":\"" + id + "\",\"turn\":\"" + json_escape(turn) +
                     "\",\"state\":\"running\"}";
        return reply;
    }
    if (request.method == "GET" && request.path.rfind("/api/collab", 0) == 0) {
        reply.no_store = true;
        std::string id = request.path.substr(std::string("/api/collab").size());
        if (!id.empty() && id[0] == '/') id = id.substr(1);
        reply.body = collab_json(id, 20);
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
    // AP-FB-BC-001 Art. 5: ingest a document, list what is held, read one back whole.
    if (request.path == "/api/document" || request.path.rfind("/api/document/", 0) == 0) {
        if (request.method == "GET" && request.path == "/api/document") {
            reply.body = document_list_json();
            return reply;
        }
        if (request.method == "POST" && request.path == "/api/document") {
            std::string name, text, path;
            json_field(request.body, "name", name);
            json_field(request.body, "text", text);
            json_field(request.body, "path", path);
            // A document that is already a file on this host may be ingested by path, but only from the harness's
            // own incoming directory: a path outside it is refused by name rather than followed.
            if (text.empty() && !path.empty()) {
                std::string incoming = g_data + "/incoming/";
                if (path.rfind(incoming, 0) != 0) {
                    reply.status = 400;
                    reply.body = json_error("document-path-refused",
                                            path + " is outside " + incoming);
                    return reply;
                }
                if (!read_file(path, text)) {
                    reply.status = 404;
                    reply.body = json_error("document-unreadable", path);
                    return reply;
                }
            }
            if (name.empty() || text.empty()) {
                reply.status = 400;
                reply.body = json_error("document-incomplete",
                                        "send {\"name\":\"AP-…\",\"text\":\"…full text…\"}");
                return reply;
            }
            std::string id;
            if (!document_save(name, text, id)) {
                reply.status = 500;
                reply.body = json_error("document-store-refused", "the document could not be stored whole");
                return reply;
            }
            reply.body = "{\"id\":\"" + json_escape(id) + "\",\"bytes\":" + std::to_string(text.size()) +
                         ",\"sha256\":\"" + sha256_hex(text) + "\",\"status\":\"complete\"}";
            return reply;
        }
        std::string id = request.path.substr(std::string("/api/document/").size());
        std::string text, meta;
        if (request.method == "GET" && !id.empty()) {
            if (!document_text(id, text, meta)) {
                reply.status = 404;
                reply.body = json_error("document-absent", id + " is not a document this harness holds");
                return reply;
            }
            reply.body = "{\"id\":\"" + json_escape(id) + "\",\"identity\":\"" + json_escape(meta) +
                         "\",\"bytes\":" + std::to_string(text.size()) + ",\"sha256\":\"" +
                         sha256_hex(text) + "\",\"text\":\"" + json_escape(text) + "\"}";
            return reply;
        }
        reply.status = 404;
        reply.body = json_error("document-route-absent", request.method + " " + request.path);
        return reply;
    }
    // AP-BC-001 Art. 6: an assignment is created, read, cancelled, suspended and resumed by name. A cancel keeps
    // every step and operation row, so stopping work never deletes its evidence.
    if (request.path == "/api/assignment" || request.path.rfind("/api/assignment/", 0) == 0) {
        if (request.method == "GET" && request.path == "/api/assignment") {
            reply.body = assignment_list_json();
            return reply;
        }
        if (request.method == "POST" && request.path == "/api/assignment") {
            std::string title, objective, authority, acceptance;
            json_field(request.body, "title", title);
            json_field(request.body, "objective", objective);
            json_field(request.body, "authority", authority);
            json_field(request.body, "acceptance", acceptance);
            std::vector<std::pair<std::string, std::string>> steps;
            size_t at = 0;
            Jv parsed;
            if (jparse(request.body, at, parsed)) {
                if (const Jv* list = parsed.get("steps"); list && list->t == 'a') {
                    for (const Jv& entry : list->a) {
                        std::string tool, args = "{}";
                        if (const Jv* t = entry.get("tool"); t && t->t == 's') tool = t->s;
                        if (const Jv* a = entry.get("arguments"); a) {
                            if (a->t == 's') args = a->s;
                            else if (a->t == 'o') {
                                args = "{";
                                bool first = true;
                                for (const auto& kv : a->o) {
                                    if (!first) args += ",";
                                    first = false;
                                    args += "\"" + json_escape(kv.first) + "\":\"" +
                                            json_escape(kv.second.s) + "\"";
                                }
                                args += "}";
                            }
                        }
                        if (!tool.empty()) steps.push_back({tool, args});
                    }
                }
            }
            if (title.empty() || steps.empty()) {
                reply.status = 400;
                reply.body = json_error("assignment-incomplete",
                                        "send {\"title\":\"…\",\"steps\":[{\"tool\":\"sh\","
                                        "\"arguments\":{\"command\":\"hostname\"}}]}");
                return reply;
            }
            std::string id;
            if (!assignment_create(title, objective, authority, acceptance, steps, id)) {
                reply.status = 500;
                reply.body = json_error("assignment-store-refused", "the assignment could not be stored");
                return reply;
            }
            reply.body = "{\"id\":\"" + json_escape(id) + "\",\"steps\":" +
                         std::to_string(steps.size()) + ",\"state\":\"active\"}";
            return reply;
        }
        std::string rest = request.path.substr(std::string("/api/assignment/").size());
        std::string id = rest, verb;
        size_t slash = rest.find('/');
        if (slash != std::string::npos) {
            id = rest.substr(0, slash);
            verb = rest.substr(slash + 1);
        }
        bool found = false;
        std::string record = assignment_one_json(id, found);
        if (!found) {
            reply.status = 404;
            reply.body = json_error("assignment-absent", id + " is not an assignment this harness holds");
            return reply;
        }
        if (request.method == "GET" && verb.empty()) {
            reply.body = record;
            return reply;
        }
        if (request.method == "POST" && verb == "cancel") {
            assignment_set_state(id, "cancelled", "owner-cancelled");
            reply.body = assignment_one_json(id, found);
            return reply;
        }
        if (request.method == "POST" && verb == "suspend") {
            assignment_set_state(id, "suspended", "owner-suspended");
            reply.body = assignment_one_json(id, found);
            return reply;
        }
        if (request.method == "POST" && verb == "resume") {
            assignment_requeue_failed(id);
            assignment_set_state(id, "active", "");
            assignment_settle(id, "");
            reply.body = assignment_one_json(id, found);
            return reply;
        }
        reply.status = 404;
        reply.body = json_error("assignment-verb-unknown", verb.empty() ? "GET only" : verb);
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
    // The work lane. It is a real thread that performs stored steps, so an assignment advances while the process
    // is alive with nobody sending a message, and a restart resumes whatever was still pending.
    if (store_held) std::thread(assignment_worker_loop).detach();
    // Any turn still marked running belongs to a process that ended mid-answer. It is re-run here, before the
    // listener opens, so a restart continues the work instead of waiting for the owner to send it again.
    if (store_held) turn_resume_all();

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
