// basement-chat, 2026-12-08.
//
// REFERENCE IMPLEMENTATION ONLY. This Windows binary is not the service and must not be described as
// one. The working service is server/posix/basement_chat_posix.cpp, running on the Debian host under
// popit-basement-chat.service (owner ruling 2026-12-08, option A: C++ with OpenSSL on that host).
// This file is kept because it is the reference the port is measured against: every route, refusal code
// and message the Debian build reproduces came from here, and the certificate identity it exported
// (sha256 2e267a54…, blake3:12ff23b5…) is the one the Debian build serves unchanged. Its listeners were
// stopped on 2026-12-08 so nothing on 192.168.0.2:8443 claims the role.
//
// The owner's request: "the real world agent chat from earlier for me to chat with deepseek about
// organizing my basement". The earlier attempt was lost with the temp-directory collision. This is the
// same surface, built where it can be read: a C/C++ Schannel server, a phone-first PWA, and a proxy that
// keeps the DeepSeek key on the machine.
//
// The secure-app lesson, in the only form this binary can actually prove:
//   - there is no plain-HTTP code path at all, not a redirect and not a warning;
//   - the certificate carries a subjectAltName for the LAN address, so the phone can trust the origin
//     after installing the exported certificate, and name matching is real rather than skipped;
//   - the browser never sees the API key: the server holds it and the page only sees replies;
//   - the page is served with a CSP that allows no third-party script, style or connection;
//   - /identity.json publishes the certificate fingerprint the page shows, and the startup banner prints
//     the same value, so a person can compare them. The page cannot prove the certificate to itself; that
//     claim is not made here.
//
// What this is not: no Shokado shader path (bto-c and skd-val are not on this host), no streaming, no
// accounts. One owner, one phone, one conversation.

#define SECURITY_WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <schannel.h>
#include <security.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <direct.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <ctime>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winhttp.lib")

static const char* kName = "basement-chat";
static const char* kIdentitySchema = "basement-chat.identity/1";
// The owner's key is a TokenRouter key, not a direct DeepSeek platform key: TokenRouter rejects an
// sk- key on its .io host and answers on .com for the free DeepSeek route named below.
static const char* kModel = "deepseek/deepseek-v4.1-flash-1017-free";
static const char* kUpstreamHost = "api.tokenrouter.com";
static const char* kUpstreamPath = "/v1/chat/completions";
static int g_upstream_port = 443;

// No system message is sent: the owner asked for a chat surface, not a persona, and a prompt they did
// not ask for is prose injected into their conversation.

static std::string g_root;      // directory holding the exe
static std::string g_web;       // <root>/web
static std::string g_data;      // <root>/data
static std::string g_secret;    // <root>/secret
static std::string g_fingerprint = "unavailable";
static std::string g_cert_file;      // <data>\basement-chat.cer, the copyable file the page names
static std::string g_origin;
static std::string g_address;   // the IPv4 the certificate is made for
static bool g_selftest = false;
static PCCERT_CONTEXT g_certificate = NULL;

// ---------------------------------------------------------------- small utilities

static bool read_file(const std::string& path, std::string& into) {
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) return false;
    fseek(file, 0, SEEK_END);
    long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (length < 0) { fclose(file); return false; }
    into.resize(static_cast<size_t>(length));
    size_t got = length ? fread(into.data(), 1, into.size(), file) : 0;
    fclose(file);
    into.resize(got);
    return got == static_cast<size_t>(length);
}

static bool write_file(const std::string& path, const std::string& bytes) {
    FILE* file = fopen(path.c_str(), "wb");
    if (!file) return false;
    size_t wrote = bytes.empty() ? 0 : fwrite(bytes.data(), 1, bytes.size(), file);
    fclose(file);
    return wrote == bytes.size();
}

static void append_file(const std::string& path, const std::string& line) {
    FILE* file = fopen(path.c_str(), "ab");
    if (!file) return;
    fwrite(line.data(), 1, line.size(), file);
    fclose(file);
}

static bool ends_with(const std::string& text, const char* suffix) {
    size_t n = strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

static std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return text;
}

static std::string trim(const std::string& text) {
    size_t begin = 0, end = text.size();
    while (begin < end && isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

static std::string utc_iso() {
    time_t now = time(NULL);
    struct tm part;
    gmtime_s(&part, &now);
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02dZ",
             part.tm_year + 1900, part.tm_mon + 1, part.tm_mday,
             part.tm_hour, part.tm_min, part.tm_sec);
    return buffer;
}

static std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char escape[8];
                    snprintf(escape, sizeof(escape), "\\u%04x", c);
                    out += escape;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

static void append_utf8(std::string& out, unsigned codepoint) {
    if (codepoint < 0x80) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Position of the value after "key": in a JSON document, or npos.
static size_t key_position(const std::string& document, const char* key, size_t from) {
    std::string needle = std::string("\"") + key + "\"";
    size_t at = document.find(needle, from);
    if (at == std::string::npos) return std::string::npos;
    at += needle.size();
    while (at < document.size() && isspace(static_cast<unsigned char>(document[at]))) ++at;
    if (at < document.size() && document[at] == ':') ++at;
    while (at < document.size() && isspace(static_cast<unsigned char>(document[at]))) ++at;
    return at;
}

static bool read_json_string(const std::string& document, size_t at, std::string& out) {
    if (at >= document.size() || document[at] != '"') return false;
    ++at;
    while (at < document.size()) {
        char c = document[at++];
        if (c == '"') return true;
        if (c != '\\') { out.push_back(c); continue; }
        if (at >= document.size()) return false;
        char escape = document[at++];
        switch (escape) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'u': {
                unsigned codepoint = 0;
                for (int i = 0; i < 4; ++i) {
                    if (at >= document.size()) return false;
                    int digit = hex_digit(document[at++]);
                    if (digit < 0) return false;
                    codepoint = (codepoint << 4) | static_cast<unsigned>(digit);
                }
                if (codepoint >= 0xD800 && codepoint <= 0xDBFF && at + 5 < document.size() &&
                    document[at] == '\\' && document[at + 1] == 'u') {
                    unsigned low = 0;
                    bool ok = true;
                    for (int i = 0; i < 4; ++i) {
                        int digit = hex_digit(document[at + 2 + i]);
                        if (digit < 0) { ok = false; break; }
                        low = (low << 4) | static_cast<unsigned>(digit);
                    }
                    if (ok && low >= 0xDC00 && low <= 0xDFFF) {
                        codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                        at += 6;
                    }
                }
                append_utf8(out, codepoint);
            } break;
            default: out.push_back(escape);
        }
    }
    return false;
}

static bool json_field(const std::string& document, const char* key, std::string& out, size_t from = 0) {
    size_t at = key_position(document, key, from);
    if (at == std::string::npos) return false;
    return read_json_string(document, at, out);
}

// ---------------------------------------------------------------- certificate

// The bytes on disk are the encoded certificate itself, never a serialized certificate context: a context
// blob carries its key-container properties and no other tool can read it as a certificate.
static bool save_der(PCCERT_CONTEXT certificate, const std::string& path) {
    return write_file(path, std::string(reinterpret_cast<const char*>(certificate->pbCertEncoded),
                                       certificate->cbCertEncoded));
}

// Why the saved certificate was not reused, for the banner. A certificate that changes on every start
// cannot be trusted: every restart would invalidate the root the owner installed.
static std::string g_cert_note = "none";

static PCCERT_CONTEXT load_der(const std::string& path, const CRYPT_KEY_PROV_INFO& key_info) {
    std::string bytes;
    if (!read_file(path, bytes) || bytes.empty()) {
        g_cert_note = "no saved certificate";
        return NULL;
    }
    PCCERT_CONTEXT certificate = CertCreateCertificateContext(
        X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(bytes.data()),
        static_cast<DWORD>(bytes.size()));
    if (!certificate) {
        g_cert_note = "saved certificate did not parse";
        return NULL;
    }
    if (!CertSetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, 0,
                                           const_cast<CRYPT_KEY_PROV_INFO*>(&key_info))) {
        g_cert_note = "key association refused " + std::to_string(GetLastError());
        CertFreeCertificateContext(certificate);
        return NULL;
    }
    return certificate;
}

// True when the certificate's subjectAltName already names this IPv4 address. A certificate reused
// after the machine takes a different LAN address is worse than no certificate: the phone trusts it and
// still refuses the name.
static bool certificate_has_ip(PCCERT_CONTEXT certificate, const std::string& address) {
    IN_ADDR wanted{};
    if (InetPtonA(AF_INET, address.c_str(), &wanted) != 1) return false;
    for (DWORD i = 0; i < certificate->pCertInfo->cExtension; ++i) {
        CERT_EXTENSION& extension = certificate->pCertInfo->rgExtension[i];
        if (strcmp(extension.pszObjId, szOID_SUBJECT_ALT_NAME2) != 0) continue;
        CERT_ALT_NAME_INFO* names = NULL;
        DWORD size = 0;
        if (!CryptDecodeObject(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2,
                               extension.Value.pbData, extension.Value.cbData, 0, NULL, &size)) {
            continue;
        }
        std::vector<BYTE> raw(size);
        if (!CryptDecodeObject(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2,
                               extension.Value.pbData, extension.Value.cbData, 0, raw.data(),
                               &size)) {
            continue;
        }
        names = reinterpret_cast<CERT_ALT_NAME_INFO*>(raw.data());
        for (DWORD n = 0; n < names->cAltEntry; ++n) {
            CERT_ALT_NAME_ENTRY& entry = names->rgAltEntry[n];
            if (entry.dwAltNameChoice != CERT_ALT_NAME_IP_ADDRESS) continue;
            if (entry.IPAddress.cbData == 4 &&
                memcmp(entry.IPAddress.pbData, &wanted, 4) == 0) {
                return true;
            }
        }
    }
    return false;
}

// The family's certificate implementation is openssl, not a Windows key container: popit-shell makes its
// secure origin with `openssl req -x509`, keeps the PEM pair, and serves the DER for the phone to install
// (popit-shell/docs/phone-commons.md). This follows that contract so both surfaces behave the same way.
static bool file_present(const std::string& path) {
    std::string bytes;
    return read_file(path, bytes) && !bytes.empty();
}

static std::wstring widen(const std::string& text);  // defined with the WinHTTP client below

static bool run_capture(const std::wstring& command, std::string& out) {
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    HANDLE read_end = NULL, write_end = NULL;
    if (!CreatePipe(&read_end, &write_end, &inherit, 0)) return false;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = write_end;
    start.hStdError = write_end;
    PROCESS_INFORMATION info{};
    std::wstring line = command;
    BOOL started = CreateProcessW(NULL, line.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL,
                                  &start, &info);
    CloseHandle(write_end);
    if (!started) {
        CloseHandle(read_end);
        return false;
    }
    char buffer[4096];
    DWORD got = 0;
    while (ReadFile(read_end, buffer, sizeof(buffer), &got, NULL) && got > 0) {
        out.append(buffer, got);
    }
    WaitForSingleObject(info.hProcess, 60000);
    CloseHandle(read_end);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    return true;
}

// The certificate's content identity is the family's, not a hash invented here: the devkit's own hash door
// prints blake3 for the bytes on disk, and the identity is published beside the SHA-256 the platform uses.
static std::string g_blake3 = "unavailable";

static std::string family_kit() {
    wchar_t given[MAX_PATH]{};
    DWORD length = GetEnvironmentVariableW(L"FAMILY_KIT", given, MAX_PATH);
    if (length > 0 && length < MAX_PATH && GetFileAttributesW(given) != INVALID_FILE_ATTRIBUTES) {
        return std::string(given, given + length);
    }
    return g_root + "\\..\\..\\orchestration-devkit\\target\\release\\devkit-example.exe";
}

static std::string blake3_of(const std::string& file) {
    std::string kit = family_kit();
    if (!file_present(kit)) return "unavailable";
    std::string out;
    if (!run_capture(L"\"" + widen(kit) + L"\" hash \"" + widen(file) + L"\"", out)) {
        return "unavailable";
    }
    size_t at = out.find("blake3:");
    if (at == std::string::npos) return "unavailable";
    size_t end = out.find_first_of("\r\n ", at);
    return out.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

static std::wstring openssl_path() {
    wchar_t given[MAX_PATH]{};
    DWORD given_length = GetEnvironmentVariableW(L"POPIT_OPENSSL", given, MAX_PATH);
    if (given_length > 0 && given_length < MAX_PATH &&
        GetFileAttributesW(given) != INVALID_FILE_ATTRIBUTES) {
        return std::wstring(given, given_length);
    }
    const wchar_t* candidates[] = {
        L"C:\\msys64\\ucrt64\\bin\\openssl.exe",
        L"C:\\Program Files\\Git\\usr\\bin\\openssl.exe",
        L"C:\\Program Files\\Git\\mingw64\\bin\\openssl.exe",
    };
    for (const wchar_t* candidate : candidates) {
        if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) return candidate;
    }
    wchar_t found[MAX_PATH]{};
    DWORD length = SearchPathW(NULL, L"openssl.exe", NULL, MAX_PATH, found, NULL);
    return length > 0 ? std::wstring(found, length) : std::wstring();
}

static bool run_quiet(const std::wstring& command) {
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION info{};
    std::wstring line = command;
    if (!CreateProcessW(NULL, line.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &start,
                        &info)) {
        return false;
    }
    WaitForSingleObject(info.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    return code == 0;
}

static bool pem_body(const std::string& text, std::string& der) {
    size_t begin = text.find("-----BEGIN ");
    if (begin == std::string::npos) return false;
    size_t body = text.find('\n', begin);
    size_t end = text.find("-----END ", body == std::string::npos ? begin : body);
    if (body == std::string::npos || end == std::string::npos) return false;
    std::string base64 = text.substr(body + 1, end - body - 1);
    DWORD length = 0;
    if (!CryptStringToBinaryA(base64.c_str(), static_cast<DWORD>(base64.size()),
                              CRYPT_STRING_BASE64, NULL, &length, NULL, NULL)) {
        return false;
    }
    der.resize(length);
    if (!CryptStringToBinaryA(base64.c_str(), static_cast<DWORD>(base64.size()),
                              CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(der.data()), &length,
                              NULL, NULL)) {
        return false;
    }
    der.resize(length);
    return true;
}

static PCCERT_CONTEXT load_pem_cert(const std::string& path,
                                    const CRYPT_KEY_PROV_INFO& key_info) {
    std::string text, der;
    if (!read_file(path, text) || !pem_body(text, der)) return NULL;
    PCCERT_CONTEXT certificate = CertCreateCertificateContext(
        X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(der.data()),
        static_cast<DWORD>(der.size()));
    if (!certificate) return NULL;
    if (!CertSetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, 0,
                                           const_cast<CRYPT_KEY_PROV_INFO*>(&key_info))) {
        CertFreeCertificateContext(certificate);
        return NULL;
    }
    return certificate;
}

static bool container_has_key(const wchar_t* container) {
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextW(&provider, container, NULL, PROV_RSA_FULL, 0)) return false;
    HCRYPTKEY key = 0;
    bool held = CryptGetUserKey(provider, AT_KEYEXCHANGE, &key) != 0;
    if (held) CryptDestroyKey(key);
    CryptReleaseContext(provider, 0);
    return held;
}

static bool import_private_key(const std::string& path, const wchar_t* container,
                               std::string& error) {
    std::string text, der;
    if (!read_file(path, text) || !pem_body(text, der)) {
        error = "key-read";
        return false;
    }
    std::string pkcs1;
    CRYPT_PRIVATE_KEY_INFO* info = NULL;
    DWORD info_size = 0;
    if (CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_PRIVATE_KEY_INFO,
                            reinterpret_cast<const BYTE*>(der.data()),
                            static_cast<DWORD>(der.size()), CRYPT_DECODE_ALLOC_FLAG, NULL,
                            &info, &info_size)) {
        pkcs1.assign(reinterpret_cast<char*>(info->PrivateKey.pbData), info->PrivateKey.cbData);
        LocalFree(info);
    } else {
        pkcs1 = der;
    }
    DWORD blob_size = 0;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_RSA_PRIVATE_KEY,
                             reinterpret_cast<const BYTE*>(pkcs1.data()),
                             static_cast<DWORD>(pkcs1.size()), 0, NULL, NULL, &blob_size)) {
        error = "key-decode";
        return false;
    }
    std::vector<BYTE> blob(blob_size);
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_RSA_PRIVATE_KEY,
                             reinterpret_cast<const BYTE*>(pkcs1.data()),
                             static_cast<DWORD>(pkcs1.size()), 0, NULL, blob.data(),
                             &blob_size)) {
        error = "key-decode";
        return false;
    }
    HCRYPTPROV dropped = 0;
    CryptAcquireContextW(&dropped, container, NULL, PROV_RSA_FULL, CRYPT_DELETEKEYSET);
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextW(&provider, container, NULL, PROV_RSA_FULL, CRYPT_NEWKEYSET)) {
        error = "key-container";
        return false;
    }
    HCRYPTKEY key = 0;
    bool imported = CryptImportKey(provider, blob.data(), blob_size, 0, CRYPT_EXPORTABLE, &key) != 0;
    if (imported) CryptDestroyKey(key);
    CryptReleaseContext(provider, 0);
    if (!imported) {
        error = "key-import";
        return false;
    }
    return true;
}

static PCCERT_CONTEXT make_certificate_container(bool force_new, std::string& error);
static std::wstring widen(const std::string& text);  // defined with the WinHTTP client below

// The certificate is the family's: openssl signs it, the PEM pair stays on disk, and a restart reuses it
// so the certificate the owner installed stays the same certificate.
static PCCERT_CONTEXT make_certificate(bool force_new, std::string& error) {
    const std::string cert_path =
        g_data + (g_selftest ? "\\selftest-cert.pem" : "\\basement-chat-cert.pem");
    const std::string key_file =
        g_data + (g_selftest ? "\\selftest-key.pem" : "\\basement-chat-key.pem");
    const std::string der_path = g_data + (g_selftest ? "\\selftest.der" : "\\basement-chat.der");
    const wchar_t* container = g_selftest ? L"basement-chat-selftest-key" : L"basement-chat-key";
    // A selftest certificate names loopback, never the LAN address the phone uses.
    const std::string address = g_selftest ? "127.0.0.1" : g_address;
    CRYPT_KEY_PROV_INFO key_info{};
    key_info.pwszContainerName = const_cast<LPWSTR>(container);
    key_info.dwProvType = PROV_RSA_FULL;
    key_info.dwKeySpec = AT_KEYEXCHANGE;

    if (!force_new && file_present(cert_path) && file_present(key_file)) {
        PCCERT_CONTEXT saved = load_pem_cert(cert_path, key_info);
        if (saved && certificate_has_ip(saved, address) && container_has_key(container)) {
            g_cert_note = "reused";
            save_der(saved, der_path);
            return saved;
        }
        if (saved) CertFreeCertificateContext(saved);
        g_cert_note = saved ? "saved certificate does not name " + address
                            : "saved certificate did not load";
    }

    std::wstring openssl = openssl_path();
    if (openssl.empty()) {
        g_cert_note = "openssl absent, using the Windows container";
        return make_certificate_container(force_new, error);
    }
    std::wstring command = L"\"" + openssl +
        L"\" req -x509 -newkey rsa:2048 -nodes -days 825 -subj \"/CN=" + widen(address) +
        L"\" -addext \"subjectAltName=IP:" + widen(address) +
        L",IP:127.0.0.1,DNS:localhost,DNS:basement.local\" -keyout \"" + widen(key_file) +
        L"\" -out \"" + widen(cert_path) + L"\"";
    // A stale pair must not be read as the new one if openssl fails.
    DeleteFileA(cert_path.c_str());
    DeleteFileA(key_file.c_str());
    if (!run_quiet(command)) {
        error = "openssl-refused";
        return NULL;
    }
    if (!file_present(cert_path) || !file_present(key_file)) {
        error = "openssl-wrote-nothing";
        return NULL;
    }
    if (!import_private_key(key_file, container, error)) return NULL;
    PCCERT_CONTEXT certificate = load_pem_cert(cert_path, key_info);
    if (!certificate) {
        error = "certificate-load";
        return NULL;
    }
    save_der(certificate, der_path);
    g_cert_note = "created by openssl";
    return certificate;
}

// The Windows key container path, used only when this machine has no openssl. It reads no PEM pair, so
// its certificate can change when the container key does; the banner names that in g_cert_note.
static PCCERT_CONTEXT make_certificate_container(bool force_new, std::string& error) {
    const std::string der_path = g_data + (g_selftest ? "\\selftest.der" : "\\basement-chat.der");
    const wchar_t* container = g_selftest ? L"basement-chat-selftest-key" : L"basement-chat-key";
    CRYPT_KEY_PROV_INFO key_info{};
    key_info.pwszContainerName = const_cast<LPWSTR>(container);
    key_info.dwProvType = PROV_RSA_FULL;
    key_info.dwKeySpec = AT_KEYEXCHANGE;

    if (!force_new) {
        PCCERT_CONTEXT existing = load_der(der_path, key_info);
        if (existing) {
            if (certificate_has_ip(existing, g_address)) {
                g_cert_note = "reused";
                return existing;
            }
            g_cert_note = "saved certificate does not name " + g_address;
            CertFreeCertificateContext(existing);
        }
    }

    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextW(&provider, container, NULL, PROV_RSA_FULL, 0)) {
        if (!CryptAcquireContextW(&provider, container, NULL, PROV_RSA_FULL,
                                  CRYPT_NEWKEYSET)) {
            error = "certificate-key-container";
            return NULL;
        }
    }
    HCRYPTKEY key = 0;
    if (!CryptGetUserKey(provider, AT_KEYEXCHANGE, &key)) {
        if (!CryptGenKey(provider, AT_KEYEXCHANGE, (2048 << 16) | CRYPT_EXPORTABLE, &key)) {
            CryptReleaseContext(provider, 0);
            error = "certificate-key";
            return NULL;
        }
    }

    DWORD name_length = 0;
    CertStrToNameW(X509_ASN_ENCODING, L"CN=basement-chat", CERT_X500_NAME_STR, NULL, NULL,
                   &name_length, NULL);
    std::vector<BYTE> name_bytes(name_length);
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=basement-chat", CERT_X500_NAME_STR, NULL,
                        name_bytes.data(), &name_length, NULL)) {
        CryptReleaseContext(provider, 0);
        error = "certificate-subject";
        return NULL;
    }
    CERT_NAME_BLOB subject{};
    subject.cbData = name_length;
    subject.pbData = name_bytes.data();

    // subjectAltName = IP:<the address the phone will use>
    IN_ADDR address{};
    if (InetPtonA(AF_INET, g_address.c_str(), &address) != 1) {
        address.S_un.S_un_b.s_b1 = 127;
        address.S_un.S_un_b.s_b4 = 1;
    }
    CERT_ALT_NAME_ENTRY alt_entry{};
    alt_entry.dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
    alt_entry.IPAddress.cbData = 4;
    alt_entry.IPAddress.pbData = reinterpret_cast<BYTE*>(&address);
    CERT_ALT_NAME_INFO alt_name{};
    alt_name.cAltEntry = 1;
    alt_name.rgAltEntry = &alt_entry;
    DWORD san_length = 0;
    if (!CryptEncodeObject(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2, &alt_name, NULL,
                           &san_length)) {
        CryptReleaseContext(provider, 0);
        error = "certificate-san-encode";
        return NULL;
    }
    std::vector<BYTE> san(san_length);
    if (!CryptEncodeObject(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2, &alt_name, san.data(),
                           &san_length)) {
        CryptReleaseContext(provider, 0);
        error = "certificate-san-encode";
        return NULL;
    }

    CERT_BASIC_CONSTRAINTS2_INFO constraints{};
    constraints.fCA = TRUE;
    constraints.fPathLenConstraint = FALSE;
    DWORD constraints_length = 0;
    if (!CryptEncodeObject(X509_ASN_ENCODING, szOID_BASIC_CONSTRAINTS2, &constraints, NULL,
                           &constraints_length)) {
        CryptReleaseContext(provider, 0);
        error = "certificate-basic-constraints";
        return NULL;
    }
    std::vector<BYTE> constraints_bytes(constraints_length);
    if (!CryptEncodeObject(X509_ASN_ENCODING, szOID_BASIC_CONSTRAINTS2, &constraints,
                           constraints_bytes.data(), &constraints_length)) {
        CryptReleaseContext(provider, 0);
        error = "certificate-basic-constraints";
        return NULL;
    }

    CERT_EXTENSION extensions[2]{};
    extensions[0].pszObjId = const_cast<LPSTR>(szOID_SUBJECT_ALT_NAME2);
    extensions[0].fCritical = FALSE;
    extensions[0].Value.cbData = san_length;
    extensions[0].Value.pbData = san.data();
    extensions[1].pszObjId = const_cast<LPSTR>(szOID_BASIC_CONSTRAINTS2);
    extensions[1].fCritical = TRUE;
    extensions[1].Value.cbData = constraints_length;
    extensions[1].Value.pbData = constraints_bytes.data();
    CERT_EXTENSIONS bundle{};
    bundle.cExtension = 2;
    bundle.rgExtension = extensions;

    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER stamp;
    stamp.LowPart = now.dwLowDateTime;
    stamp.HighPart = now.dwHighDateTime;
    stamp.QuadPart -= 24ull * 3600ull * 10000000ull;
    FILETIME start_file;
    start_file.dwLowDateTime = stamp.LowPart;
    start_file.dwHighDateTime = stamp.HighPart;
    SYSTEMTIME start{};
    FileTimeToSystemTime(&start_file, &start);
    stamp.QuadPart += 3650ull * 24ull * 3600ull * 10000000ull;
    FILETIME end_file;
    end_file.dwLowDateTime = stamp.LowPart;
    end_file.dwHighDateTime = stamp.HighPart;
    SYSTEMTIME end{};
    FileTimeToSystemTime(&end_file, &end);

    PCCERT_CONTEXT certificate = CertCreateSelfSignCertificate(
        0, &subject, 0, &key_info, NULL, &start, &end, &bundle);
    CryptReleaseContext(provider, 0);
    if (!certificate) {
        error = "certificate-create";
        return NULL;
    }
    save_der(certificate, der_path);
    return certificate;
}

static std::string certificate_fingerprint(PCCERT_CONTEXT certificate) {
    BYTE hash[64]{};
    DWORD length = sizeof(hash);
    if (!CertGetCertificateContextProperty(certificate, CERT_SHA256_HASH_PROP_ID, hash, &length)) {
        return "unavailable";
    }
    static const char* digits = "0123456789abcdef";
    std::string text;
    for (DWORD i = 0; i < length; ++i) {
        text.push_back(digits[hash[i] >> 4]);
        text.push_back(digits[hash[i] & 0x0f]);
    }
    return text;
}

static bool export_pem(PCCERT_CONTEXT certificate, const std::string& path) {
    DWORD text_length = 0;
    if (!CryptBinaryToStringA(certificate->pbCertEncoded, certificate->cbCertEncoded,
                              CRYPT_STRING_BASE64, NULL, &text_length)) {
        return false;
    }
    std::string text(text_length, '\0');
    if (!CryptBinaryToStringA(certificate->pbCertEncoded, certificate->cbCertEncoded,
                              CRYPT_STRING_BASE64, text.data(), &text_length)) {
        return false;
    }
    text.resize(text_length);
    while (!text.empty() && (text.back() == '\0' || text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    std::string pem = "-----BEGIN CERTIFICATE-----\r\n" + text + "\r\n-----END CERTIFICATE-----\r\n";
    return write_file(path, pem);
}

// A certificate that names this machine is issued by this server, so it is not in any platform store
// until it is put there. The server installs exactly this certificate into the current user's Root
// store: one certificate, this user, no administrator, and nothing else added or widened.
static bool trust_certificate(PCCERT_CONTEXT certificate) {
    HCERTSTORE store = CertOpenSystemStoreW(0, L"Root");
    if (!store) return false;
    BOOL added = CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_NEWER, NULL);
    DWORD result = GetLastError();
    CertCloseStore(store, 0);
    return added == TRUE || result == CRYPT_E_EXISTS || result == ERROR_ALREADY_EXISTS;
}

// ---------------------------------------------------------------- TLS plumbing

static bool send_all(SOCKET socket, const char* data, int length) {
    int sent = 0;
    while (sent < length) {
        int wrote = send(socket, data + sent, length - sent, 0);
        if (wrote <= 0) return false;
        sent += wrote;
    }
    return true;
}

static int recv_some(SOCKET socket, std::vector<char>& into) {
    char buffer[16384];
    int got = recv(socket, buffer, sizeof(buffer), 0);
    if (got <= 0) return got;
    into.insert(into.end(), buffer, buffer + got);
    return got;
}

static bool server_handshake(SOCKET socket, CtxtHandle* context, std::vector<char>& pending) {
    CredHandle credential{};
    SCHANNEL_CRED settings{};
    settings.dwVersion = SCHANNEL_CRED_VERSION;
    settings.cCreds = 1;
    settings.paCred = &g_certificate;
    settings.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    settings.dwFlags = SCH_USE_STRONG_CRYPTO;
    TimeStamp expiry{};
    if (AcquireCredentialsHandle(NULL, UNISP_NAME, SECPKG_CRED_INBOUND, NULL, &settings, NULL, NULL,
                                 &credential, &expiry) != SEC_E_OK) {
        return false;
    }

    bool first = true;
    bool held = false;
    for (int round = 0; round < 12 && !held; ++round) {
        if (pending.empty()) {
            if (recv_some(socket, pending) <= 0) break;
        }
        SecBuffer input[2]{};
        input[0].BufferType = SECBUFFER_TOKEN;
        input[0].pvBuffer = pending.data();
        input[0].cbBuffer = static_cast<DWORD>(pending.size());
        input[1].BufferType = SECBUFFER_EMPTY;
        SecBufferDesc input_desc{SECBUFFER_VERSION, 2, input};

        SecBuffer output[1]{};
        output[0].BufferType = SECBUFFER_TOKEN;
        SecBufferDesc output_desc{SECBUFFER_VERSION, 1, output};

        DWORD flags = ASC_REQ_STREAM | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_CONFIDENTIALITY |
                      ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_EXTENDED_ERROR;
        DWORD out_flags = 0;
        SECURITY_STATUS status = AcceptSecurityContext(
            &credential, first ? NULL : context, &input_desc, flags, 0, context, &output_desc,
            &out_flags, NULL);
        first = false;
        if (output[0].pvBuffer && output[0].cbBuffer) {
            send_all(socket, static_cast<char*>(output[0].pvBuffer), output[0].cbBuffer);
            FreeContextBuffer(output[0].pvBuffer);
        }
        DWORD extra = 0;
        for (auto& buffer : input) {
            if (buffer.BufferType == SECBUFFER_EXTRA) extra = buffer.cbBuffer;
        }
        if (status == SEC_E_OK) {
            pending.erase(pending.begin(), pending.end() - extra);
            held = true;
        } else if (status == SEC_E_INCOMPLETE_MESSAGE) {
            // keep collecting
        } else if (status == SEC_I_CONTINUE_NEEDED) {
            pending.erase(pending.begin(), pending.end() - extra);
        } else {
            break;
        }
    }
    FreeCredentialsHandle(&credential);
    return held;
}

static int tls_read(CtxtHandle* context, std::vector<char>& pending, std::vector<char>& plain) {
    if (pending.size() < 5) return 0;
    SecBuffer input[4]{};
    input[0].BufferType = SECBUFFER_DATA;
    input[0].pvBuffer = pending.data();
    input[0].cbBuffer = static_cast<DWORD>(pending.size());
    for (int i = 1; i < 4; ++i) input[i].BufferType = SECBUFFER_EMPTY;
    SecBufferDesc desc{SECBUFFER_VERSION, 4, input};
    SECURITY_STATUS status = DecryptMessage(context, &desc, 0, NULL);
    if (status == SEC_E_INCOMPLETE_MESSAGE) return 0;
    if (status == SEC_I_CONTEXT_EXPIRED) return -1;
    if (status != SEC_E_OK && status != SEC_I_RENEGOTIATE) return -2;
    DWORD extra = 0;
    for (auto& buffer : input) {
        if (buffer.BufferType == SECBUFFER_DATA) {
            const char* begin = static_cast<const char*>(buffer.pvBuffer);
            plain.insert(plain.end(), begin, begin + buffer.cbBuffer);
        }
        if (buffer.BufferType == SECBUFFER_EXTRA) extra = buffer.cbBuffer;
    }
    pending.erase(pending.begin(), pending.end() - extra);
    return 1;
}

static bool tls_write(SOCKET socket, CtxtHandle* context, const std::string& data,
                      const SecPkgContext_StreamSizes& sizes) {
    size_t offset = 0;
    while (offset < data.size()) {
        DWORD chunk = static_cast<DWORD>(
            (data.size() - offset) < sizes.cbMaximumMessage ? (data.size() - offset)
                                                            : sizes.cbMaximumMessage);
        std::vector<char> record(sizes.cbHeader + chunk + sizes.cbTrailer);
        memcpy(record.data() + sizes.cbHeader, data.data() + offset, chunk);
        SecBuffer buffers[4]{};
        buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
        buffers[0].pvBuffer = record.data();
        buffers[0].cbBuffer = sizes.cbHeader;
        buffers[1].BufferType = SECBUFFER_DATA;
        buffers[1].pvBuffer = record.data() + sizes.cbHeader;
        buffers[1].cbBuffer = chunk;
        buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
        buffers[2].pvBuffer = record.data() + sizes.cbHeader + chunk;
        buffers[2].cbBuffer = sizes.cbTrailer;
        buffers[3].BufferType = SECBUFFER_EMPTY;
        SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
        if (EncryptMessage(context, 0, &desc, 0) != SEC_E_OK) return false;
        DWORD total = buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer;
        if (!send_all(socket, record.data(), static_cast<int>(total))) return false;
        offset += chunk;
    }
    return true;
}

// ---------------------------------------------------------------- request handling

struct Request {
    std::string method;
    std::string path;
    std::string body;
};

struct Reply {
    int status = 200;
    std::string type = "application/json; charset=utf-8";
    std::string body;
    bool no_store = true;
    std::string extra;
};

static const char* reason_for(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

static std::string json_error(const char* code, const std::string& detail) {
    return std::string("{\"error\":\"") + code + "\",\"detail\":\"" + json_escape(detail) + "\"}";
}

static bool parse_request(const std::string& raw, Request& request) {
    size_t line_end = raw.find("\r\n");
    if (line_end == std::string::npos) return false;
    std::string first = raw.substr(0, line_end);
    size_t space = first.find(' ');
    if (space == std::string::npos) return false;
    request.method = first.substr(0, space);
    size_t second = first.find(' ', space + 1);
    if (second == std::string::npos) return false;
    request.path = first.substr(space + 1, second - space - 1);
    size_t query = request.path.find('?');
    if (query != std::string::npos) request.path = request.path.substr(0, query);
    return true;
}

static std::string history_path() { return g_data + "\\chat.jsonl"; }

static std::string key_path() { return g_secret + "\\tokenrouter.key"; }

static std::string read_key() {
    std::string key;
    if (!read_file(key_path(), key)) return "";
    return trim(key);
}

// The last rows of the conversation as JSON objects, newest last. Rows are written by this server, so a
// line is already an object of the shape the client reads.
static std::vector<std::string> history_rows(size_t limit) {
    std::string bytes;
    std::vector<std::string> rows;
    if (!read_file(history_path(), bytes)) return rows;
    size_t start = 0;
    while (start < bytes.size()) {
        size_t end = bytes.find('\n', start);
        if (end == std::string::npos) end = bytes.size();
        std::string line = trim(bytes.substr(start, end - start));
        if (!line.empty() && line.front() == '{') rows.push_back(line);
        start = end + 1;
    }
    if (rows.size() > limit) rows.erase(rows.begin(), rows.end() - limit);
    return rows;
}

// A stored turn. The assistant row carries the model that answered and the upstream request id, so the
// transcript itself is the provenance and the page can show it without trusting a server claim.
static void store_row(const char* role, const std::string& content,
                      const std::string& model = std::string(),
                      const std::string& request_id = std::string()) {
    std::string line = "{\"at\":\"" + utc_iso() + "\",\"role\":\"" + role + "\",\"content\":\"" +
                       json_escape(content) + "\"";
    if (!model.empty()) line += ",\"model\":\"" + json_escape(model) + "\"";
    if (!request_id.empty()) line += ",\"request_id\":\"" + json_escape(request_id) + "\"";
    line += "}\n";
    append_file(history_path(), line);
}

static std::wstring widen(const std::string& text) {
    if (text.empty()) return std::wstring();
    int need = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, NULL, 0);
    std::wstring out(need > 0 ? need - 1 : 0, L'\0');
    if (need > 1) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &out[0], need);
    return out;
}

// One HTTPS POST to the model. The key lives in this process and in the request header only; it is never
// logged, never returned and never written to the page.
static bool deepseek_call(const std::string& key, const std::string& request_json,
                          std::string& body, int& status, std::string& error) {
    HINTERNET session = WinHttpOpen(L"basement-chat/1",
                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { error = "winhttp-session"; return false; }
    // A free reasoning route can sit in a queue before the first byte. The receive ceiling is the one
    // that matters: at sixty seconds the answer arrived as `winhttp-receive` with no body at all.
    WinHttpSetTimeouts(session, 15000, 15000, 60000, 240000);

    HINTERNET connection = WinHttpConnect(session, widen(kUpstreamHost).c_str(),
                                          static_cast<INTERNET_PORT>(g_upstream_port), 0);
    if (!connection) {
        WinHttpCloseHandle(session);
        error = "winhttp-connect";
        return false;
    }
    HINTERNET request = WinHttpOpenRequest(connection, L"POST", widen(kUpstreamPath).c_str(),
                                          NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE);
    if (!request) {
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        error = "winhttp-request";
        return false;
    }
    // Each header is CRLF-terminated, including the last. The key was trimmed when it was read, so it
    // cannot carry a header break into this block.
    std::string headers = "Content-Type: application/json\r\nAuthorization: Bearer " + key + "\r\n";
    if (!WinHttpAddRequestHeaders(request, widen(headers).c_str(), static_cast<DWORD>(-1),
                                  WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        error = "winhttp-headers";
        return false;
    }
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            const_cast<char*>(request_json.data()),
                            static_cast<DWORD>(request_json.size()),
                            static_cast<DWORD>(request_json.size()), 0)) {
        error = "winhttp-send-" + std::to_string(GetLastError());
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return false;
    }
    if (!WinHttpReceiveResponse(request, NULL)) {
        error = "winhttp-receive-" + std::to_string(GetLastError());
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return false;
    }
    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
                        WINHTTP_NO_HEADER_INDEX);
    status = static_cast<int>(status_code);

    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        if (body.size() + available > 2 * 1024 * 1024) break;
        std::vector<char> buffer(available);
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), available, &read) || read == 0) break;
        body.append(buffer.data(), read);
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return true;
}

static std::string build_upstream_body(const std::vector<std::string>& rows,
                                       const std::string& text,
                                       const std::string& image) {
    std::string body = "{\"model\":\"" + std::string(kModel) +
                       "\",\"stream\":false,\"max_tokens\":1200,\"messages\":[";
    bool first = true;
    size_t used = 0;
    for (const std::string& row : rows) {
        std::string role, content;
        if (!json_field(row, "role", role) || !json_field(row, "content", content)) continue;
        if (role != "user" && role != "assistant") continue;
        if (content.size() > 4000) content = content.substr(content.size() - 4000);
        if (used + content.size() > 24000) break;
        used += content.size();
        if (!first) body += ",";
        first = false;
        body += "{\"role\":\"" + role + "\",\"content\":\"" + json_escape(content) + "\"}";
    }
    if (!first) body += ",";
    // A picture travels to the model as the model's own image part, not as a path it cannot open.
    if (image.empty()) {
        body += "{\"role\":\"user\",\"content\":\"" + json_escape(text) + "\"}";
    } else {
        body += "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"" +
                json_escape(text) + "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"" +
                image + "\"}}]}";
    }
    body += "]}";
    return body;
}

static Reply handle_api_chat(const Request& request) {
    Reply reply;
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
    // An attached picture arrives as a data URI so it is never a path the model cannot open. The request
    // reader caps the whole body, so the picture shares that ceiling with the text.
    std::string image;
    json_field(request.body, "image", image);
    if (!image.empty()) {
        bool ok = image.rfind("data:image/", 0) == 0 && image.size() <= 1500000;
        for (size_t i = 0; ok && i < image.size(); ++i) {
            char c = image[i];
            if (!(isalnum((unsigned char)c) || c == ':' || c == '/' || c == ';' || c == ',' ||
                  c == '+' || c == '=' || c == '-' || c == '_')) {
                ok = false;
            }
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
    std::string payload = build_upstream_body(history_rows(24), text, image);
    if (!deepseek_call(key, payload, upstream_body, upstream_status, failure)) {
        reply.status = 502;
        reply.body = json_error("model-unreachable", failure);
        return reply;
    }
    std::string content;
    size_t choices = key_position(upstream_body, "choices", 0);
    size_t message = choices == std::string::npos
                         ? std::string::npos
                         : key_position(upstream_body, "message", choices);
    size_t content_at = message == std::string::npos
                            ? std::string::npos
                            : key_position(upstream_body, "content", message);
    bool has_content = content_at != std::string::npos &&
                       read_json_string(upstream_body, content_at, content);
    if (upstream_status != 200 || !has_content) {
        std::string detail;
        json_field(upstream_body, "message", detail);
        if (detail.empty()) detail = upstream_body.substr(0, 400);
        reply.status = 502;
        reply.body = json_error("tokenrouter-refused",
                                "status " + std::to_string(upstream_status) + ": " + detail);
        return reply;
    }
    std::string model, request_id;
    json_field(upstream_body, "model", model);
    json_field(upstream_body, "id", request_id);
    if (model.empty()) model = kModel;
    store_row("user", text);
    store_row("assistant", content, model, request_id);
    reply.body = "{\"reply\":\"" + json_escape(content) + "\",\"at\":\"" + utc_iso() + "\"";
    reply.body += ",\"model\":\"" + json_escape(model) + "\"";
    if (!request_id.empty()) {
        reply.body += ",\"request_id\":\"" + json_escape(request_id) + "\"";
    }
    reply.body += "}";
    return reply;
}


static Reply route(const Request& request) {
    Reply reply;

    if (request.method == "GET" && request.path == "/health") {
        reply.body = std::string("{\"held\":true,\"schema\":\"") + kIdentitySchema +
                     "\",\"transport\":\"schannel-tls\",\"provider\":\"tokenrouter\"," +
                     "\"model\":\"" + kModel + "\",\"key\":" +
                     (read_key().empty() ? "false" : "true") + "}";
        return reply;
    }
    if (request.method == "GET" && request.path == "/identity.json") {
        std::string san = std::string("IP:") + g_address + (g_address == "127.0.0.1" ? "" : ", IP:127.0.0.1") + ", DNS:localhost, DNS:basement.local";
        reply.body = std::string("{\"schema\":\"") + kIdentitySchema + "\",\"name\":\"" + kName +
                     "\",\"origin\":\"" + g_origin +                      "\",\"fingerprint_sha256\":\"" +
                     g_fingerprint + "\",\"blake3_der\":\"" + g_blake3 +
                     "\",\"subject_alt_name\":\"" + san +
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
        if (!read_file(g_data + "\\basement-chat.der", der) || der.empty()) {
            reply.status = 404;
            reply.body = json_error("certificate-absent",
                                    "the server has not written its certificate yet");
        } else {
            reply.type = "application/x-x509-ca-cert";
            reply.no_store = false;
            reply.extra = "Content-Disposition: attachment; filename=\"basement-chat.cer\"\r\n";
            reply.body = der;
        }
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
        DeleteFileA(history_path().c_str());
        reply.body = "{\"cleared\":true}";
        return reply;
    }
    if (request.method == "POST" && request.path == "/api/chat") {
        return handle_api_chat(request);
    }

    if (request.method != "GET") {
        reply.status = 405;
        reply.body = json_error("method-not-allowed", request.method + " " + request.path);
        return reply;
    }

    // The only readable files. There is no path join here, so there is no traversal to refuse.
    struct Asset { const char* path; const char* file; const char* type; bool cache; };
    static const Asset assets[] = {
        {"/", "index.html", "text/html; charset=utf-8", false},
        {"/index.html", "index.html", "text/html; charset=utf-8", false},
        {"/app.js", "app.js", "text/javascript; charset=utf-8", true},
        {"/styles.css", "styles.css", "text/css; charset=utf-8", true},
        {"/sw.js", "sw.js", "text/javascript; charset=utf-8", false},
        {"/manifest.webmanifest", "manifest.webmanifest", "application/manifest+json", true},
        {"/icon.svg", "icon.svg", "image/svg+xml", true},
        {"/install", "install.html", "text/html; charset=utf-8", false},
        {"/install.html", "install.html", "text/html; charset=utf-8", false},
        {"/install.js", "install.js", "text/javascript; charset=utf-8", true},
        {"/controls.css", "controls.css", "text/css; charset=utf-8", true},
        {"/contour.js", "contour.js", "text/javascript; charset=utf-8", true},
        {"/contour.json", "contour.json", "application/json; charset=utf-8", true},
        {"/contour-boot.js", "contour-boot.js", "text/javascript; charset=utf-8", true},
        {"/install.css", "install.css", "text/css; charset=utf-8", true},
    };
    for (const Asset& asset : assets) {
        if (request.path != asset.path) continue;
        if (!read_file(g_web + "\\" + asset.file, reply.body)) {
            reply.status = 500;
            reply.body = json_error("asset-unreadable", std::string(asset.file) + " is not on disk");
            return reply;
        }
        reply.type = asset.type;
        reply.no_store = !asset.cache;
        // Revalidate rather than hold: a sixty-second cache served an old styles.css after a fix, and a
        // page is not a thing to guess the age of.
        if (asset.cache) reply.extra = "Cache-Control: no-cache\r\n";
        return reply;
    }
    reply.status = 404;
    reply.body = json_error("route-absent", "no such path: " + request.path);
    return reply;
}

static bool read_request(SOCKET socket, CtxtHandle* context, std::vector<char>& pending,
                         Request& request, std::string& raw) {
    SecPkgContext_StreamSizes sizes{};
    if (QueryContextAttributes(context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK) return false;

    std::string plain;
    size_t header_end = std::string::npos;
    size_t content_length = 0;
    for (int round = 0; round < 200; ++round) {
        header_end = plain.find("\r\n\r\n");
        if (header_end != std::string::npos) {
            size_t at = plain.find("Content-Length:");
            if (at == std::string::npos) at = plain.find("content-length:");
            if (at != std::string::npos) {
                content_length = strtoul(plain.c_str() + at + 15, NULL, 10);
            }
            if (plain.size() >= header_end + 4 + content_length) break;
        }
        std::vector<char> chunk;
        int read = tls_read(context, pending, chunk);
        if (read == 1) {
            plain.append(chunk.begin(), chunk.end());
            if (plain.size() > 512 * 1024) return false;
            continue;
        }
        if (read == 0) {
            if (recv_some(socket, pending) <= 0) break;
            continue;
        }
        break;
    }
    header_end = plain.find("\r\n\r\n");
    if (header_end == std::string::npos) return false;
    raw = plain;
    request.body = plain.substr(header_end + 4);
    if (content_length && request.body.size() > content_length) {
        request.body.resize(content_length);
    }
    return parse_request(plain.substr(0, header_end + 2), request);
}

static void serve_connection(SOCKET socket) {
    CtxtHandle context{};
    std::vector<char> pending;
    if (!server_handshake(socket, &context, pending)) {
        closesocket(socket);
        return;
    }
    SecPkgContext_StreamSizes sizes{};
    if (QueryContextAttributes(&context, SECPKG_ATTR_STREAM_SIZES, &sizes) == SEC_E_OK) {
        Request request;
        std::string raw;
        if (read_request(socket, &context, pending, request, raw)) {
            Reply reply = route(request);
            std::string head = "HTTP/1.1 " + std::to_string(reply.status) + " " +
                               reason_for(reply.status) + "\r\n" +
                               "Content-Type: " + reply.type + "\r\n" +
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
            tls_write(socket, &context, head, sizes);
        }
    }
    DeleteSecurityContext(&context);
    closesocket(socket);
}

struct Connection { SOCKET socket; };

static DWORD WINAPI connection_thread(LPVOID parameter) {
    Connection* connection = static_cast<Connection*>(parameter);
    SOCKET socket = connection->socket;
    delete connection;
    serve_connection(socket);
    return 0;
}

// One accept loop per listening socket: the LAN address for the phone, loopback for this desktop.
static DWORD WINAPI accept_loop(LPVOID parameter) {
    SOCKET listener = static_cast<SOCKET>(reinterpret_cast<INT_PTR>(parameter));
    for (;;) {
        SOCKET connection = accept(listener, NULL, NULL);
        if (connection == INVALID_SOCKET) continue;
        Connection* slot = new Connection{connection};
        HANDLE thread = CreateThread(NULL, 0, connection_thread, slot, 0, NULL);
        if (thread) CloseHandle(thread);
        else { closesocket(connection); delete slot; }
    }
    return 0;
}

static SOCKET make_listener(const std::string& host, int port, int& bound_port, std::string& error) {
    SOCKET listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listener == INVALID_SOCKET) { error = "listener"; return INVALID_SOCKET; }
    BOOL reuse = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    if (InetPtonA(AF_INET, host.c_str(), &address.sin_addr) != 1) {
        closesocket(listener);
        error = "bind-address-not-numeric: " + host;
        return INVALID_SOCKET;
    }
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        error = "bind " + host + ":" + std::to_string(port) + " code " +
                std::to_string(WSAGetLastError());
        closesocket(listener);
        return INVALID_SOCKET;
    }
    if (listen(listener, 16) != 0) {
        closesocket(listener);
        error = "listen";
        return INVALID_SOCKET;
    }
    int length = sizeof(address);
    getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
    bound_port = ntohs(address.sin_port);
    return listener;
}

// ---------------------------------------------------------------- selftest

struct ClientResult {
    bool held = false;
    int status = 0;
    std::string body;
    std::string error;
};

static bool client_handshake(SOCKET socket, CredHandle* credential, CtxtHandle* context,
                             std::vector<char>& pending) {
    bool first = true;
    for (int round = 0; round < 12; ++round) {
        SecBuffer input[2]{};
        input[0].BufferType = SECBUFFER_TOKEN;
        input[0].pvBuffer = pending.empty() ? NULL : pending.data();
        input[0].cbBuffer = static_cast<DWORD>(pending.size());
        input[1].BufferType = SECBUFFER_EMPTY;
        SecBufferDesc input_desc{SECBUFFER_VERSION, 2, input};
        SecBuffer output{SECBUFFER_TOKEN, NULL, 0};
        SecBufferDesc output_desc{SECBUFFER_VERSION, 1, &output};
        DWORD flags = ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION | ISC_REQ_CONFIDENTIALITY |
                      ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_ALLOCATE_MEMORY;
        DWORD out_flags = 0;
        SECURITY_STATUS status = InitializeSecurityContextA(
            credential, first ? NULL : context, const_cast<char*>("127.0.0.1"), flags, 0, 0,
            first ? NULL : &input_desc, 0, context, &output_desc, &out_flags, NULL);
        first = false;
        if (output.pvBuffer && output.cbBuffer) {
            send_all(socket, static_cast<char*>(output.pvBuffer), output.cbBuffer);
            FreeContextBuffer(output.pvBuffer);
        }
        if (status == SEC_E_OK) return true;
        if (status == SEC_I_CONTINUE_NEEDED) {
            pending.clear();
            if (recv_some(socket, pending) <= 0) return false;
            continue;
        }
        if (status == SEC_E_INCOMPLETE_MESSAGE) {
            if (recv_some(socket, pending) <= 0) return false;
            continue;
        }
        return false;
    }
    return false;
}

static ClientResult client_request(int port, const std::string& method, const std::string& path,
                                   const std::string& body) {
    ClientResult result;
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, 0);
    if (socket == INVALID_SOCKET) { result.error = "socket"; return result; }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    InetPtonA(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        closesocket(socket);
        result.error = "connect";
        return result;
    }
    CredHandle credential{};
    SCHANNEL_CRED settings{};
    settings.dwVersion = SCHANNEL_CRED_VERSION;
    settings.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    settings.dwFlags = SCH_USE_STRONG_CRYPTO;
    TimeStamp expiry{};
    if (AcquireCredentialsHandle(NULL, UNISP_NAME, SECPKG_CRED_OUTBOUND, NULL, &settings, NULL, NULL,
                                 &credential, &expiry) != SEC_E_OK) {
        closesocket(socket);
        result.error = "client-credential";
        return result;
    }
    CtxtHandle context{};
    std::vector<char> pending;
    if (!client_handshake(socket, &credential, &context, pending)) {
        FreeCredentialsHandle(&credential);
        closesocket(socket);
        result.error = "handshake";
        return result;
    }
    pending.clear();
    SecPkgContext_StreamSizes sizes{};
    if (QueryContextAttributes(&context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK) {
        DeleteSecurityContext(&context);
        FreeCredentialsHandle(&credential);
        closesocket(socket);
        result.error = "stream-sizes";
        return result;
    }
    std::string request = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" +
                          "Content-Type: application/json\r\nConnection: close\r\n" +
                          "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    if (!tls_write(socket, &context, request, sizes)) {
        DeleteSecurityContext(&context);
        FreeCredentialsHandle(&credential);
        closesocket(socket);
        result.error = "write";
        return result;
    }
    std::string response;
    for (int round = 0; round < 200; ++round) {
        std::vector<char> chunk;
        int read = tls_read(&context, pending, chunk);
        if (read == 1) {
            response.append(chunk.begin(), chunk.end());
            continue;
        }
        if (read == 0) {
            if (recv_some(socket, pending) <= 0) break;
            continue;
        }
        break;
    }
    DeleteSecurityContext(&context);
    FreeCredentialsHandle(&credential);
    closesocket(socket);
    size_t line_end = response.find("\r\n");
    if (line_end != std::string::npos && response.rfind("HTTP/1.1 ", 0) == 0) {
        result.status = atoi(response.c_str() + 9);
        size_t body_at = response.find("\r\n\r\n");
        if (body_at != std::string::npos) result.body = response.substr(body_at + 4);
        result.held = true;
    } else {
        result.error = "no-http-response";
    }
    return result;
}

struct AcceptArgs { SOCKET listener; int count; };

static DWORD WINAPI accept_thread(LPVOID parameter) {
    AcceptArgs* args = static_cast<AcceptArgs*>(parameter);
    for (int i = 0; i < args->count; ++i) {
        SOCKET connection = accept(args->listener, NULL, NULL);
        if (connection == INVALID_SOCKET) break;
        Connection* slot = new Connection{connection};
        HANDLE thread = CreateThread(NULL, 0, connection_thread, slot, 0, NULL);
        if (thread) CloseHandle(thread);
        else { closesocket(connection); delete slot; }
    }
    return 0;
}

static int run_selftest() {
    struct Row { bool held; std::string check; std::string detail; };
    std::vector<Row> rows;
    auto add = [&rows](bool held, const char* check, const std::string& detail) {
        rows.push_back(Row{held, check, detail});
    };

    g_selftest = true;
    _mkdir("data");
    std::string error;
    g_certificate = make_certificate(false, error);
    if (!g_certificate) {
        printf("REFUSED certificate %s\n", error.c_str());
        return 1;
    }
    g_fingerprint = certificate_fingerprint(g_certificate);
    add(g_fingerprint.size() == 64, "certificate-sha256",
        "fingerprint " + g_fingerprint.substr(0, 16) + "...");
    // The selftest certificate is made for 127.0.0.1 and must not overwrite the one the phone installs.
    bool exported = export_pem(g_certificate, g_data + "\\selftest-cert.pem");
    add(exported, "certificate-pem", exported ? "data\\selftest-cert.pem" : "export refused");

    // The SAN is the reason a phone accepts the name after trusting the certificate. It is read back
    // from the certificate rather than remembered from the code that made it.
    bool san = certificate_has_ip(g_certificate, g_address);
    add(san, "certificate-san",
        san ? "subjectAltName names " + g_address : "subjectAltName absent for " + g_address);

    int port = 0;
    SOCKET listener = make_listener("127.0.0.1", 0, port, error);
    if (listener == INVALID_SOCKET) {
        printf("REFUSED %s\n", error.c_str());
        return 1;
    }
    AcceptArgs args{listener, 8};
    HANDLE thread = CreateThread(NULL, 0, accept_thread, &args, 0, NULL);
    Sleep(120);

    ClientResult index = client_request(port, "GET", "/", "");
    add(index.held && index.status == 200 &&
            index.body.find("Basement Chat") != std::string::npos,
        "tls-index", "status " + std::to_string(index.status) + " bytes " +
                         std::to_string(index.body.size()));

    ClientResult missing = client_request(port, "GET", "/no-such-route", "");
    add(missing.held && missing.status == 404, "route-absent",
        "status " + std::to_string(missing.status));

    // No route joins a path, so the traversal is answered by the same 404 as any unknown path. The row
    // checks the refusal code rather than the word "deepseek", which the 404 detail itself carries.
    ClientResult traversal = client_request(port, "GET", "/../secret/deepseek.key", "");
    add(traversal.held && traversal.status == 404 &&
            traversal.body.find("route-absent") != std::string::npos &&
            traversal.body.find("BEGIN") == std::string::npos,
        "traversal-absent", "status " + std::to_string(traversal.status));

    // The model route is named in the binary, and an unreachable gateway is measured against a closed
    // port rather than assumed. Neither row reads or prints the key.
    add(std::string(kModel).size() > 0, "model-configured",
        std::string(kModel) + " via " + kUpstreamHost);
    {
        int saved_port = g_upstream_port;
        g_upstream_port = 9;
        std::string body, failure;
        int status = 0;
        bool reached = deepseek_call("selftest-not-a-key", "{}", body, status, failure);
        g_upstream_port = saved_port;
        add(!reached && failure.rfind("winhttp", 0) == 0, "model-unreachable",
            failure.empty() ? "a closed port answered" : failure);
    }

    ClientResult identity = client_request(port, "GET", "/identity.json", "");
    add(identity.held && identity.status == 200 &&
            identity.body.find(g_fingerprint) != std::string::npos,
        "identity-fingerprint", "status " + std::to_string(identity.status));

    ClientResult empty = client_request(port, "POST", "/api/chat", "{}");
    add(empty.held && empty.status == 400 &&
            empty.body.find("text-absent") != std::string::npos,
        "text-absent", "status " + std::to_string(empty.status));

    // A plain request on the TLS port gets no HTTP response at all: the handshake refuses it.
    {
        SOCKET plain = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<unsigned short>(port));
        InetPtonA(AF_INET, "127.0.0.1", &address.sin_addr);
        bool refused = false;
        DWORD timeout = 2000;
        setsockopt(plain, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout),
                   sizeof(timeout));
        if (connect(plain, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
            const char* request = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
            send(plain, request, static_cast<int>(strlen(request)), 0);
            char buffer[256];
            int got = recv(plain, buffer, sizeof(buffer), 0);
            refused = got <= 0 || std::string(buffer, got).find("HTTP/1.1") == std::string::npos;
        }
        closesocket(plain);
        add(refused, "plain-http-refused", refused ? "no HTTP answer on the TLS port"
                                                    : "a plain request was answered");
    }

    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    closesocket(listener);

    int refused = 0;
    for (const Row& row : rows) {
        printf("%-9s %-26s %s\n", row.held ? "held" : "REFUSED", row.check.c_str(),
               row.detail.c_str());
        if (!row.held) ++refused;
    }
    printf("\n%zu/%zu held%s\n", rows.size() - refused, rows.size(),
           refused ? ", REFUSED" : "");
    return refused ? 1 : 0;
}

// ---------------------------------------------------------------- entry

static std::string exe_directory() {
    char path[MAX_PATH]{};
    GetModuleFileNameA(NULL, path, MAX_PATH);
    std::string text = path;
    size_t slash = text.find_last_of("\\/");
    return slash == std::string::npos ? "." : text.substr(0, slash);
}

static bool create_directory(const std::string& path) {
    if (CreateDirectoryA(path.c_str(), NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_root = exe_directory();
    g_web = g_root + "\\web";
    g_data = g_root + "\\data";
    g_secret = g_root + "\\secret";

    std::string host = "127.0.0.1";
    int port = 8443;
    bool new_cert = false;
    bool selftest = false;
    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) arguments.push_back(argv[i]);
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] == "--host" && i + 1 < arguments.size()) host = arguments[++i];
        else if (arguments[i] == "--port" && i + 1 < arguments.size()) port = atoi(arguments[++i].c_str());
        else if (arguments[i] == "--new-cert") new_cert = true;
        else if (arguments[i] == "selftest") selftest = true;
        else if (arguments[i] == "--help") {
            printf("usage: basement-chat [--host <ipv4>] [--port <n>] [--new-cert] | selftest\n");
            return 0;
        }
    }

    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) {
        printf("REFUSED winsock\n");
        return 2;
    }
    create_directory(g_data);
    create_directory(g_secret);
    g_address = host;
    g_origin = "https://" + host + ":" + std::to_string(port);

    std::string error;
    g_certificate = make_certificate(new_cert, error);
    if (!g_certificate) {
        printf("REFUSED %s\n", error.c_str());
        return 2;
    }
    g_fingerprint = certificate_fingerprint(g_certificate);
    // The selftest certificate must never be written over the LAN certificate: doing that made the
    // next start mint a new certificate, which silently invalidated the one the owner had installed.
    export_pem(g_certificate,
               g_data + (selftest ? "\\selftest-cert.pem" : "\\basement-chat-cert.pem"));

    if (selftest) return run_selftest();

    bool trusted = trust_certificate(g_certificate);

    g_cert_file = g_data + "\\basement-chat.cer";
    std::string der_bytes;
    if (read_file(g_data + "\\basement-chat.der", der_bytes) && !der_bytes.empty()) {
        write_file(g_cert_file, der_bytes);
    }

    int bound = port;
    SOCKET listener = make_listener(host, port, bound, error);
    if (listener == INVALID_SOCKET) {
        printf("REFUSED %s\n", error.c_str());
        return 2;
    }
    printf("%s ready\n", kName);
    printf("origin https://%s:%d\n", host.c_str(), bound);
    printf("cert   %s\\basement-chat-cert.pem (%s)\n", g_data.c_str(), g_cert_note.c_str());
    printf("sha256 %s\n", g_fingerprint.c_str());
    // Computed by the devkit's hash door, printed so the record and the page carry the same identity.
    g_blake3 = blake3_of(g_data + "\\basement-chat.der");
    printf("blake3 %s\n", g_blake3.c_str());
    printf("trust  %s\n", trusted ? "installed in the current-user Root store"
                                  : "refused by the current-user Root store");
    printf("model  %s via %s\n", kModel, kUpstreamHost);
    printf("key    %s (%s)\n", key_path().c_str(), read_key().empty() ? "absent" : "present");
    printf("data   %s\n", history_path().c_str());
    printf("file   %s\n", g_cert_file.c_str());
    printf("press Ctrl+C to stop\n");
    fflush(stdout);

    // The certificate names 127.0.0.1 as well as the LAN address, so the server answers on both. A
    // certificate that promises an address the server refuses is a false claim, and the desktop preview
    // reaches the app on loopback while the phone reaches it on the LAN address.
    if (host != "127.0.0.1") {
        int loop_port = port;
        SOCKET loopback = make_listener("127.0.0.1", port, loop_port, error);
        if (loopback != INVALID_SOCKET) {
            printf("loop   https://127.0.0.1:%d\n", loop_port);
            HANDLE thread = CreateThread(NULL, 0, accept_loop,
                                         reinterpret_cast<LPVOID>(static_cast<INT_PTR>(loopback)), 0, NULL);
            if (thread) CloseHandle(thread);
        } else {
            printf("REFUSED loopback %s\n", error.c_str());
        }
    }
    accept_loop(reinterpret_cast<LPVOID>(static_cast<INT_PTR>(listener)));
    return 0;
}
