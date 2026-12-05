#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <cstdio>
#include <net/tls.hpp>
#include <timer.hpp>
#if defined(__XBOX360__)
#include <os.hpp>
#include <mbedtls/x509_crt.h>
#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#include <vector>
#endif
extern "C" int mbedtls_hardware_poll(void *, unsigned char *, size_t, size_t *);
#endif
#if defined(SE_MBEDTLS_USER_CONFIG)
#include <mbedtls/platform_time.h>
#endif

#if MBEDTLS_VERSION_MAJOR < 2 || MBEDTLS_VERSION_MAJOR > 3
#error "The mbedTLS TLS backend supports mbedTLS 2.28 and 3.x"
#endif

#define SE_TLS_ERR_SEND_FAILED (-0x004E)
#define SE_TLS_ERR_RECV_FAILED (-0x004C)

struct BioCtx {
    SE_Socket &socket;
    int timeoutMs = 30000;
    bool timedOut = false;
    Timer timer;

    void begin(int timeout) {
        timeoutMs = timeout;
        timedOut = false;
        timer.start();
    }
    int remaining() {
        const auto elapsed = timer.getTimeMs();
        return timeoutMs <= 0 || elapsed >= (uint64_t)timeoutMs ? 0 : timeoutMs - (int)elapsed;
    }

    explicit BioCtx(SE_Socket &s) : socket(s) {}
};

struct TlsStream::Impl {
    BioCtx bio;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
#if defined(__XBOX360__)
    mbedtls_x509_crt authorities;
#endif

    explicit Impl(SE_Socket &s) : bio(s) {
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
#if defined(__XBOX360__)
        mbedtls_x509_crt_init(&authorities);
#endif
    }

    ~Impl() {
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
#if defined(__XBOX360__)
        mbedtls_x509_crt_free(&authorities);
#endif
    }
};

static int bioSend(void *ctx, const unsigned char *buf, size_t len) {
    auto *bio = static_cast<BioCtx *>(ctx);
    int r = bio->socket.send(buf, len, bio->remaining());
    if (r < 0 && bio->socket.timedOut()) {
        bio->timedOut = true;
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    if (r < 0) return SE_TLS_ERR_SEND_FAILED;
    return r;
}

static int bioRecv(void *ctx, unsigned char *buf, size_t len) {
    auto *bio = static_cast<BioCtx *>(ctx);
    int r = bio->socket.recv(buf, len, bio->remaining());
    if (r >= 0) return r;
    if (bio->socket.timedOut()) {
        bio->timedOut = true;
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    return SE_TLS_ERR_RECV_FAILED;
}

#if defined(SE_MBEDTLS_USER_CONFIG)
extern "C" mbedtls_ms_time_t mbedtls_ms_time(void) {
    static Timer timer;
    return (mbedtls_ms_time_t)timer.getTimeMs();
}
#endif

#if defined(SE_MBEDTLS_USER_CONFIG)
extern "C" int mbedtls_hardware_poll(void *, unsigned char *out, size_t len, size_t *olen) {
    SE_Socket::randomBytes(out, len);
    *olen = len;
    return 0;
}
#endif

static int entropySource(void *, unsigned char *out, size_t len, size_t *olen) {
#if defined(__XBOX360__)
    // Never promote the generic socket PRNG fallback to a strong TLS source.
    return mbedtls_hardware_poll(nullptr, out, len, olen);
#else
    SE_Socket::randomBytes(out, len);
    *olen = len;
    return 0;
#endif
}

TlsStream::TlsStream(SE_Socket &socket) : impl(new Impl(socket)) {}

TlsStream::~TlsStream() {
    delete impl;
}

bool TlsStream::handshake(const std::string &hostname, int timeoutMs) {
    auto fail = [this](const char *step, int code) {
        char hex[16];
        snprintf(hex, sizeof(hex), "-0x%04X", (unsigned)-code);
        lastError = std::string(step) + " " + hex;
        return false;
    };
    int ret;
    if ((ret = mbedtls_entropy_add_source(&impl->entropy, entropySource, nullptr, 32, MBEDTLS_ENTROPY_SOURCE_STRONG)) != 0) return fail("entropy", ret);
    if ((ret = mbedtls_ctr_drbg_seed(&impl->drbg, mbedtls_entropy_func, &impl->entropy, nullptr, 0)) != 0) return fail("drbg seed", ret);

    if ((ret = mbedtls_ssl_config_defaults(&impl->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) != 0) return fail("ssl config", ret);
#if defined(__XBOX360__)
    const std::string caPath = OS::getRomFSLocation() + "certificates/mozilla_ca_bundle.pem";
#ifdef USE_BUNDLE
    const auto assets = Bundle::assets();
    const auto entry = assets.find(caPath);
    if (!entry) return fail("load certificate authorities", MBEDTLS_ERR_X509_FILE_IO_ERROR);
    std::vector<unsigned char> pem(entry->size() + 1, '\0');
    if (bundle_read_all(&entry->raw(), pem.data(), entry->size()) < 0)
        return fail("load certificate authorities", MBEDTLS_ERR_X509_FILE_IO_ERROR);
    ret = mbedtls_x509_crt_parse(&impl->authorities, pem.data(), pem.size());
#else
    ret = mbedtls_x509_crt_parse_file(&impl->authorities, caPath.c_str());
#endif
    if (ret != 0) return fail("load certificate authorities", ret);
    mbedtls_ssl_conf_ca_chain(&impl->conf, &impl->authorities, nullptr);
    mbedtls_ssl_conf_authmode(&impl->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
#else
    mbedtls_ssl_conf_authmode(&impl->conf, MBEDTLS_SSL_VERIFY_NONE);
#endif
    mbedtls_ssl_conf_rng(&impl->conf, mbedtls_ctr_drbg_random, &impl->drbg);
#if defined(MBEDTLS_SSL_PROTO_TLS1_3)
    mbedtls_ssl_conf_max_tls_version(&impl->conf, MBEDTLS_SSL_VERSION_TLS1_2);
#endif

    if ((ret = mbedtls_ssl_setup(&impl->ssl, &impl->conf)) != 0) return fail("ssl setup", ret);
    if ((ret = mbedtls_ssl_set_hostname(&impl->ssl, hostname.c_str())) != 0) return fail("set hostname", ret);
    mbedtls_ssl_set_bio(&impl->ssl, &impl->bio, bioSend, bioRecv, nullptr);

    impl->bio.begin(timeoutMs);
    int r;
    while ((r = mbedtls_ssl_handshake(&impl->ssl)) != 0) {
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (impl->bio.timedOut) return fail("handshake timed out", r);
            continue;
        }
        return fail("handshake", r);
    }
    return true;
}

int TlsStream::read(void *buf, size_t len, int timeoutMs) {
    impl->bio.begin(timeoutMs);
    for (;;) {
        int r = mbedtls_ssl_read(&impl->ssl, static_cast<unsigned char *>(buf), len);
        if (r >= 0) return r;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF) return 0;
        if (r == MBEDTLS_ERR_SSL_WANT_READ && !impl->bio.timedOut) continue;
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE && !impl->bio.timedOut) continue;
        return -1;
    }
}

int TlsStream::write(const void *buf, size_t len, int timeoutMs) {
    impl->bio.begin(timeoutMs);
    size_t done = 0;
    while (done < len) {
        int r = mbedtls_ssl_write(&impl->ssl, static_cast<const unsigned char *>(buf) + done, len - done);
        if (r > 0) {
            done += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (impl->bio.timedOut || impl->bio.socket.timedOut()) return -1;
            continue;
        }
        return -1;
    }
    return (int)done;
}

bool TlsStream::timedOut() const {
    return impl->bio.timedOut;
}

void TlsStream::close() {
    impl->bio.begin(1000);
    mbedtls_ssl_close_notify(&impl->ssl);
}
