# 포트폴리오 마무리 검증 기록

## 완료 범위

확인 날짜는 2026-10-15이며 기능 기준 커밋은 `d153234`다. 이번 작업은 최상위 README·설치·빌드·실행·아키텍처·실험 결과·재현 범위·면접 자료를 한글로 정리한 문서 변경이다. C++/Python 기능 코드·모델·schema·승인 묶음·기존 실험 보고서는 수정하지 않았다.

완료 기준은 원래 정한 로컬 참고용 MVP와 설명 가능한 GitHub 포트폴리오다. 남은 필수 큰 단계는 **0개**다. 새 PC의 승인 묶음 이식·실운영·자동 차단까지 완료한 것은 아니다.

## 이번에 다시 실행한 검증

| 검증 | 실제 결과 |
| --- | --- |
| Debug x64 솔루션 | `Server.sln` MSVC v142 빌드 통과 |
| C++ 수집기 | 기존 `FeatureCollectorTests` 통과 |
| C++ runtime | `AiRuntimeTests` 4개 검사 그룹 통과 |
| Python 회귀 | 365개, 167.677초, OK |
| 실제 RF Uvicorn HTTP | 5개 검사·정상 종료 통과 |
| 실제 RF C++ TCP | 12개 시나리오·정상 종료 통과 |
| 실제 입력과 모델 | TCP 메시지 28개의 직접 RF 계산·응답·저장 일치 |
| 동시 로컬 부하 | 8세션·120메시지 저장, 실패·큐 유실 0건 |
| 보호 파일 | 실제 HTTP 21개·TCP 33개의 SHA-256 불변 확인 |
| 문서 검사 | 12개 문서·로컬 링크 99개·명령 경로 15개 확인 |
| JSON 예시 | 2개 구문 검사 및 실제 Pydantic 요청·응답 schema 통과 |

Python 테스트의 임시 합성 모델 학습은 테스트 fixture이며 승인 RF를 다시 학습한 것이 아니다. 실제 RF 검사도 Train/Test CSV·수집 원본을 열지 않고 직접 만든 요청과 로컬 메시지를 사용했다. 기존 비용·정확도를 새로 측정하거나 threshold를 바꾸지 않았다.

기존 dummy 프로토콜 검사 8개의 통과는 직전 기능 단계 기록이다. 이번에는 해당 8개를 다시 실행했다고 추가 집계하지 않는다. 그 기록과 새 실제 RF 시나리오 12개를 구분한다.

## 로컬 원본 증거

이번 재확인 산출물은 기존 보고서를 덮어쓰지 않고 Git 제외 경로에 보관했다.

```text
AI/artifacts/portfolio/
  final_http/
    server.log
    verification_manifest.json
  http_result.json / http_result.md
  final_tcp/
    api.log
    *.server.log / *.server.json
    http_records.json
    verification_manifest.json
  tcp_result.json / tcp_result.md
```

기존 커밋된 기능 근거는 [RF API 보고서](operational_rf_api.md), [최종 TCP 보고서](operational_rf_tcp_runtime_v2.md)다. 새 기록은 개발 PC에서 같은 기능을 재확인한 것이지 추가적인 독립 Test나 일반화 성능 증거가 아니다.

## 문서 대조 항목

- 최상위 README와 AI·Server 안내의 현재 실제 RF 상태를 일치시킨다.
- 공개 데이터, 초기 운영, 보강 비교, 별도 보정 Test의 표본·정책을 분리한다.
- 공개 초기 LR provenance 한계·LSTM 누락 증가·첫 RF 승인 보류를 유지한다.
- 최종 Test TN 3,896·FP 68·FN 531·TP 912와 FPR/Recall 계산을 기존 JSON에 대조한다.
- 잘못된 본문 길이 FN 71/72건·첫 메시지 Recall 37.04%를 공개한다.
- 모델 비용·전체 RSS·파일 저장량·HTTP·TCP RTT·큐 유실의 의미를 구분한다.
- Markdown 링크·코드 블록·JSON 예시·명령의 실제 파일 경로를 검사한다.
- 모델·feature 계약·기대 버전·승인 해시를 문서 작업에서 바꾸지 않는다.
- Git diff가 문서만 포함하는지와 whitespace 오류 여부를 검사한다.

위 문서 검사는 새 최종 문서 묶음에 한정한다. 과거 모든 보고서의 문구를 최신 상태로 고쳐 쓰거나 과거 절대경로를 자동 이식하지 않는다.

프로그램 검사로 링크 대상 존재·코드 블록 짝·JSON 구조·예시의 실제 schema 통과·최종 혼동 행렬과 FPR/Recall 일치를 확인했다. HTTP 검사 보고서 2개와 로그 해시, TCP 산출물·보고서 28개의 해시도 대조했다. Markdown의 GitHub 화면 렌더링이나 빈 PC 설치를 완료했다고 주장하지 않는다.

## 실행 시 중요한 사실

1. Git 소스만 복제하면 실제 RF가 실행되지 않는다. 승인 파일 10개는 별도 보관본이 필요하다.
2. 승인 manifest가 원래 절대경로를 포함한다. 다른 PC나 폴더로 단순 복사한 실행은 미지원이다.
3. API는 loopback이지만 기존 TCP Listener는 `INADDR_ANY:4000`이다. 격리된 로컬 시연으로 제한한다.
4. dummy 클라이언트는 입력 문장 대신 고정 `Hellooo` 프레임을 전송한다.
5. TCP 응답이 왔다고 AI 성공이 아니다. health·worker 저장·최신 메시지 포함 여부를 확인한다.
6. 일부 검사기의 남은 단계 수는 작성 당시 고정 값이다. 현재 상태는 [완료 로드맵](../docs/project_roadmap.md)이 기준이다.

## 수행하지 않은 작업

빈 PC의 새 의존성 설치·전체 연구 일괄 재현·공식 데이터 재다운로드·사용자 모델 재학습·Test 재평가·비용 재측정·새 모델/threshold 선정·동영상 제작·GitHub commit/push·Release 업로드·운영 배포·자동 차단은 이번에 수행하지 않았다. 새 의존성 설치 명령은 현재 requirements에 근거한 안내이며 새 PC에서 모두 실행 검증했다는 주장이 아니다.

남은 선택 확장은 승인 파일 이식성, 다른 생성기·장비 평가, 본문 단서의 새 입력 계약, 저장소 보존 상한·영속성, 강한 HTTP 취소·장시간 부하다. 이는 이번 MVP의 필수 잔여 단계가 아니다.

## 바로 다음 행동

이번 문서를 커밋하고 [면접 자료](../docs/interview_guide.md)의 1분 소개·시연 순서·한계를 직접 설명하는 연습을 한다. 외부 공유나 모델 배포는 별도 결정이다.
