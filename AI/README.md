# Python 학습·추론 모듈

전체 소개는 [저장소 README](../README.md), 상세 안내는 [문서 목록](docs/README.md)에서 확인합니다. 이 문서는 최신 실행 진입점과 Python 모듈의 역할을 안내합니다. 과거 단계 문서·보고서는 작성 당시 상태를 보존합니다.

## 현재 상태

- 공개 UNSW-NB15의 LR/RF 직접 학습·오분류·Validation 실험 완료.
- 운영 메시지 별도 수집·캠페인 분리·LR/RF/LSTM 학습·비교 완료.
- 고정 RF·0.7의 별도 Test 확인과 로컬 참고용 연동 승인 완료.
- 실제 RF FastAPI·C++ TCP 종단·장애·부하 검증 완료.
- 설치·설계·실험·재현·면접 자료 정리.

현재 서비스 모델은 `rf-raw7-recovery-v1-t0.7`입니다. 원본 feature 7개를 scaler·추가 Python sliding window 없이 RF에 전달하고 `score >= 0.7`로 판단합니다. LSTM은 직접 실험했지만 서비스 모델은 아닙니다.

## 먼저 읽을 문서

| 문서 | 내용 |
| --- | --- |
| [실행 가이드](docs/getting_started.md) | 의존성·빌드·마우스 실행·결과 조회·문제 해결 |
| [아키텍처](docs/architecture.md) | C++/Python 역할·스레드·입력 의미·JSON·실패 정책 |
| [실험 결과](docs/experiment_results.md) | 공개 데이터·운영 실험·최종 선택·한계 |
| [재현 가이드](docs/reproducibility.md) | 소스와 승인 파일 복원 환경의 차이·연구 단계 지도 |
| [면접 자료](docs/interview_guide.md) | 소개 예시·용어·예상 질문·증거 문서 |

## 의존성

AI 폴더의 PowerShell에서 실행합니다. 검증한 Python 버전은 3.12.4이며 실제 RF 로더는 Python 주·부 버전과 numpy/scikit-learn 버전을 검사합니다.

```powershell
python -m pip install --target .deps -r requirements-inference.txt -r requirements-dev.txt -r requirements-evaluation.txt
```

전체 테스트·LSTM 실험에는 분리된 CPU PyTorch도 필요합니다.

```powershell
python -m pip install --target .deps_lstm -r requirements-lstm.txt
```

`.deps`는 위 명령이 만드는 로컬 라이브러리 설치 위치이며 Python의 자동 캐시가 아닙니다. `__pycache__`는 모듈 실행 시 만들어지는 바이트코드 캐시입니다. 둘 다 Git에 올리지 않습니다.

## 실제 RF와 dummy 구분

| 진입점 | 용도 |
| --- | --- |
| `run_fastapi.bat` | 승인 RF 실행, 마우스 더블클릭 가능 |
| `scripts/run_inference_api.py` | 실제 RF 검증·로딩과 Uvicorn 실행 |
| `inference_api.rf_main:app` | 실제 RF 앱 |
| `inference_api.main:app` | 과거 수집·회귀 전용 dummy 앱 |
| `scripts/run_collection_api.py` | 독립 시나리오 정답과 JSONL을 저장하는 수집 경로 |

```powershell
python -X utf8 .\scripts\run_inference_api.py
```

승인 묶음·후보 잠금 등 파일 10개와 고정 환경이 필요합니다. Git에는 해당 산출물이 없고 원래 절대경로에도 종속됩니다. 파일이 없거나 다르면 기동에 실패하며 dummy로 바꾸지 않습니다. [복원 조건](docs/reproducibility.md)을 먼저 확인합니다.

확인 주소는 [health](http://127.0.0.1:8000/health), 요청 명세는 [API 문서](http://127.0.0.1:8000/docs)입니다. 실제 RF의 `session_summary`는 HTTP 422 미지원이며 정상 판단으로 대체하지 않습니다. 오류·포화는 503입니다.

## 자동 검사

AI 폴더에서 실행합니다. 테스트가 `.deps`·`.deps_lstm`을 찾아 사용하므로 전역 Python에 같은 라이브러리를 중복 설치할 필요는 없습니다.

```powershell
python -X utf8 -m unittest discover -s tests -p "test_*.py"
```

승인 파일과 C++ Debug 빌드가 있는 환경에서는 새 경로로 종단 검사를 실행합니다. API·서버를 미리 켜지 않습니다.

```powershell
python -X utf8 .\evaluation\verify_rf_tcp_runtime.py --artifact-dir artifacts\inference_api\rf_v1\tcp_demo_01 --report-prefix reports\rf_tcp_demo_01
```

공식 Test를 읽는 명령이 아닙니다. 기존 출력이 있으면 거부하므로 다음 실행에는 새 이름을 사용합니다. 실제 완료 기록은 [최종 종단 보고서](reports/operational_rf_tcp_runtime_v2.md)입니다.

## 연구 실행 순서

공개 데이터는 EDA → 전처리 → LR/RF 학습 → 오분류·비교 → Validation 선정 순서입니다. 운영 연구는 수집·품질 검사 → 캠페인 분리 → Train 전용 학습 → Validation 선정 → 비용·후보 잠금 → 고정 Test 확인 → 실제 RF 연결 순서입니다.

과거 산출물·해시·사용 이력이 연결되므로 현재 checkout에서 마지막 명령 하나로 전체가 재생성되지는 않습니다. [단계별 재현 지도](docs/reproducibility.md)를 따릅니다. 공개 데이터의 원본 입력 42개와 운영 입력 7개는 비호환이며 누락 입력을 0으로 채워 연결하지 않습니다.

## 폴더 역할

| 폴더 | 책임 |
| --- | --- |
| `inference_api/` | 입력 검증·feature 순서·승인 파일 검증·실제 RF 응답 |
| `data_collection/` | 통제된 송신·독립 정답·비동기 기록·품질 검사 |
| `data_preparation/` | 메시지 CSV·metadata·분할·과거 시계열 창 |
| `training/` | LR/RF/LSTM 직접 학습·후보/threshold 선정 |
| `evaluation/` | 오분류·비용·고정 Test·HTTP/TCP 검증 |
| `configs/` | 입력 의미와 사전 실험 규칙 |
| `tests/` | 합성 fixture 기반 회귀 검사와 로컬 종단 도구 |
| `reports/` | 실험·검증의 커밋된 증거 |
| `docs/` | 최종 안내와 작성 당시 상태를 보존한 단계별 설명 |
| `data/`, `artifacts/` | 원본·처리 데이터와 모델·잠금·로그,대부분 Git 제외 |
| `scripts/`, `notebooks/` | 실행 명령과 분석 공간 |

완료 범위는 로컬 참고용 MVP입니다. 자동 차단·외부 침입 일반화·실운영 SLA를 주장하지 않습니다.
