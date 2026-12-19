#ifndef TLS_IO_H
#define TLS_IO_H

// 세션 I/O 계층: epoll.cpp 는 read/write/send 대신 이 함수들만 호출한다.
//  - s->ssl == NULL  -> 평문 소켓 (기존 동작 그대로)
//  - s->ssl != NULL  -> OpenSSL 로 암호화/복호화
// HTTP 파서, 세션 풀, 파일 캐시는 TLS 를 전혀 모른다.

#include "session.h"
#include <cstddef>

namespace tls { class TlsContext; }

// main.cpp 에서 생성. NULL 이면 HTTPS 비활성
extern tls::TlsContext* g_tls_ctx;

// 이벤트 루프 안에서는 예외 대신 상태값으로 처리
// (WANT_READ / WANT_WRITE 는 에러가 아니라 "나중에 다시" 라는 정상 흐름)
enum IoStatus {
    IO_OK,          // out 바이트 처리됨
    IO_WANT_READ,   // 읽기 가능해질 때까지 대기 -> EPOLLIN
    IO_WANT_WRITE,  // 쓰기 가능해질 때까지 대기 -> EPOLLOUT
    IO_CLOSED,      // 상대가 정상 종료 (EOF / close_notify)
    IO_ERROR        // 복구 불가 -> 세션 종료
};

// accept 직후 호출: SSL 객체를 만들어 세션에 붙임. 실패 시 false
bool conn_tls_attach(ClientSession* s);

// TLS 핸드셰이크 한 단계 진행
IoStatus conn_handshake(ClientSession* s);

IoStatus conn_read(ClientSession* s, char* buf, size_t len, size_t* out);
// flags 는 평문 send() 에만 적용 (MSG_MORE 등)
IoStatus conn_write(ClientSession* s, const char* buf, size_t len, int flags, size_t* out);

// 협상된 TLS 버전 (TLS1_3_VERSION=0x0304, TLS1_2_VERSION=0x0303). 평문이면 0
int conn_tls_version(const ClientSession* s);

// close_session 에서 호출: close_notify 전송 + SSL 해제
void conn_tls_close(ClientSession* s);

#endif
