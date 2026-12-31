#pragma once

// One lock for everything that goes through the SDK's kernel access, and the repair of the daemon's own credentials.
//
// The SDK's mdbg_copyout/copyin switch the process credentials around each call, and all kernel_* functions share one
// kernel read/write channel. Two threads inside them at once corrupt that state: PT_ATTACH broke, six parallel scans took
// the console down, and on 2026-12-31 the daemon was left with the right authid but no capabilities: it saw no process
// but itself, could open no folder and reported a running game as ended.

#include <atomic>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

namespace ps5mod {

inline std::atomic<uint32_t> g_cred_repairs{0};

struct KMemLock {
    static pthread_mutex_t* mu() {
        static pthread_mutex_t* m = [] {
            static pthread_mutex_t mtx;
            pthread_mutexattr_t a;
            pthread_mutexattr_init(&a);
            pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
            pthread_mutex_init(&mtx, &a);
            return &mtx;
        }();
        return m;
    }
    KMemLock() { pthread_mutex_lock(mu()); }
    ~KMemLock() { restore_creds(); pthread_mutex_unlock(mu()); }
    KMemLock(const KMemLock&) = delete;
    KMemLock& operator=(const KMemLock&) = delete;

    // The daemon gets these values once, in main(). A failed mdbg_copyout leaves the debugger authid
    // (0x4800000000000006), and the capabilities can be lost while the authid is right: check both.
    // Returns true when something had to be put back. Call it with the lock held.
    static bool restore_creds() {
        static const uint64_t kAuth = 0x4800000000010003ULL;
        uint8_t want[16], caps[16] = {0};
        memset(want, 0xff, sizeof(want));
        const pid_t me = getpid();
        const bool auth_ok = kernel_get_ucred_authid(me) == kAuth;
        const bool caps_ok = kernel_get_ucred_caps(me, caps) == 0 && memcmp(caps, want, sizeof(want)) == 0;
        if (auth_ok && caps_ok) return false;
        if (!auth_ok) kernel_set_ucred_authid(me, kAuth);
        kernel_set_ucred_caps(me, want);
        if (auth_ok) g_cred_repairs.fetch_add(1);   // the wrong authid after a failed read is normal and not counted
        return true;
    }

    // For callers without the lock. Does nothing while another thread is inside a kernel access: that thread checks at its end.
    static bool check_now() {
        if (pthread_mutex_trylock(mu()) != 0) return false;
        const bool repaired = restore_creds();
        pthread_mutex_unlock(mu());
        return repaired;
    }
};

// The SDK's module lookups, one thread at a time.
inline int kdynlib_handle(pid_t pid, const char* name, uint32_t* handle) {
    KMemLock l;
    return kernel_dynlib_handle(pid, name, handle);
}
inline intptr_t kdynlib_dlsym(pid_t pid, uint32_t handle, const char* sym) {
    KMemLock l;
    return kernel_dynlib_dlsym(pid, handle, sym);
}
inline intptr_t kdynlib_resolve(pid_t pid, uint32_t handle, const char* nid) {
    KMemLock l;
    return kernel_dynlib_resolve(pid, handle, nid);
}
inline intptr_t kdynlib_mapbase_addr(pid_t pid, uint32_t handle) {
    KMemLock l;
    return kernel_dynlib_mapbase_addr(pid, handle);
}

}  // namespace ps5mod
