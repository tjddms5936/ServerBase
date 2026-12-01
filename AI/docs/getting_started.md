# 설치·빌드·실행 가이드

## 1. 가능한 실행 범위부터 확인

| 현재 가진 것 | 가능한 작업 |
| --- | --- |
| Git 소스와 설치한 의존성 | C++ 빌드, 합성 fixture 기반 Python/C++ 테스트, 명시적 dummy 통신 확인 |
| 원래 경로에 복원한 승인 산출물 10개와 소스 | 실제 RF API, C++ 실제 추론 연동, HTTP/TCP 자동 검사 |
| 원본 데이터·중간 결과·모델·해시·사용 이력 전체 | 해당 단계의 학습·평가 결과 확인과 조건부 재현 |

**코드 복제나 pip 설치가 모델을 학습하거나 승인 파일을 다운로드하지는 않습니다.** 승인 파일이 없을 때 RF 실행에 실패하는 것은 의도한 동작입니다. [재현 가이드](reproducibility.md)에서 파일·경로 조건을 먼저 확인합니다.

## 2. 검증 환경과 설치

| 항목 | 실제 검증 환경 |
| --- | --- |
| 운영체제 | Windows 10 x64, 빌드 19045 |
| Python | 3.12.4 |
| C++ | MSVC v142, Debug x64, C++17 사용 부분 포함 |
| Windows SDK | 10.0.19041 |
| 실제 RF 라이브러리 | numpy 2.4.6, scikit-learn 1.8.0, pandas 3.0.3, joblib 1.5.3 |
| API | FastAPI 0.136.1, Uvicorn 0.46.0, Pydantic 2.13.4 |
| 선택 연구 의존성 | CPU PyTorch 2.14.1+cpu, psutil 7.2.2 |

위 버전은 재현에 사용한 기록이지 운영 보안 적합성이나 최신 버전 권장이 아닙니다. Windows 전용 IOCP·WinHTTP를 사용하므로 Linux/macOS에서 C++ 서버를 검증했다고 주장하지 않습니다.

Visual Studio Installer에서 C++ 데스크톱 개발 도구, v142 도구, 해당 Windows SDK를 준비합니다. 설치 UI는 [Microsoft C++ 설치 안내](https://learn.microsoft.com/en-us/cpp/build/vscpp-step-0-installation?view=msvc-170)를 참고합니다. VS Code의 C++ 확장만 설치하는 것과 컴파일러 설치는 다릅니다. 기존 프로젝트를 무조건 다른 toolset으로 재지정하지 않습니다.

새 소스 환경:

```powershell
git clone https://github.com/tjddms5936/ServerBase.git NetworkDetectionAI
Set-Location .\NetworkDetectionAI
$Repo = (Get-Location).Path
```

기존 작업 환경에서는 다시 복제하지 않고 현재 저장소 루트로 이동합니다.

```powershell
Set-Location C:\Users\mypc\Desktop\NetworkDetectionAI\mymy
$Repo = (Get-Location).Path
```

`$Repo`는 이 PowerShell 창에서만 유지되는 변수입니다. 다른 창에서는 본인의 저장소 루트를 다시 지정하거나 탐색기로 해당 폴더를 엽니다.

## 3. Python 라이브러리 준비

다음 명령은 AI 폴더에서 실행합니다.

```powershell
Set-Location "$Repo\AI"
python --version
python -m pip install --target .deps -r requirements-inference.txt -r requirements-dev.txt -r requirements-evaluation.txt
```

전체 회귀 테스트·LSTM 연구를 할 때는 분리된 PyTorch도 설치합니다. 실제 RF 시연만 한다면 필요하지 않습니다.

```powershell
python -m pip install --target .deps_lstm -r requirements-lstm.txt
```

`.deps`와 `.deps_lstm`은 실행 파일이 아니라 라이브러리 폴더입니다. 실행기·테스트는 이 폴더를 import 경로에 추가합니다. 일반적인 임의 `python -c` 명령은 자동으로 찾지 않을 수 있습니다. `__pycache__`는 Python이 생성하는 별도 캐시입니다.

기존 `.deps`에 다른 버전이 있으면 관련 Python 서버를 먼저 종료한 뒤 복구합니다.

```powershell
python -m pip install --upgrade --target .deps -r requirements-inference.txt -r requirements-dev.txt -r requirements-evaluation.txt
```

이 명령은 모델 파일을 복원하지 않습니다. 설치가 실패하면 실제 오류를 확인하며 승인 버전 검사를 임의로 삭제하지 않습니다.

## 4. C++ 빌드

마우스 방법:

1. `Server/Server.sln`을 Visual Studio로 엽니다.
2. 구성을 `Debug`, 플랫폼을 `x64`로 선택합니다.
3. 솔루션 빌드를 실행합니다.
4. `Server/BIN/Debug/Server.exe`와 `DummyClient.exe`를 확인합니다.

명령 방법은 Visual Studio의 Developer PowerShell에서 저장소 루트를 다시 지정한 뒤 실행합니다.

```powershell
$Repo = 'C:\Users\mypc\Desktop\NetworkDetectionAI\mymy'
Set-Location "$Repo\Server"
msbuild .\Server.sln /p:Configuration=Debug /p:Platform=x64
```

`msbuild`를 찾지 못하면 도구가 설치된 개발자 셸인지 확인합니다. 이 프로젝트의 검증 대상은 Debug x64이며 Win32·다른 toolset·Release 전체 재현을 완료한 기록은 아닙니다.

## 5. 실제 RF 마우스 시연

이 절은 승인 산출물이 **원래 경로에 복원된 환경**에만 적용합니다.

1. `AI/run_fastapi.bat`을 더블클릭하고 startup 완료를 기다립니다.
2. 브라우저에서 [health](http://127.0.0.1:8000/health)를 열어 `ready=true`, `model_kind=random_forest`, `model_version=rf-raw7-recovery-v1-t0.7`, `decision_threshold=0.7`을 확인합니다.
3. `Server/run_server.bat`을 실행합니다.
4. `Server/run_dummy_client.bat`을 실행하고 아무 문장을 입력해 Enter를 누릅니다.
5. 클라이언트의 응답과 서버의 `[AiInferenceWorker] inference stored` 로그를 확인합니다.

이 클라이언트는 입력한 문장 자체를 보내지 않고 고정 `Hellooo` 샘플 프레임을 전송합니다. 입력 내용이 공격 문자열인지 분석하는 시연이 아닙니다. 모델 결과는 실제 측정된 feature에 따라 달라지므로 수동 입력이 반드시 정상으로 판단된다고 보장하지 않습니다.

`run_all_manual_test.bat`은 창을 여는 편의 도구이지만 준비 확인 대신 고정 2초를 기다립니다. 최초 의존성 설치·모델 검증이 길어질 수 있으므로 첫 시연은 위 순서대로 각각 실행합니다.

종료 순서는 클라이언트에 `quit` → 서버에 `quit` → FastAPI 창에서 Ctrl+C입니다. 테스트 프로세스를 작업 관리자에서 임의로 종료하는 것을 정상 종료 증거로 삼지 않습니다.

## 6. 세션 결과 파일 조회

기본 서버 배치는 보고서 파일을 만들지 않습니다. 세션별 결과를 보려면 기존 C++ 서버를 종료한 뒤 Server 폴더의 PowerShell에서 실행합니다. API는 켜 둡니다.

```powershell
.\BIN\Debug\Server.exe --ai-rf --ai-report "$PWD\manual_rf_result_01.json"
```

클라이언트로 전송하고 클라이언트를 종료한 다음 서버에 `quit`을 입력합니다. 서버 종료 후 같은 폴더에 JSON이 생성됩니다. 기존 파일은 덮어쓰지 않으므로 다음에는 `manual_rf_result_02.json`처럼 새 이름을 사용합니다. 이 진단 파일은 Git에 자동 포함할 학습 데이터가 아닙니다.

| 필드 | 의미 |
| --- | --- |
| `sessions[].has_successful_result` | 이 세션에서 성공 판단이 한 번 이상 있었는가 |
| `sessions[].last_success_request_index` | 마지막 성공이 몇 번째 메시지였는가 |
| `sessions[].covers_latest_message` | 종료 시 관측한 마지막 메시지까지 판단됐는가 |
| `sessions[].response` | 저장한 실제 RF 원본 응답 |
| `sessions[].received_unix_ms` | 성공 응답을 받은 시각 |
| `failed`, `parse_failed`, `late_response` | 전송·크기·예산 실패, 응답 검증 거부, 그중 늦은 응답 |
| `queue_dropped`, `shutdown_discarded` | 큐 수용 실패와 종료 배출 예산 이후 폐기 |
| `skipped_summary` | 메시지 모델 추론에서 제외한 요약 |

`has_successful_result=true`여도 `covers_latest_message=false`이면 이전 성공만 있다는 뜻입니다. `false`를 정상 판단으로 해석하지 않습니다. 파일은 종료 시점의 조회 데모이며 실행 중 관리자 API가 아닙니다.

## 7. 자동 검사

AI 폴더의 전체 Python 회귀 검사:

```powershell
python -X utf8 -m unittest discover -s tests -p "test_*.py"
```

합성 모델·작은 fixture를 사용하는 365개 검사입니다. 실제 사용자 학습 모델을 다시 학습하거나 공식 Test를 재평가하지 않습니다. 의도적인 저장 실패 로그가 출력돼도 마지막 결과가 `OK`인지 확인합니다.

Server 폴더의 Developer PowerShell에서 C++ 독립 검사:

```powershell
msbuild .\tests\FeatureCollectorTests.vcxproj /p:Configuration=Debug /p:Platform=x64
.\tests\bin\Debug\FeatureCollectorTests.exe
msbuild .\tests\AiRuntimeTests.vcxproj /p:Configuration=Debug /p:Platform=x64
.\tests\bin\Debug\AiRuntimeTests.exe
```

승인 파일과 C++ 빌드가 있는 환경에서 실제 종단 검사: 기존 API·C++ 서버를 먼저 종료하고 AI 폴더에서 실행합니다.

```powershell
python -X utf8 .\evaluation\verify_rf_tcp_runtime.py --artifact-dir artifacts\inference_api\rf_v1\tcp_demo_01 --report-prefix reports\rf_tcp_demo_01
```

검사기가 API·서버·로컬 클라이언트를 직접 실행하고 정리합니다. 실제 RF 응답·세션 저장과 12개 시나리오를 검사합니다. 새로운 실행에는 두 출력 이름을 모두 바꿉니다. 반복 시연은 새 일반화 성능 평가가 아닙니다.

일부 기존 검사기의 출력·JSON에 있는 남은 단계 수는 작성 단계의 고정 값입니다. 프로젝트 진행 상태를 실시간 집계하는 값이 아니며 최종 완료 여부는 [완료 로드맵](project_roadmap.md)을 기준으로 읽습니다. 기존 검증 코드와 보고서를 단계 수만 바꾸려고 수정하지 않았습니다.

## 8. 소스만 있을 때 dummy 확인

승인 파일 없이 통신 구조만 확인하려는 경우에만 명시적으로 사용합니다. AI 폴더에서:

```powershell
python -X utf8 -c "import sys; sys.path[:0]=[r'.deps',r'.']; import uvicorn; uvicorn.run('inference_api.main:app', host='127.0.0.1', port=8000)"
```

다른 창의 Server 폴더에서 `BIN/Debug/Server.exe`를 **인자 없이** 실행하고 dummy 클라이언트로 전송합니다. 이때 `run_server.bat`은 RF 모드이므로 사용하지 않습니다. health의 `model_kind=dummy`·`model_version=dummy-v0`를 확인하고 실제 RF 성능 시연으로 설명하지 않습니다. RF 기동 실패 시 자동으로 이 방법을 쓰게 만드는 코드는 없습니다.

## 9. 포트와 문제 해결

FastAPI 실행기는 `127.0.0.1:8000`에 바인딩합니다. 테스트 클라이언트 목적지도 `127.0.0.1:4000`이지만, 기존 TCP Listener는 `INADDR_ANY:4000`입니다. **TCP 서버가 loopback에만 바인딩된 것은 아닙니다.** 격리된 로컬 환경에서 실행하고 외부 방화벽 허용·포트 포워딩·공개 서비스 배포를 추가하지 않습니다.

| 증상 | 확인할 것 |
| --- | --- |
| `Server.exe was not found` | Debug x64 솔루션 빌드 여부 |
| toolset/SDK를 찾지 못함 | v142·SDK 구성과 개발자 셸 |
| 승인 파일·해시·경로 오류 | [재현 가이드](reproducibility.md)의 10개 파일과 절대경로 조건 |
| numpy/sklearn 버전 오류 | 실행 중 Python 종료 후 고정 requirements 재설치 |
| `Could not import module main` | 위 공식 실행기 또는 올바른 모듈 경로 사용 여부 |
| 포트 사용 중 | 본인이 실행한 이전 프로세스 확인·정상 종료, 다른 프로세스 강제 종료 금지 |
| TCP 응답만 오고 판단 없음 | 실제 RF health·worker 실패 로그·마지막 성공 여부 |
| 실제 RF에 summary를 보내면 422 | 의도한 미지원 정책, 메시지 모델로 요약을 판단하지 않음 |
| API 503 | 모델 준비·계산 오류·동시 추론 상한 확인, 정상으로 대체하지 않음 |
| 자동 검사 출력이 이미 존재 | 기존 결과 보존 후 새 artifact/report 이름 사용 |

API 포트를 바꾸려면 AI에서 `python -X utf8 .\scripts\run_inference_api.py --port 8001`, Server에서 `Server.exe --ai-rf --ai-port 8001`을 함께 사용합니다. TCP 포트는 여전히 4000입니다.
