# 전체 아키텍처

## 1. 시스템 경계

이 시스템은 자체 TCP 애플리케이션이 관측한 이벤트로 현재 메시지를 분류합니다. 임의 네트워크의 PCAP을 실시간 수집하거나 모든 IP flow를 분석하는 구조가 아닙니다. 공개 데이터 연구 모델과 운영 메시지 모델은 별개입니다.

```mermaid
flowchart TD
    subgraph CPP[C++ 서버 프로세스]
        L[Listener와 IOCP] --> S[Session과 프레임 파싱]
        S --> B[기존 업무 처리와 TCP 응답]
        S --> O[INetworkEventObserver]
        O --> F[FeatureCollector의 세션별 상태]
        F -->|TryPush| Q[AsyncFeatureQueue 기본 용량 1024]
        Q -->|WaitPop| W[AiInferenceWorker 별도 스레드]
        W --> V[응답 JSON과 승인 정책 검사]
        V --> R[InferenceResultStore]
    end
    subgraph PY[Python API 프로세스]
        A[FastAPI와 Pydantic] --> X[고정 feature 순서 변환]
        X --> M[스레드에서 RF 계산]
        M --> D[score와 threshold 0.7 비교]
    end
    W -->|POST /predict| A
    D -->|HTTP JSON 응답| V
```

기동 시에는 승인 파일 10개·해시·입력 의미·버전을 검증하고 모델을 한 번 로딩합니다. 요청마다 학습·모델 재로딩·데이터셋 읽기를 하지 않습니다.

## 2. C++ 책임

| 클래스·타입 | 파일 | 책임 |
| --- | --- | --- |
| `ServerApp` | `ServerBase/NetApp.*` | 네트워크 초기화·Listener·worker pool·제어 루프 |
| `Listener` | `ServerBase/Listener.*` | listen·AcceptEx·세션 생성과 시작 |
| `IocpCore`, `IOCPWorkerPool` | `ServerBase/` | 완료 이벤트 수신·논리 worker 전달·세션 작업 배치 |
| `Session` | `ServerBase/Session.*` | 비동기 송수신·버퍼·프레임 파싱·오류와 observer hook |
| `ServerSession` | `Server/ServerSession.*` | 자체 업무 메시지 역직렬화·검증·응답 |
| `NetworkEvent` | `FeatureExtraction/NetworkEvent.h` | 이벤트 타입·세션 ID·두 종류 시각·바이트·프레임·오류 정보 |
| `INetworkEventObserver` | `FeatureExtraction/INetworkEventObserver.h` | 코어가 사용하는 관찰 인터페이스 |
| `FeatureCollector` | `FeatureExtraction/FeatureCollector.*` | 세션별 counter·시간·메시지 snapshot·종료 요약 |
| `AsyncFeatureQueue` | `FeatureExtraction/AsyncFeatureQueue.*` | mutex·condition_variable 기반 용량 제한 큐 |
| `AiInferenceWorker` | `FeatureExtraction/AiInferenceWorker.*` | 큐 소비·JSON·WinHTTP·응답 검증·결과 저장 |
| `InferenceResultStore` | `FeatureExtraction/InferenceResultStore.*` | mutex로 보호한 세션별 마지막 성공과 성공/이상 횟수 |
| `AiRuntimeSupport` | `FeatureExtraction/AiRuntimeSupport.h` | 실행 옵션·종료 진단 파일 |

조립은 `Server/Server/main.cpp`에서 수행합니다. `Session`에 RF나 HTTP 구현을 넣지 않습니다. observer 예외는 hook에서 잡지만 모든 부하 영향이 사라진다는 뜻은 아닙니다. collector·queue의 mutex와 snapshot 생성 비용은 여전히 존재합니다.

## 3. Python 책임

| 모듈 | 책임 |
| --- | --- |
| `scripts/run_inference_api.py` | 실제 RF 실행·loopback 주소·단일 Uvicorn worker·정상 종료 설정 |
| `inference_api/rf_main.py` | 실제 RF 앱 생성 |
| `inference_api/main.py` | 공통 lifespan·health·입력 검증·계산 슬롯·오류 응답, 명시적 dummy 앱 보존 |
| `inference_api/schemas.py` | 요청·응답 타입과 구조 |
| `inference_api/payload_validation.py` | v2 의미·타입·단위 관계·중복 값·UTC 시각·프레임 규칙 |
| `inference_api/feature_transformer.py` | 정해진 이름 순서로 입력 벡터 생성 |
| `inference_api/approved_bundle.py` | 완료 승인·잠금·정책·파일·환경 검증 후 신뢰한 같은 바이트에서 모델 로딩 |
| `inference_api/rf_service.py` | 원본 7개 float64 입력·RF 점수·0.7 판단·응답 |
| `data_collection/` | 연구 수집용 독립 정답·JSONL·품질 검사, 실제 RF 시연에서는 기본 비활성 |

현재 RF는 scaler가 없는 Pipeline입니다. 과거 LR과 LSTM에 scaler가 있었다고 모든 모델에 동일한 scaler를 붙이지 않습니다.

## 4. 메시지 하나의 흐름

1. Listener가 연결을 받아 Session을 시작하고 `SessionStarted`를 알립니다.
2. `RecvCompleted`에서 수신 완료 바이트를 누적합니다.
3. 수신 버퍼에서 완성된 애플리케이션 프레임을 찾습니다. TCP는 스트림이므로 한 번에 여러 메시지가 오거나 하나가 여러 수신에 나뉠 수 있습니다.
4. 크기·헤더·ID 범위를 확인한 뒤 `PacketParsed` 이벤트를 보냅니다.
5. collector가 현재 세션 prefix의 원본 feature 7개를 snapshot으로 고정해 `TryPush`합니다.
6. 기존 업무 본문 검증·응답 처리는 AI 결과를 기다리지 않고 진행합니다.
7. 별도 worker가 `WaitPop`으로 item을 받아 JSON을 구성해 HTTP POST합니다.
8. FastAPI가 입력과 반복 값의 일관성을 검사하고 정해진 순서로 RF에 전달합니다.
9. RF의 양성 점수를 `0.7`과 비교해 참고용 판단을 반환합니다.
10. C++가 응답 ID·모델·정책·점수 일관성을 확인한 뒤 해당 세션에 저장합니다.
11. 연결 종료 이벤트는 세션 요약을 만듭니다. 실제 RF 모드에서는 요약을 전송하지 않고 별도 제외 수로 셉니다.

`PacketParsed`는 업무 본문 검증보다 먼저입니다. 따라서 현재 본문을 검사한 뒤 발견한 오류를 해당 메시지의 과거 feature로 넣지 않습니다. 종료 요약을 과거 메시지 입력에 합치는 것도 금지합니다.

## 5. 원본 feature 계약

근거는 [`operational_feature_schema.json`](../configs/operational_feature_schema.json)입니다. wire envelope의 `schema_version=v1`과 feature 의미의 `server_application_message_v2`는 서로 다른 버전입니다.

| 순서 | 입력 | 의미·단위 | 중요한 한계 |
| --- | --- | --- | --- |
| 1 | `packet_size` | 헤더 포함 애플리케이션 프레임 바이트 | IP/TCP 패킷 크기가 아님 |
| 2 | `payload_size` | 프레임 크기에서 헤더 8바이트를 뺀 바이트 | 문자열 길이만 뜻하지 않음 |
| 3 | `connection_duration_ms` | SessionStarted부터 현재까지 ms | TCP handshake 시간 제외 |
| 4 | `message_interval_ms` | 이전·현재 PacketParsed 처리 시각 차이 ms | 네트워크 도착 간격 아님, 첫 메시지 0 |
| 5 | `bytes_received_total` | 현재까지 RecvCompleted 바이트 합 | 한 recv에 여러 메시지가 있으면 현재 프레임 뒤의 수신 바이트도 이미 포함될 수 있음 |
| 6 | `bytes_sent_total` | 현재까지 SendCompleted 바이트 합 | 원격 애플리케이션 수신·TCP ACK 확인이 아님 |
| 7 | `error_count_total` | snapshot 이전에 관측한 ProtocolError 수 | 현재 본문의 이후 오류·종료 후 이벤트 제외 |

시각 직렬화에는 `system_clock`, 간격 계산에는 `steady_clock`을 사용합니다. 세션 ID·socket handle·worker ID·request index·timestamp·scenario·정답은 RF predictor가 아닙니다. client_ip·port·TTL·TCP 재전송·본문 내부 길이 값도 현재 raw7 입력에 없습니다.

종료 요약은 request/recv/send/error count와 평균 간격 등을 포함한 별도 8개 feature 계약입니다. 메시지 모델과 입력 개수가 다르며 학습된 요약 모델은 없습니다.

## 6. JSON 형식

구조 예시이며 실제 수집값이나 탐지 성능 사례가 아닙니다.

```json
{
  "schema_version": "v1",
  "feature_contract_id": "server_application_message_v2",
  "event_type": "message",
  "queue_sequence_id": 102,
  "timestamp": "2026-10-15T00:00:00Z",
  "session": {
    "session_id": 5, "socket_handle": 100, "logic_worker_id": 0,
    "connection_duration_ms": 200.0,
    "bytes_received_total": 80, "bytes_sent_total": 40, "error_count_total": 0
  },
  "message": {
    "request_index": 3, "packet_id": 0,
    "packet_size": 24, "payload_size": 16, "message_interval_ms": 15.0
  },
  "features": {
    "packet_size": 24, "payload_size": 16,
    "connection_duration_ms": 200.0, "message_interval_ms": 15.0,
    "bytes_received_total": 80, "bytes_sent_total": 40, "error_count_total": 0
  }
}
```

중복 feature는 `session`·`message`와 정확히 같아야 합니다. 숫자 문자열·bool·음수·NaN·Infinity·추가/누락 feature·잘못된 프레임 관계를 거부합니다. 누락을 임의로 0으로 채우지 않습니다.

아래는 점수가 0.8이라고 가정한 응답 구조 예시입니다.

```json
{
  "request_id": "102",
  "label": "controlled_anomaly",
  "is_attack": true,
  "confidence": 0.8,
  "model_version": "rf-raw7-recovery-v1-t0.7",
  "received_event_type": "message",
  "anomaly_score": 0.8,
  "decision_threshold": 0.7,
  "decision_scope": "local_advisory"
}
```

`is_attack`은 기존 응답 필드 이름일 뿐 실제 침입 확정이 아닙니다. `anomaly_score`는 RF 양성 클래스 점수이며 보정된 위험 확률이 아닙니다. confidence는 반환한 클래스의 원래 점수이므로 정상 판단에서는 `1-score`입니다. score가 0.633이면 0.7 미만 정상이어도 confidence는 약 0.367일 수 있습니다.

## 7. 스레드·부하 정책

- collector는 mutex로 세션 상태를 보호하고 실시간 경로에서 `TryPush`를 사용합니다. 큐 공간이 없으면 기다리지 않고 유실을 셉니다. mutex 획득까지 없는 lock-free 구조는 아닙니다.
- 추론 worker는 별도 C++ 스레드 1개이며 `WaitPop`의 condition_variable로 잠듭니다. CPU로 큐를 계속 polling하지 않습니다.
- Python RF 계산은 작업 스레드에서 수행합니다. 프로세스당 동시 RF 계산 슬롯 1개를 넘으면 무한 대기 대신 503을 반환합니다.
- 실제 실행기는 Uvicorn worker 1개·동시 연결/작업 상한 32개를 지정합니다. 테스트용 기록 앱과 배치 학습의 설정을 같은 운영 성능이라고 해석하지 않습니다.
- `n_jobs=1`은 RF 계산 설정이며 OS 전체 스레드가 1개라는 뜻이 아닙니다.

## 8. 실패·저장·종료

| 상황 | 처리 |
| --- | --- |
| 큐가 가득 참·닫힌 뒤 TryPush | 수용 거부와 `queue_dropped`, TCP 처리는 진행 |
| 명시적 RF 모드의 summary | HTTP 없이 `skipped_summary` |
| 호환 모드의 summary 422 미지원 | 제외 수로 처리, 마지막 메시지 판단 보존 |
| API 미준비·계산 오류·포화 | 503 또는 기동 실패, dummy·정상 판단으로 대체하지 않음 |
| 응답 타입·ID·정책 불일치 | `parse_failed`, 저장하지 않음 |
| 접속·HTTP·크기·예산 오류 | `failed`, 저장하지 않음, 자동 재시도 없음 |
| HTTP 반환이 단계별 timeout 합 초과 | `late_response`와 `failed`, 늦은 성공으로 갱신하지 않음 |
| 종료 배출 예산 초과 | 남은 큐 item을 `shutdown_discarded`로 폐기 |

`late_response`는 `failed`의 부분집합이므로 두 수를 합산해 실패 총수로 쓰지 않습니다. 큐 순번은 수용된 item에만 부여되므로 큐 순번만으로 enqueue 전 유실을 모두 알 수 없습니다.

결과 저장소는 마지막 **성공**을 보존합니다. 진단 파일은 현재 request count와 마지막 성공 index를 비교해 `covers_latest_message`를 계산합니다. 과거 결과와 미판단을 정상 판단으로 바꾸지 않습니다. 메모리 기반이며 영속 저장·TTL·관리자 API는 없습니다.

종료는 collector의 큐 연결 해제 → TCP 객체 정리 → 큐 닫힘과 worker 배출/폐기 → join → 선택적 진단 파일 순서입니다. accept 대기용 미시작 세션은 실제 연결과 구분합니다. 진행 중 동기 HTTP를 즉시 강제 취소하지 않으므로 배출 예산은 프로세스의 절대 종료 시한이 아닙니다. 열린 연결 전체 종료·악의적인 무한 응답·장시간 자원 누수까지 검증하지 않았습니다.

## 9. 보안·재현 경계

API는 loopback에만 열지만 TCP Listener는 기존 `INADDR_ANY:4000`입니다. 모든 계층이 loopback 전용이라고 설명하지 않습니다. 로컬 격리 시연으로 제한하고 외부 공개를 하지 않습니다.

해시는 승인 파일 일치·손상을 검증하지만 외부 서명이나 공격자 인증 체계가 아닙니다. joblib은 신뢰하는 로컬 산출물만 로딩합니다. 승인 manifest의 절대경로 때문에 단순 폴더 이동도 불가능하며 [재현 가이드](reproducibility.md)에 제약을 명시합니다.
