#include "to_runtime.h"

// Регистровый файл виртуальной машины
uint64_t r[16] = {0};

// Буфер стека виртуальной машины (16 МБ, растёт вниз от старших адресов)
static uint64_t vm_stack[(16 * 1024 * 1024) / sizeof(uint64_t)];
uint64_t sp = (uint64_t)(uintptr_t)((uint8_t*)vm_stack + sizeof(vm_stack));
uint64_t bp = (uint64_t)(uintptr_t)((uint8_t*)vm_stack + sizeof(vm_stack));

// Системные вызовы (POSIX / Win32)
uint64_t sys_open(const char* path, int flags, int mode) {
#ifdef _WIN32
    int fd = _open(path, flags, mode);
#else
    int fd = open(path, flags, mode);
#endif
    return (uint64_t)fd;
}

int64_t sys_read(uint64_t fd, void* buf, size_t count) {
#ifdef _WIN32
    return _read((int)fd, buf, (unsigned int)count);
#else
    return read((int)fd, buf, count);
#endif
}

int64_t sys_write(uint64_t fd, const void* buf, size_t count) {
#ifdef _WIN32
    return _write((int)fd, buf, (unsigned int)count);
#else
    return write((int)fd, buf, count);
#endif
}

int32_t sys_close(uint64_t fd) {
#ifdef _WIN32
    return _close((int)fd);
#else
    return close((int)fd);
#endif
}

uint64_t sys_malloc(size_t size) {
    return (uint64_t)(uintptr_t)malloc(size);
}

void sys_free(uint64_t ptr) {
    free((void*)(uintptr_t)ptr);
}

// Функции вывода языка TO (аргумент передаётся в r[0])
void to_runtime_printi(void) {
    printf("%lld\n", (long long)r[0]);
    fflush(stdout);
}

void to_runtime_prints(void) {
    const char* str = (const char*)(uintptr_t)r[0];
    if (str) {
        printf("%s\n", str);
        fflush(stdout);
    }
}
