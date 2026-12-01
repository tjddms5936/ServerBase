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
