#include "server.h"
#include "session.h"
#include "http_parser.h"
#include "tls_io.h"
#include "stats.h"

#include <iostream>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/sendfile.h>
#include <netinet/tcp.h>

using std::cout;
using std::endl;

#define MAX_EVENTS 1024

// 세션이 기다릴 이벤트를 바꿈 (EPOLLIN 또는 EPOLLOUT)
// TLS 는 읽다가 쓰기를, 쓰다가 읽기를 요구할 수 있어서 상태와 별개로 관리
static void set_events(int epoll_fd, ClientSession* s, uint32_t want)
{
    struct epoll_event ev;
    ev.events = want | EPOLLET | EPOLLRDHUP;
    ev.data.ptr = s;
    epoll_ctl(epoll_fd, EPOLL_CTL_MOD, s->fd, &ev);
}

// TLS: 헤더 뒤 빈 공간에 파일 본문 앞부분을 붙임
//  헤더와 본문을 따로 SSL_write 하면 TLS 레코드(= TCP 세그먼트)가 2개로 나뉘고,
//  Nagle 알고리즘이 두 번째 세그먼트를 첫 세그먼트의 ACK 가 올 때까지 붙잡는다.
//  클라이언트는 delayed ACK 로 최대 40ms 늦게 ACK 하므로 요청마다 ~40ms 지연이 생김.
//  (평문은 MSG_MORE + sendfile 로 이미 묶어서 보냄)
//  요청당 한 번만 호출 -> WANT_WRITE 재시도 중에 버퍼 내용이 바뀌는 일은 없음
static void tls_coalesce_body(ClientSession* s)
{
    if (!s->ssl || s->file_remain == 0) return;

    size_t space = sizeof(s->write_buf) - s->write_len;
    size_t want = s->file_remain < space ? s->file_remain : space;
    if (want == 0) return;

    ssize_t n = pread(s->file_fd, s->write_buf + s->write_len, want, s->file_off);
    if (n <= 0) return;   // 실패하면 handle_write 의 pread 에서 다시 처리

    s->write_len += n;
    s->file_off += n;
    s->file_remain -= n;
}

//read_buf에 완성된 요청이 있으면 처리하고 쓰기 모드로 전환
static void try_process(int epoll_fd, ClientSession* s)
{
    if(s->state!=STATE_READING_HEADER) return;
    if(strstr(s->read_buf, "\r\n\r\n")==NULL) return; // 아직 헤더 미완성

    handle_request(s);
    stats_record_response(s->write_buf, s->ssl != NULL);
    tls_coalesce_body(s);
    set_events(epoll_fd, s, EPOLLOUT);
}

// Non-blocking Read Handler
static void handle_read(int epoll_fd, ClientSession* s)
{
    s->last_active = time(NULL);

    while (1) {
        size_t space = sizeof(s->read_buf) - s->read_pos - 1;
        if (space == 0) { close_session(epoll_fd, s); return; } // 헤더가 버퍼보다 큼

        size_t bytes = 0;
        IoStatus st = conn_read(s, s->read_buf + s->read_pos, space, &bytes);

        if (st == IO_WANT_READ) {
            // 더 이상 읽을 데이터 없음.
            // TLS 는 이 값이 나올 때까지 읽어야 OpenSSL 내부 버퍼까지 비워짐 (ET 모드 주의)
            set_events(epoll_fd, s, EPOLLIN);
            break;
        }
        if (st == IO_WANT_WRITE) {
            // TLS 가 읽는 도중 쓰기를 요구 (KeyUpdate 등) -> 쓰기 가능해지면 다시 읽기
            set_events(epoll_fd, s, EPOLLOUT);
            return;
        }
        if (st != IO_OK) {          // IO_CLOSED(EOF) 또는 IO_ERROR
            close_session(epoll_fd, s);
            return;
        }

        s->read_pos += bytes;
        s->read_buf[s->read_pos] = '\0';

        try_process(epoll_fd, s);
        if(s->state==STATE_WRITING) break;
    }
}

// TLS Handshake Handler (HTTPS 연결만)
static void handle_handshake(int epoll_fd, ClientSession* s)
{
    s->last_active = time(NULL);

    IoStatus st = conn_handshake(s);
    if (st == IO_WANT_READ)  { set_events(epoll_fd, s, EPOLLIN);  return; }
    if (st == IO_WANT_WRITE) { set_events(epoll_fd, s, EPOLLOUT); return; }
    if (st != IO_OK) {
        g_stats.hs_fail++;
        close_session(epoll_fd, s);
        return;
    }

    // 통계: 핸드셰이크 시간 (accept 부터 완료까지, 왕복 지연 포함)
    uint64_t took = now_us() - s->hs_start_us;
    g_stats.hs_ok++;
    g_stats.hs_time_us_sum += took;
    if (took > g_stats.hs_time_us_max) g_stats.hs_time_us_max = took;
    int ver = conn_tls_version(s);
    if (ver == 0x0304) g_stats.tls13++;
    else if (ver == 0x0303) g_stats.tls12++;

    // 핸드셰이크 완료 -> 이후는 평문 HTTP 와 똑같이 처리
    s->state = STATE_READING_HEADER;
    // 클라이언트가 핸드셰이크 마지막 메시지와 함께 HTTP 요청을 이미 보냈을 수 있음.
    // 그 데이터는 이미 소켓에서 읽혀 OpenSSL 안에 있을 수 있어서 epoll 이 다시 안 깨움 -> 바로 읽기
    handle_read(epoll_fd, s);
}

// Non-blocking Write Handler
static void handle_write(int epoll_fd, ClientSession* s)
{
    s->last_active = time(NULL);

    while (1)
    {
        // [1단계] write_buf 에 있는 것 전송
        //   - 처음엔 헤더(또는 짧은 에러 응답 전체)
        //   - TLS 면 이후 파일 본문 조각도 여기 담겨서 전송됨
        while (s->write_pos < s->write_len)
        {
            int flags = (!s->ssl && s->file_remain > 0) ? MSG_MORE : 0;
            size_t bytes = 0;
            IoStatus st = conn_write(s, s->write_buf + s->write_pos,
                                     s->write_len - s->write_pos, flags, &bytes);

            if (st == IO_WANT_WRITE) { set_events(epoll_fd, s, EPOLLOUT); return; } // 송신 버퍼 가득 참
            if (st == IO_WANT_READ)  { set_events(epoll_fd, s, EPOLLIN);  return; } // TLS 가 읽기를 요구
            if (st != IO_OK)         { close_session(epoll_fd, s);        return; }
            s->write_pos += bytes;
            if (s->ssl) g_stats.bytes_https += bytes;
            else        g_stats.bytes_http  += bytes;
        }

        if (s->file_remain == 0) break; // 보낼 본문 없음 -> 전송 완료

        if (!s->ssl)
        {
            // [2단계-평문] 파일 본문을 sendfile로 전송 (커널 안에서 복사, zero-copy)
            while(s->file_remain>0)
            {
                ssize_t sent=sendfile(s->fd, s->file_fd, &s->file_off, s->file_remain);
                if(sent<0)
                {
                    if(errno==EAGAIN || errno==EWOULDBLOCK) return;
                    if(errno==EINTR) continue;
                    close_session(epoll_fd, s);
                    return;
                }
                if(sent==0)
                {
                    // 전송 도중 파일이 잘린 경우: Content-Length를 지킬 수 없으니 연결 종료
                    close_session(epoll_fd, s);
                    return;
                }
                s->file_remain -= sent;
                g_stats.bytes_http += sent;
            }
            break;
        }

        // [2단계-TLS] sendfile 은 암호화를 못 하므로 (kTLS 없이는)
        //  파일 조각을 write_buf 로 읽어온 뒤 1단계 루프에서 SSL_write 로 보냄.
        //  write_buf 를 다 보내기 전엔 다시 채우지 않음 -> WANT_WRITE 재시도 시 같은 데이터 보장
        size_t chunk = s->file_remain < sizeof(s->write_buf) ? s->file_remain : sizeof(s->write_buf);
        ssize_t n = pread(s->file_fd, s->write_buf, chunk, s->file_off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close_session(epoll_fd, s); return; } // 읽기 실패 또는 파일이 잘림

        s->write_pos = 0;
        s->write_len = n;
        s->file_off += n;
        s->file_remain -= n;
    }

    //[전송 완료] keep-alive
    if(!s->keep_alive)
    {
        close_session(epoll_fd, s);
        return;
    }
    //keep-alive:연결은 유지하고 다음 요청을 기다림
    reset_session(s);
    set_events(epoll_fd, s, EPOLLIN);

    try_process(epoll_fd, s); // 이미 받아둔 다음 요청이 있으면 바로 처리

    // TLS: 다음 요청이 OpenSSL 내부 버퍼에 남아 있으면 소켓은 비어 있어서 epoll 이 안 깨움
    if (s->ssl && s->state == STATE_READING_HEADER)
        handle_read(epoll_fd, s);
}

// 대기 중인 접속을 모두 accept (tls=true 면 HTTPS 연결로 세팅)
static void accept_all(int epoll_fd, int listen_fd, bool tls)
{
    // EAGAIN이 뜰 때까지 반복하여 대기 중인 모든 접속 요청 처리
    while (1) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(listen_fd, (struct sockaddr*)&client_addr, &client_len);

        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break; // 정상 소진
            if (errno == EINTR) continue;                       // 시그널로 중단
            break;
        }

        // Non-blocking 전환
        fcntl(client_fd, F_SETFL, fcntl(client_fd, F_GETFL, 0) | O_NONBLOCK);

        ClientSession* s = create_session(client_fd);
        if (!s) {
            // 풀이 가득 참: 받을 수 없는 연결은 바로 닫음
            g_stats.rejected_pool_full++;
            close(client_fd);
            continue;
        }

        if (tls) {
            if (!conn_tls_attach(s)) {
                // epoll 등록 전이라 close_session 의 EPOLL_CTL_DEL 은 실패해도 무해
                close_session(epoll_fd, s);
                continue;
            }
            s->state = STATE_HANDSHAKE;  // 첫 이벤트는 ClientHello 수신

            // TLS 는 MSG_MORE 로 묶을 수 없어서 Nagle 지연을 끔 (큰 파일의 마지막 조각 등)
            int one = 1;
            setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            s->hs_start_us = now_us();
            g_stats.conn_https++;
        } else {
            g_stats.conn_http++;
        }

        struct epoll_event ev;
        ev.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
        ev.data.ptr = s;
        if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, client_fd, &ev) < 0) {
            // 등록 실패 시에도 세션과 소켓을 정리
            close_session(epoll_fd, s);
        }
    }
}

// Event Loop
void run_event_loop(int epoll_fd, int listen_fd, int tls_listen_fd)
{
    signal(SIGPIPE, SIG_IGN);
    struct epoll_event events[MAX_EVENTS];

    while (1)
    {
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, 1000); // 1s timeout

        for (int i = 0; i < nfds; i++)
        {
            // Listen socket: 새 연결
            if (events[i].data.fd == listen_fd) {
                accept_all(epoll_fd, listen_fd, false);
            }
            else if (tls_listen_fd >= 0 && events[i].data.fd == tls_listen_fd) {
                accept_all(epoll_fd, tls_listen_fd, true);
            }
            // 클라이언트 입출력 처리
            else {
                ClientSession* s = (ClientSession*)events[i].data.ptr;

                if (events[i].events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
                    if (s->state == STATE_HANDSHAKE) g_stats.hs_fail++; // 핸드셰이크 도중 끊김
                    close_session(epoll_fd, s);
                    continue;
                }

                // 이벤트 종류가 아니라 세션 상태로 분기:
                // TLS 는 읽기 상태에서 EPOLLOUT 을, 쓰기 상태에서 EPOLLIN 을 기다릴 수 있음
                switch (s->state) {
                    case STATE_HANDSHAKE:      handle_handshake(epoll_fd, s); break;
                    case STATE_READING_HEADER: handle_read(epoll_fd, s);      break;
                    case STATE_WRITING:        handle_write(epoll_fd, s);     break;
                    default: break;
                }
            }
        }
        // [타임아웃 체크 로직]
        time_t current_time = time(NULL);
        const double TIMEOUT_LIMIT = 10.0;

        for (auto it = g_sessions.begin(); it != g_sessions.end();)
        {
            ClientSession* s = *it;
            if (current_time - s->last_active > TIMEOUT_LIMIT)
            {
                cout << "Session timeout! FD: " << s->fd << endl;
                g_stats.timeouts++;
                if (s->state == STATE_HANDSHAKE) g_stats.hs_fail++; // 핸드셰이크 도중 멈춘 연결
                close_session(epoll_fd, s);   // 이 안에서 g_sessions.erase 호출
                it = g_sessions.begin();
            } else {
                ++it;
            }
        }
    }
}