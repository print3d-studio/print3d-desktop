#include "PrintedUpdater.hpp"
#include "Http.hpp"

#include <curl/curl.h>
#include <openssl/evp.h>

#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

#ifdef __APPLE__
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace Slic3r {

namespace fs = boost::filesystem;
using json   = nlohmann::json;

namespace {

// Where a download may come from. What is downloaded is checked against the signature as well.
bool our_place(const std::string& url)
{
    for (const char* p : {"https://print3d.studio/", "https://downloads.print3d.studio/", "https://github.com/print3d-studio/"})
        if (url.rfind(p, 0) == 0)
            return true;
    return false;
}

std::string text_of(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool version_like(const std::string& v)
{
    return !v.empty() && v.size() <= 16 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; }) && v.front() != '.' && v.back() != '.';
}

struct Pull
{
    std::FILE*                         file{nullptr};
    std::string*                       text{nullptr};
    EVP_MD_CTX*                        sum{nullptr};
    std::uint64_t                      got{0}, most{0};
    const std::atomic<bool>*           stop{nullptr};
    std::function<void(std::uint64_t)> progress;
};

size_t take(char* data, size_t size, size_t count, void* to)
{
    Pull&        p = *static_cast<Pull*>(to);
    const size_t n = size * count;
    if (p.got + n > p.most || (p.stop != nullptr && *p.stop))
        return 0; // ends the transfer
    if (p.file != nullptr && std::fwrite(data, 1, n, p.file) != n)
        return 0;
    if (p.text != nullptr)
        p.text->append(data, n);
    if (p.sum != nullptr && EVP_DigestUpdate(p.sum, data, n) != 1)
        return 0;
    p.got += n;
    if (p.progress)
        p.progress(p.got);
    return n;
}

int watch(void* to, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    const Pull& p = *static_cast<Pull*>(to);
    return p.stop != nullptr && *p.stop ? 1 : 0;
}

// Downloads over a checked HTTPS connection, following redirects to HTTPS addresses only.
bool pull(const std::string& url, Pull& p, long seconds)
{
    Http::tls_global_init();
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl)
        return false;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "PRINT3D");
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 6L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef CURLSSLOPT_NATIVE_CA
    curl_easy_setopt(curl.get(), CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
#endif
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L);
    if (seconds > 0)
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, seconds);
    // A long download may take as long as it takes, but not stand still.
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 200L);
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 45L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &p);
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, watch);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &p);
    const CURLcode code = curl_easy_perform(curl.get());
    if (code != CURLE_OK)
        BOOST_LOG_TRIVIAL(info) << "printed update: " << url << ": " << curl_easy_strerror(code);
    return code == CURLE_OK;
}

#ifdef __APPLE__

// Only an app signed with PRINT3D's own Apple Developer ID is ever put in place.
const char* const SIGNED_BY_US = "=anchor apple generic and identifier \"studio.print3d.desktop\" and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
                                 " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists and certificate leaf[subject.OU] = \"JA2JTP2574\"";
const char* const STAGED = ".PRINT3D-update";

// Runs one of macOS's own tools (no shell) and waits for it. Returns its exit code, or -1.
int run(const std::vector<std::string>& args, std::string* out = nullptr)
{
    std::vector<char*> argv;
    for (const std::string& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    int pipe_ends[2] = {-1, -1};
    if (out != nullptr && ::pipe(pipe_ends) != 0)
        return -1;
    posix_spawn_file_actions_t acts;
    posix_spawn_file_actions_init(&acts);
    posix_spawn_file_actions_addopen(&acts, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&acts, 2, "/dev/null", O_WRONLY, 0);
    if (out != nullptr) {
        posix_spawn_file_actions_adddup2(&acts, pipe_ends[1], 1);
        posix_spawn_file_actions_addclose(&acts, pipe_ends[0]);
        posix_spawn_file_actions_addclose(&acts, pipe_ends[1]);
    } else
        posix_spawn_file_actions_addopen(&acts, 1, "/dev/null", O_WRONLY, 0);
    pid_t     pid = 0;
    const int bad = ::posix_spawn(&pid, args[0].c_str(), &acts, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&acts);
    if (out != nullptr) {
        ::close(pipe_ends[1]);
        char    buf[512];
        ssize_t n = 0;
        while (bad == 0 && (n = ::read(pipe_ends[0], buf, sizeof(buf))) > 0)
            if (out->size() < 65536)
                out->append(buf, static_cast<size_t>(n));
        ::close(pipe_ends[0]);
    }
    if (bad != 0)
        return -1;
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// The running app's own bundle (".../PRINT3D.app"), or an empty path.
fs::path bundle()
{
    boost::system::error_code ec;
    const fs::path            exe = boost::dll::program_location();
    const fs::path            app = fs::canonical(exe, ec).parent_path().parent_path().parent_path();
    return !ec && app.extension() == ".app" ? app : fs::path();
}

// Why the running app cannot be replaced where it is, or an empty string.
std::string in_the_way(const fs::path& app)
{
    const std::string path = app.string();
    if (path.empty() || path.find("/AppTranslocation/") != std::string::npos || path.rfind("/Volumes/", 0) == 0)
        return "Move PRINT3D to your Applications folder, open it from there, then try again.";
    if (::access(app.parent_path().c_str(), W_OK) != 0)
        return "This Mac account is not allowed to change PRINT3D. Ask whoever set the Mac up to update it.";
    return {};
}

// A DMG opened for as long as this lives.
struct Mounted
{
    fs::path at;
    bool     open{false};
    Mounted(const fs::path& dmg, const fs::path& where) : at(where)
    {
        boost::system::error_code ec;
        fs::create_directories(at, ec);
        open = run({"/usr/bin/hdiutil", "attach", "-nobrowse", "-readonly", "-noautoopen", "-quiet", "-mountpoint", at.string(), dmg.string()}) == 0;
    }
    ~Mounted()
    {
        if (open && run({"/usr/bin/hdiutil", "detach", at.string(), "-quiet"}) != 0)
            run({"/usr/bin/hdiutil", "detach", at.string(), "-force", "-quiet"});
        boost::system::error_code ec;
        fs::remove(at, ec);
    }
};

// Copies the app out of the DMG to beside the running one and checks the copy. Returns what went wrong, or an empty string.
std::string unpack(const fs::path& dmg, const fs::path& folder, const fs::path& app, const std::string& version, fs::path& staged)
{
    const char* const broken = "The download could not be opened. Try again.";
    boost::system::error_code ec;
    staged = app.parent_path() / (std::string(STAGED) + "-" + version + ".app");
    fs::remove_all(staged, ec);
    {
        Mounted disk(dmg, folder / "disk");
        if (!disk.open)
            return broken;
        fs::path found;
        for (fs::directory_iterator it(disk.at, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".app" && !fs::is_symlink(it->path()))
                found = it->path();
        if (found.empty())
            return broken;
        if (run({"/usr/bin/ditto", found.string(), staged.string()}) != 0)
            return "There was not enough room, or PRINT3D could not be written. Nothing was changed.";
    }
    // The copy is checked, not the disk it came from.
    std::string says;
    if (run({"/usr/bin/codesign", "--verify", "--deep", "--strict", "-R", SIGNED_BY_US, staged.string()}) != 0 ||
        run({"/usr/sbin/spctl", "--assess", "--type", "execute", staged.string()}) != 0)
        return "The download is not a genuine copy of PRINT3D, so it was not installed.";
    run({"/usr/bin/defaults", "read", (staged / "Contents" / "Info.plist").string(), "CFBundleShortVersionString"}, &says);
    says.erase(std::remove_if(says.begin(), says.end(), [](unsigned char c) { return std::isspace(c) != 0; }), says.end());
    if (says != version)
        return "The download is another version than expected, so it was not installed.";
    return {};
}

#endif // __APPLE__

} // namespace

bool PrintedUpdater::later(const std::string& a, const std::string& b)
{
    auto parts = [](const std::string& v) {
        std::vector<long> out;
        for (size_t pos = 0; out.size() < 4;) {
            out.push_back(std::strtol(v.c_str() + pos, nullptr, 10));
            const size_t dot = v.find('.', pos);
            if (dot == std::string::npos)
                break;
            pos = dot + 1;
        }
        out.resize(4, 0);
        return out;
    };
    return parts(a) > parts(b);
}

bool PrintedUpdater::parse(const std::string& text, const std::string& mine, PrintedRelease& out)
{
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object())
        return false;
    PrintedRelease r;
    r.version = text_of(j, "version");
    if (!version_like(r.version))
        return false;
#if defined(__APPLE__)
    const char* const here = "mac";
#elif defined(_WIN32)
    const char* const here = "windows";
#else
    const char* const here = "linux";
#endif
    const auto file = j.find(here);
    if (file == j.end() || !file->is_object()) {
        // Out for another kind of computer only: there is nothing newer for this one.
        r.version = mine;
        out       = r;
        return true;
    }
    // A version may reach one kind of computer later than another.
    if (const std::string own = text_of(*file, "version"); version_like(own))
        r.version = own;
    r.url    = text_of(*file, "url");
    r.sha256 = text_of(*file, "sha256");
    if (const auto size = file->find("size"); size != file->end() && size->is_number_unsigned())
        r.size = size->get<std::uint64_t>();
    if (!our_place(r.url))
        return false;
    const bool whole = r.sha256.size() == 64 && std::all_of(r.sha256.begin(), r.sha256.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }) &&
                       r.size > 0 && r.size < 2000000000ull;
#ifdef __APPLE__
    r.installs = whole;
#else
    (void) whole;
#endif
    const std::string least = text_of(j, "min_version");
    // (Never a version that the new one itself would not satisfy: nobody could get past it.)
    r.required = version_like(least) && later(least, mine) && !later(least, r.version);
    const auto notes = j.find("notes");
    if (notes != j.end() && notes->is_string())
        r.notes.push_back(notes->get<std::string>().substr(0, 160));
    else if (notes != j.end() && notes->is_array())
        for (const json& n : *notes)
            if (n.is_string() && r.notes.size() < 6)
                r.notes.push_back(n.get<std::string>().substr(0, 160));
    out = std::move(r);
    return true;
}

void PrintedUpdater::look(std::vector<std::string> urls, std::string mine, std::function<void(bool, PrintedRelease)> done)
{
    std::thread([urls = std::move(urls), mine = std::move(mine), done = std::move(done)] {
        PrintedRelease newest;
        bool           reached = false;
        for (const std::string& url : urls) {
            std::string text;
            Pull        p;
            p.text = &text;
            p.most = 65536;
            if (pull(url, p, 15) && parse(text, mine, newest)) {
                reached = true;
                break;
            }
        }
        done(reached, newest);
    }).detach();
}

void PrintedUpdater::fetch(const PrintedRelease& release, const std::string& folder, std::function<void(std::uint64_t, bool)> progress, std::function<void(std::string)> done)
{
    m_stop = false;
#ifdef __APPLE__
    std::thread([this, release, at = fs::path(folder), progress = std::move(progress), done = std::move(done)] {
        boost::system::error_code ec;
        const fs::path            app = bundle(), dmg = at / "PRINT3D.dmg";
        std::string               error = in_the_way(app);
        fs::path                  staged;
        if (error.empty()) {
            fs::remove_all(at, ec);
            ec.clear();
            fs::create_directories(at, ec);
            // Room for the download and, unpacked, about three times as much.
            const fs::space_info room = fs::space(at, ec);
            if (!ec && room.available < release.size * 5)
                error = "There is not enough free space on this Mac for the update.";
        }
        if (error.empty()) {
            std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> sum(EVP_MD_CTX_new(), EVP_MD_CTX_free);
            Pull                                                    p;
            p.file = std::fopen(dmg.c_str(), "wb");
            p.sum  = sum.get();
            p.most = release.size;
            p.stop = &m_stop;
            p.progress = [&progress](std::uint64_t n) { progress(n, false); };
            bool ok = p.file != nullptr && EVP_DigestInit_ex(sum.get(), EVP_sha256(), nullptr) == 1 && pull(release.url, p, 0);
            if (p.file != nullptr && std::fclose(p.file) != 0)
                ok = false;
            unsigned char digest[EVP_MAX_MD_SIZE];
            unsigned int  len = 0;
            std::string   hex;
            if (ok && EVP_DigestFinal_ex(sum.get(), digest, &len) == 1)
                for (unsigned int i = 0; i < len; ++i) {
                    char two[3];
                    std::snprintf(two, sizeof(two), "%02x", digest[i]);
                    hex += two;
                }
            if (m_stop)
                error = "stopped";
            else if (!ok)
                error = "The download did not finish. Check your internet connection and try again.";
            else if (p.got != release.size || hex != release.sha256)
                error = "The download arrived damaged. Try again.";
        }
        if (error.empty()) {
            progress(release.size, true);
            error = unpack(dmg, at, app, release.version, staged);
            if (error.empty() && m_stop)
                error = "stopped";
        }
        fs::remove_all(at, ec);
        if (!error.empty()) {
            if (!staged.empty())
                fs::remove_all(staged, ec);
            BOOST_LOG_TRIVIAL(warning) << "printed update: " << error;
        } else {
            m_staged = staged.string();
            m_app    = app.string();
        }
        done(error);
    }).detach();
#else
    (void) release;
    (void) folder;
    (void) progress;
    done("This computer cannot install the update by itself.");
#endif
}

bool PrintedUpdater::swap_and_reopen()
{
#ifdef __APPLE__
    if (m_staged.empty() || m_app.empty())
        return false;
    // Checked once more: some time may have passed since it was put there.
    if (run({"/usr/bin/codesign", "--verify", "--strict", "-R", SIGNED_BY_US, m_staged}) != 0) {
        BOOST_LOG_TRIVIAL(error) << "printed update: the new app did not check out at the last moment";
        return false;
    }
    // Both change places in one step, so there is never a moment without an app; on a disk that
    // cannot do that, one after the other, and back again if the second fails.
    if (::renamex_np(m_staged.c_str(), m_app.c_str(), RENAME_SWAP) != 0) {
        const std::string old = m_staged + ".old";
        if (::rename(m_app.c_str(), old.c_str()) != 0)
            return false;
        if (::rename(m_staged.c_str(), m_app.c_str()) != 0) {
            ::rename(old.c_str(), m_app.c_str());
            return false;
        }
        m_staged = old;
    }
    // A small helper waits for this process to end, opens the new app and takes the old one away.
    const std::string wait = "n=0; while kill -0 \"$1\" 2>/dev/null && [ $n -lt 300 ]; do sleep 0.2; n=$((n+1)); done; /usr/bin/open \"$2\"; /bin/rm -rf \"$3\"";
    const std::string pid  = std::to_string(::getpid());
    const char*       argv[] = {"/bin/sh", "-c", wait.c_str(), "printed-update", pid.c_str(), m_app.c_str(), m_staged.c_str(), nullptr};
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    pid_t     child = 0;
    const int bad   = ::posix_spawn(&child, "/bin/sh", nullptr, &attr, const_cast<char* const*>(argv), environ);
    posix_spawnattr_destroy(&attr);
    if (bad != 0)
        BOOST_LOG_TRIVIAL(error) << "printed update: installed, but it could not be opened again by itself";
    m_staged.clear();
    return true;
#else
    return false;
#endif
}

void PrintedUpdater::clear_leftovers()
{
#ifdef __APPLE__
    const fs::path app = bundle();
    if (app.empty())
        return;
    boost::system::error_code ec;
    std::vector<fs::path>     old;
    for (fs::directory_iterator it(app.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename().string().rfind(STAGED, 0) == 0)
            old.push_back(it->path());
    for (const fs::path& p : old)
        fs::remove_all(p, ec);
#endif
}

} // namespace Slic3r
