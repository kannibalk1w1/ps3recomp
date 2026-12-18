/* Isolated executable link wrappers. These check the reachable filesystem
 * libc pointer boundaries as well as direct read/write calls. Shared-library
 * internal syscalls and arbitrary ioctl/socket interfaces remain unobserved. */
#define _GNU_SOURCE
#include "mode9_access_probe.h"
#include <stdio.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <limits.h>
#include <netdb.h>
#include <unistd.h>
extern ssize_t __real_read(int, void*, size_t);
extern ssize_t __real_write(int, const void*, size_t);
extern ssize_t __real_pread(int, void*, size_t, off_t);
extern ssize_t __real_pwrite(int, const void*, size_t, off_t);
extern size_t __real_fread(void*, size_t, size_t, FILE*);
extern size_t __real_fwrite(const void*, size_t, size_t, FILE*);
extern void __real__exit(int) __attribute__((noreturn));
extern int __real_mprotect(void*, size_t, int);
extern int __real_munmap(void*, size_t);
extern void* __real_mmap(void*, size_t, int, int, int, off_t);
extern ssize_t __real_send(int, const void*, size_t, int);
extern ssize_t __real_recv(int, void*, size_t, int);
extern ssize_t __real_sendto(int, const void*, size_t, int, const struct sockaddr*, socklen_t);
extern ssize_t __real_recvfrom(int, void*, size_t, int, struct sockaddr*, socklen_t*);
extern int __real_setsockopt(int, int, int, const void*, socklen_t);
extern int __real_getsockopt(int, int, int, void*, socklen_t*);
extern ssize_t __real_process_vm_readv(pid_t, const struct iovec*, unsigned long,
    const struct iovec*, unsigned long, unsigned long);
extern int __real_getaddrinfo(const char*, const char*, const struct addrinfo*, struct addrinfo**);
extern struct hostent* __real_gethostbyname(const char*);
extern uint8_t* vm_base;
#define CHECK(p, n, op) do { if (MODE9_PROBE_ACTIVE()) \
    mode9_access_probe_host((p), (n), (op), (uintptr_t)__builtin_return_address(0)); } while (0)
static uint64_t span(size_t size, size_t count)
{ return size && count > UINT64_MAX / size ? UINT64_MAX : (uint64_t)size * count; }
ssize_t __wrap_read(int fd, void* p, size_t n)
{ CHECK(p, n, MODE9_OP_KERNEL_WRITE); return __real_read(fd, p, n); }
ssize_t __wrap_write(int fd, const void* p, size_t n)
{ CHECK(p, n, MODE9_OP_KERNEL_READ); return __real_write(fd, p, n); }
ssize_t __wrap_pread(int fd, void* p, size_t n, off_t o)
{ CHECK(p, n, MODE9_OP_KERNEL_WRITE); return __real_pread(fd, p, n, o); }
ssize_t __wrap_pwrite(int fd, const void* p, size_t n, off_t o)
{ CHECK(p, n, MODE9_OP_KERNEL_READ); return __real_pwrite(fd, p, n, o); }
size_t __wrap_fread(void* p, size_t size, size_t n, FILE* f)
{ CHECK(p, span(size,n), MODE9_OP_KERNEL_WRITE); return __real_fread(p,size,n,f); }
size_t __wrap_fwrite(const void* p, size_t size, size_t n, FILE* f)
{ CHECK(p, span(size,n), MODE9_OP_KERNEL_READ); return __real_fwrite(p,size,n,f); }
void __wrap__exit(int code)
{
    /* The title intentionally skips atexit on clean POSIX shutdown. Failed
     * access recorders exit with nonzero status and must never recurse. */
    if (code == 0) mode9_access_probe_finish();
    __real__exit(code);
}
int __wrap_mprotect(void* p, size_t n, int prot)
{ CHECK(p, n, MODE9_OP_MAPPING); return __real_mprotect(p, n, prot); }
int __wrap_munmap(void* p, size_t n)
{ CHECK(p, n, MODE9_OP_MAPPING); return __real_munmap(p, n); }
void* __wrap_mmap(void* p, size_t n, int prot, int flags, int fd, off_t off)
{
    if (flags & MAP_FIXED) CHECK(p, n, MODE9_OP_MAPPING);
    return __real_mmap(p, n, prot, flags, fd, off);
}
ssize_t __wrap_send(int fd, const void* p, size_t n, int flags)
{ CHECK(p, n, MODE9_OP_KERNEL_READ); return __real_send(fd, p, n, flags); }
ssize_t __wrap_recv(int fd, void* p, size_t n, int flags)
{ CHECK(p, n, MODE9_OP_KERNEL_WRITE); return __real_recv(fd, p, n, flags); }
ssize_t __wrap_sendto(int fd, const void* p, size_t n, int flags,
                    const struct sockaddr* addr, socklen_t len)
{
    CHECK(p, n, MODE9_OP_KERNEL_READ);
    CHECK(addr, len, MODE9_OP_KERNEL_READ);
    return __real_sendto(fd, p, n, flags, addr, len);
}
ssize_t __wrap_recvfrom(int fd, void* p, size_t n, int flags,
                      struct sockaddr* addr, socklen_t* len)
{
    CHECK(p, n, MODE9_OP_KERNEL_WRITE);
    if (MODE9_PROBE_ACTIVE() && addr && len) {
        CHECK(len, sizeof(*len), MODE9_OP_KERNEL_WRITE);
        CHECK(addr, *len, MODE9_OP_KERNEL_WRITE);
    }
    return __real_recvfrom(fd, p, n, flags, addr, len);
}
int __wrap_setsockopt(int fd, int level, int name, const void* p, socklen_t n)
{ CHECK(p, n, MODE9_OP_KERNEL_READ); return __real_setsockopt(fd, level, name, p, n); }
int __wrap_getsockopt(int fd, int level, int name, void* p, socklen_t* n)
{
    if (MODE9_PROBE_ACTIVE() && n) {
        CHECK(n, sizeof(*n), MODE9_OP_KERNEL_WRITE);
        CHECK(p, *n, MODE9_OP_KERNEL_WRITE);
    }
    return __real_getsockopt(fd, level, name, p, n);
}
ssize_t __wrap_process_vm_readv(pid_t pid, const struct iovec* local, unsigned long nl,
    const struct iovec* remote, unsigned long nr, unsigned long flags)
{
    if (MODE9_PROBE_ACTIVE()) {
        /* Linux rejects counts above IOV_MAX without accessing the vectors.
         * Actual linked caller ppu_host_read uses one local and one remote. */
        if (nl > IOV_MAX || nr > IOV_MAX)
            return __real_process_vm_readv(pid, local, nl, remote, nr, flags);
        CHECK(local, span(sizeof(*local), nl), MODE9_OP_KERNEL_READ);
        CHECK(remote, span(sizeof(*remote), nr), MODE9_OP_KERNEL_READ);
        for (unsigned long i = 0; i < nl; ++i)
            CHECK(local[i].iov_base, local[i].iov_len, MODE9_OP_KERNEL_WRITE);
        if (pid == getpid()) for (unsigned long i = 0; i < nr; ++i)
            CHECK(remote[i].iov_base, remote[i].iov_len, MODE9_OP_KERNEL_READ);
    }
    return __real_process_vm_readv(pid, local, nl, remote, nr, flags);
}
static void deny_guest_dns_string(const char* p, uintptr_t pc)
{
    /* Actual sysNet/cellNet entry points can pass guest strings into NSS.
     * Keep that interface outside the initial diagnostic admission rather
     * than infer safety of every libc/NSS implementation or copy guest data. */
    uintptr_t address = (uintptr_t)p, start = (uintptr_t)vm_base;
    if (MODE9_PROBE_ACTIVE() && address >= start && address - start < 0x100000000ull)
        mode9_access_probe_unsupported(0xd501, address - start, 0, pc);
}
int __wrap_getaddrinfo(const char* node, const char* service,
                     const struct addrinfo* hints, struct addrinfo** result)
{
    deny_guest_dns_string(node, (uintptr_t)__builtin_return_address(0));
    deny_guest_dns_string(service, (uintptr_t)__builtin_return_address(0));
    CHECK(hints, hints ? sizeof(*hints) : 0, MODE9_OP_KERNEL_READ);
    CHECK(result, result ? sizeof(*result) : 0, MODE9_OP_KERNEL_WRITE);
    return __real_getaddrinfo(node, service, hints, result);
}
struct hostent* __wrap_gethostbyname(const char* name)
{
    deny_guest_dns_string(name, (uintptr_t)__builtin_return_address(0));
    return __real_gethostbyname(name);
}
