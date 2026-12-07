#pragma once
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace routewalker::mem {

inline bool syscallWorks() {
    static const bool works = [] {
        char sink[8];
        struct iovec local{sink, sizeof(sink)};
        struct iovec remote{reinterpret_cast<void*>(0x1000), sizeof(sink)};
        const long got = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
        return got < 0 && errno == EFAULT;
    }();
    return works;
}

inline bool safeRead(const void* address, void* out, std::size_t size) {
    if (!address) return false;
    struct iovec local{out, size};
    struct iovec remote{const_cast<void*>(address), size};
    const long got = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (got == static_cast<long>(size)) return true;
    if (got >= 0 || errno == EFAULT) return false;
    if (errno != ENOSYS && errno != EPERM) return false;
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    if (value < 0x10000 || (value & 0x3) != 0) return false;
    std::memcpy(out, address, size);
    return true;
}

inline bool safeWrite(void* address, const void* in, std::size_t size) {
    if (!address) return false;
    struct iovec local{const_cast<void*>(in), size};
    struct iovec remote{address, size};
    const long put = syscall(SYS_process_vm_writev, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (put == static_cast<long>(size)) return true;
    if (put >= 0 || errno == EFAULT) return false;
    if (errno != ENOSYS && errno != EPERM) return false;
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    if (value < 0x10000 || (value & 0x3) != 0) return false;
    std::memcpy(address, in, size);
    return true;
}

template <class T>
inline bool rd(const void* base, std::size_t offset, T& out) {
    return base && safeRead(static_cast<const char*>(base) + offset, &out, sizeof(T));
}

inline bool plausiblePtr(std::uint64_t v) {
    return v >= 0x10000 && v < 0x0000800000000000ull && (v & 7) == 0;
}

} // namespace routewalker::mem
