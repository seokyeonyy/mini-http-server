#ifndef TLS_H
#define TLS_H

#include <openssl/ssl.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace tls {

// OpenSSL 에러 큐를 문자열로 모아서 비움
std::string drain_errors();

// OpenSSL 에러를 담는 예외
class TlsError : public std::runtime_error {
public:
    explicit TlsError(const std::string& where)
        : std::runtime_error(where + ": " + drain_errors()) {}
};

// unique_ptr 용 커스텀 deleter
struct SslCtxDeleter { void operator()(SSL_CTX* p) const noexcept { SSL_CTX_free(p); } };
struct SslDeleter    { void operator()(SSL* p)     const noexcept { SSL_free(p); } };

using SslCtxPtr = std::unique_ptr<SSL_CTX, SslCtxDeleter>;
using SslPtr    = std::unique_ptr<SSL, SslDeleter>;

// 서버 전체에서 1개만 생성해서 공유
class TlsContext {
public:
    TlsContext(const std::string& cert_path, const std::string& key_path);

    TlsContext(const TlsContext&) = delete;
    TlsContext& operator=(const TlsContext&) = delete;
    TlsContext(TlsContext&&) noexcept = default;
    TlsContext& operator=(TlsContext&&) noexcept = default;

    SSL_CTX* get() const noexcept { return ctx_.get(); }

    // 커넥션마다 호출해서 SSL 객체 생성 (2단계에서 사용)
    SslPtr new_ssl(int fd) const;

private:
    SslCtxPtr ctx_;
};

} // namespace tls

#endif // TLS_H