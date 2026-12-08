#include "PrintedUpload.hpp"

#include <curl/curl.h>

#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>

#include <boost/log/trivial.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <boost/nowide/cstdio.hpp>
#endif

namespace Slic3r {

struct PrintedUpload::Impl
{
    std::string       host, code, pin, local_path, remote;
    Progress          progress;
    Done              done;
    std::atomic<bool> cancelled{false};
    bool              pin_refused{false};
    std::uint64_t     total{0};
    std::uint64_t     last_sent{0};

    void run();
    bool copy(std::string& error, bool& dropped);

    static int      check_pin(X509_STORE_CTX* store, void* arg);
    static CURLcode on_ssl_ctx(CURL* curl, void* ssl_ctx, void* arg);
    static int      on_progress(void* arg, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow);
};

namespace {

std::string hex(const unsigned char* data, size_t len)
{
    std::string out;
    char        buf[3];
    for (size_t i = 0; i < len; ++i) {
        std::snprintf(buf, sizeof(buf), "%02x", data[i]);
        out += buf;
    }
    return out;
}

size_t on_read(char* buffer, size_t size, size_t nitems, void* arg)
{
    return std::fread(buffer, size, nitems, static_cast<std::FILE*>(arg));
}

std::FILE* open_for_reading(const std::string& path)
{
#ifdef _WIN32
    return boost::nowide::fopen(path.c_str(), "rb");
#else
    return std::fopen(path.c_str(), "rb");
#endif
}

} // namespace

// Called by OpenSSL in place of its own chain check: the printer's certificate is its own
// authority, so the only question is whether it is the certificate remembered for it.
int PrintedUpload::Impl::check_pin(X509_STORE_CTX* store, void* arg)
{
    auto* impl = static_cast<Impl*>(arg);
    X509* cert = X509_STORE_CTX_get0_cert(store);
    if (cert == nullptr) {
        X509_STORE_CTX_set_error(store, X509_V_ERR_APPLICATION_VERIFICATION);
        return 0;
    }
    if (impl->pin.empty())
        return 1;
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int  len = 0;
    if (X509_digest(cert, EVP_sha256(), digest, &len) == 1 && hex(digest, len) == impl->pin)
        return 1;
    impl->pin_refused = true;
    X509_STORE_CTX_set_error(store, X509_V_ERR_APPLICATION_VERIFICATION);
    return 0;
}

CURLcode PrintedUpload::Impl::on_ssl_ctx(CURL*, void* ssl_ctx, void* arg)
{
    auto* ctx = static_cast<SSL_CTX*>(ssl_ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
    SSL_CTX_set_cert_verify_callback(ctx, &Impl::check_pin, arg);
    return CURLE_OK;
}

int PrintedUpload::Impl::on_progress(void* arg, curl_off_t, curl_off_t, curl_off_t, curl_off_t sent)
{
    auto* impl = static_cast<Impl*>(arg);
    if (impl->cancelled.load())
        return 1;
    const auto now = static_cast<std::uint64_t>(sent < 0 ? 0 : sent);
    // Report about every 1% so the owner is not flooded.
    if (impl->progress && now != impl->last_sent && (now == impl->total || now - impl->last_sent >= impl->total / 100 + 1)) {
        impl->last_sent = now;
        impl->progress(now, impl->total);
    }
    return 0;
}

void PrintedUpload::Impl::run()
{
    for (bool second = false;; second = true) {
        std::string error;
        bool        dropped = false;
        if (copy(error, dropped)) {
            done(true, "");
            return;
        }
        if (dropped && !second && !cancelled.load()) {
            last_sent = 0;
            if (progress)
                progress(0, 0);
            for (int i = 0; i < 30 && !cancelled.load(); ++i) // a moment, so the printer notices too
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!cancelled.load())
                continue;
        }
        done(false, cancelled.load() ? std::string() : error);
        return;
    }
}

// One try. False: `error` says why, and `dropped` that the connection broke off part of the way.
bool PrintedUpload::Impl::copy(std::string& error, bool& dropped)
{
    std::FILE* file = open_for_reading(local_path);
    if (file == nullptr) {
        error = "The sliced file could not be read.";
        return false;
    }
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    total = size > 0 ? static_cast<std::uint64_t>(size) : 0;

    CURL* curl = curl_easy_init();
    if (curl == nullptr || total == 0) {
        if (curl != nullptr)
            curl_easy_cleanup(curl);
        std::fclose(file);
        error = "The sliced file could not be read.";
        return false;
    }

    const bool        v6  = host.find(':') != std::string::npos && host.front() != '[';
    const std::string url = "ftps://" + (v6 ? "[" + host + "]" : host) + ":990/" + remote;
    char              why[CURL_ERROR_SIZE] = {0};

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERNAME, "bblp");
    curl_easy_setopt(curl, CURLOPT_PASSWORD, code.c_str());
    curl_easy_setopt(curl, CURLOPT_USE_SSL, static_cast<long>(CURLUSESSL_ALL));
    // The pin check above stands in for the usual authority and host name checks.
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, &Impl::on_ssl_ctx);
    curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, this);
    curl_easy_setopt(curl, CURLOPT_FTP_USE_EPSV, 0L);
    curl_easy_setopt(curl, CURLOPT_FTP_SKIP_PASV_IP, 1L);
    curl_easy_setopt(curl, CURLOPT_PROXY, ""); // the printer is on the local network
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 40L);
    curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
    curl_easy_setopt(curl, CURLOPT_READFUNCTION, on_read);
    curl_easy_setopt(curl, CURLOPT_READDATA, file);
    curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(total));
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &Impl::on_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, this);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, why);

    const CURLcode rc = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    std::fclose(file);

    if (rc == CURLE_OK)
        return true;
    if (cancelled.load())
        return false;
    const std::string detail = why[0] != 0 ? std::string(why) : std::string(curl_easy_strerror(rc));
    BOOST_LOG_TRIVIAL(warning) << "printed upload: " << detail;
    dropped = last_sent > 0 && !pin_refused &&
              (rc == CURLE_OPERATION_TIMEDOUT || rc == CURLE_SEND_ERROR || rc == CURLE_RECV_ERROR || rc == CURLE_GOT_NOTHING || rc == CURLE_PARTIAL_FILE);
    if (dropped)
        error = printed_upload_dropped;
    else if (pin_refused)
        error = "The printer's identity has changed since it was set up. Forget the printer in Settings and add it again.";
    else if (rc == CURLE_LOGIN_DENIED)
        error = "The printer refused the access code. Check the code on the printer's screen.";
    else if (rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_OPERATION_TIMEDOUT)
        error = "The printer could not be reached. Check it is on and on the same network.";
    else if (rc == CURLE_REMOTE_DISK_FULL || rc == CURLE_UPLOAD_FAILED || rc == CURLE_REMOTE_ACCESS_DENIED) {
        // Most often there is simply no USB drive (or card) in the printer: the printer saves each
        // print there before it starts (seen on an X2D with no drive: FTP 553).
        error = "Put a USB drive in the printer's front port (A1, P1 and X1 printers use a microSD card), "
                "then send again. The printer saves each print there before it starts. If one is in, it may be full.";
    }
    else
        error = "The file could not be copied to the printer. (" + detail + ")";
    return false;
}

PrintedUpload::PrintedUpload() : m_impl(std::make_shared<Impl>()) {}
PrintedUpload::~PrintedUpload() = default;

std::shared_ptr<PrintedUpload> PrintedUpload::start(const std::string& host,
                                                    const std::string& code,
                                                    const std::string& pin,
                                                    const std::string& local_path,
                                                    const std::string& remote,
                                                    Progress           progress,
                                                    Done               done)
{
    std::shared_ptr<PrintedUpload> upload(new PrintedUpload());
    Impl&                          impl = *upload->m_impl;
    impl.host       = host;
    impl.code       = code;
    impl.pin        = pin;
    impl.local_path = local_path;
    impl.remote     = remote;
    impl.progress   = std::move(progress);
    impl.done       = std::move(done);
    // The thread keeps the state alive until the copy has ended, whoever lets go first.
    std::thread([state = upload->m_impl] { state->run(); }).detach();
    return upload;
}

void PrintedUpload::cancel() { m_impl->cancelled.store(true); }

} // namespace Slic3r
