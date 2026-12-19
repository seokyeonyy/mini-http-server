#include "server.h"
#include "session_pool.h"
#include "tls.h"
#include "tls_io.h"
#include "stats.h"

#include <iostream>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
using std::cout;
using std::endl;

#define HTTP_PORT  8080
#define HTTPS_PORT 8443

// listen 소켓 생성 + bind + listen + non-blocking + epoll 등록
// 실패하면 -1
static int make_listener(int epoll_fd, int port)
{
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == -1) {
        perror("socket failed");
        return -1;
    }

    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("bind failed");
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, SOMAXCONN) == -1) {
        perror("listen failed");
        close(listen_fd);
        return -1;
    }

    // listen 소켓 Non-blocking 설정
    fcntl(listen_fd, F_SETFL, fcntl(listen_fd, F_GETFL, 0) | O_NONBLOCK);

    struct epoll_event ev;
    ev.events = EPOLLIN | EPOLLET;
    ev.data.fd = listen_fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, listen_fd, &ev);
    return listen_fd;
}

int main() {
    // epoll 인스턴스 생성
    int epoll_fd = epoll_create1(0);

    int listen_fd = make_listener(epoll_fd, HTTP_PORT);
    if (listen_fd == -1) return 1;

    // TLS 컨텍스트: 인증서가 없거나 잘못되면 HTTPS 없이 HTTP 만 실행
    int tls_listen_fd = -1;
    tls::TlsContext* tls_ctx = NULL;
    try {
        tls_ctx = new tls::TlsContext("cert.pem", "key.pem");
        g_tls_ctx = tls_ctx;
        tls_listen_fd = make_listener(epoll_fd, HTTPS_PORT);
    } catch (const tls::TlsError& e) {
        std::cerr << "[tls] disabled: " << e.what() << '\n';
    }

    pool_init(); // 세션 풀 미리 확보
    stats_init();

    cout << "Server listening on port " << HTTP_PORT << " (http)" << endl;
    if (tls_listen_fd >= 0)
        cout << "Server listening on port " << HTTPS_PORT << " (https)" << endl;

    // 이벤트 루프 실행
    run_event_loop(epoll_fd, listen_fd, tls_listen_fd);

    close(listen_fd);
    if (tls_listen_fd >= 0) close(tls_listen_fd);
    delete tls_ctx;
    close(epoll_fd);
    return 0;
}
