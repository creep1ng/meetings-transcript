// Socket calls that Blood's std does not cover, such as polling one socket with a timeout. Descriptors are plain ints here.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <unistd.h>

// A leading '@' names an abstract socket.
int actas_sock_connect(const char *path) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    size_t n = strlen(path);
    if (n >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path, path, n);
    if (path[0] == '@') a.sun_path[0] = 0;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && connect(fd, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + n) == 0) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

int actas_sock_accept(int listener) { return accept4(listener, nullptr, nullptr, SOCK_CLOEXEC); }

bool actas_sock_waiting(int listener) {
    struct pollfd p = {.fd = listener, .events = POLLIN};
    return poll(&p, 1, 0) > 0;
}

// Bytes read, 0 when nothing arrived in time, -1 when the other side is gone.
int64_t actas_sock_recv(int fd, uint8_t *dst, size_t cap, int timeout_ms) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int ready = poll(&p, 1, timeout_ms);
    if (ready == 0 || (ready < 0 && errno == EINTR)) return 0;
    ssize_t n = recv(fd, dst, cap, 0);
    if (n < 0 && errno == EINTR) return 0;
    return n > 0 ? n : -1;
}

// False when the peer is gone, or has not read for two seconds.
bool actas_sock_send(int fd, const uint8_t *src, size_t n) {
    while (n) {
        ssize_t sent = send(fd, src, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent < 0) {
            struct pollfd p = {.fd = fd, .events = POLLOUT};
            if (errno == EINTR || (errno == EAGAIN && poll(&p, 1, 2000) > 0)) continue;
            return false;
        }
        src += sent;
        n -= sent;
    }
    return true;
}

uint32_t actas_uid(void) { return getuid(); }

void actas_sock_close(int fd) { close(fd); }

uint64_t actas_disk_free(const char *path) {
    struct statvfs st;
    return statvfs(path, &st) ? 0 : (uint64_t)st.f_bavail * st.f_frsize;
}
