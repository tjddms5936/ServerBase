#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <locale>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#include <Windows.h>

namespace worker_queue_metrics
{
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

class LatencyHistogram
{
public:
    void Record(Clock::duration elapsed)
    {
        const auto us = std::chrono::ceil<std::chrono::microseconds>(elapsed).count();
        const auto bucket = us <= FineLimit ? us : FineLimit + (us - FineLimit + CoarseStep - 1) / CoarseStep;
        ++buckets_[static_cast<std::size_t>(std::min(bucket, LastBucket))];
        ++samples_;
        maxUs_ = std::max(maxUs_, us);
    }

    void Merge(const LatencyHistogram& other)
    {
        for (std::size_t i = 0; i < buckets_.size(); ++i)
            buckets_[i] += other.buckets_[i];
        samples_ += other.samples_;
        maxUs_ = std::max(maxUs_, other.maxUs_);
    }

    std::int64_t Percentile(unsigned percent) const
    {
        if (samples_ == 0)
            return 0;
        const auto rank = (samples_ * percent + 99) / 100;
        std::uint64_t cumulative = 0;
        for (std::int64_t i = 0; i < LastBucket; ++i)
        {
            cumulative += buckets_[static_cast<std::size_t>(i)];
            if (cumulative >= rank)
                return i <= FineLimit ? i : FineLimit + (i - FineLimit) * CoarseStep;
        }
        return maxUs_;
    }

private:
    static constexpr std::int64_t FineLimit = 1000;
    static constexpr std::int64_t CoarseStep = 100;
    static constexpr std::int64_t LastBucket = 11000;
    std::array<std::uint64_t, LastBucket + 1> buckets_{};
    std::uint64_t samples_ = 0;
    std::int64_t maxUs_ = 0;
};

struct Stats
{
    std::uint64_t enqueueLocks = 0;
    std::uint64_t dequeueLocks = 0;
    std::uint64_t dequeued = 0;
    std::uint64_t dispatched = 0;
    std::uint64_t forwarded = 0;
    std::size_t maxBatch = 0;
    LatencyHistogram enqueueWait;
    LatencyHistogram dispatchWait;
};

inline thread_local Stats threadStats;
inline Stats totals;
inline std::mutex totalsMutex;
inline int batchLimit = 1;

inline void RecordBatch(std::size_t count)
{
    ++threadStats.dequeueLocks;
    threadStats.dequeued += count;
    threadStats.maxBatch = std::max(threadStats.maxBatch, count);
}

inline void RecordDispatch(TimePoint firstEnqueuedAt)
{
    if (firstEnqueuedAt != TimePoint{})
    {
        ++threadStats.dispatched;
        threadStats.dispatchWait.Record(Clock::now() - firstEnqueuedAt);
    }
}

inline void MergeThread()
{
    const std::lock_guard<std::mutex> lock(totalsMutex);
    totals.enqueueLocks += threadStats.enqueueLocks;
    totals.dequeueLocks += threadStats.dequeueLocks;
    totals.dequeued += threadStats.dequeued;
    totals.dispatched += threadStats.dispatched;
    totals.forwarded += threadStats.forwarded;
    totals.maxBatch = std::max(totals.maxBatch, threadStats.maxBatch);
    totals.enqueueWait.Merge(threadStats.enqueueWait);
    totals.dispatchWait.Merge(threadStats.dispatchWait);
}

inline bool WriteReport()
{
    const auto ratio = [](std::uint64_t value, std::uint64_t base) {
        return base == 0 ? 0.0 : static_cast<double>(value) / base;
    };
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report << std::fixed << std::setprecision(6)
        << "mode,batch_limit,enqueue_locks,dequeue_locks,dequeued_events,dispatched_events,forwarded_events,"
        << "max_batch,mean_batch,enqueue_locks_per_event,dequeue_locks_per_event,"
        << "enqueue_lock_wait_p50_us,enqueue_lock_wait_p99_us,dispatch_wait_p50_us,dispatch_wait_p99_us\n"
        << (batchLimit == 0 ? "swap" : batchLimit == 1 ? "single" : "batch") << ',' << batchLimit << ','
        << totals.enqueueLocks << ',' << totals.dequeueLocks << ',' << totals.dequeued << ',' << totals.dispatched << ','
        << totals.forwarded << ',' << totals.maxBatch << ',' << ratio(totals.dequeued, totals.dequeueLocks) << ','
        << ratio(totals.enqueueLocks, totals.dequeued) << ',' << ratio(totals.dequeueLocks, totals.dequeued) << ','
        << totals.enqueueWait.Percentile(50) << ',' << totals.enqueueWait.Percentile(99) << ','
        << totals.dispatchWait.Percentile(50) << ',' << totals.dispatchWait.Percentile(99) << '\n';
    const auto text = report.str();
    std::cout << "WORKER_QUEUE_METRICS\n" << text << std::flush;

    const DWORD size = GetEnvironmentVariableW(L"WORKER_QUEUE_METRICS_FILE", nullptr, 0);
    if (size == 0)
        return true;
    std::vector<wchar_t> path(size);
    if (GetEnvironmentVariableW(L"WORKER_QUEUE_METRICS_FILE", path.data(), size) != size - 1)
        return false;
    const HANDLE file = CreateFileW(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const auto bytes = static_cast<DWORD>(text.size());
    const BOOL ok = WriteFile(file, text.data(), bytes, &written, nullptr);
    CloseHandle(file);
    return ok && written == bytes;
}
}
