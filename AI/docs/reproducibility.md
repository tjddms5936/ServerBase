# 재현 가이드와 공개 범위

## 1. 재현의 종류를 구분

이 저장소는 소스·설정·요약 보고서·문서를 제공합니다. 데이터·모델·환경 전체를 포함한 이식 가능한 실행 배포본은 아닙니다. 설치·실행 절차는 [실행 가이드](getting_started.md)를 함께 봅니다.

| 경로 | 필요한 것 | 확인할 수 있는 것 | 확인하지 못하는 것 |
| --- | --- | --- | --- |
| 소스 검사 | Git checkout·고정 Python 의존성·C++ 도구 | 합성 fixture 회귀 검사·빌드·명시적 dummy 통신 | 승인 RF의 실제 판단 |
| 기존 승인 결과 확인 | 아래 10개 산출물·원래 절대경로·현재 소스 | 승인 검증·RF HTTP/TCP 연동·세션 저장 | 새 데이터 일반화·새 학습 재현 |
| 연구 재실행 | 공식 CSV·운영 원본·각 단계 모델·해시·사용 이력 | 원래 조건의 학습/평가 재현 또는 별도 실험 | 다른 환경에서 동일 해시·지표의 무조건 보장 |

현재 개발 PC에서 기능·테스트를 재검증했습니다. **빈 PC에 의존성을 새로 설치하고 전체 연구를 처음부터 끝까지 자동 재현한 결과는 없습니다.** 이 한계를 숨기기 위해 모델 파일을 임의 생성하거나 승인 검사를 완화하지 않습니다.

## 2. Git에 있는 것과 없는 것

| 구분 | Git 포함 여부 |
| --- | --- |
| C++/Python 소스, 테스트, 사전 설정, 문서 | 포함 |
| `AI/reports/`의 커밋된 지표·비교·예측 보고서 | 포함 |
| 원본 CSV·수집 JSONL·처리된 CSV/NPZ | 제외 |
| joblib·checkpoint·scaler·모델 schema·잠금·승인 manifest | 대부분 `AI/artifacts/` 아래, 제외 |
| 빌드된 exe/lib·중간 빌드 결과 | 제외 |
| `.deps`, `.deps_lstm`, `.venv`, `__pycache__` | 제외 |

요약 보고서가 있다고 실제 모델이나 원본이 함께 제공된 것은 아닙니다. 이 문서 작업에서 외부 업로드·GitHub Release·모델 다운로드 경로를 새로 만들지 않았습니다. 신뢰할 수 있는 별도 보관본이 없는 새 환경은 먼저 소스 검증 경로를 사용합니다.

## 3. 실제 RF 실행에 필요한 최소 산출물

`AI/configs/operational_rf_serving.json`은 Git에 있는 설정입니다. 이 설정이 검증하는 로컬 파일은 다음 10개입니다.

```text
AI/artifacts/operational_message/recovery_v1/
  cost_v1/
    candidate_lock.json
  test_v1/
    evaluation_manifest.json
    evaluation_protocol_lock.json
    test_verdict.json
    deployment_bundle/
      pipeline.joblib
      feature_schema.json
      model_input_schema.json
      label_map.json
      decision_policy.json
      deployment_manifest.json
```

모델 하나만 복사하거나 `deployment_bundle/`의 6개만 복사하는 것으로는 부족합니다. 완료 평가 manifest·Test 판정·후보 잠금·승인 묶음이 함께 연결돼야 합니다. 기동은 이 승인 자료만 읽고 과거 Train/Test CSV·예측 CSV·JSONL을 다시 열지 않습니다.

기본 고정 해시:

| 대상 | SHA-256 |
| --- | --- |
| 평가 완료 manifest | `2940c4ac6bcd28819f6f6e4c4319a8fd745267aa195cf7d77b62006fa10efdb6` |
| 배포 manifest | `257a43ba5045ae4a258931c9cbaab6899c627b825f72c18203c389e39546aad8` |
| RF 모델 | `c0200b9fa7a4d4bab0e038f633527f94bc90481ade1b6d76c06b6162ad03f9c2` |

joblib은 pickle 기반이므로 신뢰하는 로컬 원본만 사용합니다. 해시 비교가 악성 파일의 안전성이나 외부 기관의 서명을 보장하지 않습니다.

### 중요한 절대경로 제약

원래 승인 manifest·판정은 아래 저장소 루트의 절대경로를 포함하고 현재 로더는 연결 경로도 검사합니다.

```text
C:\Users\mypc\Desktop\NetworkDetectionAI\mymy
```

따라서 다른 PC·사용자·폴더에 10개 파일을 같은 상대 구조로 복사해도 경로 검사에 실패할 수 있습니다. serving 설정의 `evaluation_root`만 바꿔도 해결되지 않습니다. manifest 내용을 직접 고치면 고정 SHA-256·상위 연결까지 달라집니다.

현재 검증한 복원 범위는 **신뢰하는 보관본을 원래 경로에 복원하는 것**입니다. 다른 경로로의 승인 묶음 이식은 별도의 설계·검증이 필요한 미구현 확장입니다. 검사를 지우거나 해시만 새 값으로 바꾸는 것을 같은 승인 결과의 재현이라고 설명하지 않습니다.

## 4. 공개 데이터 연구 재실행

[UNSW-NB15 공식 안내](https://research.unsw.edu.au/projects/unsw-nb15-dataset)의 다운로드 연결과 이용·인용 조건을 확인합니다. 공식 안내의 Train/Test 크기는 175,341/82,332행입니다. 원본을 이 저장소에서 재배포하지 않습니다.

AI 폴더 기준 배치:

```text
data/raw/unsw_nb15/
  UNSW_NB15_training-set.csv
  UNSW_NB15_testing-set.csv
  UNSW_NB15_features.csv
```

설명 파일은 `UNSW-NB15_features.csv` 또는 `NUSW-NB15_features.csv` 이름도 현재 탐색 후보에 포함됩니다. 이름만 비슷한 다른 데이터가 아니라 실제 설명 파일인지 확인합니다. 설명 파일 인코딩의 UTF-8/CP1252 대체 처리는 EDA에 구현돼 있습니다.

다음은 **새 연구 checkout 또는 출력 백업을 확보한 별도 환경**에서 사용하는 순서입니다. 초기 스크립트 일부는 고정 경로 보고서를 덮어쓸 수 있으므로 승인된 기존 작업 폴더에서 무심코 일괄 실행하지 않습니다.

```powershell
python -X utf8 .\scripts\inspect_unsw_nb15.py
python -X utf8 .\scripts\preprocess_unsw_nb15.py
python -X utf8 .\training\train_logistic_regression.py
python -X utf8 .\evaluation\analyze_logistic_errors.py
python -X utf8 .\training\train_random_forest.py
python -X utf8 .\evaluation\compare_baselines.py
python -X utf8 .\training\run_validation_experiment.py
```

초기 baseline 전처리는 전체 공식 Train, 후속 Validation 실험은 Train 내부 학습 부분만 fit합니다. 전처리 입력 열 수 194/192 차이를 파일 손상으로 단정하지 않습니다. 초기 공식 Test는 이미 탐색에 사용됐고 새 미사용 평가 자료가 아닙니다.

## 5. 운영 연구 단계 지도

운영 원본은 특정 시나리오·빌드·코드·모델·seed의 해시와 연결됩니다. 아래는 **선행 산출물이 필요한 의존 순서**이지 현재 소스만으로 연속 실행이 보장되는 설치 스크립트가 아닙니다.

| 순서 | 주요 진입점 | 선행 조건·기록 |
| --- | --- | --- |
| 초기 수집·분리 | `scripts/collect_operational_traffic.py`, `scripts/prepare_operational_dataset.py` | 빌드·로컬 수집 API·독립 정답 |
| 초기 LR/RF·선정 | `training/train_operational_logistic_regression.py`, `training/train_operational_random_forest.py`, `training/run_operational_validation_experiment.py` | v1 데이터와 schema |
| 독립 보강·학습 | `scripts/collect_operational_augmentation.py`, `training/run_operational_augmentation_experiment.py` | 기존 기준 모델·해시·보강 계획 |
| 시계열·LSTM | `scripts/prepare_operational_sequences.py`, `training/run_operational_lstm_experiment.py` | 같은 세션의 창·Train 전용 scaler·PyTorch |
| 첫 최종 평가 | `evaluation/run_operational_final_evaluation.py` | 기존 LR/RF/LSTM·Validation 비용·후보 잠금 |
| 진단·새 수집 | `evaluation/analyze_operational_rf_errors.py`, `scripts/collect_operational_recovery.py` | 첫 평가·기준 RF·완료 진단·계획 |
| 새 RF 선정 | `training/run_operational_recovery_experiment.py` | recovery Train/Validation·원본 provenance |
| 비용·잠금 | `evaluation/run_operational_recovery_cost.py` | 완료된 선정·모델·schema·보고서 |
| 고정 새 Test | `evaluation/run_operational_recovery_test.py` | 고정 비용 완료 해시·잠금·공용 holdout 기록 |
| 실제 RF 연결 | `scripts/run_inference_api.py`, `evaluation/verify_rf_tcp_runtime.py` | 위 승인 파일 10개·원래 경로·현재 C++ 빌드 |

이전 소스가 달라지면 보호 해시가 실패하는 것이 정상입니다. 재현을 위해 기존 잠금을 결과에 맞춰 고치지 않습니다. 새 코드·새 수집은 별도 실험 ID와 출력 경로로 계획하고, 새 모델을 서비스하려면 설정·승인·C++의 기대 버전까지 일관되게 검토해야 합니다.

## 6. Git 이력으로 당시 코드를 찾기

최종 문서 작성 직전 기능 기준 커밋은 `d153234`입니다. 주요 단계는 다음 이력으로 확인할 수 있습니다.

| 커밋 | 내용 |
| --- | --- |
| `8e756e9` | 공개 데이터 파이프라인·LR |
| `505a137` | 공개 RF 비교 |
| `0cf2ddb` | 중복 그룹 Validation |
| `d1875ca` | 운영 학습·독립 보강·LSTM 관련 작업 |
| `5af79bb` | 첫 최종 비교와 RF 승인 보류 |
| `51f0eff` | 새 RF 후보·Validation 선정 |
| `24a4350` | 선정 RF 비용·후보 잠금 |
| `8f672bb` | 고정 새 Test·로컬 승인 |
| `06aff53` | 실제 RF FastAPI 연결 |
| `d153234` | C++ 실제 RF 종단·장애·부하 |

현재 작업을 되돌리지 않고 `git log`와 `git show <커밋>:<저장소 상대경로>`로 당시 파일을 읽을 수 있습니다. Git 이력은 코드의 재현 단서이며 Git 제외 데이터·모델까지 복원하지는 않습니다.

## 7. Test와 재수집 규칙

두 운영 Test는 이미 평가에 사용했습니다. `artifacts/operational_final_evaluation/holdout_usage/`의 공용 사용 기록을 보존합니다. 같은 잠근 정책 재확인은 재현 검사이며 새로운 독립 성능으로 세지 않습니다. 기록을 삭제하고 정책을 바꿔 같은 Test를 다시 미사용으로 취급하지 않습니다.

재수집은 원래 프로그램과 seed가 같아도 실제 타이밍·스레드 배치·recv 묶임이 달라질 수 있습니다. 새 CSV 해시나 성능이 원본과 항상 같다는 보장은 없습니다. 나쁜 run만 제거하거나 정답·역할을 바꾸지 않으며 실패 원본도 보존합니다.

## 8. 이번에 재확인한 것

실제 확인한 빌드·테스트·HTTP/TCP 검사·문서 링크·보호 해시와 실행 범위는 [마무리 검증 기록](../reports/portfolio_completion.md)에 적습니다. 모델 재학습·Test 재예측·다른 PC 설치를 수행하지 않은 경우 완료했다고 표시하지 않습니다.
