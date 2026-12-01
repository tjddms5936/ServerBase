# NetworkDetectionAI

**직접 학습한 모델의 실험·선정부터 C++ TCP 서버의 비동기 추론 연동까지 구현한 네트워크 이상 탐지 연구·시스템 프로젝트입니다.**

공개 침입 탐지 데이터로 Logistic Regression과 RandomForest를 학습한 뒤, 실제 수집 입력과 공개 데이터의 의미가 다름을 확인했습니다. 이후 통제된 로컬 메시지 데이터를 별도로 수집하고 LR·RF·LSTM을 비교했습니다. 최종적으로 원본 입력 7개의 RF·threshold 0.7을 FastAPI와 C++ 서버에 연결했습니다.

> 완료 범위는 **로컬 애플리케이션 메시지의 정상·통제된 이상을 참고용으로 판단하는 MVP**입니다. 인터넷 전체 트래픽을 수집하는 패킷 기반 IDS, 실운영 보안 제품, 자동 차단 시스템은 아닙니다.

## 읽는 순서

| 목적 | 문서 |
| --- | --- |
| 설치·빌드·마우스 실행·결과 조회 | [실행 가이드](AI/docs/getting_started.md) |
| 클래스 역할·스레드·JSON·실패 정책 | [전체 아키텍처](AI/docs/architecture.md) |
| 문제 정의·실험 설계·결과·한계 | [최종 실험 보고서](AI/docs/experiment_results.md) |
| 데이터·모델 복원 조건·재실행 범위 | [재현 가이드](AI/docs/reproducibility.md) |
| 1분 소개·설계 질문·개념 복습 | [면접 설명 자료](AI/docs/interview_guide.md) |
| 완료 범위와 향후 확장 구분 | [완료 로드맵](AI/docs/project_roadmap.md) |

## 해결하려던 문제

1. 높은 Accuracy만으로 충분한지, 정상 오탐과 이상 누락을 함께 분석합니다.
2. 공개 데이터의 높은 성능이 실제 수집 입력에서도 유효한지 확인합니다.
3. 과거 메시지를 사용하는 LSTM이 단일 메시지 모델보다 나은지 실험합니다.
4. AI 추론이 느리거나 실패해도 TCP 송수신을 계속 처리하도록 구성합니다.

## 전체 흐름

```mermaid
flowchart LR
    C[로컬 테스트 클라이언트] --> T[C++ TCP 코어와 Session]
    T --> O[Observer 이벤트]
    O --> F[FeatureCollector]
    F --> Q[용량 제한 비동기 큐]
    Q --> W[별도 추론 worker]
    W -->|JSON HTTP POST| A[FastAPI 입력 검증]
    A --> M[승인 RF와 threshold 0.7]
    M -->|판단 응답| W
    W --> S[세션별 마지막 성공 결과]
    S --> R[종료 진단 JSON]
```

TCP 응답은 AI 판단 완료를 기다리지 않습니다. `Session`은 가벼운 이벤트만 전달하고 HTTP는 별도 worker가 수행합니다. UNSW의 flow feature에 자체 메시지 통계를 억지로 대입하지 않습니다.

## 주요 결과

### 공개 데이터 연구

UNSW-NB15 초기 공식 Test 82,332건의 threshold 0.5 결과입니다. 이후 Validation 선정 실험과 구분합니다.

| 모델 | Accuracy | F1 | Recall | 정상 FPR | FP / FN |
| --- | ---: | ---: | ---: | ---: | ---: |
| Logistic Regression | 80.96% | 84.91% | 97.24% | 38.99% | 14,425 / 1,249 |
| RandomForest | 86.97% | 89.29% | 98.69% | 27.39% | 10,136 / 592 |

같은 공식 Test를 초기 진단·비교에 사용한 개발 결과이며 새 미사용 Test 성능이라고 주장하지 않습니다. 초기 LR 학습 당시 입력 해시가 없다는 provenance 한계도 보존했습니다. 근거: [공개 데이터 비교](AI/reports/model_comparison.md).

### 운영 입력 연구와 최종 선택

- 같은 Validation 513건에서 LSTM은 RF보다 FP를 30→13건으로 줄였지만 FN이 9→50건으로 늘어 전체 개선이 아니었습니다.
- 이전 고정 RF의 Test 1,071건은 FPR 16.01%로 사전 기준을 넘어서 배포를 보류했습니다. Test를 보고 LSTM으로 교체하지 않았습니다.
- 별도 보정 캠페인을 사전 분리하고 RF 입력 표현 4개·threshold 5개를 비교한 뒤, 비용 확인과 후보 잠금을 거쳐 새 Test를 평가했습니다.

**최종 고정 RF·0.7의 별도 Test 5,407건:**

| 지표 | 결과 |
| --- | ---: |
| Accuracy / Precision | 88.92% / 93.06% |
| Recall / F1 | 63.20% / 75.28% |
| ROC-AUC | 0.966644 |
| 전체 정상 FPR / 정상 묶음 FPR | 1.72% / 5.18% |
| TN / FP / FN / TP | 3,896 / 68 / 531 / 912 |

**잘못된 본문 길이 메시지 72건 중 71건은 놓쳤습니다.** 전체 기준 통과와 특정 유형 탐지 실패를 함께 공개합니다. 이전 Test와 표본·정책이 다르므로 두 Test 숫자를 직접적인 개선율로 비교하지 않습니다. 근거: [고정 RF Test 결과](AI/reports/operational_recovery_test.md).

### 비용과 시스템 검증

| 구분 | 확인 결과 | 해석 범위 |
| --- | --- | --- |
| 선정 RF 비용 | 단일 중앙값 4.3371ms, 가장 높은 프로세스 p95 4.7538ms | Validation 기반 오프라인 변환·추론·판정, HTTP·큐 제외 |
| 메모리 | 프로세스 전체 네이티브 peak RSS 154.90MiB | 모델 단독 메모리가 아님 |
| 승인 파일 | 필수 5개 777,289바이트 | manifest 포함 전체 묶음과 구분 |
| 실제 TCP 종단 | 12개 시나리오, 메시지 28개의 직접 RF 계산·저장 일치 | 새 탐지 정확도 평가가 아님 |
| 동시 부하 | 8세션·120메시지 저장, 전송/파싱 실패·큐 유실 0건 | 유한 로컬 검사, 최대 처리량·운영 SLA가 아님 |
| 자동 검사 | Python 365개, C++ 수집기·runtime 검사, 기존 프로토콜 종단 8개 통과 | 검증 환경·범위는 상세 문서 참조 |

근거: [선정 RF 비용](AI/reports/operational_recovery_cost.md), [RF TCP 종단 결과](AI/reports/operational_rf_tcp_runtime_v2.md).

## 설치와 실행

**코드만 복제하면 승인 RF가 자동으로 생기지 않습니다.** 원본 데이터·모델·빌드 결과·`.deps`는 Git 제외 대상입니다. 승인 manifest에는 원래 절대경로도 포함돼 있어 모델 파일만 다른 폴더에 복사해도 실행되지 않습니다. 복원 조건은 [재현 가이드](AI/docs/reproducibility.md)에 공개했습니다.

검증 환경은 Windows 10 x64, Python 3.12.4, MSVC v142, Windows SDK 10.0.19041입니다. 실제 RF 의존성은 `AI/requirements-inference.txt`에 고정했습니다. 소스만 있는 환경도 [실행 가이드](AI/docs/getting_started.md)의 설치·C++ 빌드·자동 테스트를 진행할 수 있습니다.

승인 산출물이 복원된 환경에서의 마우스 실행 순서:

1. `AI/run_fastapi.bat` 실행 후 [health](http://127.0.0.1:8000/health)에서 `random_forest` 확인.
2. `Server/run_server.bat` 실행.
3. `Server/run_dummy_client.bat`에서 메시지 전송.
4. 클라이언트 종료 → 서버에 `quit` → API에 Ctrl+C 순서로 종료.

세션 결과 JSON을 남기는 방법과 자동 종단 검사 명령은 [실행 가이드](AI/docs/getting_started.md)에 있습니다. dummy 클라이언트는 입력한 문장 자체가 아니라 고정 샘플 메시지를 전송하는 테스트 도구입니다.

API는 loopback에 바인딩하지만 기존 TCP Listener는 `INADDR_ANY:4000`입니다. TCP까지 loopback 전용이라고 가정하지 말고 격리된 로컬 시연으로 제한합니다.

## 저장소 구조

```text
Server/
  ServerBase/         IOCP·연결·세션·프로토콜 코어
  Server/             서버 조립과 실행 진입점
  DummyClient/        수동 통신 확인용 클라이언트
  FeatureExtraction/ Observer·수집기·큐·HTTP worker·결과 저장소
  tests/              C++ 독립 검사
AI/
  inference_api/      FastAPI 검증·승인 묶음 로딩·RF 추론
  data_collection/    통제된 수집·독립 정답·품질 검사
  data_preparation/   데이터셋·분할·시계열 창 구성
  training/           직접 학습과 Validation 선정
  evaluation/         오분류·비용·Test·연동 검증
  configs/            사전 실험 규칙과 입력 계약
  reports/            커밋된 지표·비교·검증 보고서
  docs/               실행·설계·실험·면접 자료
  data/, artifacts/   로컬 데이터·모델·증거 파일, 대부분 Git 제외
```

## 기여와 한계

기존 알고리즘의 수식을 새로 발명한 연구가 아니라, **입력의 관측 한계와 오분류를 근거로 가설을 세우고 직접 학습·제한 실험·승인 보류·독립 확인·시스템 연동을 수행한 프로젝트**입니다. LSTM을 사용했다는 사실보다 개선되지 않은 결과도 보존하고 비교 조건을 분리한 점을 강조합니다.

입력에 본문 의미·TCP/IP 헤더가 없고, 생성기·장비가 같으며 최종 Test 캠페인은 2개입니다. 모델 점수는 보정된 실제 위험 확률이 아닙니다. 결과 저장 TTL·영속 저장·관리자 API·자동 차단·장시간 안정성 검증은 구현하지 않았습니다. 외부 서비스에 공개하지 않고 통제된 로컬 시연에 사용합니다.

공개 데이터의 출처·인용·이용 조건은 [UNSW-NB15 공식 안내](https://research.unsw.edu.au/projects/unsw-nb15-dataset)를 따릅니다. CIC-IDS2017과 Transformer는 향후 확장 후보이며 이번 완료 범위의 구현 성과로 포함하지 않습니다.
