#pragma once
#include <cstdint>

#if defined(__linux__)
    #include <pthread.h>
    #include <sched.h>
#elif defined(__APPLE__)
    #include <pthread.h>
    #include <mach/mach.h>
    #include <mach/thread_policy.h>
#endif

class CpuAffinity {
public:
    static bool pin_current_thread(int core_id) noexcept {
#if defined(__linux__)
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(core_id, &cpuset);
        return pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#elif defined(__APPLE__)
        // macOS XNU uses affinity tags (advisory grouping rather than hard core binding)
        thread_affinity_policy_data_t policy = { core_id + 1 };
        kern_return_t ret = thread_policy_set(
            mach_thread_self(),
            THREAD_AFFINITY_POLICY,
            reinterpret_cast<thread_policy_t>(&policy),
            THREAD_AFFINITY_POLICY_COUNT
        );
        return (ret == KERN_SUCCESS) || (ret == KERN_NOT_SUPPORTED); // Apple Silicon returns KERN_NOT_SUPPORTED
#else
        (void)core_id;
        return false;
#endif
    }

    static int current_core() noexcept {
#if defined(__linux__)
        return sched_getcpu();
#else
        return -1; // Not exposed directly in macOS user-space
#endif
    }
};