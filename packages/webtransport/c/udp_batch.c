#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

static uint8_t rhage_dummy_byte = 0;

#if defined(__APPLE__)
#include <dlfcn.h>

struct rhage_msghdr_x {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
    size_t msg_datalen;
};

typedef ssize_t (*rhage_sendmsg_x_fn)(int s, const struct rhage_msghdr_x *msgp, unsigned int cnt, int flags);
typedef ssize_t (*rhage_recvmsg_x_fn)(int s, struct rhage_msghdr_x *msgp, unsigned int cnt, int flags);

static pthread_once_t rhage_x_once = PTHREAD_ONCE_INIT;
static rhage_sendmsg_x_fn rhage_sendmsg_x_ptr = NULL;
static rhage_recvmsg_x_fn rhage_recvmsg_x_ptr = NULL;

static void rhage_init_x_syms(void) {
    if (sizeof(rhage_sendmsg_x_ptr) == sizeof(void *)) {
        void *sym = dlsym(RTLD_DEFAULT, "sendmsg_x");
        if (sym != NULL) {
            memcpy(&rhage_sendmsg_x_ptr, &sym, sizeof(rhage_sendmsg_x_ptr));
        }
    }
    if (sizeof(rhage_recvmsg_x_ptr) == sizeof(void *)) {
        void *sym = dlsym(RTLD_DEFAULT, "recvmsg_x");
        if (sym != NULL) {
            memcpy(&rhage_recvmsg_x_ptr, &sym, sizeof(rhage_recvmsg_x_ptr));
        }
    }
}

static rhage_sendmsg_x_fn rhage_resolve_sendmsg_x(void) {
    (void)pthread_once(&rhage_x_once, rhage_init_x_syms);
    return rhage_sendmsg_x_ptr;
}

static rhage_recvmsg_x_fn rhage_resolve_recvmsg_x(void) {
    (void)pthread_once(&rhage_x_once, rhage_init_x_syms);
    return rhage_recvmsg_x_ptr;
}
#endif

#define RHAGE_MAX_BATCH 64

int32_t rhage_udp_backend(void) {
#if defined(__linux__)
    return 1;
#elif defined(__APPLE__)
    if (rhage_resolve_sendmsg_x() != NULL && rhage_resolve_recvmsg_x() != NULL) {
        return 2;
    }
    return 0;
#else
    return 0;
#endif
}

static int rhage_set_fd_flags(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) {
        return -1;
    }
    int fdfl = fcntl(fd, F_GETFD, 0);
    if (fdfl < 0 || fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC) < 0) {
        return -1;
    }
    return 0;
}

static int rhage_fill_sockaddr(
    struct sockaddr_storage *ss,
    socklen_t *out_len,
    uint8_t family,
    const uint8_t *ip16,
    uint16_t port
) {
    if (ip16 == NULL) {
        errno = EINVAL;
        return -1;
    }
    memset(ss, 0, sizeof(*ss));
    if (family == 4) {
        struct sockaddr_in *sin = (struct sockaddr_in *)ss;
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
        sin->sin_len = (uint8_t)sizeof(*sin);
#endif
        sin->sin_family = AF_INET;
        sin->sin_port = htons(port);
        memcpy(&sin->sin_addr, ip16, 4);
        *out_len = (socklen_t)sizeof(*sin);
        return 0;
    }
    if (family == 6) {
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)ss;
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
        sin6->sin6_len = (uint8_t)sizeof(*sin6);
#endif
        sin6->sin6_family = AF_INET6;
        sin6->sin6_port = htons(port);
        memcpy(&sin6->sin6_addr, ip16, 16);
        *out_len = (socklen_t)sizeof(*sin6);
        return 0;
    }
    errno = EAFNOSUPPORT;
    return -1;
}

static void rhage_extract_sockaddr(
    const struct sockaddr_storage *ss,
    uint8_t *out_family,
    uint8_t *out_ip16,
    uint16_t *out_port
) {
    memset(out_ip16, 0, 16);
    if (ss->ss_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ss;
        *out_family = 4;
        memcpy(out_ip16, &sin->sin_addr, 4);
        *out_port = ntohs(sin->sin_port);
        return;
    }
    if (ss->ss_family == AF_INET6) {
        const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ss;
        *out_family = 6;
        memcpy(out_ip16, &sin6->sin6_addr, 16);
        *out_port = ntohs(sin6->sin6_port);
        return;
    }
    *out_family = 0;
    *out_port = 0;
}

static int rhage_is_wouldblock_send(int err) {
    return err == EAGAIN || err == EWOULDBLOCK || err == ENOBUFS;
}

int32_t rhage_udp_bind(
    const uint8_t *ip_bytes,
    size_t ip_len,
    uint16_t port,
    int32_t buf_bytes
) {
    if (ip_bytes == NULL) {
        errno = EINVAL;
        return -1;
    }
    int af = 0;
    if (ip_len == 4) {
        af = AF_INET;
    } else if (ip_len == 16) {
        af = AF_INET6;
    } else {
        errno = EINVAL;
        return -1;
    }

    int fd = socket(af, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }

    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, (socklen_t)sizeof(one));
    if (af == AF_INET6) {
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, (socklen_t)sizeof(one)) < 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
    }
    if (buf_bytes > 0) {
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf_bytes, (socklen_t)sizeof(buf_bytes));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf_bytes, (socklen_t)sizeof(buf_bytes));
    }
    if (rhage_set_fd_flags(fd) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }

    uint8_t ip16[16];
    memset(ip16, 0, sizeof(ip16));
    memcpy(ip16, ip_bytes, ip_len);
    struct sockaddr_storage ss;
    socklen_t slen = 0;
    if (rhage_fill_sockaddr(&ss, &slen, ip_len == 4 ? 4 : 6, ip16, port) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (bind(fd, (const struct sockaddr *)&ss, slen) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int32_t rhage_udp_getsock_port(int32_t fd) {
    struct sockaddr_storage ss;
    socklen_t slen = (socklen_t)sizeof(ss);
    memset(&ss, 0, sizeof(ss));
    if (getsockname(fd, (struct sockaddr *)&ss, &slen) < 0) {
        return -1;
    }
    if (ss.ss_family == AF_INET) {
        return (int32_t)ntohs(((const struct sockaddr_in *)&ss)->sin_port);
    }
    if (ss.ss_family == AF_INET6) {
        return (int32_t)ntohs(((const struct sockaddr_in6 *)&ss)->sin6_port);
    }
    errno = EAFNOSUPPORT;
    return -1;
}

int32_t rhage_udp_close(int32_t fd) {
    if (fd < 0) {
        return 0;
    }
    return close(fd);
}

int32_t rhage_udp_send_one(
    int32_t fd,
    uint8_t family,
    const uint8_t *ip16,
    size_t ip16_len,
    uint16_t port,
    const uint8_t *data,
    size_t data_len
) {
    if (ip16 == NULL || ip16_len < 16 || (data_len > 0 && data == NULL)) {
        errno = EINVAL;
        return -1;
    }
    struct sockaddr_storage ss;
    socklen_t slen = 0;
    if (rhage_fill_sockaddr(&ss, &slen, family, ip16, port) < 0) {
        return -1;
    }
    const void *buf = data_len == 0 ? (const void *)&rhage_dummy_byte : (const void *)data;
    ssize_t rc;
    do {
        rc = sendto(fd, buf, data_len, 0, (const struct sockaddr *)&ss, slen);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        if (rhage_is_wouldblock_send(errno)) {
            return 0;
        }
        return -1;
    }
    return 1;
}

int32_t rhage_udp_send_batch(
    int32_t fd,
    const uint8_t *families,
    size_t families_len,
    const uint8_t *ips16,
    size_t ips16_len,
    const uint16_t *ports,
    size_t ports_len,
    const uint8_t *data,
    size_t data_len,
    const uint32_t *offsets,
    size_t offsets_len,
    const uint32_t *lens,
    size_t lens_len,
    uint32_t count
) {
    if (count == 0) {
        return 0;
    }
    uint32_t n = count > RHAGE_MAX_BATCH ? RHAGE_MAX_BATCH : count;
    if (
        families == NULL ||
        ips16 == NULL ||
        ports == NULL ||
        offsets == NULL ||
        lens == NULL ||
        families_len < n ||
        ports_len < n ||
        offsets_len < n ||
        lens_len < n ||
        ips16_len / 16 < n
    ) {
        errno = EINVAL;
        return -1;
    }

    struct sockaddr_storage addrs[RHAGE_MAX_BATCH];
    socklen_t addr_lens[RHAGE_MAX_BATCH];
    struct iovec iovs[RHAGE_MAX_BATCH];

    for (uint32_t i = 0; i < n; i++) {
        size_t off = (size_t)offsets[i];
        size_t len = (size_t)lens[i];
        if (off > data_len || len > data_len - off) {
            errno = EINVAL;
            return -1;
        }
        if (len > 0 && data == NULL) {
            errno = EINVAL;
            return -1;
        }
        if (rhage_fill_sockaddr(&addrs[i], &addr_lens[i], families[i], ips16 + (size_t)i * 16, ports[i]) < 0) {
            return -1;
        }
        iovs[i].iov_base = len == 0 ? (void *)&rhage_dummy_byte : (void *)(data + off);
        iovs[i].iov_len = len;
    }

#if defined(__linux__)
    struct mmsghdr msgs[RHAGE_MAX_BATCH];
    memset(msgs, 0, sizeof(msgs));
    for (uint32_t i = 0; i < n; i++) {
        msgs[i].msg_hdr.msg_name = &addrs[i];
        msgs[i].msg_hdr.msg_namelen = addr_lens[i];
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }
    int sent;
    do {
        sent = sendmmsg(fd, msgs, n, 0);
    } while (sent < 0 && errno == EINTR);
    if (sent < 0) {
        if (rhage_is_wouldblock_send(errno)) {
            return 0;
        }
        return -1;
    }
    return sent;
#elif defined(__APPLE__)
    rhage_sendmsg_x_fn fn = rhage_resolve_sendmsg_x();
    if (fn != NULL) {
        struct rhage_msghdr_x msgs[RHAGE_MAX_BATCH];
        memset(msgs, 0, sizeof(msgs));
        for (uint32_t i = 0; i < n; i++) {
            msgs[i].msg_name = &addrs[i];
            msgs[i].msg_namelen = addr_lens[i];
            msgs[i].msg_iov = &iovs[i];
            msgs[i].msg_iovlen = 1;
            msgs[i].msg_datalen = iovs[i].iov_len;
        }
        ssize_t sent;
        do {
            sent = fn(fd, msgs, n, 0);
        } while (sent < 0 && errno == EINTR);
        if (sent >= 0) {
            return (int32_t)sent;
        }
        if (rhage_is_wouldblock_send(errno)) {
            return 0;
        }
        if (errno != ENOSYS && errno != EOPNOTSUPP && errno != EINVAL) {
            return -1;
        }
    }
#endif

    int32_t sent_fallback = 0;
    for (uint32_t i = 0; i < n; i++) {
        ssize_t rc;
        do {
            rc = sendto(
                fd,
                iovs[i].iov_base,
                iovs[i].iov_len,
                0,
                (const struct sockaddr *)&addrs[i],
                addr_lens[i]
            );
        } while (rc < 0 && errno == EINTR);
        if (rc < 0) {
            if (rhage_is_wouldblock_send(errno)) {
                break;
            }
            if (sent_fallback > 0) {
                break;
            }
            return -1;
        }
        sent_fallback++;
    }
    return sent_fallback;
}

int32_t rhage_udp_recv_batch(
    int32_t fd,
    uint8_t *data,
    size_t data_len,
    uint32_t stride,
    uint32_t *out_lens,
    size_t out_lens_len,
    uint8_t *out_families,
    size_t out_families_len,
    uint8_t *out_ips16,
    size_t out_ips16_len,
    uint16_t *out_ports,
    size_t out_ports_len,
    uint32_t max_count
) {
    if (max_count == 0 || stride == 0) {
        return 0;
    }
    uint32_t n = max_count > RHAGE_MAX_BATCH ? RHAGE_MAX_BATCH : max_count;
    if (
        data == NULL ||
        out_lens == NULL ||
        out_families == NULL ||
        out_ips16 == NULL ||
        out_ports == NULL ||
        out_lens_len < n ||
        out_families_len < n ||
        out_ips16_len / 16 < n ||
        out_ports_len < n ||
        data_len / n < (size_t)stride
    ) {
        errno = EINVAL;
        return -1;
    }

    struct sockaddr_storage addrs[RHAGE_MAX_BATCH];
    struct iovec iovs[RHAGE_MAX_BATCH];

    for (uint32_t i = 0; i < n; i++) {
        memset(&addrs[i], 0, sizeof(addrs[i]));
        iovs[i].iov_base = data + (size_t)i * (size_t)stride;
        iovs[i].iov_len = stride;
    }

#if defined(__linux__)
    struct mmsghdr msgs[RHAGE_MAX_BATCH];
    memset(msgs, 0, sizeof(msgs));
    for (uint32_t i = 0; i < n; i++) {
        msgs[i].msg_hdr.msg_name = &addrs[i];
        msgs[i].msg_hdr.msg_namelen = (socklen_t)sizeof(addrs[i]);
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }
    int got;
    do {
        got = recvmmsg(fd, msgs, n, MSG_DONTWAIT, NULL);
    } while (got < 0 && errno == EINTR);
    if (got < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        return -1;
    }
    int32_t kept = 0;
    for (int i = 0; i < got; i++) {
        if ((msgs[i].msg_hdr.msg_flags & MSG_TRUNC) != 0) {
            continue;
        }
        uint32_t len = msgs[i].msg_len;
        if (len > stride) {
            len = stride;
        }
        if (kept != i && len > 0) {
            memmove(data + (size_t)kept * (size_t)stride, data + (size_t)i * (size_t)stride, len);
        }
        out_lens[kept] = len;
        rhage_extract_sockaddr(&addrs[i], &out_families[kept], out_ips16 + (size_t)kept * 16, &out_ports[kept]);
        kept++;
    }
    return kept;
#elif defined(__APPLE__)
    rhage_recvmsg_x_fn fn = rhage_resolve_recvmsg_x();
    if (fn != NULL) {
        struct rhage_msghdr_x msgs[RHAGE_MAX_BATCH];
        memset(msgs, 0, sizeof(msgs));
        for (uint32_t i = 0; i < n; i++) {
            msgs[i].msg_name = &addrs[i];
            msgs[i].msg_namelen = (socklen_t)sizeof(addrs[i]);
            msgs[i].msg_iov = &iovs[i];
            msgs[i].msg_iovlen = 1;
            msgs[i].msg_datalen = stride;
        }
        ssize_t got;
        do {
            got = fn(fd, msgs, n, 0);
        } while (got < 0 && errno == EINTR);
        if (got >= 0) {
            int32_t kept = 0;
            for (ssize_t i = 0; i < got; i++) {
                if ((msgs[i].msg_flags & MSG_TRUNC) != 0) {
                    continue;
                }
                size_t raw_len = msgs[i].msg_datalen;
                uint32_t len = raw_len > (size_t)stride ? stride : (uint32_t)raw_len;
                if ((ssize_t)kept != i && len > 0) {
                    memmove(data + (size_t)kept * (size_t)stride, data + (size_t)i * (size_t)stride, len);
                }
                out_lens[kept] = len;
                rhage_extract_sockaddr(&addrs[i], &out_families[kept], out_ips16 + (size_t)kept * 16, &out_ports[kept]);
                kept++;
            }
            return kept;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        if (errno != ENOSYS && errno != EOPNOTSUPP && errno != EINVAL) {
            return -1;
        }
    }
#endif

    int32_t got_fallback = 0;
    for (uint32_t i = 0; i < n; i++) {
        struct msghdr mh;
        memset(&mh, 0, sizeof(mh));
        memset(&addrs[got_fallback], 0, sizeof(addrs[got_fallback]));
        iovs[got_fallback].iov_base = data + (size_t)got_fallback * (size_t)stride;
        iovs[got_fallback].iov_len = stride;
        mh.msg_name = &addrs[got_fallback];
        mh.msg_namelen = (socklen_t)sizeof(addrs[got_fallback]);
        mh.msg_iov = &iovs[got_fallback];
        mh.msg_iovlen = 1;
        ssize_t rc;
        do {
            rc = recvmsg(fd, &mh, 0);
        } while (rc < 0 && errno == EINTR);
        if (rc < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (got_fallback > 0) {
                break;
            }
            return -1;
        }
        if ((mh.msg_flags & MSG_TRUNC) != 0) {
            continue;
        }
        uint32_t len = (size_t)rc > (size_t)stride ? stride : (uint32_t)rc;
        out_lens[got_fallback] = len;
        rhage_extract_sockaddr(&addrs[got_fallback], &out_families[got_fallback], out_ips16 + (size_t)got_fallback * 16, &out_ports[got_fallback]);
        got_fallback++;
    }
    return got_fallback;
}
