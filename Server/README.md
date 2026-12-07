# C++ TCP 서버 모듈

Windows IOCP 기반 TCP 코어에 observer·feature 수집·bounded queue·HTTP worker·세션별 결과 저장을 결합했습니다. 전체 소개는 [저장소 README](../README.md), 설치·빌드는 [실행 가이드](../AI/docs/getting_started.md)를 확인합니다.

## 책임 분리

| 폴더 | 역할 |
| --- | --- |
| `ServerBase/` | Listener·Session·IOCP·버퍼·프로토콜 등 네트워크 코어 |
| `Server/` | observer·collector·worker를 조립하는 진입점과 업무 메시지 처리 |
| `FeatureExtraction/` | 이벤트·누적 feature·큐·별도 HTTP worker·세션 결과 저장 |
| `DummyClient/` | 고정 샘플 프레임의 수동 송수신 확인 |
| `tests/` | 수집기·큐·worker 수명주기 등의 독립 검사 |
| `BIN/`, `LIB/` | 로컬 빌드 결과, Git 제외 |

## 빌드

검증 구성은 MSVC v142·Windows SDK 10.0.19041의 **Debug x64**입니다. Visual Studio에서 `Server.sln`을 열고 이 구성을 선택하거나 Developer PowerShell의 Server 폴더에서 실행합니다.

```powershell
msbuild .\Server.sln /p:Configuration=Debug /p:Platform=x64
```

`BIN/Debug/Server.exe`와 `BIN/Debug/DummyClient.exe`가 생성됩니다. Win32나 다른 toolset으로 검증한 결과는 아닙니다.

## 실제 RF 실행

먼저 Python 승인 RF를 실행해야 판단이 저장됩니다. API가 없어도 TCP가 처리될 수 있으므로 TCP 응답만 보고 AI 성공으로 판단하지 않습니다.

```powershell
.\BIN\Debug\Server.exe --ai-rf --ai-report "$PWD\manual_rf_result_01.json"
```

다른 창에서 `run_dummy_client.bat`을 실행합니다. 종료는 클라이언트 `quit` → 서버 `quit` → API Ctrl+C 순서입니다. 보고서는 서버 종료 뒤 생성되며 기존 파일은 덮어쓰지 않으므로 매번 새 이름을 사용합니다.

`run_server.bat`도 `--ai-rf`로 실행하지만 기본적으로 진단 파일은 만들지 않습니다. 인자 없는 `Server.exe`는 과거 dummy 수집 호환 모드이므로 실제 RF 시연에는 명시적 모드를 사용합니다.

## 검사와 한계

C++ 검사 명령은 [tests 안내](tests/README.md), 실제 RF의 12개 종단 시나리오는 [검증 설명](../AI/docs/operational_rf_tcp_runtime.md)에 있습니다.

`Session`은 이벤트만 전달하고 HTTP는 추론 worker에서 수행합니다. 큐 포화·AI 실패·파싱 거부·늦은 응답·종료 폐기를 분리하며 이전 성공과 최신 메시지 판단 여부를 구분합니다. 현재 저장소는 메모리 기반이며 TTL·영속 저장·실행 중 관리자 API는 없습니다. 종료 배출 예산은 진행 중 HTTP를 즉시 강제 취소하는 절대 종료 시한이 아닙니다.

## 워커 큐 배치 실험 재현

세 방식은 수신·송신 처리와 종료 순서를 공유합니다. 로직 워커가 준비된 이벤트를 공유 큐에서 가져오는 단위만 다릅니다. 한 건이 준비되면 즉시 가져가고, 큐 락을 해제한 뒤 같은 워커의 이벤트를 FIFO 순서로 처리합니다.

| 버전 | 꺼내는 방식 | MSBuild 속성 |
| --- | --- | --- |
| `single` | 한 건 | `/p:WorkerQueueBatchSize=1` |
| `batch` | 준비된 이벤트를 최대 20건 | `/p:WorkerQueueBatchSize=20` |
| `swap` | 공유 deque를 비어 있는 로컬 deque와 교환 | `/p:WorkerQueueBatchSize=0` |

### 빌드

Python 3과 Visual Studio C++ v142 빌드 도구가 설치된 Windows에서 저장소 루트의 PowerShell을 사용합니다.

```powershell
python -B .\Server\experiments\worker-queue\Prepare-WorkerQueue.py
```

빌드 스크립트는 별도 소스 복사본에서 `127.0.0.1:44002`를 설정한 뒤 일반 Release 3종과 계측 Release 3종을 빌드합니다. 세 버전에 같은 BenchmarkClient를 사용합니다. 기본 빌드 경로는 `Server/performance-results/worker-queue/experiment-builds`입니다. 이미 존재하는 경로 대신 새 `--output-root`를 지정할 수 있습니다. VS 설치가 여러 개면 `--msbuild`로 원하는 MSBuild.exe를 고르고, 측정 시 빌드 경로를 바꿨다면 아래의 두 명령에 같은 `-BuildRoot`를 넘깁니다.

### 큐 내부 계측

PowerShell 두 창을 저장소 루트에서 열고, 양쪽에서 아래 변수들을 지정합니다.

```powershell
$measure = '.\Server\experiments\worker-queue\Measure-WorkerQueue.ps1'
$variant = 'single'
$result = Join-Path (Get-Location) "Server\performance-results\worker-queue\manual-results\repro\queue-$variant"
```

창 A에서 계측 서버를 실행합니다.

```powershell
& $measure -Action Start -Variant $variant -Metric Queue -OutputDirectory $result
```

`Listening on port : 44002`가 보이면 창 B에서 부하를 줍니다.

```powershell
& $measure -Action Measure -Variant $variant -Metric Queue -Mode open-loop `
    -Connections 128 -Rate 5000 -DurationSeconds 10 -OutputDirectory $result
```

측정 뒤 창 A의 서버에 `quit`을 입력하면 CSV가 저장됩니다. 카운터는 서버 프로세스 수명 동안 누적되므로, 각 실행에서 새 서버에 부하를 한 번만 줍니다. 두 창 모두 `$variant`와 결과 경로를 `batch`, `swap` 순으로 바꿔 반복합니다. 이 모드는 워밍업 0초이고, 같은 128개 연결과 10초 설정에서 `-Rate`를 10,000 → 20,000 → 40,000 → 80,000으로 올려 배치가 실제로 커지는지 탐색할 수 있습니다.

| CSV 지표 | 집계 범위 |
| --- | --- |
| `enqueue_locks` / `dequeue_locks` | 넣기와 한 건 이상 꺼내기에 성공한 임계 구역 횟수 |
| `dequeued_events` / `dispatched_events` / `forwarded_events` | 꺼낸 이벤트, 실제 핸들러 호출, 다른 큐로 전달한 이벤트 수. 연결과 송수신 완료도 포함 |
| `dequeue_locks_per_event`, `mean_batch`, `max_batch` | 이벤트당 꺼내기 락, 락 한 번당 평균·최대 이벤트 수 |
| `enqueue_lock_wait_p50_us` / `p99_us` | 생산자가 락 획득을 시도해 소유하기까지의 시간 |
| `dispatch_wait_p50_us` / `p99_us` | 최초 큐 등록부터 실제 핸들러 호출 직전까지의 시간. 로컬 배치 대기와 워커 간 전달도 포함 |

계측은 워커별로 집계하고 스레드 종료 뒤 합칩니다. 대기 시간은 1ms까지 1µs, 그 이후 100µs 구간으로 집계합니다. JSON의 `measurement.requests_submitted_per_sec`, `missed_schedule`, `missed_no_idle_connection`으로 목표 부하가 세 버전에 비슷하게 들어갔는지 확인합니다.

### 일반 Release의 처리량과 응답 p99

두 창의 명령을 모두 `-Metric Network`로 바꾸고 결과 경로도 각 버전의 새 폴더로 정합니다. 이 경로는 계측을 적용하지 않은 서버에서 워밍업 3초 뒤 본 측정을 실행합니다. JSON의 `measurement.valid_responses_per_sec`, `measurement.failed_requests`, `measurement.latency_ms.p99`를 같은 연결 수와 실제 제출률에서 비교합니다. 원본 CSV와 JSON은 `performance-results` 아래에 저장해 Git에서 제외합니다.
