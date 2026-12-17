#ifndef TLS_IO_H
#define TLS_IO_H

// 세션 I/O 계층: epoll.cpp 는 read/write/send 대신 이 함수들만 호출한다.
// 지금은 평문 소켓만 지원. 다음 단계에서 여기에 TLS 를 끼워 넣는다.
// HTTP 파서, 세션 풀, 파일 캐시는 이 계층 아래를 전혀 모른다.

#include "session.h"
#include <cstddef>

// 이벤트 루프 안에서는 예외 대신 상태값으로 처리
// (WANT_READ / WANT_WRITE 는 에러가 아니라 "나중에 다시" 라는 정상 흐름)
enum IoStatus {
    IO_OK,          // out 바이트 처리됨
    IO_WANT_READ,   // 읽기 가능해질 때까지 대기 -> EPOLLIN
    IO_WANT_WRITE,  // 쓰기 가능해질 때까지 대기 -> EPOLLOUT
    IO_CLOSED,      // 상대가 정상 종료 (EOF / close_notify)
    IO_ERROR        // 복구 불가 -> 세션 종료
};

IoStatus conn_read(ClientSession* s, char* buf, size_t len, size_t* out);
// flags 는 평문 send() 에만 적용 (MSG_MORE 등)
IoStatus conn_write(ClientSession* s, const char* buf, size_t len, int flags, size_t* out);

#endif
