#pragma once
#include <mutex>
// Every producer sharing the native graphics queue must use the same lock.
inline std::recursive_mutex& VulkanQueueMutex() {
    static std::recursive_mutex mutex;
    return mutex;
}
