// Small positional file adapter for native float buffers. A saved take owns
// its original file even if another window atomically publishes a new one.
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#define seek _fseeki64
#define tell _ftelli64
#else
#include <unistd.h>
#define seek fseeko
#define tell ftello
#endif

uint64_t orvia_file_open(const char *path, size_t n, uint32_t mode) {
    if (!n || n > 32767 || memchr(path, 0, n)) return 0;
#ifdef _WIN32
    wchar_t name[32768];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, (int)n, name, 32767);
    if (count <= 0) return 0;
    name[count] = 0;
    DWORD flags = mode == 2 ? FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE : FILE_ATTRIBUTE_NORMAL;
    HANDLE file = CreateFileW(name, mode ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                  FILE_SHARE_READ | FILE_SHARE_DELETE | (mode ? 0 : FILE_SHARE_WRITE),
                  NULL, mode ? CREATE_NEW : OPEN_EXISTING,
                  flags | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(file);
        return 0;
    }
    int fd = _open_osfhandle((intptr_t)file, _O_BINARY | _O_NOINHERIT | (mode ? _O_RDWR : _O_RDONLY));
    if (fd < 0) { CloseHandle(file); return 0; }
    FILE *stream = _fdopen(fd, mode ? "r+b" : "rb");
    if (!stream) { _close(fd); if (mode) DeleteFileW(name); }
#else
    char name[32768];
    memcpy(name, path, n);
    name[n] = 0;
    int fd = open(name, O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
                  (mode ? O_EXCL | O_CREAT | O_RDWR : O_RDONLY), 0600);
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (mode == 2 && unlink(name))) {
        close(fd);
        if (mode) unlink(name);
        return 0;
    }
    FILE *stream = fdopen(fd, mode ? "r+b" : "rb");
    if (!stream) { close(fd); if (mode == 1) unlink(name); }
#endif
    return (uint64_t)stream;
}

void orvia_file_close(uint64_t ptr) { if (ptr) fclose((FILE *)ptr); }

uint64_t orvia_file_size(uint64_t ptr) {
    FILE *file = (FILE *)ptr;
    if (!file || seek(file, 0, SEEK_END)) return 0;
    int64_t size = tell(file);
    return size > 0 ? size : 0;
}

uint32_t orvia_file_read(uint64_t ptr, uint64_t offset, void *buf, size_t n) {
    FILE *file = (FILE *)ptr;
    return file && !seek(file, offset, SEEK_SET) && fread(buf, 1, n, file) == n;
}

uint32_t orvia_file_write(uint64_t ptr, uint64_t offset, const void *buf, size_t n) {
    FILE *file = (FILE *)ptr;
    return file && !seek(file, offset, SEEK_SET) && fwrite(buf, 1, n, file) == n && !fflush(file);
}

uint32_t orvia_file_samples(uint64_t ptr, uint64_t offset, float *buf, size_t n) {
    return orvia_file_read(ptr, offset, buf, n*sizeof(float));
}

uint32_t orvia_file_save(uint64_t ptr, uint64_t offset, const float *buf, size_t n) {
    return orvia_file_write(ptr, offset, buf, n*sizeof(float));
}
