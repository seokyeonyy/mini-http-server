#ifndef SERVER_H
#define SERVER_H
 
// tls_listen_fd 가 -1 이면 HTTPS 없이 HTTP 만 처리
void run_event_loop(int epoll_fd, int listen_fd, int tls_listen_fd);

#endif