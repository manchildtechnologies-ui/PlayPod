// SPDX-License-Identifier: AGPL-3.0-or-later
// playpod.elf: everything in one file. Copies Play Pod onto the PS5, then asks
// the ELF loader that started it to start the player, Control Center card, and overlay.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>
#include "bundle.h"

#define FOLDER "/user/data/playpod/"
#define PLAYER FOLDER "vintendo-musicd.elf"
#define CC_CARD FOLDER "vintendo-cc-card.elf"
#define CARD FOLDER "vintendo-shellui-service.elf"
#define STAMP_FILE FOLDER "installed.ver"
#define MUSIC_DIR "/user/data/vintendo-native-ui"
#define PHONE_KEY MUSIC_DIR "/phone.key"
#define CC_STATE MUSIC_DIR "/cc-state.txt"
#define CC_FORCE_RELOAD MUSIC_DIR "/cc-force-reload"
#define CARD_PROCESS "vintendo-native-ui"
#define CC_PROCESS "vintendo-cc-card"
#define PLAYER_PROCESS "vintendo-musicd"
#define LOADER_PORT 9021
#define PLAYER_PORT 9132

#ifndef PLAYPOD_BUILD_STAMP
#define PLAYPOD_BUILD_STAMP "dev"
#endif

typedef struct { char unused[45]; char message[3075]; } notification;
int sceKernelSendNotificationRequest(int, notification*, size_t, int);

static void notify(const char* format, ...) {
    notification request;
    memset(&request, 0, sizeof request);
    va_list args;
    va_start(args, format);
    vsnprintf(request.message, sizeof request.message, format, args);
    va_end(args);
    (void)sceKernelSendNotificationRequest(0, &request, sizeof request, 0);
}

static void pause_ms(long ms) {
    struct timespec wait = {ms / 1000, (ms % 1000) * 1000000L};
    (void)nanosleep(&wait, NULL);
}

static pid_t find_process(const char* prefix) {
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    pid_t found = -1;
    size_t size = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) || !size || size > 16 * 1024 * 1024) return -1;
    size += size / 4;
    char* data = malloc(size);
    if (!data) return -1;
    if (!sysctl(mib, 4, data, &size, NULL, 0))
        for (size_t at = 0; at + sizeof(struct kinfo_proc) <= size;) {
            const struct kinfo_proc* p = (const struct kinfo_proc*)(data + at);
            if (p->ki_structsize < (int)sizeof *p || (size_t)p->ki_structsize > size - at) break;
            if (!strncmp(p->ki_comm, prefix, strlen(prefix))) found = p->ki_pid;
            at += (size_t)p->ki_structsize;
        }
    free(data);
    return found;
}

static int card_running(void) { return find_process(CARD_PROCESS) > 0; }
static int cc_running(void) { return find_process(CC_PROCESS) > 0; }
static int file_exists(const char* path) { struct stat st; return stat(path, &st) == 0; }

static int same_installed_stamp(void) {
    FILE* f = fopen(STAMP_FILE, "r");
    if (!f) return 0;
    char buf[128] = {0};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return !strcmp(buf, PLAYPOD_BUILD_STAMP);
}

static void write_installed_stamp(void) {
    FILE* f = fopen(STAMP_FILE, "w");
    if (!f) return;
    fprintf(f, "%s\n", PLAYPOD_BUILD_STAMP);
    fclose(f);
}

static int dial(int port, int timeout_s) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval timeout = {timeout_s, 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr*)&to, sizeof to)) { close(fd); return -1; }
    return fd;
}

static int player_running(void) {
    const int fd = dial(PLAYER_PORT, 1);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

static void stop_old_player(void) {
    pid_t pid = find_process(PLAYER_PROCESS);
    if (pid <= 0) return;
    (void)kill(pid, SIGTERM);
    for (int i = 0; i < 20; ++i) {
        if (find_process(PLAYER_PROCESS) <= 0 && !player_running()) return;
        pause_ms(200);
    }
    pid = find_process(PLAYER_PROCESS);
    if (pid > 0) (void)kill(pid, SIGKILL);
    pause_ms(300);
}

static int write_all(int fd, const void* data, size_t size) {
    const char* at = data;
    while (size) {
        const ssize_t n = write(fd, at, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        at += n;
        size -= (size_t)n;
    }
    return 1;
}

static int install(const struct bundled_file* file) {
    char path[256], temporary[256];
    snprintf(path, sizeof path, "%s", file->path);
    for (char* p = path + 1; *p; ++p)
        if (*p == '/') {
            *p = 0;
            if (mkdir(path, 0755) && errno != EEXIST) return 0;
            *p = '/';
        }
    snprintf(temporary, sizeof temporary, "%s.new", path);
    (void)unlink(temporary);
    const int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return 0;
    const int ok = write_all(fd, file->data, (size_t)(file->end - file->data));
    if (close(fd) || !ok || rename(temporary, path)) { (void)unlink(temporary); return 0; }
    return 1;
}

static const struct bundled_file* bundled(const char* path) {
    for (size_t i = 0; i < bundle_count; ++i) if (!strcmp(bundle[i].path, path)) return &bundle[i];
    return NULL;
}

static int plain_start_fds[3], plain_starts;

// Newer loaders start a file by its path; older ones only take the ELF itself.
static int start(const char* path) {
    char text[512];
    int fd = dial(LOADER_PORT, 8);
    if (fd < 0) return 0;
    char encoded[192];
    size_t e = 0;
    for (const char* p = path; *p && e + 4 < sizeof encoded; ++p) {
        if (*p == '/') { memcpy(encoded + e, "%2F", 3); e += 3; }
        else encoded[e++] = *p;
    }
    encoded[e] = 0;
    const int n = snprintf(text, sizeof text,
        "GET /?uri=file%%3A%s%%3Fpipe%%3D0 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", encoded);
    size_t got = 0;
    if (write_all(fd, text, (size_t)n))
        while (got < sizeof text - 1) {
            const ssize_t r = recv(fd, text + got, sizeof text - 1 - got, 0);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
    close(fd);
    text[got] = 0;
    if (!strncmp(text, "HTTP/1.", 7)) return !strncmp(text + 8, " 200", 4) && !strstr(text, "Error spawning payload");

    const struct bundled_file* file = bundled(path);
    fd = dial(LOADER_PORT, 8);
    if (fd < 0 || !file) return 0;
    if (!write_all(fd, file->data, (size_t)(file->end - file->data)) || plain_starts == 3) { close(fd); return 0; }
    (void)shutdown(fd, SHUT_WR);
    plain_start_fds[plain_starts++] = fd; // its output; closing it could stop the payload
    return 1;
}

static int wait_for(int (*ready)(void), int seconds) {
    for (int i = 0; i < seconds * 4; ++i) {
        if (ready()) return 1;
        pause_ms(250);
    }
    return 0;
}

static int wait_cc_ready(pid_t old_shell, int seconds) {
    for (int i = 0; i < seconds * 4; ++i) {
        FILE* f = fopen(CC_STATE, "r");
        if (f) {
            char state[32] = {0};
            int spid = 0;
            int got = fscanf(f, "%31s %d", state, &spid);
            fclose(f);
            if (got >= 1 && !strcmp(state, "failed")) return 0;
            if (got == 2 && !strcmp(state, "ready") && spid > 0) {
                pid_t cur = find_process("SceShellUI");
                if (cur == (pid_t)spid) {
                    if (cur != old_shell) pause_ms(2000);
                    return 1;
                }
            }
        }
        pause_ms(250);
    }
    return 0;
}

int main(void) {
    (void)signal(SIGPIPE, SIG_IGN);
    const int same_ver = same_installed_stamp();
    if (same_ver && card_running() && player_running() && cc_running()) {
        notify("Play Pod is already running.\nHold L3 + R3 to open it.");
        return 0;
    }

    const int upgrading = !same_ver && (card_running() || player_running() || cc_running());
    if (upgrading && player_running()) stop_old_player();

    for (size_t i = 0; i < bundle_count; ++i)
        if (!install(&bundle[i])) {
            notify("Play Pod couldn't be installed.\nIs the PS5's storage full?");
            return 1;
        }
    write_installed_stamp();

    if (!player_running() && (!start(PLAYER) || !wait_for(player_running, 20))) {
        notify("Play Pod's player couldn't start.\nRestart your PS5 and try again.");
        return 1;
    }
    for (int i = 0; i < 20 && !file_exists(PHONE_KEY); ++i) pause_ms(250);

    // Optional native Control Center Music Card hook. If unsupported on this FW,
    // Play Pod still starts its L3 + R3 overlay normally.
    int cc_ready = 0;
    if (bundled(CC_CARD)) {
        pid_t old_shell = find_process("SceShellUI");
        (void)unlink(CC_STATE);
        if (upgrading) {
            int fd = open(CC_FORCE_RELOAD, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) close(fd);
        }
        if (start(CC_CARD)) cc_ready = wait_cc_ready(old_shell, 35);
    }

    // If SceShellUI just reloaded, wait for any departing old overlay service to exit
    // before launching the fresh overlay against the new SceShellUI PID.
    if (upgrading) {
        for (int i = 0; i < 40 && card_running(); ++i) pause_ms(250);
    }

    pause_ms(1000);
    if (!card_running() && (!start(CARD) || !wait_for(card_running, 20))) {
        notify("Play Pod couldn't start.\nRestart your PS5 and try again.");
        return 1;
    }
    // It exits again at once if the PS5 interface can't take it.
    pause_ms(5000);
    if (!card_running()) {
        notify("Play Pod couldn't start.\nRestart your PS5 and try again.");
        return 1;
    }
    if (cc_ready) notify("Play Pod is ready.\nHold L3 + R3 or use the Control Center Music card.");
    else notify("Play Pod is ready.\nHold L3 + R3 to open it.");
    for (int i = 0; i < plain_starts; ++i) {
        char ignored[512];
        ssize_t n;
        while ((n = recv(plain_start_fds[i], ignored, sizeof ignored, 0)) > 0 ||
               (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))) {}
    }
    return 0;
}
