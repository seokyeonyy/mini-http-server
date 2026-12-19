#include "tls_io.h"
#include "tls.h"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <cerrno>
#include <iostream>
#include <unistd.h>
#include <sys/socket.h>

tls::TlsContext* g_tls_ctx = NULL;

// SSL_get_error() 결과를 IoStatus 로 변환
static IoStatus map_ssl_error(SSL* ssl, int ret)
{
    int err = SSL_get_error(ssl, ret);
    switch (err) {
        case SSL_ERROR_WANT_READ:   return IO_WANT_READ;
        case SSL_ERROR_WANT_WRITE:  return IO_WANT_WRITE;
        case SSL_ERROR_ZERO_RETURN: return IO_CLOSED;  // close_notify 수신 (또는 갑작스런 EOF)
        case SSL_ERROR_SYSCALL:     return IO_ERROR;   // ECONNRESET 등 소켓 에러
        default:
            // SSL_ERROR_SSL: 프로토콜 오류, https 포트에 http 로 접속 등
            std::cerr << "[tls] error: " << tls::drain_errors() << '\n';
            return IO_ERROR;
    }
}

bool conn_tls_attach(ClientSession* s)
{
    if (!g_tls_ctx) return false;
    try {
        // 소유권은 세션이 가져가고, 해제는 conn_tls_close 에서 직접 한다.
        // (세션 풀은 생성자/소멸자를 부르지 않으므로 unique_ptr 대신 raw 포인터)
        s->ssl = g_tls_ctx->new_ssl(s->fd).release();
        return true;
    } catch (const tls::TlsError& e) {
        std::cerr << "[tls] attach failed: " << e.what() << '\n';
        s->ssl = NULL;
        return false;
    }
}

IoStatus conn_handshake(ClientSession* s)
{
    // 에러 큐는 스레드 단위: 이전 세션의 찌꺼기가 남아 있으면 SSL_get_error 가 틀린 값을 줌
    ERR_clear_error();
    int r = SSL_do_handshake(s->ssl);
    if (r == 1) return IO_OK;
    return map_ssl_error(s->ssl, r);
}

IoStatus conn_read(ClientSession* s, char* buf, size_t len, size_t* out)
{
    *out = 0;
    if (!s->ssl) {
        for (;;) {
            ssize_t n = read(s->fd, buf, len);
            if (n > 0)  { *out = n; return IO_OK; }
            if (n == 0) return IO_CLOSED;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return IO_WANT_READ;
            return IO_ERROR;
        }
    }

    ERR_clear_error();
    int r = SSL_read_ex(s->ssl, buf, len, out);
    if (r == 1) return IO_OK;
    // 주의: SSL_read 도 IO_WANT_WRITE 를 줄 수 있음 (TLS 1.3 KeyUpdate 등)
    return map_ssl_error(s->ssl, r);
}

IoStatus conn_write(ClientSession* s, const char* buf, size_t len, int flags, size_t* out)
{
    *out = 0;
    if (!s->ssl) {
        for (;;) {
            ssize_t n = send(s->fd, buf, len, flags);
            if (n >= 0) { *out = n; return IO_OK; }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return IO_WANT_WRITE;
            return IO_ERROR;
        }
    }

    ERR_clear_error();
    int r = SSL_write_ex(s->ssl, buf, len, out);
    if (r == 1) return IO_OK;
    // IO_WANT_WRITE 면 같은 데이터(write_buf 의 같은 구간)를 EPOLLOUT 후 다시 보내야 함
    return map_ssl_error(s->ssl, r);
}

int conn_tls_version(const ClientSession* s)
{
    return s->ssl ? SSL_version(s->ssl) : 0;
}

void conn_tls_close(ClientSession* s)
{
    if (!s->ssl) return;
    // 핸드셰이크가 끝난 연결만 close_notify 를 한 번 보냄 (상대 응답은 기다리지 않음)
    if (SSL_is_init_finished(s->ssl)) {
        ERR_clear_error();
        SSL_shutdown(s->ssl);
    }
    ERR_clear_error();
    SSL_free(s->ssl);
    s->ssl = NULL;
}
