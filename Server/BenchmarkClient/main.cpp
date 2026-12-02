#include <chrono>
#include <exception>
#include <filesystem>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

// 서버와 동일한 패킷 정의와 직렬화를 사용한다. 소켓과 워커는 클라이언트가 별도로 관리한다.
#include "../ServerBase/ServerPch.h"
#include "IocpWorker.h"
#include <timeapi.h>

namespace
{
// 서버의 8192바이트 수신 링 버퍼에서 빈 상태를 구분하는 1바이트를 빼면 프레임 최대 크기는 8191바이트다.
constexpr std::size_t MaxFrameBytes = 8191;
// 채팅 문자열을 제외한 크기다. 헤더, 문자열 길이 필드, data2가 여기에 포함된다.
constexpr std::size_t ChatOverhead = sizeof(PacketHeader) + sizeof(std::uint16_t) + sizeof(std::int32_t);
// 워커가 나눠 쓸 전체 목표 요청률의 상한이다. 구간 최대 길이에서도 시간표 계산이 64비트 범위에 들어간다.
constexpr int MaxRate = 1000000;
static_assert(sizeof(PacketHeader) == 8 && sizeof(int) == sizeof(std::int32_t));

// 명령줄 옵션을 받지 않았을 때 사용할 측정 조건을 보관한다.
struct Options
{
    std::wstring host = L"127.0.0.1";
    std::uint16_t port = 4000;
    int connections = 16;
    int workers = 2;
    int messageBytes = 64;
    int warmupSeconds = 3;
    int durationSeconds = 10;
    int connectTimeoutMs = 5000;
    int timeoutMs = 2000;
    bool openLoop = false;
    int rate = 0;
    std::filesystem::path output;
};

// 실행 범위에서 Winsock을 초기화하고, 예외로 종료될 때도 정리한다.
class Winsock
{
public:
    // 소켓 관련 함수를 호출하기 전에 Winsock 2.2를 초기화한다.
    Winsock()
    {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        if (result != 0)
            throw std::runtime_error("WSAStartup failed: " + std::to_string(result));
    }

    // Run의 지역 객체 소멸 순서에 따라 워커가 정리된 뒤 Winsock을 해제한다.
    ~Winsock() { WSACleanup(); }
};

// 오픈 루프 실행 중 타이머 해상도를 요청하고 측정 범위를 벗어나면 원래 설정으로 돌린다.
class TimerResolution
{
public:
    // 1ms 해상도 요청의 성공 여부를 보관해 종료 시 같은 요청만 해제한다.
    explicit TimerResolution(bool useFineTimers) : active_(useFineTimers && timeBeginPeriod(1) == TIMERR_NOERROR) {}
    ~TimerResolution() { if (active_) timeEndPeriod(1); }
    TimerResolution(const TimerResolution&) = delete;
    TimerResolution& operator=(const TimerResolution&) = delete;

    // 해상도 요청에 실패하면 기본 Windows 타이머 주기를 고려해 더 일찍 대기에서 빠져나온다.
    std::chrono::milliseconds WaitGuard() const { return std::chrono::milliseconds(active_ ? 1 : 16); }

private:
    bool active_;
};

// 명령줄에서 사용할 수 있는 옵션, 기본값과 종료 코드 안내를 출력한다.
void PrintUsage(std::ostream& out)
{
    out << "BenchmarkClient [--host 127.0.0.1] [--port 4000] [--connections 16]\n"
        << "  [--workers 2] [--message-bytes 64] [--warmup-seconds 3] [--duration-seconds 10]\n"
        << "  [--connect-timeout-ms 5000] [--timeout-ms 2000]\n"
        << "  [--mode closed-loop | --mode open-loop --rate REQUESTS_PER_SECOND]\n"
        << "  [--output new-report.json]\n"
        << "Sends one CS_CHAT at a time per connection and prints a JSON report.\n"
        << "Open-loop rate is shared by all workers. Missed slots are recorded in the JSON report.\n"
        << "Exit 2 indicates missed slots, an incomplete or a failed run; inspect the JSON counters.\n";
}

// Windows 명령줄의 UTF-16 문자열을 JSON과 오류 메시지에 사용할 UTF-8로 변환한다.
std::string Utf8(const std::wstring& input)
{
    if (input.empty())
        return {};
    // 필요한 바이트 수를 먼저 구한 다음 같은 크기의 버퍼에 변환 결과를 기록한다.
    const int length = static_cast<int>(input.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes == 0)
        throw std::invalid_argument("Invalid Unicode in arguments");
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), length, result.data(), bytes, nullptr, nullptr))
        throw std::invalid_argument("Invalid Unicode in arguments");
    return result;
}

// 숫자 옵션을 지정된 범위 안의 정수로 읽고, 잘못된 값이면 해당 옵션 이름을 포함한 오류를 낸다.
int ReadInteger(const std::wstring& flag, const std::wstring& value, int minimum, int maximum)
{
    if (!value.empty() && value.size() <= 10 && value.find_first_not_of(L"0123456789") == std::wstring::npos)
    {
        const auto number = std::stoll(value);
        if (number >= minimum && number <= maximum)
            return static_cast<int>(number);
    }
    throw std::invalid_argument(Utf8(flag) + " must be in " + std::to_string(minimum)
        + ".." + std::to_string(maximum));
}

// 기본 설정 위에 명령줄 인자를 적용하고, 지원하는 값과 범위를 검증한다.
Options ParseOptions(int argc, wchar_t** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring flag = argv[i];
        // 다음 인자도 옵션 이름이면 현재 옵션에 값이 빠진 것으로 처리한다.
        if (i + 1 == argc || std::wstring_view(argv[i + 1]).substr(0, 2) == L"--")
            throw std::invalid_argument("Missing value for " + Utf8(flag));
        const std::wstring value = argv[++i];
        if (flag == L"--host" && !value.empty()) options.host = value;
        else if (flag == L"--port") options.port = static_cast<std::uint16_t>(ReadInteger(flag, value, 1, 65535));
        else if (flag == L"--connections") options.connections = ReadInteger(flag, value, 1, 4096);
        else if (flag == L"--workers") options.workers = ReadInteger(flag, value, 1, 64);
        else if (flag == L"--message-bytes") options.messageBytes = ReadInteger(flag, value, 0, static_cast<int>(MaxFrameBytes - ChatOverhead));
        else if (flag == L"--warmup-seconds") options.warmupSeconds = ReadInteger(flag, value, 0, 3600);
        else if (flag == L"--duration-seconds") options.durationSeconds = ReadInteger(flag, value, 1, 3600);
        else if (flag == L"--connect-timeout-ms") options.connectTimeoutMs = ReadInteger(flag, value, 1, 60000);
        else if (flag == L"--timeout-ms") options.timeoutMs = ReadInteger(flag, value, 1, bench::LatencyHistogram::MaxTimeoutMs);
        else if (flag == L"--mode" && (value == L"closed-loop" || value == L"open-loop")) options.openLoop = value == L"open-loop";
        else if (flag == L"--rate") options.rate = ReadInteger(flag, value, 1, MaxRate);
        else if (flag == L"--output" && !value.empty()) options.output = value;
        else throw std::invalid_argument("Unsupported option or value: " + Utf8(flag));
    }
    if (options.openLoop && options.rate == 0)
        throw std::invalid_argument("--mode open-loop requires --rate");
    if (!options.openLoop && options.rate != 0)
        throw std::invalid_argument("--rate requires --mode open-loop");
    return options;
}

// 호스트 이름 또는 IPv4 주소와 포트를 TCP 연결에 쓸 sockaddr_in으로 변환한다.
sockaddr_in ResolveTarget(const Options& options)
{
    ADDRINFOW hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    ADDRINFOW* addresses = nullptr;
    const auto port = std::to_wstring(options.port);
    const int result = GetAddrInfoW(options.host.c_str(), port.c_str(), &hints, &addresses);
    if (result != 0)
        throw std::runtime_error("IPv4 address lookup failed: " + std::to_string(result));
    // 주소 목록의 수명이 끝나기 전에 첫 번째 IPv4 주소를 값으로 복사한다.
    const sockaddr_in target = *reinterpret_cast<const sockaddr_in*>(addresses->ai_addr);
    FreeAddrInfoW(addresses);
    return target;
}

// 임시 TCP 소켓을 통해 비동기 연결 함수 ConnectEx의 포인터를 얻는다.
LPFN_CONNECTEX FindConnectEx()
{
    const SOCKET socket = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (socket == INVALID_SOCKET)
        throw std::runtime_error("WSASocket failed: " + std::to_string(WSAGetLastError()));
    GUID guid = WSAID_CONNECTEX;
    DWORD bytes = 0;
    LPFN_CONNECTEX connectEx = nullptr;
    // Winsock 확장 함수는 해당 소켓의 프로바이더에서 조회한다.
    const int result = WSAIoctl(socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
        &connectEx, sizeof(connectEx), &bytes, nullptr, nullptr);
    const int error = result == SOCKET_ERROR ? WSAGetLastError() : 0;
    closesocket(socket);
    if (!connectEx)
        throw std::runtime_error("ConnectEx lookup failed: " + std::to_string(error));
    return connectEx;
}

// 기존 패킷의 직렬화 규칙으로 송신 또는 응답 검증에 쓸 프레임 전체를 만든다.
std::vector<std::uint8_t> EncodeFrame(IIocpPacket& packet)
{
    OutputMemoryStream payload;
    packet.SerializePayload(payload);
    // 전체 길이에는 헤더도 포함된다. 본문 길이를 먼저 알아야 헤더를 채울 수 있다.
    OutputMemoryStream header;
    header.Serialize(packet.PkgHeader.pkgID, static_cast<std::int32_t>(sizeof(PacketHeader) + payload.GetBuffer().size()));
    auto bytes = header.GetBuffer();
    bytes.insert(bytes.end(), payload.GetBuffer().begin(), payload.GetBuffer().end());
    return bytes;
}

using Workers = std::vector<std::unique_ptr<bench::IocpWorker>>;

// 워커마다 스레드 하나를 띄우고, 준비가 끝나면 단계 실행을 시작한 뒤 모두 합류한다.
template <typename Prepare, typename Phase>
void RunWorkers(const Workers& workers, Prepare prepare, Phase phase)
{
    std::vector<std::exception_ptr> failures(workers.size());
    std::vector<std::thread> threads;
    threads.reserve(workers.size());
    // 모든 스레드에 같은 시작 신호를 보낸다. 측정 단계에서는 먼저 공통 종료 시각을 정한다.
    std::promise<bool> release;
    const auto gate = release.get_future().share();
    try
    {
        for (std::size_t index = 0; index < workers.size(); ++index)
        {
            // 시작 신호를 기다리고, 워커에서 발생한 예외는 호출 스레드에 전달할 수 있게 보관한다.
            threads.emplace_back([&, index] {
                if (!gate.get())
                    return;
                try { phase(*workers[index], index); }
                catch (...) { failures[index] = std::current_exception(); }
            });
        }
        prepare();
        release.set_value(true);
    }
    catch (...)
    {
        // 스레드 생성이나 사전 준비가 실패하면 이미 만든 스레드에도 중단 신호를 보낸다.
        release.set_value(false);
        for (auto& thread : threads)
            thread.join();
        throw;
    }
    for (auto& thread : threads)
        thread.join();
    // 모든 워커의 실행이 끝난 뒤 저장해 둔 예외를 호출자에게 다시 던진다.
    for (const auto& failure : failures)
    {
        if (failure)
            std::rethrow_exception(failure);
    }
}

// 따옴표, 역슬래시, 제어 문자를 이스케이프하고 JSON 문자열 리터럴을 만든다.
std::string JsonString(const std::string& value)
{
    std::ostringstream out;
    out << '"';
    for (const char ch : value)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') out << '\\' << ch;
        else if (byte < 32) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
        else out << ch;
    }
    out << '"';
    return out.str();
}

// 워밍업 또는 측정 구간 하나의 응답 수, 바이트 수, 실패와 지연을 JSON으로 기록한다.
void WriteRequestStats(std::ostream& out, const bench::RequestStats& stats, int seconds, bool openLoop)
{
    out << "{\n";
    if (openLoop)
    {
        out << "    \"requests_scheduled\": " << stats.scheduled << ",\n"
            << "    \"requests_submitted\": " << stats.submitted << ",\n"
            << "    \"requests_submitted_per_sec\": " << (seconds > 0 ? static_cast<double>(stats.submitted) / seconds : 0.0) << ",\n"
            << "    \"missed_requests\": " << stats.Missed() << ",\n"
            << "    \"missed_no_idle_connection\": " << stats.missedNoIdleConnection << ",\n"
            << "    \"missed_schedule\": " << stats.missedSchedule << ",\n";
    }
    // 초당 정상 응답 수에는 해당 구간 안에서 완료한 정상 응답만 사용한다.
    out << "    \"requests_started\": " << stats.started << ",\n"
        << "    \"valid_responses\": " << stats.valid << ",\n"
        << "    \"valid_responses_in_window\": " << stats.validInWindow << ",\n"
        << "    \"valid_responses_after_window\": " << stats.valid - stats.validInWindow << ",\n"
        << "    \"valid_responses_per_sec\": " << (seconds > 0 ? static_cast<double>(stats.validInWindow) / seconds : 0.0) << ",\n"
        << "    \"failed_requests\": " << stats.Errors() << ",\n"
        << "    \"failure_rate\": " << (stats.started > 0 ? static_cast<double>(stats.Errors()) / stats.started : 0.0) << ",\n"
        << "    \"timeouts\": " << stats.timeouts << ",\n"
        << "    \"disconnected\": " << stats.disconnected << ",\n"
        << "    \"io_errors\": " << stats.ioErrors << ",\n"
        << "    \"invalid_responses\": " << stats.invalidResponses << ",\n"
        << "    \"unfinished_requests\": " << stats.Unfinished() << ",\n"
        << "    \"sent_bytes\": " << stats.sentBytes << ",\n"
        << "    \"received_bytes\": " << stats.receivedBytes << ",\n"
        << "    \"latency_ms\": {\"samples\": " << stats.latency.Samples();

    // 성공 응답이 하나도 없으면 지연을 계산할 표본이 없으므로 JSON의 null로 표현한다.
    if (stats.latency.Samples() == 0)
        out << ", \"mean\": null, \"p50\": null, \"p95\": null, \"p99\": null, \"max\": null";
    else
        out << ", \"mean\": " << stats.latency.MeanMs()
            << ", \"p50\": " << stats.latency.PercentileMs(50)
            << ", \"p95\": " << stats.latency.PercentileMs(95)
            << ", \"p99\": " << stats.latency.PercentileMs(99)
            << ", \"max\": " << stats.latency.MaxMs();
    out << "}\n  }";
}

// 실제 실행 조건과 연결 통계, 워밍업·측정 결과를 한 개의 JSON 보고서로 조립한다.
std::string MakeReport(const Options& options, int workerCount, const sockaddr_in& target,
    std::size_t requestBytes, std::size_t responseBytes, const bench::WorkerStats& stats, bool clean)
{
    char ipv4[INET_ADDRSTRLEN]{};
    if (!InetNtopA(AF_INET, &target.sin_addr, ipv4, sizeof(ipv4)))
        throw std::runtime_error("Unable to format the target address");
    std::ostringstream out;
    // Windows 지역 설정과 관계없이 JSON 숫자의 소수점 표기를 일정하게 유지한다.
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6)
        << "{\n  \"schema_version\": 1,\n"
        << "  \"status\": \"" << (clean ? "ok" : "degraded") << "\",\n"
        << "  \"config\": {\n"
        << "    \"mode\": \"" << (options.openLoop ? "open-loop" : "closed-loop") << "\",\n";
    if (options.openLoop)
        out << "    \"rate\": " << options.rate << ",\n";
    out << "    \"host\": " << JsonString(Utf8(options.host)) << ",\n"
        << "    \"target_ipv4\": " << JsonString(ipv4) << ",\n"
        << "    \"port\": " << options.port << ",\n"
        << "    \"connections\": " << options.connections << ",\n"
        << "    \"workers\": " << workerCount << ",\n"
        << "    \"message_bytes\": " << options.messageBytes << ",\n"
        << "    \"request_frame_bytes\": " << requestBytes << ",\n"
        << "    \"response_frame_bytes\": " << responseBytes << ",\n"
        << "    \"warmup_seconds\": " << options.warmupSeconds << ",\n"
        << "    \"duration_seconds\": " << options.durationSeconds << ",\n"
        << "    \"connect_timeout_ms\": " << options.connectTimeoutMs << ",\n"
        << "    \"timeout_ms\": " << options.timeoutMs << ",\n"
        << "    \"client_tcp_nodelay\": true\n  },\n"
        << "  \"connections\": {\"connected\": " << stats.connected
        << ", \"connect_errors\": " << stats.connectErrors
        << ", \"connect_timeouts\": " << stats.connectTimeouts << "},\n"
        << "  \"warmup\": ";
    WriteRequestStats(out, stats.warmup, options.warmupSeconds, options.openLoop);
    out << ",\n  \"measurement\": ";
    WriteRequestStats(out, stats.measurement, options.durationSeconds, options.openLoop);
    out << "\n}\n";
    return out.str();
}

// JSON 보고서를 새 파일로 저장하고 기록한 바이트 수를 확인한다.
void SaveReport(const std::filesystem::path& path, const std::string& report)
{
    // 앞선 측정 결과를 보존한다. CREATE_NEW는 실행 중 같은 경로에 파일이 생긴 경우에도 덮어쓰기를 막는다.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create output file (use a new path): " + std::to_string(GetLastError()));
    DWORD written = 0;
    const auto size = static_cast<DWORD>(report.size());
    const BOOL success = WriteFile(file, report.data(), size, &written, nullptr);
    CloseHandle(file);
    if (!success || written != size)
        throw std::runtime_error("Could not write the complete report");
}

// 패킷 준비, 접속, 반복 측정, 통계 병합과 보고서 출력까지 한 번의 실행을 진행한다.
int Run(const Options& options)
{
    if (!options.output.empty() && std::filesystem::exists(options.output))
        throw std::invalid_argument("Output file already exists; choose a new path");

    const Winsock winsock;
    const auto target = ResolveTarget(options);
    const auto connectEx = FindConnectEx();
    // 측정 전에 전송용 채팅 프레임과 바이트 단위로 비교할 정상 응답을 각각 한 번 직렬화한다.
    CP_CHAT chat;
    chat.data.assign(static_cast<std::size_t>(options.messageBytes), 'x');
    const auto request = EncodeFrame(chat);
    SP_CHAT reply;
    reply.data = "Hello my world";
    const auto expectedResponse = EncodeFrame(reply);

    // 워커 수는 연결 수 이하로 제한한다. 균등하게 배분하고 나머지는 앞쪽 워커에 하나씩 더 준다.
    Workers workers;
    const int workerCount = std::min(options.connections, options.workers);
    for (int i = 0; i < workerCount; ++i)
    {
        const auto connections = static_cast<std::size_t>(options.connections / workerCount + (i < options.connections % workerCount));
        workers.push_back(std::make_unique<bench::IocpWorker>(connections, target, connectEx, request,
            expectedResponse, std::chrono::milliseconds(options.connectTimeoutMs), std::chrono::milliseconds(options.timeoutMs)));
    }
    // 연결 준비를 먼저 끝낸 뒤 모든 워커가 측정 시간표를 공유하며 요청 전송을 시작한다.
    RunWorkers(workers, [] {}, [](bench::IocpWorker& worker, std::size_t) { worker.Connect(); });

    {
        const TimerResolution timerResolution(options.openLoop);
        bench::Timeline timeline{};
        RunWorkers(workers, [&] {
            // 오픈 루프는 워커가 시작 신호를 받은 뒤 첫 발송을 준비할 짧은 여유를 둔다.
            timeline.start = bench::Clock::now() + std::chrono::milliseconds(options.openLoop ? 20 : 0);
            timeline.warmupEnd = timeline.start + std::chrono::seconds(options.warmupSeconds);
            timeline.end = timeline.warmupEnd + std::chrono::seconds(options.durationSeconds);
        }, [&](bench::IocpWorker& worker, std::size_t index) {
            worker.Measure(timeline, { static_cast<std::uint64_t>(options.rate), index,
                static_cast<std::uint64_t>(workerCount), timerResolution.WaitGuard() });
        });
    }

    // 워커가 모두 끝난 뒤 각자의 카운터와 지연 히스토그램을 합친다.
    auto total = std::make_unique<bench::WorkerStats>();
    for (const auto& worker : workers)
        total->Merge(worker->Stats());
    // 열린 연결 수, 실패·미완료, 발송 누락, 측정 구간 내 유효 응답을 모두 확인한다.
    const bool clean = total->connected == static_cast<std::uint64_t>(options.connections)
        && total->warmup.Errors() == 0 && total->warmup.Unfinished() == 0
        && total->measurement.Errors() == 0 && total->measurement.Unfinished() == 0
        && total->warmup.Missed() == 0 && total->measurement.Missed() == 0
        && total->measurement.validInWindow != 0;

    const auto report = MakeReport(options, workerCount, target, request.size(), expectedResponse.size(), *total, clean);
    std::cout << report;
    if (!options.output.empty())
        SaveReport(options.output, report);
    return clean ? 0 : 2;
}
}

// 유니코드 인자를 받는 프로그램 진입점이다. 도움말을 처리하거나 측정을 시작하고 종료 코드를 반환한다.
int wmain(int argc, wchar_t** argv)
{
    if (argc == 2 && std::wstring_view(argv[1]) == L"--help")
    {
        PrintUsage(std::cout);
        return 0;
    }
    try
    {
        return Run(ParseOptions(argc, argv));
    }
    catch (const std::exception& error)
    {
        std::cerr << "BenchmarkClient: " << error.what() << '\n';
        return 1;
    }
}
