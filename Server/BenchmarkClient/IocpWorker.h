#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <WinSock2.h>
#include <Windows.h>
#include <mswsock.h>

#include "BenchmarkStats.h"

#include <vector>

namespace bench
{
// 측정 단계에서 모든 워커가 공유하는 시작 시각과 두 구간의 종료 시각이다.
struct Timeline
{
    Clock::time_point start;
    Clock::time_point warmupEnd;
    Clock::time_point end;
};

// 전체 목표 요청률과 이 워커가 담당할 발송 시각의 순번을 보관한다.
struct ArrivalSchedule
{
    std::uint64_t rate;
    std::uint64_t workerIndex;
    std::uint64_t workerCount;
    std::chrono::milliseconds waitGuard;
};

// 자기 IOCP 포트를 통해 여러 TCP 연결을 진행하고 워커별 통계를 기록한다.
class IocpWorker
{
public:
    // 담당 연결 수와 통신 설정을 받아 연결 상태 메모리와 IOCP 포트를 준비한다.
    IocpWorker(std::size_t connections, const sockaddr_in& target, LPFN_CONNECTEX connectEx,
        const std::vector<std::uint8_t>& request, const std::vector<std::uint8_t>& expectedResponse,
        std::chrono::milliseconds connectTimeout, std::chrono::milliseconds requestTimeout);
    // 진행 중인 I/O의 취소 완료를 회수한 뒤 포트를 닫는다.
    ~IocpWorker();
    // 소켓과 IOCP 포트의 소유권이 중복되지 않도록 복사를 금지한다.
    IocpWorker(const IocpWorker&) = delete;
    IocpWorker& operator=(const IocpWorker&) = delete;

    // 연결 준비 예산 안에서 담당 소켓들의 접속을 완료한다.
    void Connect();
    // 연결된 소켓에서 워밍업, 측정 및 남은 요청 처리를 수행한다.
    void Measure(const Timeline& timeline, const ArrivalSchedule& schedule);
    // 호출자가 워커 종료 후 병합할 통계를 읽기 전용으로 반환한다.
    const WorkerStats& Stats() const { return stats_; }

private:
    // 소켓에 올려 둔 비동기 작업의 종류다. Idle은 대기 중인 작업이 없는 상태다.
    enum class Operation { Idle, Connect, Send, Receive };
    // 보고서에서 서로 다른 카운터에 기록하는 요청 실패 원인이다.
    enum class Failure { Timeout, Disconnected, IoError, InvalidResponse };

    // 연결 하나의 소켓, I/O 컨텍스트, 송수신 진행 위치와 요청 집계 상태를 보관한다.
    struct Connection
    {
        SOCKET socket = INVALID_SOCKET;
        // 연결당 비동기 작업 하나만 올리므로, 완료를 받은 뒤 같은 OVERLAPPED를 재사용한다.
        OVERLAPPED overlapped{};
        Operation operation = Operation::Idle;
        // 운영체제가 비동기 I/O 중 참조하는 송수신 메모리는 연결 객체가 소유한다.
        std::vector<std::uint8_t> request;
        std::array<std::uint8_t, 256> responseBuffer{};
        DWORD receiveFlags = 0;
        std::size_t sent = 0;
        std::size_t received = 0;
        Clock::time_point started{};
        // 시작 시 선택한 집계 구간을 요청이 끝날 때까지 유지한다. nullptr이면 진행 중인 요청이 없다.
        RequestStats* requestStats = nullptr;
        // 요청 마감 순서 목록에 연결 자체를 연결해 별도 노드 할당을 피한다.
        Connection* previous = nullptr;
        Connection* next = nullptr;
    };

    // IOCP에서 꺼낸 완료 한 건에 연결, 작업 종류, 전송 바이트 수와 오류 코드를 담는다.
    struct Completion
    {
        Connection* connection = nullptr;
        Operation operation = Operation::Idle;
        DWORD bytes = 0;
        DWORD error = 0;
    };

    void StartConnect(Connection& connection);
    void FinishConnect(Connection& connection, DWORD error);
    void RunOpenLoopPhase(Clock::time_point start, Clock::time_point end, RequestStats& stats,
        const ArrivalSchedule& schedule);
    void ReturnIdleConnection(Connection& connection);
    bool ProcessCompletion(DWORD waitMs);
    void StartRequest(Connection& connection, Clock::time_point now);
    void FinishRequest(Connection& connection, Clock::time_point now);
    void FailRequest(Connection& connection, Failure reason);
    void PostSend(Connection& connection);
    void PostReceive(Connection& connection);
    void HandleCompletion(const Completion& completion);
    void AppendDeadline(Connection& connection);
    void RemoveDeadline(Connection& connection);
    void ExpireRequests(Clock::time_point now);
    Completion WaitForCompletion(DWORD waitMs);
    void TrackOperation(Connection& connection, Operation operation);
    void DrainClosedSockets() noexcept;
    static void Close(Connection& connection) noexcept;

    // 초기 생성 이후 크기를 바꾸지 않아 완료 키로 등록한 각 Connection 주소를 유지한다.
    std::vector<Connection> connections_;
    sockaddr_in target_;
    LPFN_CONNECTEX connectEx_;
    const std::vector<std::uint8_t>& request_;
    const std::vector<std::uint8_t>& expectedResponse_;
    std::chrono::milliseconds connectTimeout_;
    std::chrono::milliseconds requestTimeout_;
    HANDLE port_ = nullptr;
    // 포트에서 아직 회수하지 않은 I/O 완료 수다. 소켓을 닫은 뒤의 취소 완료도 포함한다.
    std::size_t pending_ = 0;
    // 요청 제한 시간이 모두 같으므로 시작 순서대로 연결하면 마감 순서도 유지된다.
    Connection* oldest_ = nullptr;
    Connection* newest_ = nullptr;
    // 오픈 루프는 미리 할당한 순환 큐에서 빈 연결을 꺼내 골고루 사용한다.
    std::vector<Connection*> idleConnections_;
    std::size_t idleHead_ = 0;
    std::size_t idleCount_ = 0;
    bool openLoop_ = false;
    Timeline timeline_{};
    WorkerStats stats_;
};
}
