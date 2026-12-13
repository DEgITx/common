// Linux and Android: certificate bundles and directories.

#include <degitx/sys/file.hpp>
#include <degitx/tls/platform/system_roots.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace degitx::tls::detail {
namespace {

// Large enough for any real bundle (Debian's is about 220 KiB); bounds a hostile file.
constexpr std::size_t kMaxFileSize = std::size_t{16} * 1024 * 1024;

// Adds the certificates of one PEM file; false if it could not be read or held none.
bool add_file(TrustStore& store, const std::string& path) {
    Result<std::string> text = sys::read_file(path, kMaxFileSize);
    return text && store.add_pem(*text).has_value();
}

// Adds every PEM file of a directory (in any order; duplicates do no harm).
void add_directory(TrustStore& store, const std::string& path) {
    std::error_code error;
    std::filesystem::directory_iterator entries(path, error);
    for (; !error && entries != std::filesystem::directory_iterator{}; entries.increment(error)) {
        if (entries->is_regular_file(error)) {
            (void)add_file(store, entries->path().string());
        }
    }
}

#if !defined(__ANDROID__)
std::vector<std::string> split_paths(std::string_view list) {
    std::vector<std::string> paths;
    while (!list.empty()) {
        const std::size_t colon = list.find(':');
        const std::string_view path = list.substr(0, colon);
        if (!path.empty()) {
            paths.emplace_back(path);
        }
        if (colon == std::string_view::npos) {
            break;
        }
        list.remove_prefix(colon + 1);
    }
    return paths;
}
#endif

} // namespace

Status add_system_roots(TrustStore& store) {
#if defined(__ANDROID__)
    // Android 14+ ships updatable roots in the Conscrypt APEX; older versions in /system. Each
    // file holds one PEM certificate (followed by a text dump, which is skipped).
    for (const char* directory :
         {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
        add_directory(store, directory);
        if (!store.empty()) {
            break;
        }
    }
#else
    // The OpenSSL convention: these variables replace the defaults.
    const char* file = std::getenv("SSL_CERT_FILE");       // NOLINT(concurrency-mt-unsafe)
    const char* directories = std::getenv("SSL_CERT_DIR"); // NOLINT(concurrency-mt-unsafe)
    if (file != nullptr || directories != nullptr) {
        if (file != nullptr) {
            (void)add_file(store, file);
        }
        if (directories != nullptr) {
            for (const std::string& directory : split_paths(directories)) {
                add_directory(store, directory);
            }
        }
        return {};
    }
    // The bundles of the common distributions; the first that exists is the system's.
    constexpr std::array kBundles = {
        "/etc/ssl/certs/ca-certificates.crt",                // Debian, Ubuntu, Arch, Gentoo
        "/etc/pki/tls/certs/ca-bundle.crt",                  // Fedora, RHEL
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // CentOS, RHEL 7+
        "/etc/ssl/ca-bundle.pem",                            // openSUSE
        "/etc/pki/tls/cacert.pem",                           // OpenELEC
        "/etc/ssl/cert.pem",                                 // Alpine
    };
    for (const char* bundle : kBundles) {
        if (add_file(store, bundle)) {
            return {};
        }
    }
    for (const char* directory : {"/etc/ssl/certs", "/etc/pki/tls/certs"}) {
        add_directory(store, directory);
    }
#endif
    return {};
}

} // namespace degitx::tls::detail
