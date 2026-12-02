#include "IocpWorker.h"

#include <cstring>
#include <stdexcept>
#include <string>

namespace bench
{
namespace
{
constexpr std::uint64_t NanosecondsPerSecond = 1000000000;

// 마감까지 남은 시간을 IOCP 대기에 사용할 밀리초로 올림한다. 이미 지났으면 즉시 확인할 수 있게 0을 반환한다.
DWORD TimeUntil(Clock::time_point deadline)
{
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    return remaining.count() > 0 ? static_cast<DWORD>(remaining.count()) : 0;
}
}

// 연결 상태를 미리 할당하고 이 워커가 담당 소켓의 완료를 받을 IOCP 포트를 연다.
IocpWorker::IocpWorker(std::size_t connections, const sockaddr_in& target, LPFN_CONNECTEX connectEx,
    const std::vector<std::uint8_t>& request, const std::vector<std::uint8_t>& expectedResponse,
    std::chrono::milliseconds connectTimeout, std::chrono::milliseconds requestTimeout)
    : connections_(connections), target_(target), connectEx_(connectEx), request_(request),
      expectedResponse_(expectedResponse), connectTimeout_(connectTimeout), requestTimeout_(requestTimeout)
{
    port_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    if (!port_)
        throw std::runtime_error("CreateIoCompletionPort failed: " + std::to_string(GetLastError()));
}

// 소켓을 닫고 완료를 회수한다. 커널이 참조할 수 있는 연결 메모리는 이 과정이 끝날 때까지 유지한다.
IocpWorker::~IocpWorker()
{
    for (auto& connection : connections_)
        Close(connection);
    DrainClosedSockets();
    CloseHandle(port_);
}

// 담당 연결들의 비동기 접속을 올리고 공통 준비 예산 안에서 성공과 실패를 집계한다.
void IocpWorker::Connect()
{
    const auto deadline = Clock::now() + connectTimeout_;
    for (auto& connection : connections_)
    {
        if (Clock::now() >= deadline)
        {
            ++stats_.connectTimeouts;
            continue;
        }
        StartConnect(connection);
    }

    // 시작한 순서와 관계없이 포트에 먼저 도착한 연결 완료부터 처리한다.
    while (pending_ != 0 && Clock::now() < deadline)
    {
        const auto completion = WaitForCompletion(TimeUntil(deadline));
        if (completion.connection)
            FinishConnect(*completion.connection, completion.error);
    }

    // 제한 시간까지 완료를 받지 못한 소켓을 닫고, 취소 완료까지 회수한 뒤 다음 단계로 넘어간다.
    for (auto& connection : connections_)
    {
        if (connection.operation == Operation::Connect)
        {
            ++stats_.connectTimeouts;
            Close(connection);
        }
    }
    DrainClosedSockets();
}

// 비동기 TCP 소켓을 만들고 IOCP에 연결한 뒤 ConnectEx로 접속을 요청한다.
void IocpWorker::StartConnect(Connection& connection)
{
    connection.socket = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    // ConnectEx 호출 전에 로컬 주소를 바인딩한다. 완료 키에는 나중에 상태를 찾을 수 있도록 연결 주소를 등록한다.
    if (connection.socket == INVALID_SOCKET
        || bind(connection.socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR
        || !CreateIoCompletionPort(reinterpret_cast<HANDLE>(connection.socket), port_,
            reinterpret_cast<ULONG_PTR>(&connection), 0))
    {
        ++stats_.connectErrors;
        Close(connection);
        return;
    }

    // 즉시 성공과 WSA_IO_PENDING 모두 접수된 작업이다. 두 경우 모두 IOCP에서 완료를 기다린다.
    const BOOL started = connectEx_(connection.socket, reinterpret_cast<const sockaddr*>(&target_),
        sizeof(target_), nullptr, 0, nullptr, &connection.overlapped);
    if (!started && WSAGetLastError() != WSA_IO_PENDING)
    {
        ++stats_.connectErrors;
        Close(connection);
        return;
    }
    TrackOperation(connection, Operation::Connect);
}

// 접속 완료 결과를 확인하고 소켓 설정과 송신 데이터를 준비한다.
void IocpWorker::FinishConnect(Connection& connection, DWORD error)
{
    // ConnectEx의 연결 정보를 소켓에 반영하고, 작은 요청 전송에 TCP_NODELAY를 적용한다.
    constexpr BOOL disableNagle = TRUE;
    if (error != 0
        || setsockopt(connection.socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr, 0) == SOCKET_ERROR
        || setsockopt(connection.socket, IPPROTO_TCP, TCP_NODELAY,
            reinterpret_cast<const char*>(&disableNagle), sizeof(disableNagle)) == SOCKET_ERROR)
    {
        ++stats_.connectErrors;
        Close(connection);
        return;
    }
    // 미리 직렬화한 요청을 소켓별 메모리에 한 번 복사한다. 반복 전송의 완료까지 같은 메모리를 유지한다.
    connection.request = request_;
    ++stats_.connected;
}

// 부하 모델에 맞춰 요청을 시작하고 구간 종료 후 남은 완료와 취소를 회수한다.
void IocpWorker::Measure(const Timeline& timeline, const ArrivalSchedule& schedule)
{
    timeline_ = timeline;
    openLoop_ = schedule.rate != 0;
    if (openLoop_)
    {
        idleConnections_.resize(connections_.size());
        for (auto& connection : connections_)
        {
            if (connection.socket != INVALID_SOCKET)
                ReturnIdleConnection(connection);
        }
        RunOpenLoopPhase(timeline_.start, timeline_.warmupEnd, stats_.warmup, schedule);
        RunOpenLoopPhase(timeline_.warmupEnd, timeline_.end, stats_.measurement, schedule);
    }
    else
    {
        for (auto& connection : connections_)
        {
            if (connection.socket != INVALID_SOCKET)
                StartRequest(connection, Clock::now());
        }
    }

    // 클로즈드 루프는 완료 시 다음 요청을 시작한다. 두 모델 모두 남은 완료와 취소까지 처리한다.
    while (pending_ != 0)
    {
        ExpireRequests(Clock::now());
        const DWORD waitMs = oldest_ ? TimeUntil(oldest_->started + requestTimeout_) : INFINITE;
        ProcessCompletion(waitMs);
    }
}

// 응답과 무관한 발송 시간표를 따라 한 구간을 진행한다. 워커마다 전체 순번 중 자기 몫을 교대로 가져간다.
void IocpWorker::RunOpenLoopPhase(Clock::time_point start, Clock::time_point end, RequestStats& stats,
    const ArrivalSchedule& schedule)
{
    const auto seconds = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(end - start).count());
    const auto totalSlots = seconds * schedule.rate;
    auto nextSlot = schedule.workerIndex;
    if (nextSlot >= totalSlots)
        return;

    auto remaining = (totalSlots - 1 - nextSlot) / schedule.workerCount + 1;
    stats.scheduled = remaining;
    while (remaining != 0)
    {
        ExpireRequests(Clock::now());
        // 모든 연결이 끊기면 이후 시각에도 발송할 수 없다. 남은 시각을 한 번에 집계한다.
        if (idleCount_ == 0 && !oldest_)
        {
            stats.missedNoIdleConnection += remaining;
            return;
        }

        const auto now = Clock::now();
        if (now >= end)
        {
            stats.missedSchedule += remaining;
            return;
        }
        if (now >= start)
        {
            const auto elapsedNs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count());
            const auto lastDue = elapsedNs * schedule.rate / NanosecondsPerSecond;
            if (lastDue >= nextSlot)
            {
                // 워커가 늦어진 동안 쌓인 요청을 한꺼번에 보내지 않는다. 자기 순번 중 가장 최근 것만 발송을 시도한다.
                const auto due = (lastDue - nextSlot) / schedule.workerCount + 1;
                stats.missedSchedule += due - 1;
                remaining -= due;
                nextSlot += due * schedule.workerCount;
                if (idleCount_ == 0)
                    ++stats.missedNoIdleConnection;
                else
                {
                    auto& connection = *idleConnections_[idleHead_];
                    idleHead_ = (idleHead_ + 1) % idleConnections_.size();
                    --idleCount_;
                    StartRequest(connection, now);
                }
                if (remaining == 0)
                    return;
            }
        }

        // 절대 시각을 사용해 이전 발송 지연이 다음 발송 간격으로 누적되지 않게 한다.
        const auto nextOffset = std::chrono::nanoseconds(
            (nextSlot * NanosecondsPerSecond + schedule.rate - 1) / schedule.rate);
        auto wakeAt = start + std::chrono::ceil<Clock::duration>(nextOffset);
        if (oldest_)
            wakeAt = std::min(wakeAt, oldest_->started + requestTimeout_);

        // IOCP의 대기 인자는 밀리초 단위다. 발송이 가까우면 대기 호출 대신 짧게 확인한다.
        const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(wakeAt - Clock::now() - schedule.waitGuard);
        const DWORD waitMs = wait.count() > 0 ? static_cast<DWORD>(wait.count()) : 0;
        if ((pending_ == 0 && waitMs == 0) || !ProcessCompletion(waitMs))
            YieldProcessor();
    }
}

// 정상 응답을 받은 연결을 빈 연결 순환 큐의 끝에 넣는다.
void IocpWorker::ReturnIdleConnection(Connection& connection)
{
    idleConnections_[(idleHead_ + idleCount_) % idleConnections_.size()] = &connection;
    ++idleCount_;
}

// 완료 한 건을 회수한다. 이미 닫힌 소켓의 취소 완료는 요청 실패를 다시 집계하지 않는다.
bool IocpWorker::ProcessCompletion(DWORD waitMs)
{
    const auto completion = WaitForCompletion(waitMs);
    if (!completion.connection)
        return false;
    if (completion.connection->socket != INVALID_SOCKET)
        HandleCompletion(completion);
    return true;
}

// 종료 시각 전이면 요청 시작을 기록하고 첫 송신을 올린다. 시간이 끝났으면 소켓을 닫는다.
void IocpWorker::StartRequest(Connection& connection, Clock::time_point now)
{
    if (now >= timeline_.end)
    {
        Close(connection);
        return;
    }

    connection.started = now;
    connection.sent = 0;
    connection.received = 0;
    // 요청을 시작한 구간에 성공·실패와 지연을 기록한다. 워밍업 요청의 늦은 응답은 측정 통계로 넘어가지 않는다.
    auto& stats = now < timeline_.warmupEnd ? stats_.warmup : stats_.measurement;
    connection.requestStats = &stats;
    ++stats.started;
    AppendDeadline(connection);
    PostSend(connection);
}

// 요청 프레임에서 아직 전송하지 않은 바이트를 WSASend로 등록한다.
void IocpWorker::PostSend(Connection& connection)
{
    // 직전 작업의 완료를 회수한 상태에서 컨텍스트를 초기화하고 남은 구간만 지정한다.
    connection.overlapped = {};
    WSABUF buffer{};
    buffer.buf = reinterpret_cast<char*>(connection.request.data() + connection.sent);
    buffer.len = static_cast<ULONG>(connection.request.size() - connection.sent);
    if (WSASend(connection.socket, &buffer, 1, nullptr, 0, &connection.overlapped, nullptr) == SOCKET_ERROR
        && WSAGetLastError() != WSA_IO_PENDING)
    {
        FailRequest(connection, Failure::IoError);
        return;
    }
    // 첫 송신이 Winsock에 접수된 요청만 센다. 부분 송신을 이어서 올릴 때는 더하지 않는다.
    if (openLoop_ && connection.sent == 0)
        ++connection.requestStats->submitted;
    TrackOperation(connection, Operation::Send);
}

// 응답 조각 하나를 받을 비동기 WSARecv를 올린다. 받은 조각은 완료 처리에서 검증한다.
void IocpWorker::PostReceive(Connection& connection)
{
    // 받은 조각을 바로 검증하므로 매 수신에 같은 연결별 버퍼를 사용한다.
    connection.overlapped = {};
    WSABUF buffer{};
    buffer.buf = reinterpret_cast<char*>(connection.responseBuffer.data());
    buffer.len = static_cast<ULONG>(connection.responseBuffer.size());
    connection.receiveFlags = 0;
    if (WSARecv(connection.socket, &buffer, 1, nullptr, &connection.receiveFlags, &connection.overlapped, nullptr) == SOCKET_ERROR
        && WSAGetLastError() != WSA_IO_PENDING)
    {
        FailRequest(connection, Failure::IoError);
        return;
    }
    TrackOperation(connection, Operation::Receive);
}

// 송수신 완료를 검사하고 남은 송수신을 등록하거나, 요청을 성공 또는 실패로 마친다.
void IocpWorker::HandleCompletion(const Completion& completion)
{
    auto& connection = *completion.connection;
    auto& stats = *connection.requestStats;
    if (completion.operation == Operation::Send)
        stats.sentBytes += completion.bytes;
    else
        stats.receivedBytes += completion.bytes;

    // 완료를 처리하는 시점이 이미 요청 마감 시각을 지났다면 타임아웃으로 기록한다.
    if (Clock::now() >= connection.started + requestTimeout_)
    {
        FailRequest(connection, Failure::Timeout);
        return;
    }
    if (completion.error != 0)
    {
        FailRequest(connection, Failure::IoError);
        return;
    }
    if (completion.bytes == 0)
    {
        FailRequest(connection, Failure::Disconnected);
        return;
    }

    // 송신 완료 바이트를 누적한다. 프레임 전체가 전송되면 그때 응답 수신을 시작한다.
    if (completion.operation == Operation::Send)
    {
        connection.sent += completion.bytes;
        if (connection.sent < connection.request.size())
            PostSend(connection);
        else
            PostReceive(connection);
        return;
    }

    // 연결당 진행 중인 요청은 하나다. 이미 검증한 위치부터 기대하는 SC_CHAT 바이트와 비교한다.
    if (completion.bytes > expectedResponse_.size() - connection.received
        || std::memcmp(expectedResponse_.data() + connection.received,
            connection.responseBuffer.data(), completion.bytes) != 0)
    {
        FailRequest(connection, Failure::InvalidResponse);
        return;
    }
    connection.received += completion.bytes;
    if (connection.received == expectedResponse_.size())
        FinishRequest(connection, Clock::now());
    else
        PostReceive(connection);
}

// 성공 건수와 왕복 지연을 기록한 뒤, 부하 모델에 따라 연결을 반환하거나 다음 요청을 시작한다.
void IocpWorker::FinishRequest(Connection& connection, Clock::time_point now)
{
    if (now >= connection.started + requestTimeout_)
    {
        FailRequest(connection, Failure::Timeout);
        return;
    }

    auto& stats = *connection.requestStats;
    ++stats.valid;
    // 종료 후 마감 안에 완료한 성공 응답도 지연에는 포함한다. 초당 응답 수에는 구간 안에서 끝난 응답만 넣는다.
    const bool inWindow = &stats == &stats_.measurement ? now < timeline_.end : now < timeline_.warmupEnd;
    if (inWindow)
        ++stats.validInWindow;
    stats.latency.Record(now - connection.started);
    RemoveDeadline(connection);
    connection.requestStats = nullptr;
    if (openLoop_)
        ReturnIdleConnection(connection);
    else
        StartRequest(connection, Clock::now());
}

// 요청을 원인별 실패로 한 번 집계하고 마감 목록에서 뺀 뒤 소켓을 닫는다.
void IocpWorker::FailRequest(Connection& connection, Failure reason)
{
    auto& stats = *connection.requestStats;
    switch (reason)
    {
    case Failure::Timeout: ++stats.timeouts; break;
    case Failure::Disconnected: ++stats.disconnected; break;
    case Failure::IoError: ++stats.ioErrors; break;
    case Failure::InvalidResponse: ++stats.invalidResponses; break;
    }
    // 늦거나 잘못된 응답이 후속 요청에 연결되지 않도록 이 소켓의 요청 반복을 끝낸다.
    RemoveDeadline(connection);
    connection.requestStats = nullptr;
    Close(connection);
}

// 새 요청을 시작할 때 마감 순서 목록의 끝에 담당 연결을 추가한다.
void IocpWorker::AppendDeadline(Connection& connection)
{
    connection.previous = newest_;
    connection.next = nullptr;
    if (newest_)
        newest_->next = &connection;
    else
        oldest_ = &connection;
    newest_ = &connection;
}

// 완료된 연결의 앞뒤 포인터와 목록의 시작·끝을 갱신해 마감 순서 목록에서 제거한다.
void IocpWorker::RemoveDeadline(Connection& connection)
{
    if (connection.previous)
        connection.previous->next = connection.next;
    else
        oldest_ = connection.next;
    if (connection.next)
        connection.next->previous = connection.previous;
    else
        newest_ = connection.previous;
}

// 마감이 빠른 연결부터 확인해 현재 시각까지 기한이 지난 요청만 실패 처리한다.
void IocpWorker::ExpireRequests(Clock::time_point now)
{
    while (oldest_ && now >= oldest_->started + requestTimeout_)
        FailRequest(*oldest_, Failure::Timeout);
}

// 운영체제에 정상적으로 등록된 I/O의 종류를 저장하고 미회수 완료 수를 늘린다.
void IocpWorker::TrackOperation(Connection& connection, Operation operation)
{
    connection.operation = operation;
    ++pending_;
}

// IOCP에서 완료 한 건을 꺼낸다. 대기 시간만 지나면 빈 결과를 반환한다.
IocpWorker::Completion IocpWorker::WaitForCompletion(DWORD waitMs)
{
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* overlapped = nullptr;
    const BOOL success = GetQueuedCompletionStatus(port_, &bytes, &key, &overlapped, waitMs);
    const DWORD error = success ? 0 : GetLastError();
    if (!overlapped)
    {
        if (error == WAIT_TIMEOUT)
            return {};
        throw std::runtime_error("GetQueuedCompletionStatus failed: " + std::to_string(error));
    }

    // 실패한 I/O도 완료 항목이 있으면 회수한다. 연결의 상태를 비운 뒤에만 다음 작업에서 같은 컨텍스트를 쓸 수 있다.
    auto& connection = *reinterpret_cast<Connection*>(key);
    const auto operation = connection.operation;
    connection.operation = Operation::Idle;
    --pending_;
    return { &connection, operation, bytes, error };
}

// 닫힌 소켓에 남아 있는 완료를 모두 회수해 비동기 I/O가 참조하던 메모리의 수명을 지킨다.
void IocpWorker::DrainClosedSockets() noexcept
{
    // 소켓을 닫아도 취소 완료는 나중에 들어올 수 있으므로 미회수 완료 수가 0이 될 때까지 기다린다.
    while (pending_ != 0)
        WaitForCompletion(INFINITE);
}

// 열린 소켓을 닫고, 후속 완료 처리에서 닫힌 상태로 구분할 수 있게 핸들을 무효화한다.
void IocpWorker::Close(Connection& connection) noexcept
{
    if (connection.socket != INVALID_SOCKET)
    {
        closesocket(connection.socket);
        connection.socket = INVALID_SOCKET;
    }
}
}
