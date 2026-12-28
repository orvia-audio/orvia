#ifndef __APPLE__
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char **environ;
#endif

// Keep unrelated processes (including the optional release check) independent.
// Reap only children started by this helper.
static pid_t children[16];

void orvia_host_reap(void) {
    for (int i = 0; i < 16; ++i) {
        if (!children[i]) continue;
        pid_t pid = waitpid(children[i], NULL, WNOHANG);
        if (pid == children[i] || (pid < 0 && errno == ECHILD)) children[i] = 0;
    }
}

static int start(char *path, char **args) {
    orvia_host_reap();
    int free_slot = -1;
    for (int i = 0; i < 16; ++i) {
        if (!children[i]) free_slot = i;
    }
    if (free_slot < 0) return 0;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t files;
    if (posix_spawnattr_init(&attr)) return 0;
    if (posix_spawn_file_actions_init(&files)) {
        posix_spawnattr_destroy(&attr);
        return 0;
    }
#ifdef __APPLE__
    int error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
#else
    int error = posix_spawn_file_actions_addclosefrom_np(&files, 3);
#endif
    pid_t pid = 0;
    if (!error) error = posix_spawnp(&pid, path, &files, &attr, args, environ);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
    if (error) return 0;
    children[free_slot] = pid;
    return 1;
}

uint32_t orvia_host_launch(uint32_t engine) {
    char path[PATH_MAX];
#ifdef __APPLE__
    char name[PATH_MAX];
    uint32_t n = sizeof(name);
    if (_NSGetExecutablePath(name, &n) || !realpath(name, path)) return 0;
#else
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path));
    if (n <= 0 || n >= sizeof(path)) return 0;
    path[n] = 0;
#endif
    char *base = strrchr(path, '/');
    const char *target = engine ? "orvia-engine" : "orvia";
    if (!base || (size_t)(base - path) + 2 + strlen(target) > sizeof(path)) return 0;
    strcpy(base+1, target);
    char *args[] = {path, NULL};
    return start(path, args);
}

uint32_t orvia_host_open(const char *value, size_t len) {
    if (len == 0 || len >= PATH_MAX || memchr(value, 0, len)) return 0;
    char arg[PATH_MAX];
    memcpy(arg, value, len);
    arg[len] = 0;
#ifdef __APPLE__
    char program[] = "/usr/bin/open";
#else
    char program[] = "xdg-open";
#endif
    char *args[] = {program, arg, NULL};
    return start(program, args);
}

uint32_t orvia_host_legacy_engine(void) { return 0; }
