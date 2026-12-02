# BenchmarkClient

기존 `CS_CHAT` 요청을 여러 TCP 연결에서 반복해 Windows IOCP 서버의 처리량과 응답 지연을 측정한다. Visual Studio의 `Server.sln`에 포함되어 있다. 각 워커가 자신의 IOCP와 여러 소켓을 관리하고 연결당 요청 한 개를 진행한다. **Closed-loop**는 응답을 검증하면 같은 연결에서 다음 요청을 시작한다. **Open-loop**는 전체 목표 요청률에 맞춰 정해진 시각에 빈 연결로 발송을 시도한다.

## 빌드와 실행

Windows SDK와 MSVC v142가 설치된 Visual Studio 개발자 PowerShell에서 `Server` 디렉터리 기준으로 실행한다.

```powershell
msbuild .\Server.sln '/t:Server;BenchmarkClient' /p:Configuration=Release /p:Platform=x64
```

별도 콘솔에서 서버를 실행하고 리슨 로그를 확인한 다음 클라이언트를 실행한다.

```powershell
.\BIN\Release\Server.exe
```

```powershell
.\BIN\Release\BenchmarkClient.exe --host 127.0.0.1 --port 4000 --connections 16 --workers 2 --message-bytes 256 --warmup-seconds 3 --duration-seconds 10 --output baseline-closed-01.json
```

- `--host`는 IPv4 주소 또는 IPv4로 해석되는 호스트명을 받는다. 서버 기본 포트는 `4000`이다.
- `--mode` 기본값은 `closed-loop`다. `--mode open-loop`일 때 `--rate`에 초당 목표 요청 건수 `1..1000000`을 지정한다. 이 값은 모든 워커가 나눠 사용하는 전체 요청률이다.
- `--connections` 기본값은 16, `--workers` 기본값은 2다. 실제 워커 수는 연결 수를 넘지 않는다. `--connect-timeout-ms`는 워커별 연결 준비 예산으로 기본 5초다.
- `--message-bytes`는 채팅 문자열의 바이트 수다. 범위는 `0..8177`이며 요청 프레임에는 헤더 8바이트, 문자열 길이 2바이트, `data2` 4바이트가 추가된다. 응답은 기존 고정 `SC_CHAT` 프레임 24바이트다. 클라이언트는 `TCP_NODELAY`를 사용한다.
- `--warmup-seconds` 기본값은 3, `--duration-seconds` 기본값은 10이다. `--timeout-ms`는 요청 전송 시작부터 응답 확인까지의 제한이며 기본 2초다. 요청 실패 시 해당 소켓을 닫으므로 늦게 도착한 응답이 다음 요청에 집계되지 않는다.
- JSON을 표준 출력으로 내보낸다. `--output`을 지정하면 같은 내용을 새 파일에 저장한다. 새 경로를 사용하여 앞선 실행 결과를 보존한다.

### Open-loop 실행 예시

```powershell
.\BIN\Release\BenchmarkClient.exe --mode open-loop --rate 10000 --connections 16 --workers 2 --message-bytes 256 --warmup-seconds 3 --duration-seconds 10 --output baseline-open-10000-01.json
```

이 설정은 워밍업에 30,000건, 본 측정에 100,000건의 발송을 예약한다. 예약 시각에 해당 워커의 빈 연결이 없으면 그 요청을 건너뛴다. 워커가 여러 예약 시각을 놓쳤다면 가장 최근 시각의 발송만 시도하고, 앞선 시각은 발송 누락으로 기록한다.

종료 코드 `0`은 요청한 연결이 모두 열리고 워밍업·측정에서 발송 누락·오류·미응답 없이 유효한 측정 응답을 얻은 실행이다. `2`는 연결 실패, 발송 누락, 응답 실패, 미완료 또는 유효한 측정 응답 없음이 기록된 실행이다. 두 경우 모두 보고서가 생성된다. `1`은 잘못된 옵션, 준비 오류 또는 보고서 저장 오류다.

## 보고서 읽기

| 필드 | 정의 |
| --- | --- |
| `connections` | 연결 성공, 실패, 연결 준비 타임아웃 건수 |
| `warmup` | 워밍업 구간에 시작한 요청의 통계 |
| `measurement` | 측정 구간에 시작한 요청의 통계 |
| `requests_scheduled` | Open-loop에서 해당 구간에 예약한 요청 수. 전체 워커의 합은 목표 요청률 × 구간 초다. |
| `requests_started` | 발송을 시도한 요청 수. 첫 송신 호출이 즉시 실패한 요청도 포함한다. |
| `requests_submitted`, `requests_submitted_per_sec` | Open-loop에서 첫 송신이 Winsock에 접수된 요청 수와 초당 접수 건수 |
| `missed_requests` | Open-loop에서 예약했지만 시작하지 못한 요청 수. 워커에 빈 연결이 없었던 `missed_no_idle_connection`과 워커가 발송 시각을 놓친 `missed_schedule`을 더한 값이다. |
| `valid_responses_per_sec` | 측정 종료 시각 전에 검증한 응답 수를 설정한 측정 초로 나눈 값 |
| `valid_responses_after_window` | 구간 중 시작해서 구간 종료 후 요청 타임아웃 내에 완료한 응답. 처리량 계산에서는 제외하고 유효 응답 및 지연에 포함한다. |
| `latency_ms` | 첫 전송 요청 직전부터 전체 응답 검증 완료까지의 시간. 성공 요청 기준이다. p50/p95/p99는 10ms까지 10µs, 100ms까지 0.1ms, 1초까지 1ms, 그 이상은 10ms 단위 히스토그램의 버킷 상한이다. |
| `failed_requests`, `unfinished_requests` | 실패한 요청과 완료 분류에 들어가지 않은 요청. 실패는 타임아웃, EOF, 소켓 오류, 응답 검증 실패로 나뉜다. |
| `sent_bytes`, `received_bytes` | 처리한 Winsock 완료의 바이트 합계. 애플리케이션 TCP 프레임 바이트이며, 실패 후 버린 취소 완료는 합계에서 제외한다. |

연결 준비는 워밍업 전에 수행한다. 측정 종료 시 신규 요청을 중단하고 이미 시작한 요청은 각자의 타임아웃까지 처리한다. 워밍업에 시작한 요청은 응답이 측정 구간에 들어와도 워밍업에 남는다. Open-loop의 `latency_ms`도 실제 발송 시도부터 응답 검증까지의 시간이다. 목표 부하가 실제로 들어갔는지 확인하려면 p99와 함께 초당 접수 건수와 발송 누락 수를 본다. Open-loop 워커는 발송 시각이 가까워지면 시계를 짧은 간격으로 확인한다. 같은 호스트에서 비교할 때는 이때의 클라이언트 CPU 사용량도 측정한다.

전후 비교에서는 동일한 BenchmarkClient 실행 파일, 서버의 Release 빌드 설정, 로그·AI 실행 조건과 부하 옵션을 사용한다. 같은 호스트에서 실행하는 경우 측정 결과에 루프백 환경임을 표시하고 클라이언트와 서버 CPU를 각각 확인한다. 서버 변경 효과처럼 해석하기 전에 응답 실패율과 실제 연결 수가 같은지도 확인한다.

## 클라이언트 검증

```powershell
python .\BenchmarkClient\test_benchmark_client.py .\BIN\Release\BenchmarkClient.exe
```

표준 라이브러리만 사용하는 로컬 TCP 대역으로 정상·분할 응답, 응답 타임아웃, 잘못된 응답, 연결 종료, 연결 거절과 결과 파일 저장을 점검한다. Open-loop의 워커별 목표 요청률 분배와 발송 누락 집계도 검증한다.
