#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

namespace bench
{
// 시스템 시각 조정의 영향을 받지 않는 단조 시계로 요청 시간과 마감을 잰다.
using Clock = std::chrono::steady_clock;

// 지연을 구간별 건수로 기록해 저장 공간을 일정하게 유지한다. 백분위는 해당 구간의 상한으로 반환한다.
class LatencyHistogram
{
public:
    static constexpr int MaxTimeoutMs = 60000;

    // 성공 요청의 지연 한 건을 기록하고 표본 수, 시간 합계, 최댓값을 갱신한다.
    void Record(Clock::duration duration)
    {
        const auto us = std::chrono::ceil<std::chrono::microseconds>(duration).count();
        // 짧은 지연은 촘촘하게 본다. 10ms, 100ms, 1초 경계를 지나면 구간 폭을 넓혀 배열 크기를 제한한다.
        const auto bucket = us <= 10000 ? (us + 9) / 10
            : us <= 100000 ? 1000 + (us - 10000 + 99) / 100
            : us <= 1000000 ? 1900 + (us - 100000 + 999) / 1000
            : std::min<std::int64_t>(LastBucket, 2800 + (us - 1000000 + 9999) / 10000);
        // 평균과 최댓값은 구간 상한으로 반올림하기 전의 원래 지연으로 계산한다.
        ++counts_[static_cast<std::size_t>(bucket)];
        ++samples_;
        total_ += duration;
        maximum_ = std::max(maximum_, duration);
    }

    // 두 분포의 구간별 건수와 원본 지연 요약값을 합친다.
    void Merge(const LatencyHistogram& other)
    {
        for (std::size_t i = 0; i < counts_.size(); ++i)
            counts_[i] += other.counts_[i];
        samples_ += other.samples_;
        total_ += other.total_;
        maximum_ = std::max(maximum_, other.maximum_);
    }

    // 기록한 성공 응답 표본 수를 반환한다.
    std::uint64_t Samples() const { return samples_; }
    // 표본이 있을 때, 원래 지연의 합계를 표본 수로 나눈 평균을 밀리초로 반환한다.
    double MeanMs() const { return ToMs(total_) / static_cast<double>(samples_); }
    // 기록된 원래 지연 중 최댓값을 밀리초로 반환한다.
    double MaxMs() const { return ToMs(maximum_); }

    // 낮은 지연 구간부터 누적해 요청한 백분위에 해당하는 구간 상한을 밀리초로 반환한다.
    double PercentileMs(unsigned percentile) const
    {
        // 예를 들어 101건의 p99는 올림한 100번째 표본이 속한 구간이다.
        const std::uint64_t rank = (samples_ * percentile + 99) / 100;
        std::uint64_t cumulative = 0;
        for (std::size_t i = 0; i < counts_.size(); ++i)
        {
            cumulative += counts_[i];
            if (cumulative >= rank)
                return static_cast<double>(UpperBoundUs(i)) / 1000.0;
        }
        return MaxMs();
    }

private:
    static constexpr int LastBucket = 2800 + (MaxTimeoutMs - 1000) / 10;

    // 배열 인덱스를 Record에서 사용한 구간의 마이크로초 상한으로 되돌린다.
    static std::size_t UpperBoundUs(std::size_t bucket)
    {
        if (bucket <= 1000) return bucket * 10;
        if (bucket <= 1900) return 10000 + (bucket - 1000) * 100;
        if (bucket <= 2800) return 100000 + (bucket - 1900) * 1000;
        return 1000000 + (bucket - 2800) * 10000;
    }

    // 시계의 시간 간격을 소수점이 있는 밀리초 값으로 변환한다.
    static double ToMs(Clock::duration duration)
    {
        return std::chrono::duration<double, std::milli>(duration).count();
    }

    std::array<std::uint64_t, LastBucket + 1> counts_{};
    std::uint64_t samples_ = 0;
    Clock::duration total_{};
    Clock::duration maximum_{};
};

// 한 워커가 워밍업 또는 본 측정 구간에서 시작한 요청의 결과를 모은다.
struct RequestStats
{
    // 오픈 루프에서 예약한 발송 시각, 첫 WSASend 접수, 발송하지 못한 시각을 센다.
    std::uint64_t scheduled = 0;
    std::uint64_t submitted = 0;
    std::uint64_t missedNoIdleConnection = 0;
    std::uint64_t missedSchedule = 0;
    std::uint64_t started = 0;
    std::uint64_t valid = 0;
    // 정상 응답 중 같은 구간 안에서 검증까지 끝난 건수다. 이 값으로 처리량을 계산한다.
    std::uint64_t validInWindow = 0;
    std::uint64_t timeouts = 0;
    std::uint64_t disconnected = 0;
    std::uint64_t ioErrors = 0;
    std::uint64_t invalidResponses = 0;
    std::uint64_t sentBytes = 0;
    std::uint64_t receivedBytes = 0;
    LatencyHistogram latency;

    // 네 가지 실패 유형의 건수를 합친다.
    std::uint64_t Errors() const { return timeouts + disconnected + ioErrors + invalidResponses; }
    // 시작한 요청 중 아직 성공과 실패 어느 쪽으로도 분류되지 않은 건수를 반환한다.
    std::uint64_t Unfinished() const { return started - valid - Errors(); }
    // 예약했지만 시작하지 못한 발송 시각의 전체 건수를 반환한다.
    std::uint64_t Missed() const { return missedNoIdleConnection + missedSchedule; }

    // 같은 구간의 카운터와 지연 분포를 합친다.
    void Merge(const RequestStats& other)
    {
        scheduled += other.scheduled;
        submitted += other.submitted;
        missedNoIdleConnection += other.missedNoIdleConnection;
        missedSchedule += other.missedSchedule;
        started += other.started;
        valid += other.valid;
        validInWindow += other.validInWindow;
        timeouts += other.timeouts;
        disconnected += other.disconnected;
        ioErrors += other.ioErrors;
        invalidResponses += other.invalidResponses;
        sentBytes += other.sentBytes;
        receivedBytes += other.receivedBytes;
        latency.Merge(other.latency);
    }
};

// 연결 준비 통계와 요청을 시작한 구간별 통계를 워커 단위로 보관한다.
struct WorkerStats
{
    std::uint64_t connected = 0;
    std::uint64_t connectErrors = 0;
    std::uint64_t connectTimeouts = 0;
    RequestStats warmup;
    RequestStats measurement;

    // 연결 수와 워밍업·측정 통계를 각각 합쳐 전체 실행 통계를 만든다.
    void Merge(const WorkerStats& other)
    {
        connected += other.connected;
        connectErrors += other.connectErrors;
        connectTimeouts += other.connectTimeouts;
        warmup.Merge(other.warmup);
        measurement.Merge(other.measurement);
    }
};
}
