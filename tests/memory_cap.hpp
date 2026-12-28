// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A hard limit on this process's memory, for tests that decode damaged data: what a bad length asks
// for must fail here, not on the machine. True when the limit is in place.
#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SEEDARC_TEST_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SEEDARC_TEST_SANITIZED 1
#endif
#endif

inline bool cap_memory(std::uint64_t bytes) {
#if defined(SEEDARC_TEST_SANITIZED)
    static_cast<void>(bytes); // the sanitizers reserve terabytes of addresses
    return true;
#elif defined(_WIN32)
    const auto job = CreateJobObjectW(nullptr, nullptr); // kept until the process ends
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limit.ProcessMemoryLimit = static_cast<SIZE_T>(bytes);
    return job != nullptr &&
           SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) &&
           AssignProcessToJobObject(job, GetCurrentProcess());
#else
    const rlimit limit{static_cast<rlim_t>(bytes), static_cast<rlim_t>(bytes)};
    return setrlimit(RLIMIT_AS, &limit) == 0;
#endif
}
