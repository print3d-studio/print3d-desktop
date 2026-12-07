#include "PrintedK2Video.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <boost/system/error_code.hpp>

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

namespace Slic3r {

namespace asio = boost::asio;
using tcp      = asio::ip::tcp;
using Bytes    = std::vector<unsigned char>;
using Clock    = std::chrono::steady_clock;
using Error    = boost::system::error_code;

namespace {

const char* const UNREACHED = "Can't reach the printer's camera.";
const char* const SILENT    = "The camera did not answer.";
const char* const DROPPED   = "The camera connection dropped.";

struct Free
{
    void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
    void operator()(EVP_PKEY_CTX* p) const { EVP_PKEY_CTX_free(p); }
    void operator()(X509* p) const { X509_free(p); }
    void operator()(SSL_CTX* p) const { SSL_CTX_free(p); }
    void operator()(SSL* p) const { SSL_free(p); }
    void operator()(EVP_CIPHER_CTX* p) const { EVP_CIPHER_CTX_free(p); }
};
template<class T> using Owned = std::unique_ptr<T, Free>;

std::string letters(size_t n)
{
    static const char a[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string       s(n, 'a');
    Bytes             r(n);
    RAND_bytes(r.data(), static_cast<int>(n));
    for (size_t i = 0; i < n; ++i)
        s[i] = a[r[i] % 62];
    return s;
}

std::string base64(const std::string& s)
{
    Bytes     out(4 * ((s.size() + 2) / 3) + 1);
    const int n = EVP_EncodeBlock(out.data(), reinterpret_cast<const unsigned char*>(s.data()), static_cast<int>(s.size()));
    return std::string(reinterpret_cast<const char*>(out.data()), n > 0 ? n : 0);
}

std::string unbase64(std::string s)
{
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n' || c == ' ' || c == '"'; }), s.end());
    if (s.empty() || s.size() % 4 != 0)
        return {};
    Bytes     out(s.size() / 4 * 3 + 1);
    const int n = EVP_DecodeBlock(out.data(), reinterpret_cast<const unsigned char*>(s.data()), static_cast<int>(s.size()));
    return n < 0 ? std::string() : std::string(reinterpret_cast<const char*>(out.data()), n);
}

// The text of "sdp" in the printer's small JSON answer.
std::string sdp_of(const std::string& j)
{
    size_t at = j.find("\"sdp\"");
    if (at == std::string::npos || (at = j.find(':', at)) == std::string::npos || (at = j.find('"', at)) == std::string::npos)
        return {};
    std::string out;
    for (++at; at < j.size() && j[at] != '"'; ++at) {
        if (j[at] != '\\') {
            out += j[at];
            continue;
        }
        if (++at >= j.size())
            break;
        out += j[at] == 'n' ? '\n' : j[at] == 'r' ? '\r' : j[at] == 't' ? '\t' : j[at];
    }
    return out;
}

// What follows `key` on its line.
std::string line_of(const std::string& sdp, const std::string& key)
{
    const size_t at = sdp.find(key);
    if (at == std::string::npos)
        return {};
    const size_t from = at + key.size(), end = sdp.find_first_of("\r\n", from);
    return sdp.substr(from, end == std::string::npos ? std::string::npos : end - from);
}

std::string fingerprint(X509* cert)
{
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int  n = 0;
    if (cert == nullptr || X509_digest(cert, EVP_sha256(), md, &n) != 1)
        return {};
    std::string out;
    char        b[4];
    for (unsigned int i = 0; i < n; ++i) {
        std::snprintf(b, sizeof(b), i ? ":%02X" : "%02X", md[i]);
        out += b;
    }
    return out;
}

void put16(Bytes& b, unsigned v) { b.push_back(static_cast<unsigned char>(v >> 8)); b.push_back(static_cast<unsigned char>(v)); }
void put32(Bytes& b, uint32_t v) { put16(b, v >> 16); put16(b, v & 0xFFFF); }

// ---- STUN: "are you there", both ways ----
void attribute(Bytes& m, unsigned type, const unsigned char* v, size_t n)
{
    put16(m, type);
    put16(m, static_cast<unsigned>(n));
    if (n > 0)
        m.insert(m.end(), v, v + n);
    while (m.size() % 4 != 0)
        m.push_back(0);
}
void set_length(Bytes& m, size_t n)
{
    m[2] = static_cast<unsigned char>(n >> 8);
    m[3] = static_cast<unsigned char>(n);
}
void sign(Bytes& m, const std::string& key)
{
    set_length(m, m.size() - 20 + 24);
    unsigned char h[EVP_MAX_MD_SIZE];
    unsigned int  n = 0;
    HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), m.data(), m.size(), h, &n);
    attribute(m, 0x0008, h, 20);
    set_length(m, m.size() - 20 + 8);
    uint32_t c = 0xFFFFFFFFu;
    for (const unsigned char b : m) {
        c ^= b;
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    Bytes f;
    put32(f, ~c ^ 0x5354554Eu);
    attribute(m, 0x8028, f.data(), 4);
}

int accept_any(X509_STORE_CTX*, void*) { return 1; } // checked against the answer's fingerprint instead

} // namespace

class PrintedK2Video::Impl
{
public:
    Impl(std::string host, Hooks hooks) : m_host(std::move(host)), m_hooks(std::move(hooks)) {}

    void stop()
    {
        std::lock_guard<std::mutex> lock(m_call); // waits for a hook that is running
        m_stop = true;
    }

    void run()
    {
        std::string why;
        try {
            why = receive();
        } catch (const std::exception&) {
            why = DROPPED;
        }
        std::lock_guard<std::mutex> lock(m_call);
        if (!m_stop && m_hooks.ended)
            m_hooks.ended(why);
        m_stop = true;
    }

private:
    // Runs what was asked of m_io until `done`, for at most so many seconds. Checks for stop() in between.
    bool until(const bool& done, double seconds)
    {
        const auto end = Clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
        while (!done && !m_stop && Clock::now() < end) {
            m_io.restart();
            m_io.run_one_for(std::chrono::milliseconds(100));
        }
        return done;
    }

    bool connect(tcp::socket& s, unsigned short port, double seconds)
    {
        Error ec;
        auto  there = asio::ip::make_address(m_host, ec);
        if (ec) { // a name, not an address
            const auto found = tcp::resolver(m_io).resolve(m_host, "", ec);
            if (ec || found.empty())
                return false;
            there = found.begin()->endpoint().address();
        }
        auto done = std::make_shared<bool>(false), good = std::make_shared<bool>(false);
        s.async_connect({there, port}, [done, good](const Error& e) { *good = !e; *done = true; });
        if (!until(*done, seconds) || !*good) {
            s.close(ec);
            return false;
        }
        s.set_option(tcp::no_delay(true), ec);
        return true;
    }

    // One question to the printer on port 8000: our offer in, its answer out.
    std::string ask(const std::string& offer, std::string& mine)
    {
        tcp::socket s(m_io);
        if (!connect(s, 8000, 5))
            return {};
        Error ec;
        mine = s.local_endpoint(ec).address().to_string();
        std::string o = offer;
        const size_t at = o.find("@ME@");
        if (at != std::string::npos)
            o.replace(at, 4, mine);
        std::string j = "{\"type\":\"offer\",\"sdp\":\"";
        for (const char c : o)
            j += c == '\r' ? std::string("\\r") : c == '\n' ? std::string("\\n") : std::string(1, c);
        const std::string body = base64(j + "\"}");
        asio::write(s, asio::buffer("POST /call/webrtc_local HTTP/1.1\r\nHost: " + m_host + ":8000\r\nContent-Type: text/plain\r\nContent-Length: " +
                                    std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body), ec);
        std::string got;
        auto        chunk = std::make_shared<std::array<char, 8192>>();
        const auto  end   = Clock::now() + std::chrono::seconds(12); // the K2 can be slow to answer the first time
        for (;;) {
            auto done = std::make_shared<bool>(false);
            auto n    = std::make_shared<size_t>(0);
            s.async_read_some(asio::buffer(*chunk), [done, n, chunk](const Error&, size_t k) { *n = k; *done = true; });
            if (!until(*done, std::chrono::duration<double>(end - Clock::now()).count()))
                break;
            if (*n == 0)
                break;
            got.append(chunk->data(), *n);
            const size_t head = got.find("\r\n\r\n");
            if (head != std::string::npos) {
                std::string low = got.substr(0, head);
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                const size_t cl = low.find("content-length:");
                if (cl != std::string::npos && got.size() >= head + 4 + static_cast<size_t>(std::max(0, std::atoi(low.c_str() + cl + 15))))
                    break;
            }
            if (got.size() > 200000)
                break;
        }
        s.close(ec);
        const size_t head = got.find("\r\n\r\n");
        return head == std::string::npos ? std::string() : sdp_of(unbase64(got.substr(head + 4)));
    }

    bool send(const unsigned char* p, size_t n)
    {
        Bytes m;
        m.reserve(n + 2);
        put16(m, static_cast<unsigned>(n)); // over TCP each message has its length in front (RFC 4571)
        m.insert(m.end(), p, p + n);
        Error ec;
        asio::write(*m_sock, asio::buffer(m), ec);
        return !ec;
    }

    bool check_in()
    {
        Bytes m;
        put16(m, 0x0001);
        put16(m, 0);
        put32(m, 0x2112A442u);
        m.resize(20);
        RAND_bytes(m.data() + 8, 12);
        const std::string user = m_their_name + ":" + m_name;
        attribute(m, 0x0006, reinterpret_cast<const unsigned char*>(user.data()), user.size());
        unsigned char tie[8];
        RAND_bytes(tie, 8);
        attribute(m, 0x802A, tie, 8);
        attribute(m, 0x0025, nullptr, 0);
        Bytes pr;
        put32(pr, 1518280447u);
        attribute(m, 0x0024, pr.data(), 4);
        sign(m, m_their_word);
        return send(m.data(), m.size());
    }

    bool answer_check(const unsigned char* p)
    {
        Bytes m;
        put16(m, 0x0101);
        put16(m, 0);
        m.insert(m.end(), p + 4, p + 20);
        Error      ec;
        const auto from = m_sock->remote_endpoint(ec);
        Bytes      x    = {0, 1};
        put16(x, from.port() ^ 0x2112u);
        put32(x, (from.address().is_v4() ? static_cast<uint32_t>(from.address().to_v4().to_uint()) : 0u) ^ 0x2112A442u);
        attribute(m, 0x0020, x.data(), x.size());
        sign(m, m_word);
        return send(m.data(), m.size());
    }

    bool make_identity()
    {
        EVP_PKEY*           key = nullptr;
        Owned<EVP_PKEY_CTX> c(EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr));
        if (!c || EVP_PKEY_keygen_init(c.get()) <= 0 || EVP_PKEY_CTX_set_ec_paramgen_curve_nid(c.get(), NID_X9_62_prime256v1) <= 0 ||
            EVP_PKEY_keygen(c.get(), &key) <= 0)
            return false;
        m_key.reset(key);
        m_cert.reset(X509_new());
        X509_set_version(m_cert.get(), 2);
        ASN1_INTEGER_set(X509_get_serialNumber(m_cert.get()), 1);
        X509_gmtime_adj(X509_getm_notBefore(m_cert.get()), -86400);
        X509_gmtime_adj(X509_getm_notAfter(m_cert.get()), 86400L * 30);
        X509_set_pubkey(m_cert.get(), key);
        X509_NAME* name = X509_get_subject_name(m_cert.get());
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("print3d"), -1, -1, 0);
        X509_set_issuer_name(m_cert.get(), name);
        return X509_sign(m_cert.get(), key, EVP_sha256()) > 0;
    }

    // ---- SRTP, receiving (AES128_CM_HMAC_SHA1_80) ----
    void aes(const unsigned char* key, const unsigned char* iv, unsigned char* buf, size_t n)
    {
        int out = 0;
        EVP_EncryptInit_ex(m_aes.get(), EVP_aes_128_ctr(), nullptr, key, iv);
        EVP_EncryptUpdate(m_aes.get(), buf, &out, buf, static_cast<int>(n));
    }
    void derive(const unsigned char* key, const unsigned char* salt, unsigned char label, unsigned char* out, size_t n)
    {
        unsigned char iv[16] = {0};
        std::memcpy(iv, salt, 14);
        iv[7] ^= label;
        std::memset(out, 0, n);
        aes(key, iv, out, n);
    }
    // Decrypts in place; false when it is not from the printer. `n` becomes the packet's length without its seal.
    bool open(unsigned char* p, size_t& n)
    {
        if (n < 22)
            return false;
        size_t head = 12 + 4 * static_cast<size_t>(p[0] & 0x0F);
        if (p[0] & 0x10) {
            if (n < head + 4)
                return false;
            head += 4 + 4 * ((static_cast<size_t>(p[head + 2]) << 8) | p[head + 3]);
        }
        const size_t end = n - 10;
        if (end < head)
            return false;
        const unsigned seq  = (static_cast<unsigned>(p[2]) << 8) | p[3];
        uint32_t       turn = m_turns; // how often the 16-bit count has gone round
        if (m_any) {
            if (m_last_seq < 32768) {
                if (static_cast<int>(seq) - static_cast<int>(m_last_seq) > 32768 && turn > 0)
                    --turn;
            } else if (static_cast<int>(m_last_seq) - 32768 > static_cast<int>(seq))
                ++turn;
        }
        Bytes t;
        put32(t, turn);
        m_seal.assign(p, p + end);
        m_seal.insert(m_seal.end(), t.begin(), t.end());
        unsigned char h[EVP_MAX_MD_SIZE];
        unsigned int  hn = 0;
        HMAC(EVP_sha1(), m_auth, 20, m_seal.data(), m_seal.size(), h, &hn);
        if (CRYPTO_memcmp(h, p + end, 10) != 0)
            return false;
        unsigned char iv[16] = {0};
        std::memcpy(iv, m_salt, 14);
        for (int i = 0; i < 4; ++i)
            iv[4 + i] ^= p[8 + i];
        const uint64_t index = (static_cast<uint64_t>(turn) << 16) | seq;
        for (int i = 0; i < 6; ++i)
            iv[8 + i] ^= static_cast<unsigned char>(index >> (40 - 8 * i));
        aes(m_enc, iv, p + head, end - head);
        if (!m_any || turn > m_turns || (turn == m_turns && seq > m_last_seq)) {
            m_turns    = turn;
            m_last_seq = seq;
        }
        m_any = true;
        n     = end;
        return true;
    }

    std::string receive()
    {
        m_aes.reset(EVP_CIPHER_CTX_new());
        m_name = letters(8);
        m_word = letters(24);
        if (!m_aes || !make_identity())
            return UNREACHED;

        // ---- the question ----
        std::string       me;
        const std::string answer = ask("v=0\r\no=- 4611731400430051336 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0\r\na=msid-semantic: WMS\r\n"
                                       "m=video 9 UDP/TLS/RTP/SAVPF 96\r\nc=IN IP4 0.0.0.0\r\na=rtcp:9 IN IP4 0.0.0.0\r\n"
                                       "a=candidate:1 1 tcp 1518280447 @ME@ 9 typ host tcptype active generation 0\r\n"
                                       "a=ice-ufrag:" + m_name + "\r\na=ice-pwd:" + m_word + "\r\na=ice-options:trickle\r\na=fingerprint:sha-256 " + fingerprint(m_cert.get()) +
                                       "\r\na=setup:actpass\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\na=rtpmap:96 H264/90000\r\na=rtcp-fb:96 nack\r\na=rtcp-fb:96 nack pli\r\n"
                                       "a=fmtp:96 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n", me);
        if (m_stop)
            return {};
        if (answer.empty())
            return me.empty() ? UNREACHED : SILENT;
        m_their_name = line_of(answer, "a=ice-ufrag:");
        m_their_word = line_of(answer, "a=ice-pwd:");
        std::string print = line_of(answer, "a=fingerprint:sha-256 ");
        std::transform(print.begin(), print.end(), print.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        int    port = 0;
        size_t at   = 0;
        while (port == 0 && (at = answer.find("a=candidate:", at)) != std::string::npos) {
            const size_t      eol = answer.find_first_of("\r\n", at);
            const std::string l   = answer.substr(at, eol == std::string::npos ? std::string::npos : eol - at);
            char              proto[8] = {0}, ip[64] = {0};
            int               p = 0;
            if (std::sscanf(l.c_str(), "a=candidate:%*s %*d %7s %*u %63s %d", proto, ip, &p) == 3 && (proto[0] == 'T' || proto[0] == 't') &&
                l.find("tcptype passive") != std::string::npos && p > 0 && p < 65536)
                port = p;
            at += 12;
        }
        if (port == 0 || m_their_name.empty() || m_their_word.empty() || print.empty())
            return "This printer's camera sends its video in a way PRINT3D can't show yet.";

        // ---- the line ----
        m_sock = std::make_unique<tcp::socket>(m_io);
        if (!connect(*m_sock, static_cast<unsigned short>(port), 5))
            return m_stop ? std::string() : std::string(UNREACHED);
        Owned<SSL_CTX> ctx(SSL_CTX_new(DTLS_client_method()));
        if (!ctx || SSL_CTX_use_certificate(ctx.get(), m_cert.get()) != 1 || SSL_CTX_use_PrivateKey(ctx.get(), m_key.get()) != 1 ||
            SSL_CTX_set_tlsext_use_srtp(ctx.get(), "SRTP_AES128_CM_SHA1_80") != 0)
            return UNREACHED;
        SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_cert_verify_callback(ctx.get(), accept_any, nullptr);
        Owned<SSL> ssl(SSL_new(ctx.get()));
        BIO *      in = BIO_new(BIO_s_mem()), *out = BIO_new(BIO_s_mem());
        BIO_set_mem_eof_return(in, -1);
        BIO_set_mem_eof_return(out, -1);
        SSL_set_bio(ssl.get(), in, out);
        SSL_set_options(ssl.get(), SSL_OP_NO_QUERY_MTU);
        SSL_set_mtu(ssl.get(), 1200);
        SSL_set_connect_state(ssl.get());

        bool       there = false, safe = false, reading = false;
        Bytes      buf;
        auto       chunk = std::make_shared<std::array<unsigned char, 65536>>();
        auto       got   = std::make_shared<long>(0); // what the last read brought: bytes, -1 for an error, 0 for nothing yet
        const auto began = Clock::now();
        auto       last_check = began - std::chrono::hours(1), last_packet = began;
        std::string flight; // DTLS messages waiting in `out` come back as one run of bytes: each record is sent on its own
        while (!m_stop) {
            const auto now = Clock::now();
            if (now - last_check > std::chrono::milliseconds(there ? 2000 : 250)) {
                last_check = now;
                if (!check_in())
                    return DROPPED;
            }
            if (there && !safe) {
                SSL_do_handshake(ssl.get());
                DTLSv1_handle_timeout(ssl.get());
                if (SSL_is_init_finished(ssl.get())) {
                    X509*             cert = SSL_get_peer_certificate(ssl.get());
                    const std::string seen = fingerprint(cert);
                    if (cert != nullptr)
                        X509_free(cert);
                    unsigned char km[60];
                    if (seen != print || SSL_get_selected_srtp_profile(ssl.get()) == nullptr ||
                        SSL_export_keying_material(ssl.get(), km, sizeof(km), "EXTRACTOR-dtls_srtp", 19, nullptr, 0, 0) != 1)
                        return "The camera's identity did not match. Try again.";
                    derive(km + 16, km + 46, 0, m_enc, 16); // the printer's key and salt: it is the one sending
                    derive(km + 16, km + 46, 1, m_auth, 20);
                    derive(km + 16, km + 46, 2, m_salt, 14);
                    safe = true;
                }
            }
            for (int n; (n = static_cast<int>(BIO_ctrl_pending(out))) > 0;) {
                std::string more(n, '\0');
                const int   r = BIO_read(out, &more[0], n);
                if (r <= 0)
                    break;
                flight.append(more, 0, r);
            }
            while (flight.size() >= 13) {
                const size_t n = 13 + ((static_cast<size_t>(static_cast<unsigned char>(flight[11])) << 8) | static_cast<unsigned char>(flight[12]));
                if (flight.size() < n)
                    break;
                if (!send(reinterpret_cast<const unsigned char*>(flight.data()), n))
                    return DROPPED;
                flight.erase(0, n);
            }
            if (!reading) {
                reading = true;
                *got    = 0;
                m_sock->async_read_some(asio::buffer(*chunk), [got, chunk](const Error& e, size_t n) { *got = e || n == 0 ? -1 : static_cast<long>(n); });
            }
            m_io.restart();
            m_io.run_one_for(std::chrono::milliseconds(50));
            if (*got < 0)
                return DROPPED;
            if (*got > 0) {
                buf.insert(buf.end(), chunk->begin(), chunk->begin() + *got);
                reading = false;
                size_t o = 0;
                while (buf.size() - o >= 2) {
                    const size_t n = (static_cast<size_t>(buf[o]) << 8) | buf[o + 1];
                    if (buf.size() - o < 2 + n)
                        break;
                    unsigned char* p = buf.data() + o + 2;
                    o += 2 + n;
                    if (n == 0)
                        continue;
                    if (p[0] < 4 && n >= 20) {
                        const unsigned type = (static_cast<unsigned>(p[0]) << 8) | p[1];
                        if (type == 0x0001 && !answer_check(p))
                            return DROPPED;
                        if (type == 0x0101)
                            there = true;
                    } else if (p[0] >= 20 && p[0] < 64) {
                        BIO_write(in, p, static_cast<int>(n));
                        if (safe) {
                            unsigned char junk[2048];
                            if (SSL_read(ssl.get(), junk, sizeof(junk)) <= 0 && (SSL_get_shutdown(ssl.get()) & SSL_RECEIVED_SHUTDOWN) != 0)
                                return DROPPED;
                        } else
                            SSL_do_handshake(ssl.get());
                    } else if (p[0] >= 128 && p[0] < 192 && safe) {
                        const unsigned kind = p[1] & 0x7F;
                        size_t         len  = n;
                        if ((kind >= 64 && kind <= 95) || !open(p, len)) // reports about the video, and anything not sealed by the printer
                            continue;
                        last_packet = Clock::now();
                        std::lock_guard<std::mutex> lock(m_call);
                        if (m_stop)
                            return {};
                        if (m_hooks.packet)
                            m_hooks.packet(Bytes(p, p + len));
                    }
                }
                buf.erase(buf.begin(), buf.begin() + o);
            }
            if (Clock::now() - last_packet > std::chrono::seconds(last_packet == began ? 20 : 10)) // it restarts its camera when a print starts
                return safe && last_packet != began ? DROPPED : SILENT;
        }
        SSL_shutdown(ssl.get());
        return {};
    }

    const std::string            m_host;
    Hooks                        m_hooks;
    std::mutex                   m_call;
    std::atomic<bool>            m_stop{false};
    asio::io_context             m_io{1};
    std::unique_ptr<tcp::socket> m_sock;
    std::string                  m_name, m_word, m_their_name, m_their_word;
    Owned<EVP_PKEY>              m_key;
    Owned<X509>                  m_cert;
    Owned<EVP_CIPHER_CTX>        m_aes;
    unsigned char                m_enc[16]{}, m_auth[20]{}, m_salt[14]{};
    Bytes                        m_seal;
    bool                         m_any{false};
    unsigned                     m_last_seq{0};
    uint32_t                     m_turns{0};
};

std::shared_ptr<PrintedK2Video> PrintedK2Video::start(const std::string& host, Hooks hooks)
{
    auto impl = std::make_shared<Impl>(host, std::move(hooks));
    std::thread([impl] { impl->run(); }).detach();
    return std::make_shared<PrintedK2Video>(impl);
}

void PrintedK2Video::stop() { m_impl->stop(); }

} // namespace Slic3r
