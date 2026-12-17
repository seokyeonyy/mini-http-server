#include "tls.h"
#include <openssl/err.h>

#include <csignal>
#include <iostream>

namespace tls{
std::string drain_errors()
{
    std::string out;
    char buf[256];
    while (unsigned long e = ERR_get_error()){
        ERR_error_string_n(e, buf, sizeof(buf));
        if(!out.empty())out += "|";
        out+=buf;
    }
    return out.empty() ? "unkown error":out;

}

TlsContext::TlsContext(const std::string& cert_path, const std::string& key_path)
{
    // 끊긴 소켓에 write 할 때 프로세스가 죽지 않도록
    std::signal(SIGPIPE, SIG_IGN);

    // OpenSSL 1.1.0+ 는 라이브러리 초기화 자동
    ctx_.reset(SSL_CTX_new(TLS_server_method()));
    if(!ctx_) throw TlsError("SSL_CTX_new");

    // TLS 1.2 미만 거부
    if(!SSL_CTX_set_min_proto_version(ctx_.get(), TLS1_2_VERSION))
        throw TlsError("set_min_proto_version");

    // 인증서 체인 + 개인키
    if(SSL_CTX_use_certificate_chain_file(ctx_.get(), cert_path.c_str())!=1)
        throw TlsError("use_certificate_chain_file("+ cert_path + ")");
        
    if (SSL_CTX_use_PrivateKey_file(ctx_.get(), key_path.c_str(), SSL_FILETYPE_PEM) != 1)
        throw TlsError("use_PrivateKey_file(" + key_path + ")");

    if (SSL_CTX_check_private_key(ctx_.get())!=1)
        throw TlsError("check_private_key");

    // non-blocking 필수 모드
    //  - PARTIAL_WRITE: SSL_write 가 일부만 쓰고 반환 가능
    //  - ACCEPT_MOVING_WRITE_BUFFER: WANT_WRITE 재시도 시 버퍼 주소가 바뀌어도 허용

    SSL_CTX_set_mode(ctx_.get(), SSL_MODE_ENABLE_PARTIAL_WRITE|SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    // close_notify 없이 끊긴 연결을 에러 대신 EOF 로 처리 (OpenSSL 3.x)
    // 서버 측 암호 선호 순서 사용
    SSL_CTX_set_options(ctx_.get(), SSL_OP_IGNORE_UNEXPECTED_EOF|SSL_OP_CIPHER_SERVER_PREFERENCE);

    // 세션 캐시 (재접속 핸드셰이크 단축)
    SSL_CTX_set_session_cache_mode(ctx_.get(), SSL_SESS_CACHE_SERVER);

    std::cerr<<"[tls]context ready (" << OpenSSL_version(OPENSSL_VERSION)<<")\n";
}

SslPtr TlsContext::new_ssl(int fd) const
{
    SslPtr ssl(SSL_new(ctx_.get()));
    if(!ssl) throw TlsError("SSL_new");
    if(SSL_set_fd(ssl.get(), fd)!=1) throw TlsError("SSL_set_fd");
    SSL_set_accept_state(ssl.get());
    return ssl;
}


}