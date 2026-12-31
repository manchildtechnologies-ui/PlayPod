/* SPDX-License-Identifier: AGPL-3.0-or-later
 * vintendo-cc-card.elf: installs PlayPod's native Control Center Music Card
 * script into SceShellUI's Hermes runtime and keeps it active across reloads.
 *
 * Hermes hook, remote mmap, and cooperative SceShellUI reload coordination
 * are adapted from ps5-spotify-card and ps5-discord-ng (MIT License).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <machine/reg.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "cave_ctx.h"
#include "cave_embed.h"
#include "script_embed.h"
#include "remote.h"
#include "shellui_coord.h"

#define DIR        "/user/data/vintendo-native-ui"
#define OVERLAY    "/user/data/playpod/vintendo-shellui-service.elf"
#define CAVE_SIZE  0x4000u
#define SCRIPT_CAP 0x40000u
#define LOADER_PORT 9021

#ifndef VERSION
#define VERSION "unknown"
#endif

typedef struct notify_request { char useless[45]; char message[3075]; } notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
int sceKernelSetProcessName(const char *name);

static volatile sig_atomic_t g_stop = 0;
static char g_key[17];
static uint8_t g_instance[16];
static pthread_mutex_t g_log_mtx = PTHREAD_MUTEX_INITIALIZER;

static void on_sig(int s) { (void)s; g_stop = 1; }

static void say(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_log_mtx);
    FILE *f = fopen(DIR "/cc-loader.log", "a");
    if (f) {
        fprintf(f, "%ld %s\n", (long)time(NULL), line);
        fclose(f);
    }
    pthread_mutex_unlock(&g_log_mtx);
}

static void toast(const char *msg) {
    notify_request_t r;
    memset(&r, 0, sizeof(r));
    snprintf(r.message, sizeof(r.message), "%s", msg);
    sceKernelSendNotificationRequest(0, &r, sizeof(r), 0);
}

static void write_state(const char *state, pid_t pid) {
    char tmp[320], dst[320];
    snprintf(tmp, sizeof(tmp), "%s/cc-state.txt.tmp", DIR);
    snprintf(dst, sizeof(dst), "%s/cc-state.txt", DIR);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%s %d\n", state, (int)pid);
    if (fclose(f) == 0) rename(tmp, dst);
    else unlink(tmp);
}

static int exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static char *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || sz > (long)SCRIPT_CAP - 64) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[got] = 0;
    *out_len = got;
    return buf;
}

static int claim_instance(void) {
    arc4random_buf(g_instance, sizeof(g_instance));
    char tmp[320], dst[320];
    snprintf(tmp, sizeof(tmp), "%s/cc-card.inst.tmp", DIR);
    snprintf(dst, sizeof(dst), "%s/cc-card.inst", DIR);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    ssize_t n = write(fd, g_instance, sizeof(g_instance));
    close(fd);
    if (n != (ssize_t)sizeof(g_instance) || rename(tmp, dst) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int other_copy_took_over(void) {
    uint8_t cur[16];
    int fd = open(DIR "/cc-card.inst", O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, cur, sizeof(cur));
    close(fd);
    return n == (ssize_t)sizeof(cur) && memcmp(cur, g_instance, sizeof(cur)) != 0;
}

static int load_phone_key(void) {
    for (int i = 0; i < 60 && !g_stop; i++) {
        int fd = open(DIR "/phone.key", O_RDONLY);
        if (fd >= 0) {
            char buf[17];
            memset(buf, 0, sizeof(buf));
            ssize_t n = read(fd, buf, 16);
            close(fd);
            if (n == 16 && strspn(buf, "0123456789abcdef") == 16) {
                memcpy(g_key, buf, 17);
                return 0;
            }
        }
        usleep(250000);
    }
    return -1;
}

/* ---- process helpers ---- */

static int named(const uint8_t *p, int size, const char *n, size_t nl) {
    for (int i = 0; i + (int)nl + 1 <= size; i++)
        if (p[i] == (uint8_t)n[0] && !memcmp(p + i, n, nl) && !p[i + nl]) return 1;
    return 0;
}

static pid_t find_pid(const char *comm) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    pid_t found = -1;
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
    sz += 0x4000;
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
    for (uint8_t *p = buf; p + 76 <= buf + sz;) {
        int ss = *(int *)p;
        if (ss < 76 || p + ss > buf + sz) break;
        pid_t pid = *(pid_t *)(p + 72);
        if (pid != getpid() && named(p, ss, comm, strlen(comm))) found = pid;
        p += ss;
    }
    free(buf);
    return found;
}

static int named_prefix(const uint8_t *p, int size, const char *n, size_t nl) {
    for (int i = 0; i + (int)nl <= size; i++)
        if (p[i] == (uint8_t)n[0] && !memcmp(p + i, n, nl)) return 1;
    return 0;
}

static pid_t find_pid_prefix(const char *prefix) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    pid_t found = -1;
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
    sz += 0x4000;
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
    for (uint8_t *p = buf; p + 76 <= buf + sz;) {
        int ss = *(int *)p;
        if (ss < 76 || p + ss > buf + sz) break;
        pid_t pid = *(pid_t *)(p + 72);
        if (pid != getpid() && named_prefix(p, ss, prefix, strlen(prefix))) found = pid;
        p += ss;
    }
    free(buf);
    return found;
}

static int overlay_running(void) {
    return find_pid_prefix("vintendo-native-ui") > 0;
}

static void launch_overlay_via_elfldr(void) {
    if (!exists(OVERLAY)) return;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(LOADER_PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&to, sizeof(to)) != 0) { close(fd); return; }
    char encoded[192], req[512];
    size_t e = 0;
    for (const char *p = OVERLAY; *p && e + 4 < sizeof(encoded); ++p) {
        if (*p == '/') { memcpy(encoded + e, "%2F", 3); e += 3; }
        else encoded[e++] = *p;
    }
    encoded[e] = 0;
    int n = snprintf(req, sizeof(req),
        "GET /?uri=file%%3A%s%%3Fpipe%%3D0 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n",
        encoded);
    if (n > 0) (void)write(fd, req, (size_t)n);
    char reply[256];
    (void)recv(fd, reply, sizeof(reply), 0);
    close(fd);
    say("requested overlay relaunch after SceShellUI restart");
}

static int rd(pid_t pid, uintptr_t a, void *o, size_t l) { return mdbg_copyout(pid, (intptr_t)a, o, l); }
static int wr(pid_t pid, uintptr_t a, const void *s, size_t l) {
    struct ptrace_io_desc io = {.piod_op = PIOD_WRITE_D, .piod_offs = (void *)a, .piod_addr = (void *)s, .piod_len = l};
    return pt(PT_IO, pid, &io, 0);
}

/* ---- finding Hermes' evaluateJavaScript slot (9.20 - 14.42) ---- */

#define X 0x100
static const uint16_t SIG_EVAL[] = {0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x48,0x83,0xec,0x20,0x4c,0x8b,0x35,X,X,X,X,0x48,0x89,0xfb,0x49,0x89,0xc8,0xc5,0xf8,0x57,0xc0};
static const uint16_t SIG_PREP[] = {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x48,0x4c,0x8b,0x25,X,X,X,X,0xc5,0xf8,0x57,0xc0,0x49,0x89,0xce};
static const uint16_t SIG_EPREP[] = {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0xa8,0x01,0x00,0x00,0x48,0x8b,0x05,X,X,X,X,0x49,0x89,0xf6};
static const uint16_t SIG_PREP_960[] = {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x50,0x4c,0x8b,0x25,X,X,X,X,0x49,0x89,0xd6,0x49,0x89,0xf7,0x48,0x89,0xfb,0xc5,0xf8,0x57,0xc0};
static const uint16_t SIG_EPREP_960[] = {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0xa8,0x01,0x00,0x00,0x48,0x8b,0x05,X,X,X,X,0x48,0x89,0xbd,0x38,0xfe,0xff,0xff};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static intptr_t find_sig(const uint8_t *b, size_t n, const uint16_t *s, size_t l) {
    intptr_t hit = -1;
    for (size_t i = 0; i + l <= n; i++) {
        size_t k = 0;
        while (k < l && (s[k] == X || b[i + k] == s[k])) k++;
        if (k == l) { if (hit >= 0) return -1; hit = (intptr_t)i; }
    }
    return hit;
}

static int matches(const uint8_t *b, const uint16_t *s, size_t l) {
    for (size_t k = 0; k < l; k++)
        if (s[k] != X && b[k] != s[k]) return 0;
    return 1;
}

static struct { uintptr_t ev, pr, ep, slot; } g_found;

static int has_sig(pid_t pid, uintptr_t a, const uint16_t *s, size_t l) {
    uint8_t b[64];
    return l <= sizeof(b) && !rd(pid, a, b, l) && matches(b, s, l);
}
#define HAS(pid, a, s) has_sig(pid, a, s, COUNT(s))
#define FIND(b, n, s) find_sig(b, n, s, COUNT(s))

static int slot_valid(pid_t pid, uintptr_t base) {
    uint64_t pair[2] = {base + g_found.pr, base + g_found.ep}, seen[2];
    return g_found.slot && !rd(pid, base + g_found.slot + 8, seen, 16) && !memcmp(seen, pair, 16) &&
           HAS(pid, base + g_found.ev, SIG_EVAL) &&
           (HAS(pid, base + g_found.pr, SIG_PREP) || HAS(pid, base + g_found.pr, SIG_PREP_960)) &&
           (HAS(pid, base + g_found.ep, SIG_EPREP) || HAS(pid, base + g_found.ep, SIG_EPREP_960));
}

static uintptr_t find_slot(pid_t pid, uintptr_t base) {
    if (slot_valid(pid, base)) return base + g_found.slot;
    uintptr_t end = base, text_end = 0;
    for (; end - base < 0x800000u; end += 0x4000u) {
        int pr = kernel_get_vmem_protection(pid, (intptr_t)end, 1);
        if (pr < 0) break;
        if (!text_end && !(pr & PROT_EXEC)) text_end = end;
    }
    size_t n = end - base, tn = text_end ? text_end - base : 0;
    if (tn < 0x1000u || n < 0x10000u) { say("libhermes bounds wrong (%zx/%zx)", tn, n); return 0; }
    uint8_t *m = malloc(n);
    if (!m) return 0;
    for (size_t o = 0; o < n; o += 0x40000u)
        if (rd(pid, base + o, m + o, n - o < 0x40000u ? n - o : 0x40000u)) {
            say("cannot read libhermes");
            free(m);
            return 0;
        }
    intptr_t ev = FIND(m, tn, SIG_EVAL), pr = FIND(m, tn, SIG_PREP), ep = FIND(m, tn, SIG_EPREP);
    if (pr < 0 && ep < 0) { pr = FIND(m, tn, SIG_PREP_960); ep = FIND(m, tn, SIG_EPREP_960); }
    uintptr_t slot = 0;
    int hits = 0;
    if (ev >= 0 && pr >= 0 && ep >= 0) {
        uint64_t pair[2] = {base + (uintptr_t)pr, base + (uintptr_t)ep};
        for (size_t i = tn + 8; i + 16 <= n; i += 8)
            if (!memcmp(m + i, pair, 16)) { slot = base + i - 8; hits++; }
        if (hits != 1) slot = 0;
    }
    if (!slot) {
        say("evaluateJavaScript not found (%ld %ld %ld) hits=%d", (long)ev, (long)pr, (long)ep, hits);
    } else {
        g_found.ev = (uintptr_t)ev; g_found.pr = (uintptr_t)pr; g_found.ep = (uintptr_t)ep;
        g_found.slot = slot - base;
    }
    free(m);
    return slot;
}

/* ---- saved cave lookup (supports chaining beneath other payloads) ---- */

struct saved_cave { int32_t pid; uint32_t pad; uint64_t addr; };

static uintptr_t load_saved_cave(pid_t pid) {
    struct saved_cave sc;
    int fd = open(DIR "/cc-cave.bin", O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, &sc, sizeof(sc));
    close(fd);
    return (n == (ssize_t)sizeof(sc) && sc.pid == (int32_t)pid) ? (uintptr_t)sc.addr : 0;
}

static void save_cave(pid_t pid, uintptr_t addr) {
    struct saved_cave sc = {.pid = (int32_t)pid, .pad = 0, .addr = (uint64_t)addr};
    int fd = open(DIR "/cc-cave.bin", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    (void)write(fd, &sc, sizeof(sc));
    close(fd);
}

static char *load_script(size_t *len) {
    size_t n = 0;
    char *src = read_file_all(DIR "/playpod_cc.js", &n);
    if (src) say("using override %s/playpod_cc.js (%zu bytes)", DIR, n);
    else {
        n = sizeof(playpod_cc_js);
        src = malloc(n + 1);
        if (!src) return NULL;
        memcpy(src, playpod_cc_js, n);
        src[n] = 0;
    }
    const char *needle = "@PLAYPOD_KEY@";
    size_t nl = strlen(needle);
    char *k = strstr(src, needle);
    if (k) {
        size_t head = (size_t)(k - src);
        size_t tail = n - head - nl;
        char *out = malloc(head + 16 + tail + 1);
        if (out) {
            memcpy(out, src, head);
            memcpy(out + head, g_key, 16);
            memcpy(out + head + 16, k + nl, tail + 1);
            n = head + 16 + tail;
        }
        free(src);
        src = out;
    }
    if (src && n + 1 > SCRIPT_CAP) { say("script too large"); free(src); return NULL; }
    *len = n;
    return src;
}

static int install_attached(struct remote *t, uintptr_t gadget, const char *js, size_t n) {
    pid_t pid = t->pid;
    uint32_t h = 0;
    if (kernel_dynlib_handle(pid, "libhermes-0.11.sprx", &h)) { say("libhermes not loaded"); return -1; }
    uintptr_t base = (uintptr_t)kernel_dynlib_mapbase_addr(pid, h);
    int known = g_found.slot != 0;
    uintptr_t slot = base ? find_slot(pid, base) : 0;
    uint64_t cur = 0;
    if (!slot || rd(pid, slot, &cur, 8) || !cur) return known ? -2 : -1;

    uintptr_t script = remote_mmap(t, gadget, SCRIPT_CAP);
    int bad = script && wr(pid, script, js, n + 1);
    if (!script) { say("no memory for script: %s (%d)", t->why, t->err); return -2; }
    if (bad) { say("cannot write script"); return -1; }

    /* Check if our cave is already at slot or at our saved address for this PID. */
    uintptr_t candidates[2] = {(uintptr_t)cur - CAVE_PP_HOOK_EVAL, load_saved_cave(pid)};
    for (int i = 0; i < 2; i++) {
        uintptr_t ours = candidates[i];
        uint64_t magic = 0;
        if (ours >= 0x10000 && !rd(pid, ours, &magic, 8) && !memcmp(&magic, "PPCARD01", 8)) {
            struct jsi_buf b = {ours + offsetof(struct cave_ctx, buf_vtable), n, script};
            if (wr(pid, ours + offsetof(struct cave_ctx, script), &b, sizeof(b))) return -1;
            say("already installed at %#lx, script refreshed", (unsigned long)ours);
            return 0;
        }
    }

    uintptr_t cave = remote_mmap(t, gadget, CAVE_SIZE);
    if (!cave) { say("no memory for cave: %s (%d)", t->why, t->err); return -2; }
    uint8_t *img = calloc(1, CAVE_SIZE);
    if (!img) return -1;
    memcpy(img, cave_bin, sizeof(cave_bin));
    struct cave_ctx c = {
        .orig_eval = cur,
        .enabled = 1,
        .buf_vtable = {cave + CAVE_PP_BUF_DTOR, cave + CAVE_PP_BUF_DTOR, cave + CAVE_PP_BUF_SIZE, cave + CAVE_PP_BUF_DATA},
        .ctrl = {0, 0x40000000, 0x40000000},
        .script = {cave + offsetof(struct cave_ctx, buf_vtable), n, script},
        .script_holder = {cave + offsetof(struct cave_ctx, script), cave + offsetof(struct cave_ctx, ctrl)},
        .url = {.text = "ppcard", .ptr = cave + offsetof(struct cave_ctx, url), .size = 6, .cap_or_size = 6, .cap = 0x1f},
    };
    memcpy(&c.magic, "PPCARD01", 8);
    memcpy(img, &c, sizeof(c));
    bad = wr(pid, cave, img, CAVE_SIZE);
    free(img);
    if (bad || kernel_mprotect(pid, (intptr_t)cave, CAVE_SIZE, PROT_READ | PROT_EXEC | PROT_WRITE)) {
        say("cannot place cave");
        return -1;
    }

    int prot = kernel_get_vmem_protection(pid, (intptr_t)slot, 8);
    kernel_set_vmem_protection(pid, (intptr_t)slot, 8, (prot < 0 ? 0 : prot) | PROT_READ | PROT_WRITE);
    uint64_t target = cave + CAVE_PP_HOOK_EVAL, check = 0;
    bad = wr(pid, slot, &target, 8);
    if (prot >= 0) kernel_set_vmem_protection(pid, (intptr_t)slot, 8, prot);
    if (bad || rd(pid, slot, &check, 8) || check != target) { say("cannot set hook"); return -1; }
    save_cave(pid, cave);
    say("hooked: slot %#lx, cave %#lx, previous %#lx", (unsigned long)slot, (unsigned long)cave, (unsigned long)cur);
    return 1;
}

static int install_once(pid_t pid) {
    int lock = shellui_coord_attach_lock(5000);
    if (lock < 0) { say("another payload holds attach.lock"); return -1; }
    int rc = -1;
    size_t n = 0;
    uintptr_t gadget = remote_gadget(pid);
    if (!gadget) say("no syscall gadget");
    char *js = gadget ? load_script(&n) : NULL;
    for (int i = 0; js && i < 30 && find_pid("SceShellUI") == pid; i++) {
        struct remote t;
        int64_t before = remote_ms(), stopped;
        if (!remote_attach(&t, pid)) {
            stopped = remote_ms();
            rc = install_attached(&t, gadget, js, n);
            if (remote_detach(&t)) { say("detach failed: %s (%d)", t.why, t.err); rc = -1; }
            say("attach=%ldms held=%ldms sigs=%d rc=%d",
                (long)(stopped - before), (long)(remote_ms() - stopped), t.passed, rc);
            break;
        }
        if (strcmp(t.why, "attach")) { say("cannot stop SceShellUI: %s (%d)", t.why, t.err); break; }
        usleep(150000);
    }
    free(js);
    shellui_coord_attach_unlock(lock);
    return rc;
}

static int install(pid_t pid) {
    int rc = -1;
    for (int i = 0; i < 6; i++) {
        if (i) { usleep(250000); say("retry install (%d)", i); }
        rc = install_once(pid);
        if (rc != -2 || find_pid("SceShellUI") != pid) break;
    }
    return rc;
}

static int hermes_ready(pid_t pid) {
    uint32_t h = 0;
    return !kernel_dynlib_handle(pid, "libhermes-0.11.sprx", &h) && h;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    sceKernelSetProcessName("vintendo-cc-card.elf");

    mkdir("/user/data/vintendo-native-ui", 0755);
    mkdir(DIR, 0755);
    rename(DIR "/cc-loader.log", DIR "/cc-loader.log.old");
    unlink(DIR "/cc-stop");

    if (claim_instance() != 0) {
        write_state("failed", 0);
        return 1;
    }
    say("start PlayPod Control Center card %s, fw %08x", VERSION, kernel_get_fw_version());

    if (load_phone_key() != 0) {
        say("phone.key unavailable; exiting");
        write_state("failed", 0);
        return 1;
    }

    pid_t pid = find_pid("SceShellUI");
    int rc = (pid > 0 && hermes_ready(pid)) ? install(pid) : -1;
    if (rc < 0) {
        say("initial install failed (pid=%d)", (int)pid);
        write_state("failed", pid);
        return 1;
    }

    int force_reload = exists(DIR "/cc-force-reload");
    if (force_reload) unlink(DIR "/cc-force-reload");
    if (rc == 1 || force_reload) {
        /* Fresh hook or upgrade: reload SceShellUI once so mc/homeCard evaluates playpod_cc.js. */
        write_state("reloading", pid);
        shellui_coord_request("PlayPod", pid, SHELLUI_COORD_IMMEDIATE, SHELLUI_COORD_IMMEDIATE);
    } else {
        write_state("ready", pid);
    }

    int saw_overlay = overlay_running();
    time_t restarts[4] = {0};
    for (unsigned tick = 0; !g_stop; tick++) {
        usleep(200000);
        shellui_coord_tick(pid, toast);
        if (tick % 5) continue;
        if (exists(DIR "/cc-stop")) { say("stopped by marker"); unlink(DIR "/cc-stop"); return 0; }
        if (other_copy_took_over()) { say("newer copy took over"); return 0; }
        if (!saw_overlay && overlay_running()) saw_overlay = 1;

        pid_t now = find_pid("SceShellUI");
        if (now <= 0 || now == pid) continue;
        int planned = shellui_coord_was_intentional(pid);
        pid = now;
        if (!planned) {
            memmove(restarts, restarts + 1, sizeof(restarts) - sizeof(restarts[0]));
            restarts[3] = time(NULL);
            if (restarts[1] && restarts[3] - restarts[1] < 120) {
                say("SceShellUI restarted 3 times in 2 min; stopping");
                write_state("failed", pid);
                return 1;
            }
        }
        say("SceShellUI restarted (%s), new pid=%d", planned ? "planned" : "unplanned", (int)pid);
        for (int i = 0; i < 300 && !g_stop && find_pid("SceShellUI") == pid && !hermes_ready(pid); i++)
            usleep(50000);
        rc = install(pid);
        if (rc < 0) {
            say("reinstall failed on pid=%d", (int)pid);
            write_state("failed", pid);
        } else {
            write_state("ready", pid);
            if (saw_overlay) {
                /* Wait briefly for SceShellUI to finish booting, then restore L3+R3 overlay. */
                usleep(2000000);
                if (!g_stop && !overlay_running()) launch_overlay_via_elfldr();
            }
        }
    }
    say("stopped on signal");
    return 0;
}
