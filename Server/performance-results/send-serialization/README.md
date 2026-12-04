# 송신 직렬화 전후 측정

측정용 빌드는 루프백 `127.0.0.1:44001`에서 실행한다. 전후 모두 이전 수신 버퍼 개선을 포함하며, 송신 패킷 직렬화 경로를 비교한다. 측정 스크립트는 포트를 사용하는 서버의 실행 경로가 선택한 빌드와 일치하는지 확인하고, 두 버전에 같은 BenchmarkClient를 사용한다.

## 할당 수와 중간 복사량

서버용 PowerShell에서 개선 전 계측 서버를 시작한다.

```powershell
$builds = Join-Path $env:LOCALAPPDATA 'mymy-sendperf-dfvuclmk'
& "$builds\before-counts\BIN\Release\Server.exe"
```

리슨 메시지를 확인하고 별도의 PowerShell에서 실행한다.

```powershell
Set-Location 'C:\Users\mypc\Desktop\NetworkDetectionAI\mymy\Server'
.\performance-results\send-serialization\Measure-SendSerialization.ps1 -Variant before -Metric Counts
```

벤치마크가 끝나면 서버 콘솔에 `quit`을 입력한다. 아래 순서로 출력된 한 줄을 기록한다.

```text
SEND_SERIALIZATION,frames,temporary_vector_allocations,send_buffer_allocations,new_slabs,staging_copy_bytes
```

| 열 | 계측 위치 |
| --- | --- |
| `frames` | 직렬화한 프레임을 송신 큐에 넣기 직전 |
| `temporary_vector_allocations` | 직렬화용 벡터의 용량이 늘어난 횟수 |
| `send_buffer_allocations` | 송신 영역을 참조하는 `SendBuffer` 객체를 새로 만든 횟수 |
| `new_slabs` | 송신 메모리 슬랩을 새로 만든 횟수 |
| `staging_copy_bytes` | 직렬화 벡터에서 슬랩으로 옮긴 바이트의 총합 |

임시 할당 횟수와 복사량은 각각 `frames`로 나눠 패킷당 값도 구한다. 송신 버퍼 객체 수와 새 슬랩 수를 함께 기록하면 중간 벡터 비용과 송신 저장 공간 비용을 구분할 수 있다. 기준 부하는 Open-loop 초당 1,000건, 워밍업 0초, 본 측정 5초다.

서버 창에서 `& "$builds\after-counts\BIN\Release\Server.exe"`를 실행하고 같은 측정 명령에 `-Variant after`를 지정한다. 새 PowerShell 창을 사용하면 그 창에서 `$builds`를 먼저 설정한다.

## CPU 시간/응답 패킷

계측용 서버를 `quit`으로 종료한 뒤 일반 Release 서버를 시작한다.

```powershell
$builds = Join-Path $env:LOCALAPPDATA 'mymy-sendperf-dfvuclmk'
& "$builds\before\BIN\Release\Server.exe"
```

벤치마크 창에서 실행한다.

```powershell
.\performance-results\send-serialization\Measure-SendSerialization.ps1 -Variant before -Metric Cpu
```

서버를 교체해 `& "$builds\after\BIN\Release\Server.exe"`로 실행하고 같은 명령에 `-Variant after`를 지정한다.

기본 조건은 16개 연결, Open-loop 초당 5,000건, 별도 워밍업 3초, 본 측정 30초다. `-Rate`와 `-DurationSeconds`를 조정할 때는 같은 값으로 전후를 측정한다. 스크립트는 본 측정용 클라이언트 실행 직전과 직후에 해당 서버 프로세스의 누적 CPU 시간을 읽고, 그 실행에서 완료한 정상 응답 패킷 수로 나눈다. CPU 시간은 서버 프로세스 전체의 사용자·커널 CPU 시간 합계이며, 측정 실행의 연결 준비와 마지막 응답 정리를 포함한다.

스크립트 옆 `manual-results`에 BenchmarkClient JSON과 CPU CSV를 저장한다. CPU/패킷은 CSV의 `server_cpu_us_per_packet`을 확인한다. 상대 비교 전에 `submitted_per_sec`, 발송 누락, 요청 실패도 함께 본다.
