// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <mutex>

#if defined(__linux__)
#include <cerrno>
#include <pthread.h>
#include <system_error>
#endif

namespace s7::transport::detail {

#if defined(__linux__)
// A device-paced owner shares the stream table with ordinary I/O threads.
// Let a lock holder inherit the waiting owner's scheduling priority.
class StreamTableMutex {
public:
    StreamTableMutex()
    {
        pthread_mutexattr_t attributes;
        check(pthread_mutexattr_init(&attributes));
        int error = pthread_mutexattr_setprotocol(&attributes, PTHREAD_PRIO_INHERIT);
        if (!error) error = pthread_mutex_init(&mutex_, &attributes);
        pthread_mutexattr_destroy(&attributes);
        if (error == ENOTSUP) error = pthread_mutex_init(&mutex_, nullptr);
        check(error);
    }
    ~StreamTableMutex() { pthread_mutex_destroy(&mutex_); }
    StreamTableMutex(const StreamTableMutex&) = delete;
    StreamTableMutex& operator=(const StreamTableMutex&) = delete;
    void lock() { check(pthread_mutex_lock(&mutex_)); }
    void unlock() noexcept { pthread_mutex_unlock(&mutex_); }

private:
    static void check(int error)
    {
        if (error) throw std::system_error(error, std::generic_category(), "stream table mutex");
    }
    pthread_mutex_t mutex_;
};
using StreamTableCondition = std::condition_variable_any;
#else
using StreamTableMutex = std::mutex;
using StreamTableCondition = std::condition_variable;
#endif

} // namespace s7::transport::detail
