/*
 * OunceKnife — local TCP 55556 Contents Delivery ("nim") server.
 * Ported from nx2-exfat-installer/source/nim_server.{h,c} by JmpCallPoo.
 */

#include "ok_exfat_internal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define OK_EXFAT_DELIVERY_MAGIC_REQUEST 0x7152444Cu /* "LDRq" */
#define OK_EXFAT_DELIVERY_MAGIC_REPLY   0x7352444Cu /* "LDRs" */

#define OK_EXFAT_MSG_EXIT                           0
#define OK_EXFAT_MSG_GET_META_PACKAGED_CONTENT_INFO 1
#define OK_EXFAT_MSG_GET_CONTENT                    2
#define OK_EXFAT_MSG_UPDATE_PROGRESS                4

#define OK_EXFAT_NIM_PORT        55556
#define OK_EXFAT_STREAM_CHUNK    (128 * 1024)

static pthread_t g_ok_exfat_nim_thread;
static bool g_ok_exfat_nim_started = false;
static atomic_bool g_ok_exfat_nim_active;
static const OkExfatFirmwareCatalog *g_ok_exfat_nim_catalog = NULL;

static atomic_bool g_ok_exfat_nim_stop_requested;
static atomic_int g_ok_exfat_nim_listen_state; /* 0 = starting, 1 = listening, -1 = failed */
static atomic_int g_ok_exfat_nim_bind_errno;
static atomic_bool g_ok_exfat_nim_client_ever_connected;
static atomic_bool g_ok_exfat_nim_client_connected;
static atomic_uint g_ok_exfat_nim_meta_served;
static atomic_uint g_ok_exfat_nim_content_served;
static atomic_ullong g_ok_exfat_nim_bytes_streamed;
static atomic_ullong g_ok_exfat_nim_total_reported;

static pthread_mutex_t g_ok_exfat_nim_err_mutex = PTHREAD_MUTEX_INITIALIZER;
static char g_ok_exfat_nim_last_error[160];

static u8 g_ok_exfat_nim_chunk_buf[OK_EXFAT_STREAM_CHUNK];

static void OkExfatNimSetError(const char *fmt, ...) {
    char buf[160];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    pthread_mutex_lock(&g_ok_exfat_nim_err_mutex);
    snprintf(g_ok_exfat_nim_last_error, sizeof(g_ok_exfat_nim_last_error), "%s", buf);
    pthread_mutex_unlock(&g_ok_exfat_nim_err_mutex);
    ok_exfat_log_printf("nim_err: %s\n", buf);
}

static bool OkExfatNimSendAll(int fd, const void *buf, size_t len) {
    const u8 *p = (const u8 *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static int OkExfatNimRecvExact(int fd, void *buf, size_t len) {
    u8 *p = (u8 *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n == 0) return (got == 0) ? 0 : -1;
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        got += (size_t)n;
    }
    return 1;
}

static bool OkExfatNimSendReplyHeader(int fd, u8 msg_id, s64 data_size) {
    u8 hdr[16] = {0};
    u32 magic = OK_EXFAT_DELIVERY_MAGIC_REPLY;
    memcpy(hdr + 0, &magic, 4);
    hdr[4] = msg_id;
    hdr[5] = 0;
    memset(hdr + 6, 0, 2);
    memcpy(hdr + 8, &data_size, 8);
    return OkExfatNimSendAll(fd, hdr, sizeof(hdr));
}

static void OkExfatNimHandleSession(int cli, u32 peer_ip) {
    ok_exfat_log_printf("nim: client connected (%u.%u.%u.%u)\n",
                        (peer_ip >> 24) & 0xffu, (peer_ip >> 16) & 0xffu,
                        (peer_ip >> 8) & 0xffu, peer_ip & 0xffu);
    atomic_store(&g_ok_exfat_nim_client_ever_connected, true);
    atomic_store(&g_ok_exfat_nim_client_connected, true);

    while (!atomic_load(&g_ok_exfat_nim_stop_requested)) {
        u8 hdr[16];
        int r = OkExfatNimRecvExact(cli, hdr, sizeof(hdr));
        if (r == 0) {
            ok_exfat_log_printf("nim: client closed connection\n");
            break;
        }
        if (r < 0) {
            OkExfatNimSetError("recv header error (errno=%d)", errno);
            break;
        }

        u32 magic = 0;
        u16 meta_size = 0;
        s64 data_size = 0;
        memcpy(&magic, hdr + 0, 4);
        u8 msg_id = hdr[4];
        memcpy(&meta_size, hdr + 6, 2);
        memcpy(&data_size, hdr + 8, 8);

        if (magic != OK_EXFAT_DELIVERY_MAGIC_REQUEST || data_size < 0 || meta_size > 0x1000) {
            OkExfatNimSetError("bad header magic=0x%08x id=%u meta=%u sz=%lld",
                               magic, msg_id, meta_size, (long long)data_size);
            break;
        }

        size_t rem_meta = meta_size;
        while (rem_meta > 0) {
            u8 sink[128];
            size_t step = rem_meta < sizeof(sink) ? rem_meta : sizeof(sink);
            if (OkExfatNimRecvExact(cli, sink, step) <= 0) goto done;
            rem_meta -= step;
        }

        if (msg_id == OK_EXFAT_MSG_EXIT) {
            ok_exfat_log_printf("nim: Exit received (metas=%u files=%u bytes=%llu)\n",
                                atomic_load(&g_ok_exfat_nim_meta_served),
                                atomic_load(&g_ok_exfat_nim_content_served),
                                (unsigned long long)atomic_load(&g_ok_exfat_nim_bytes_streamed));
            break;
        } else if (msg_id == OK_EXFAT_MSG_GET_META_PACKAGED_CONTENT_INFO) {
            if (data_size != 16) {
                OkExfatNimSetError("cmd1 invalid data_size=%lld", (long long)data_size);
                break;
            }
            u8 key_raw[16];
            if (OkExfatNimRecvExact(cli, key_raw, sizeof(key_raw)) <= 0) break;

            u64 tid = 0;
            u32 ver = 0;
            memcpy(&tid, key_raw + 0, 8);
            memcpy(&ver, key_raw + 8, 4);
            u8 mtype = key_raw[12];

            const OkExfatCatalogMeta *meta = ok_exfat_catalog_find_meta(g_ok_exfat_nim_catalog, tid, ver, mtype);
            if (!meta) {
                OkExfatNimSetError("meta missing tid=0x%016llx ver=0x%08x type=%u",
                                   (unsigned long long)tid, ver, mtype);
                break;
            }
            if (!OkExfatNimSendReplyHeader(cli, OK_EXFAT_MSG_GET_META_PACKAGED_CONTENT_INFO, sizeof(meta->packaged_info)) ||
                !OkExfatNimSendAll(cli, meta->packaged_info, sizeof(meta->packaged_info))) {
                OkExfatNimSetError("failed sending packaged info (errno=%d)", errno);
                break;
            }
            atomic_fetch_add(&g_ok_exfat_nim_meta_served, 1);
            ok_exfat_log_printf("nim: cmd1 tid=0x%016llx ver=0x%08x type=%u OK\n",
                                (unsigned long long)tid, ver, mtype);
        } else if (msg_id == OK_EXFAT_MSG_GET_CONTENT) {
            if (data_size != 24) {
                OkExfatNimSetError("cmd2 invalid data_size=%lld", (long long)data_size);
                break;
            }
            u8 arg[24];
            if (OkExfatNimRecvExact(cli, arg, sizeof(arg)) <= 0) break;
            const u8 *cid = arg;
            u8 flag = arg[16];

            const OkExfatCatalogFile *fe = ok_exfat_catalog_find_file(g_ok_exfat_nim_catalog, cid);
            if (!fe) {
                OkExfatNimSetError("missing NCA for ContentId %02x%02x%02x%02x...",
                                   cid[0], cid[1], cid[2], cid[3]);
                break;
            }
            FILE *f = fopen(fe->path, "rb");
            if (!f) {
                OkExfatNimSetError("cannot open NCA (errno=%d)", errno);
                break;
            }
            if (!OkExfatNimSendReplyHeader(cli, OK_EXFAT_MSG_GET_CONTENT, (s64)fe->size)) {
                fclose(f);
                OkExfatNimSetError("failed sending content header (errno=%d)", errno);
                break;
            }

            bool io_ok = true;
            u64 sent_file = 0;
            while (sent_file < fe->size && !atomic_load(&g_ok_exfat_nim_stop_requested)) {
                size_t to_read = OK_EXFAT_STREAM_CHUNK;
                if (fe->size - sent_file < to_read) {
                    to_read = (size_t)(fe->size - sent_file);
                }
                size_t rd = fread(g_ok_exfat_nim_chunk_buf, 1, to_read, f);
                if (rd != to_read) {
                    io_ok = false;
                    break;
                }
                if (!OkExfatNimSendAll(cli, g_ok_exfat_nim_chunk_buf, rd)) {
                    io_ok = false;
                    break;
                }
                sent_file += rd;
                if (flag == 0) {
                    atomic_fetch_add(&g_ok_exfat_nim_bytes_streamed, rd);
                }
            }
            fclose(f);
            if (!io_ok) {
                OkExfatNimSetError("stream aborted on %s (errno=%d)", fe->path, errno);
                break;
            }
            atomic_fetch_add(&g_ok_exfat_nim_content_served, 1);
            ok_exfat_log_printf("nim: cmd2 sent %llu B (%s)\n", (unsigned long long)fe->size, fe->path);
        } else if (msg_id == OK_EXFAT_MSG_UPDATE_PROGRESS) {
            if (data_size != 8) {
                OkExfatNimSetError("cmd4 invalid data_size=%lld", (long long)data_size);
                break;
            }
            s64 tot = 0;
            if (OkExfatNimRecvExact(cli, &tot, sizeof(tot)) <= 0) break;
            if (tot >= 0) atomic_store(&g_ok_exfat_nim_total_reported, (unsigned long long)tot);
            if (!OkExfatNimSendReplyHeader(cli, OK_EXFAT_MSG_UPDATE_PROGRESS, 0)) {
                OkExfatNimSetError("failed sending cmd4 ack");
                break;
            }
            ok_exfat_log_printf("nim: UpdateProgress total=%lld\n", (long long)tot);
        } else {
            OkExfatNimSetError("unknown cmd id=%u", msg_id);
            break;
        }
    }

done:
    close(cli);
    atomic_store(&g_ok_exfat_nim_client_connected, false);
}

static void *OkExfatNimThread(void *arg) {
    (void)arg;

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        int e = errno;
        atomic_store(&g_ok_exfat_nim_bind_errno, e);
        OkExfatNimSetError("socket() failed errno=%d", e);
        atomic_store(&g_ok_exfat_nim_listen_state, -1);
        return NULL;
    }

    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(OK_EXFAT_NIM_PORT);

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lfd, 2) < 0) {
        int e = errno;
        atomic_store(&g_ok_exfat_nim_bind_errno, e);
        OkExfatNimSetError("bind/listen %u failed errno=%d", OK_EXFAT_NIM_PORT, e);
        close(lfd);
        atomic_store(&g_ok_exfat_nim_listen_state, -1);
        return NULL;
    }

    ok_exfat_log_printf("nim: loopback TCP server listening on 0.0.0.0:%u\n", OK_EXFAT_NIM_PORT);
    atomic_store(&g_ok_exfat_nim_listen_state, 1);

    bool sel_err_logged = false;
    while (!atomic_load(&g_ok_exfat_nim_stop_requested)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(lfd, &rfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 250000 };
        int sel = select(lfd + 1, &rfds, NULL, NULL, &tv);
        if (sel < 0) {
            if (errno != EINTR && !sel_err_logged) {
                OkExfatNimSetError("select error errno=%d", errno);
                sel_err_logged = true;
            }
            continue;
        }
        if (sel == 0) continue;

        struct sockaddr_in peer = {0};
        socklen_t plen = sizeof(peer);
        int cli = accept(lfd, (struct sockaddr *)&peer, &plen);
        if (cli >= 0) {
            OkExfatNimHandleSession(cli, ntohl(peer.sin_addr.s_addr));
        } else if (errno != EINTR && errno != EWOULDBLOCK && errno != EAGAIN) {
            OkExfatNimSetError("accept error errno=%d", errno);
        }
    }

    close(lfd);
    ok_exfat_log_printf("nim: loopback TCP server stopped\n");
    return NULL;
}

void ok_exfat_nim_reset_stats(void) {
    atomic_store(&g_ok_exfat_nim_client_ever_connected, false);
    atomic_store(&g_ok_exfat_nim_client_connected, false);
    atomic_store(&g_ok_exfat_nim_meta_served, 0);
    atomic_store(&g_ok_exfat_nim_content_served, 0);
    atomic_store(&g_ok_exfat_nim_bytes_streamed, 0);
    atomic_store(&g_ok_exfat_nim_total_reported, 0);
    atomic_store(&g_ok_exfat_nim_listen_state, 0);
    atomic_store(&g_ok_exfat_nim_bind_errno, 0);
    pthread_mutex_lock(&g_ok_exfat_nim_err_mutex);
    g_ok_exfat_nim_last_error[0] = '\0';
    pthread_mutex_unlock(&g_ok_exfat_nim_err_mutex);
}

bool ok_exfat_nim_start(const OkExfatFirmwareCatalog *catalog) {
    if (g_ok_exfat_nim_started) return false;

    ok_exfat_nim_reset_stats();
    g_ok_exfat_nim_catalog = catalog;
    atomic_store(&g_ok_exfat_nim_stop_requested, false);
    atomic_store(&g_ok_exfat_nim_listen_state, 0);
    atomic_store(&g_ok_exfat_nim_bind_errno, 0);

    if (pthread_create(&g_ok_exfat_nim_thread, NULL, OkExfatNimThread, NULL) != 0) {
        OkExfatNimSetError("pthread_create failed");
        return false;
    }
    g_ok_exfat_nim_started = true;
    atomic_store(&g_ok_exfat_nim_active, true);

    for (int i = 0; i < 300; i++) {
        int ls = atomic_load(&g_ok_exfat_nim_listen_state);
        if (ls == 1) return true;
        if (ls < 0) break;
        svcSleepThread(10000000ULL);
    }

    if (atomic_load(&g_ok_exfat_nim_listen_state) == 0) {
        OkExfatNimSetError("timed out waiting for TCP %u listen", OK_EXFAT_NIM_PORT);
    }
    ok_exfat_nim_stop();
    return false;
}

void ok_exfat_nim_stop(void) {
    if (!g_ok_exfat_nim_started) return;
    atomic_store(&g_ok_exfat_nim_stop_requested, true);
    pthread_join(g_ok_exfat_nim_thread, NULL);
    g_ok_exfat_nim_started = false;
    atomic_store(&g_ok_exfat_nim_active, false);
}

void ok_exfat_nim_request_stop(void) {
    if (atomic_load(&g_ok_exfat_nim_active)) {
        atomic_store(&g_ok_exfat_nim_stop_requested, true);
    }
}

bool ok_exfat_nim_client_connected(void) {
    return atomic_load(&g_ok_exfat_nim_client_connected);
}

bool ok_exfat_nim_client_ever_connected(void) {
    return atomic_load(&g_ok_exfat_nim_client_ever_connected);
}

unsigned int ok_exfat_nim_meta_served(void) {
    return atomic_load(&g_ok_exfat_nim_meta_served);
}

unsigned int ok_exfat_nim_content_served(void) {
    return atomic_load(&g_ok_exfat_nim_content_served);
}

unsigned long long ok_exfat_nim_bytes(void) {
    return atomic_load(&g_ok_exfat_nim_bytes_streamed);
}

unsigned long long ok_exfat_nim_total_bytes(void) {
    return atomic_load(&g_ok_exfat_nim_total_reported);
}

void ok_exfat_nim_copy_last_error(char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    pthread_mutex_lock(&g_ok_exfat_nim_err_mutex);
    snprintf(out, out_sz, "%s", g_ok_exfat_nim_last_error);
    pthread_mutex_unlock(&g_ok_exfat_nim_err_mutex);
}
