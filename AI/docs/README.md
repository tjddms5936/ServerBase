# 프로젝트 문서 안내

최신 상태는 [최상위 README](../../README.md)와 [완료 로드맵](project_roadmap.md)을 기준으로 읽습니다. 단계별 문서와 JSON 보고서의 dummy·승인 전·남은 단계 수는 **그 단계 당시의 기록**입니다. 과거 실험 파일을 최신 상태로 덮어쓰지 않습니다.

## 최종 문서

| 문서 | 읽을 때 |
| --- | --- |
| [설치·빌드·실행](getting_started.md) | 설치·수동 시연·세션 결과 조회·자동 검사를 할 때 |
| [전체 아키텍처](architecture.md) | C++/Python 역할·스레드·입력 의미·실패 정책을 볼 때 |
| [최종 실험 보고서](experiment_results.md) | 가설·비교 조건·LSTM 결과·최종 선택·한계를 확인할 때 |
| [재현 가이드](reproducibility.md) | 소스·데이터·승인 파일의 공개 범위와 재실행 조건을 확인할 때 |
| [면접 설명 자료](interview_guide.md) | 1분 소개·기술 질문·핵심 개념을 준비할 때 |
| [완료 로드맵](project_roadmap.md) | 최초 목표의 완료 여부와 별도 확장을 구분할 때 |
| [마무리 검증 기록](../reports/portfolio_completion.md) | 최종 문서 단계에서 실제로 확인한 내용을 볼 때 |

## 근거로 이어 읽기

| 주제 | 설명 | 실제 결과 |
| --- | --- | --- |
| 공개 데이터와 입력 불일치 | [입력 정합성](feature_alignment.md) | [공개 LR/RF 비교](../reports/model_comparison.md) |
| 운영 데이터와 독립 정답 | [트래픽 생성](traffic_generation.md) | [보정 데이터셋](../reports/operational_recovery_dataset.md) |
| LSTM 비교 | [직접 학습](operational_lstm_experiment.md) | [Validation 결과](../reports/operational_lstm_validation.md) |
| 첫 Test 승인 보류 | [평가 설계](operational_final_evaluation.md) | [성능·비용](../reports/operational_final_evaluation.md) |
| 새 RF의 Validation 선정 | [보정 실험](operational_recovery_experiment.md) | [전체 20개 정책](../reports/operational_recovery_comparison.md) |
| 후보 비용·잠금 | [비용 설계](operational_recovery_cost.md) | [실측 결과](../reports/operational_recovery_cost.md) |
| 최종 고정 Test | [승인 확인](operational_recovery_test.md) | [Test 결과](../reports/operational_recovery_test.md) |
| 실제 모델 로딩 | [RF API](operational_rf_api.md) | [실제 HTTP 검사](../reports/operational_rf_api.md) |
| C++ 종단 동작 | [TCP 연동](operational_rf_tcp_runtime.md) | [최종 12개 검사](../reports/operational_rf_tcp_runtime_v2.md) |

면접 준비는 최상위 README → 실험 보고서 → 아키텍처 → 면접 자료 순서로 읽습니다. 처음부터 모든 과거 단계 문서를 순서대로 읽을 필요는 없습니다.
