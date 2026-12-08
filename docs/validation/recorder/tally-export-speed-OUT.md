# 탤리 내보내기 속도 개선 결과

r10의 1080p60 녹화본에 컷 6개를 적용한 결과, 최종본은 **38.68초에서 5.13초**, 카메라 1대와 마이크 2개의 소재 내보내기는 **38.25초에서 5.16초**로 줄었다. 두 MP4 모두 출력 3,510프레임 중 3,239프레임(92.28%)을 복사했고 271프레임을 인코딩했다. 검은 프레임은 0개였다.

## 실측

2026-12-08, RTX 5060 Ti, 드라이버 610.88, 저장소 고정 FFmpeg 8.1 LGPL SDK, Release 빌드에서 측정했다. 개선 전 수치는 요청에 첨부된 동일 프로젝트·컷의 측정값이다. 입력은 r10의 60초 녹화, 출력은 58.5초다.

| 모드 | 개선 전 | 개선 후 elapsedSeconds | videoFramesPerSecond | 속도 배수 | 시간 단축 |
|---|---:|---:|---:|---:|---:|
| 최종본 | 38.68초 | 5.134102초 | 683.66 fps | 7.53배 | 86.7% |
| 소재 | 38.25초 | 5.162440초 | 679.91 fps | 7.41배 | 86.5% |

| 카메라 처리 단계 | 최종본 전 → 후 | 소재 전 → 후 |
|---|---:|---:|
| 렌더 | 23.96 → 2.831초 | 23.81 → 2.809초 |
| 전체 디코딩 검증 | 14.18 → 2.010초 | 13.84 → 1.999초 |

최종본에서 복사 구간은 0.967초(3,351 fps), 인코딩 구간은 1.762초(154 fps), 검증은 1,746 fps였다. 앞의 두 시간에는 각 구간의 PCM 렌더·AAC·패킷 쓰기가 들어간다. 전체 렌더에는 먹서 개설·마무리와 디코더 해제도 들어간다.

`plainProbe`의 `stages[].atSeconds`는 작업 시작부터 해당 알림까지의 누적 초다.

| 최종본 이벤트 | 누적 초 | 소재 이벤트 | 누적 초 |
|---|---:|---|---:|
| prepare | 0.001265 | cam1/prepare | 0.002063 |
| render | 0.256786 | cam1/render | 0.221400 |
| verify | 3.087925 | cam1/verify | 3.030658 |
| publish | 5.097861 | cam1/publish | 5.029564 |
| complete | 5.100657 | cam1/complete | 5.032277 |
| | | cam1.mp4/verified | 5.065003 |
| | | mic01.wav/audio | 5.066208 |
| | | mic01.wav/verified | 5.113291 |
| | | mic02.wav/audio | 5.114448 |
| | | mic02.wav/verified | 5.158297 |
| | | complete | 5.162020 |

작업 시작 때 있던 `RecorderProbe.exe export --fixture plain`을 숨은 바탕화면에서 `--mode final`과 `--mode materials`로 각각 실행했다. 두 번 모두 `--project C:/Users/claude/tools/claude_harness/recorder_validation/r10/project/project.recorder --cuts 6`을 사용했다. `--out-dir`과 `--report`는 각 모드 전용 임시 경로를 지정했다. 이 도구의 `elapsedSeconds`는 r10 복제와 컷 준비 후 내보내기 컨트롤러를 시작해 작업 스레드 종료를 기다리는 구간이다.

## 파일과 함수

| 변경 파일 | 함수와 동작 |
|---|---|
| `recorder/src/export/FinalVideoExporter.cpp`, `.h` | `useD3D11Decoder`가 렌더 디코더와 검증 디코더의 NVIDIA 장치 선택 및 D3D11 전용 형식 협상을 맡는다. `verify`는 모든 H.264 프레임의 D3D11 형식·오류·시각·B프레임·수량을 확인하고 AAC 앞뒤 보정과 두 디코더의 EOF를 검사한다. 화소 관찰 콜백에만 CPU NV12를 전달한다. MPEG-4 시험에는 소프트웨어 디코더를 사용한다. |
| 같은 파일의 `planVideoRuns`, `run` | 기존 `mappingAt`과 `VideoIndex::frameAt`으로 같은 소재의 패킷 번호가 1씩 증가하는 구간을 만든다. 첫 IDR부터 마지막 패킷까지 복사하고, 앞부분과 검은 화면은 NVENC에 제출한다. 첫 사용 소재의 회전 행렬을 출력에 쓴다. PCM은 최대 8,192샘플 블록으로 미리 렌더하고 낮은 샘플레이트에서는 영상 한 프레임을 포함해 먹서의 250 ms 이내로 제한한다. |
| `recorder/src/export/H264StreamCopy.cpp`, `.h` | `h264CopyIncompatibility`가 avcC와 Annex-B의 전체 SPS·PPS 목록 및 모든 색인 패킷의 길이를 검사한다. `framesBeforeIdr`가 인코딩할 접두 구간을 구한다. `IndexedPacketReader::read`는 별도 디먹서에서 PTS·DTS·길이·파일 위치·크기·키 플래그를 대조하고 `avccPacketToAnnexB`에서 NAL의 실제 IDR 여부까지 확인한다. 복사 패킷은 side data를 제거하고 출력 시간 기준에서 PTS=DTS=n, duration=1로 기록한다. |
| `recorder/src/record/NvencEncoder.cpp`, `.h` | `submit`에 강제 IDR 요청을 추가하고 `receive`가 요청에 해당하는 키 패킷을 확인한다. 녹화 호출의 기본 IDR 주기는 1초다. 내보내기는 첫 인코딩 프레임과 복사 직후 인코딩 프레임에 IDR을 요청하고, 복사 시작 전 `hasPendingPackets`로 출력 순서를 확인한다. |
| `recorder/src/export/MaterialExporter.cpp` | `RelayIo::splitWritesForTesting`이 안쪽 어댑터의 분할 설정을 전달하며 기본값은 false다. `run`은 자식 카메라의 검증·복사 통계를 소재 manifest에 싣고, 전체 진행률에서 카메라 MP4와 WAV에 각각 측정 시간에 맞는 비중을 준다. |
| `recorder/src/export/ExportJob.cpp`, `.h` | `ExportPublication::commit`이 소유한 임시 폴더 안에서 검증된 미디어 이름을 확정한 시점을 알려준다. 이 시각을 manifest에 기록한 뒤 manifest를 동기화하고 폴더 전체를 원자적으로 공개한다. |
| `recorder/tests/FinalExportTests.cpp`, `MaterialExportTests.cpp` | P프레임에서 시작하는 컷과 IDR이 없는 짧은 구간의 인코딩 길이를 확인한다. 소재 카메라 쓰기는 어댑터 없음·분할 꺼짐·분할 켜짐 세 경우를 확인한다. |
| `recorder/tests/SmartExportTests.cpp`, `TestMain.cpp`, `recorder/CMakeLists.txt` | 변환·호환성 단위 시험과 실제 NVENC 최종본·소재·프로필 불일치 시험을 `smart-export`로 등록했다. |

## 복사 판정과 기록 해석

- 소재 전체를 인코딩하는 조건은 원본 NAL 길이 접두가 4바이트와 다르거나, avcC 또는 인코더 Annex-B에서 유효한 SPS·PPS 목록을 얻을 수 없거나, 두 목록의 수·순서·바이트가 다르거나, 원본 패킷 하나라도 출력 한 프레임과 재생 길이가 다른 경우다. 원본과 출력의 fps 차이도 패킷 길이 검사에 해당한다.
- 복사 가능한 소재라도 구간 중간의 P프레임에서 시작하면 다음 IDR 직전까지 인코딩한다. 구간 안에 IDR이 없으면 해당 구간 전체를 인코딩한다. 같은 소재의 연속 패킷을 가리키는 인접 클립은 컷 표시를 지나서도 복사할 수 있다.
- 기존 색인의 입력 요건 위반, 읽은 패킷과 색인의 불일치, 복사 직전 NVENC 대기 패킷, D3D11VA·NVENC 오류는 작업 실패로 처리한다. 유효한 소재가 복사 호환성 검사에서 탈락하면 기존 디코딩·인코딩 경로로 처리한다.
- 카메라 행의 `copiedFrames + encodedFrames = frameCount`이며 `blackFrames`는 `encodedFrames`에 포함된다. `streamCopySources`에는 소재별 가능 여부(`eligible`), 실제 복사 여부(`streamCopy`), 이유 및 수량이 들어간다. 진행률은 실측 보정값인 복사 3,350 fps, 인코딩 148 fps, 검증 1,740 fps와 해당 출력의 예정 프레임 수로 계산한다.
- 기존 코드에서는 진행률 알림도 `observer.video`를 통해 호출했다. 이를 독립 콜백으로 분리해 앱에서 진행률을 표시하는 동안에도 H.264 검증 프레임을 GPU에 유지한다. 디스크 manifest의 `stageSeconds.publish`는 검증된 미디어 이름을 확정한 시점까지이고, `complete`와 `elapsedSeconds`에는 manifest 쓰기와 최종 폴더 이름 변경이 들어간다.

## 검증

`cmake --build --preset local-release --target RecorderTests RecorderProbe Recorder -- -m -v:m -nologo`로 세 대상을 빌드했다. 컴파일·링크 오류 0건이다. 실행은 모두 `run_tests_hidden_desktop.py`를 사용했다.

| 개별 실행 묶음 | 통과 | 실패 |
|---|---:|---:|
| final-export-sources | 22 | 0 |
| materials-alignment | 20 | 0 |
| export-lifecycle | 6 | 0 |
| export-audio-range | 6 | 0 |
| wav-export | 6 | 0 |
| encoder-contract | 6 | 0 |
| ui-wiring | 51 | 0 |
| playback-engine | 48 | 0 |
| smart-export | 5 | 0 |

인자 없는 `RecorderTests`는 **43개 묶음 전체 통과**, 종료 코드 0, 109초였다. 하위 시험 요약을 합산하면 791회 통과·실패 0회다. 이 수에는 ASIO·네이티브 PCM 22회와 두 묶음에서 실행하는 WAV 청크 시험이 들어간다. 별도 JSON으로 결과를 내는 `edit-property`도 시드 909로 편집 1,000회를 통과했다.

NVENC 시험은 30 fps 테이크 두 개에 원본 프레임 번호와 테이크 번호를 그려 넣었다. 순서를 바꾼 클립, 양 끝이 P프레임인 컷, 연속 클립, 검은 구간을 포함한다. 최종본과 소재 각각 75프레임 전부에서 화소를 대조했고, 복사 39·인코딩 36(검정 4)을 디스크 manifest와 맞췄다. IDR에서 시작하는 8프레임 선택 구간은 전부 복사됐다. 두 번째 테이크를 Main 프로필로 바꾸자 그 테이크에서 사용한 23프레임은 전부 인코딩되고 첫 번째 테이크의 복사는 유지됐다.

r10에서도 별도로 확인했다. 편집된 체크포인트에서 출력 프레임별 원본 패킷 번호를 구한 뒤, 원본과 결과 MP4의 실제 파일 오프셋에서 바이트를 읽어 대조했다. 최종본·소재 각각 복사 3,239개 전부의 데이터와 키 플래그가 일치했다. 각 출력에서 인코딩을 시작한 여섯 지점은 모두 IDR NAL이었다.

초기 개별 실행에서 긴 임시 경로 때문에 Windows 파일 열기와 가져오기가 실패했고, 이어진 UI 시험이 접근 위반으로 끝났다. 작업 폴더 안에 짧은 전용 임시 경로를 지정해 세 묶음을 다시 실행했으며 같은 바이너리에서 모두 통과했다.

**커밋 메시지 초안** `recorder: IDR부터 H.264 패킷을 복사하고 D3D11VA로 내보내기 검증`
