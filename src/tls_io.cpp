#include "tls_io.h"

#include <cerrno>
#include <unistd.h>
#include <sys/socket.h>

IoStatus conn_read(ClientSession* s, char* buf, size_t len, size_t* out)
{
    *out = 0;
    for (;;) {
        ssize_t n = read(s->fd, buf, len);
        if (n > 0)  { *out = n; return IO_OK; }
        if (n == 0) return IO_CLOSED;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return IO_WANT_READ;
        return IO_ERROR;
    }
}

IoStatus conn_write(ClientSession* s, const char* buf, size_t len, int flags, size_t* out)
{
    *out = 0;
    for (;;) {
        ssize_t n = send(s->fd, buf, len, flags);
        if (n >= 0) { *out = n; return IO_OK; }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return IO_WANT_WRITE;
        return IO_ERROR;
    }
}
