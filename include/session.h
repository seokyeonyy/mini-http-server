#ifndef SESSION_H
#define SESSION_H
#include <ctime>
#include <cstddef>
#include <vector>
#include <sys/types.h>

enum ConnState {
    STATE_HANDSHAKE,      // TLS 핸드셰이크 진행 중 (HTTPS 연결만)
    STATE_READING_HEADER,
    STATE_READING_BODY,
    STATE_PROCESSING,
    STATE_WRITING,
    STATE_DISCONNECTING
};

struct CacheEntry;
struct ssl_st;  // OpenSSL 의 SSL 타입 (헤더 전체를 include 하지 않으려고 전방 선언)

struct ClientSession {
    int fd;
    struct ssl_st* ssl;  // NULL 이면 평문 HTTP, 아니면 HTTPS
    long long hs_start_us; // 핸드셰이크 시작 시각 (통계용)
    ConnState state;

    char read_buf[8192];
    size_t read_pos;

    char write_buf[8192];
    size_t write_pos;
    size_t write_len;

    char method[16];
    char path[256];
    char version[16]; // HTTP/1.0, HTTP/1.1 (keep-alive 판단용)
    size_t content_length;

    int keep_alive;  // 이번 요청 후 연결을 유지할지
    size_t req_len;  // 이번 요청이 read_buf에서 차지한 바이트 수
    int req_count;  // 이 연결에서 처리한 요청 수
    time_t last_active;

    CacheEntry* file_entry;
    int file_fd; // 본문으로 보낼 파일 (-1이면 파일 본문 없음)
    off_t file_off; // 파일에서 다음에 보낼 위치
    size_t file_remain; // 남은 바이트 수


};

// 전역 세션 목록: 선언만 하고, 정의는 session.cpp에 있음
extern std::vector<ClientSession*> g_sessions;

ClientSession* create_session(int fd);
void close_session(int epoll_fd, ClientSession* s);
void reset_session(ClientSession* s);

#endif