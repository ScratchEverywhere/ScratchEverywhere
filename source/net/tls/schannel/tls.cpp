#include <net/tls.hpp>

#include <algorithm>
#include <cstring>
#include <vector>

#define SECURITY_WIN32
#include <windows.h>

#include <schnlsp.h>
#include <security.h>
#include <sspi.h>

struct TlsStream::Impl {
    SE_Socket &socket;
    int timeoutMs = 30000;
    bool timedOut = false;

    CredHandle cred{};
    CtxtHandle ctx{};
    bool hasCred = false;
    bool hasCtx = false;
    SecPkgContext_StreamSizes sizes{};

    std::vector<unsigned char> enc;
    std::vector<unsigned char> dec;
    size_t decPos = 0;

    explicit Impl(SE_Socket &s) : socket(s) {}

    ~Impl() {
        if (hasCtx) DeleteSecurityContext(&ctx);
        if (hasCred) FreeCredentialsHandle(&cred);
    }

    int fill(int ms) {
        unsigned char tmp[16384];
        int r = socket.recv(tmp, sizeof(tmp), ms);
        if (r > 0) {
            enc.insert(enc.end(), tmp, tmp + r);
            return r;
        }
        if (r < 0 && socket.timedOut()) timedOut = true;
        return r;
    }

    bool sendAll(const void *buf, size_t len, int ms) {
        const char *p = static_cast<const char *>(buf);
        size_t done = 0;
        while (done < len) {
            int r = socket.send(p + done, len - done, ms);
            if (r < 0) {
                if (socket.timedOut()) timedOut = true;
                return false;
            }
            done += (size_t)r;
            if (r == 0) break;
        }
        return done == len;
    }

    void keepExtra(size_t extra) {
        if (extra >= enc.size()) return;
        enc.erase(enc.begin(), enc.end() - extra);
    }
};

TlsStream::TlsStream(SE_Socket &socket) : impl(new Impl(socket)) {}

TlsStream::~TlsStream() {
    close();
    delete impl;
}

bool TlsStream::handshake(const std::string &hostname, int timeoutMs) {
    Impl &s = *impl;
    s.timedOut = false;

    SCHANNEL_CRED credData{};
    credData.dwVersion = SCHANNEL_CRED_VERSION;
    credData.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    credData.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_NO_DEFAULT_CREDS;

    TimeStamp expiry;
    SECURITY_STATUS st = AcquireCredentialsHandleA(nullptr, const_cast<char *>(UNISP_NAME_A), SECPKG_CRED_OUTBOUND,
                                                   nullptr, &credData, nullptr, nullptr, &s.cred, &expiry);
    if (st != SEC_E_OK) {
        lastError = "AcquireCredentialsHandle failed";
        return false;
    }
    s.hasCred = true;

    const DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                        ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;
    DWORD outFlags = 0;
    bool first = true;

    for (;;) {
        SecBuffer inBufs[2];
        SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inBufs};
        SecBuffer outBufs[1];
        SecBufferDesc outDesc{SECBUFFER_VERSION, 1, outBufs};

        outBufs[0] = {0, SECBUFFER_TOKEN, nullptr};
        if (!first) {
            inBufs[0] = {(unsigned long)s.enc.size(), SECBUFFER_TOKEN, s.enc.data()};
            inBufs[1] = {0, SECBUFFER_EMPTY, nullptr};
        }

        st = InitializeSecurityContextA(&s.cred, first ? nullptr : &s.ctx, const_cast<char *>(hostname.c_str()), flags, 0, 0,
                                        first ? nullptr : &inDesc, 0, &s.ctx, &outDesc, &outFlags, &expiry);
        if (!first || st == SEC_I_CONTINUE_NEEDED) s.hasCtx = true;
        first = false;

        if (outBufs[0].pvBuffer) {
            bool ok = outBufs[0].cbBuffer == 0 || s.sendAll(outBufs[0].pvBuffer, outBufs[0].cbBuffer, timeoutMs);
            FreeContextBuffer(outBufs[0].pvBuffer);
            if (!ok) {
                lastError = "Failed to send handshake data";
                return false;
            }
        }

        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            if (s.fill(timeoutMs) <= 0) {
                lastError = s.timedOut ? "Handshake timed out" : "Connection closed during handshake";
                return false;
            }
            continue;
        }

        if (st == SEC_I_CONTINUE_NEEDED || st == SEC_E_OK) {
            size_t extra = inBufs[1].BufferType == SECBUFFER_EXTRA ? inBufs[1].cbBuffer : 0;
            s.keepExtra(extra);
            if (extra == 0) s.enc.clear();

            if (st == SEC_E_OK) break;
            if (s.enc.empty() && s.fill(timeoutMs) <= 0) {
                lastError = s.timedOut ? "Handshake timed out" : "Connection closed during handshake";
                return false;
            }
            continue;
        }

        lastError = "TLS handshake failed (SECURITY_STATUS " + std::to_string((long)st) + ")";
        return false;
    }

    if (QueryContextAttributes(&s.ctx, SECPKG_ATTR_STREAM_SIZES, &s.sizes) != SEC_E_OK) {
        lastError = "QueryContextAttributes failed";
        return false;
    }
    return true;
}

int TlsStream::read(void *buf, size_t len, int timeoutMs) {
    Impl &s = *impl;
    if (!s.hasCtx || len == 0) return -1;
    s.timedOut = false;

    for (;;) {
        if (s.decPos < s.dec.size()) {
            size_t n = std::min(len, s.dec.size() - s.decPos);
            memcpy(buf, s.dec.data() + s.decPos, n);
            s.decPos += n;
            if (s.decPos == s.dec.size()) {
                s.dec.clear();
                s.decPos = 0;
            }
            return (int)n;
        }

        if (!s.enc.empty()) {
            SecBuffer bufs[4];
            bufs[0] = {(unsigned long)s.enc.size(), SECBUFFER_DATA, s.enc.data()};
            bufs[1] = {0, SECBUFFER_EMPTY, nullptr};
            bufs[2] = {0, SECBUFFER_EMPTY, nullptr};
            bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

            SECURITY_STATUS st = DecryptMessage(&s.ctx, &desc, 0, nullptr);
            if (st == SEC_E_OK) {
                size_t extra = 0;
                for (auto &b : bufs) {
                    if (b.BufferType == SECBUFFER_DATA && b.cbBuffer > 0) {
                        auto *p = static_cast<unsigned char *>(b.pvBuffer);
                        s.dec.assign(p, p + b.cbBuffer);
                        s.decPos = 0;
                    } else if (b.BufferType == SECBUFFER_EXTRA) {
                        extra = b.cbBuffer;
                    }
                }
                if (extra) s.keepExtra(extra);
                else s.enc.clear();
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) return 0;
            if (st != SEC_E_INCOMPLETE_MESSAGE) return -1;
        }

        int r = s.fill(timeoutMs);
        if (r == 0) return 0;
        if (r < 0) return -1;
    }
}

int TlsStream::write(const void *buf, size_t len, int timeoutMs) {
    Impl &s = *impl;
    if (!s.hasCtx) return -1;
    s.timedOut = false;

    const unsigned char *p = static_cast<const unsigned char *>(buf);
    std::vector<unsigned char> msg(s.sizes.cbHeader + s.sizes.cbMaximumMessage + s.sizes.cbTrailer);
    size_t done = 0;
    while (done < len) {
        size_t chunk = std::min<size_t>(len - done, s.sizes.cbMaximumMessage);
        memcpy(msg.data() + s.sizes.cbHeader, p + done, chunk);

        SecBuffer bufs[4];
        bufs[0] = {s.sizes.cbHeader, SECBUFFER_STREAM_HEADER, msg.data()};
        bufs[1] = {(unsigned long)chunk, SECBUFFER_DATA, msg.data() + s.sizes.cbHeader};
        bufs[2] = {s.sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, msg.data() + s.sizes.cbHeader + chunk};
        bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

        if (EncryptMessage(&s.ctx, 0, &desc, 0) != SEC_E_OK) return -1;
        if (!s.sendAll(msg.data(), bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer, timeoutMs)) return -1;
        done += chunk;
    }
    return (int)done;
}

bool TlsStream::timedOut() const {
    return impl->timedOut;
}

void TlsStream::close() {
    Impl &s = *impl;
    if (!s.hasCtx) return;

    DWORD shutdown = SCHANNEL_SHUTDOWN;
    SecBuffer tok = {sizeof(shutdown), SECBUFFER_TOKEN, &shutdown};
    SecBufferDesc tokDesc{SECBUFFER_VERSION, 1, &tok};
    if (ApplyControlToken(&s.ctx, &tokDesc) == SEC_E_OK) {
        SecBuffer out = {0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &out};
        DWORD outFlags = 0;
        TimeStamp expiry;
        SECURITY_STATUS st = InitializeSecurityContextA(&s.cred, &s.ctx, nullptr,
                                                        ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM,
                                                        0, 0, nullptr, 0, &s.ctx, &outDesc, &outFlags, &expiry);
        if (out.pvBuffer) {
            if ((st == SEC_E_OK || st == SEC_I_CONTEXT_EXPIRED) && out.cbBuffer > 0) s.sendAll(out.pvBuffer, out.cbBuffer, 1000);
            FreeContextBuffer(out.pvBuffer);
        }
    }
    DeleteSecurityContext(&s.ctx);
    s.hasCtx = false;
}
