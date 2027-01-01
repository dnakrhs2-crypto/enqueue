# Enqueue (앤큐)

2026-09-03까지의 이름은 GoCue였다. 옛 .gocue 프로젝트는 그대로 열리고, 설정 폴더(%APPDATA%\GoCue)는 첫 실행 때 %APPDATA%\Enqueue로 복사된다.

Windows용 오디오 큐 플레이어. QLab의 오디오 기능을 단계적으로 옮기고 있다 (진행 계획: `docs/superpowers/plans/2026-09-02-gocue-qlab-features.md`).

- 출력 장치: ASIO / WASAPI (`juce::AudioDeviceManager`, 메뉴 `설정 > 오디오 출력 설정`). 다채널 출력은 ASIO에서만, 다른 모드는 출력 1-2로 제한
- 재생 포맷: WAV / AIFF / FLAC / MP3 / OGG / AAC·M4A·MP4(Media Foundation), 최대 24채널 파일
- **레벨 매트릭스**(파일 채널 × 큐 출력, 겡, 트림) + **오디오 패치**(큐 출력 → 장치 출력 라우팅, 출력 인서트, 최대 64채널 장치) + **오디션**(Alt+Space / Alt+V: 소리 없이 또는 대체 패치로)
- **페이드 큐**: 재생 중인 대상 큐의 메인·매트릭스·속도·VST3 파라미터를 시간에 걸쳐 변경(절대/상대, 활성 칸, 완료 시 정지, S커브/파라메트릭/직선/커스텀 + 오디오 도메인, 라이브 미리보기, 되돌리기)
- **볼륨 큐**(Ctrl+Alt+7): 재생 중인 대상 곡을 멈추지 않고 원래 볼륨(큐 자체 게인) 대비 설정한 dB로 바꿈(0 = 원래대로, -3/-6/원래대로 버튼), 시간·커브는 큐마다. 같은 큐를 다시 눌러도 누적되지 않고, 대상이 재생 중이 아니면 건너뜀(자동 시작 없음). 원래 볼륨과 다르게 재생 중인 곡은 활성 큐 카드·표 이름 칸에 "볼륨 -6 dB" 배지
- **슬라이스**(파형에 마커, 슬라이스마다 재생 횟수 / 건너뜀 / 무한, WAV 큐 마커 가져오기) + **피치 유지**(속도 0.25~4배, Signalsmith Stretch) + **디밴프 큐**(루프를 음악적으로 끝내고 그 순간 다음 큐 시작)
- **그룹 큐**: 타임라인(자식 전부 동시, 각자 프리웨이트 — 그룹 탭의 막대 편집기) / 플레이리스트(차례로 한 바퀴, 셔플·크로스페이드, 두 번째 GO = 다음 곡) / 순차 반복(차례로 계속) / 랜덤 반복(무작위로 계속, 한 바퀴마다 다시 섞음) / 첫 큐 시작(+진입) / 랜덤(GO마다 한 곡, 한 바퀴 한 번씩). 표에서 접기, 색 막대, `Ctrl+G` 묶기
- **제어 큐**: 시작·정지·일시정지·로드·리셋·이동(goto)·대기·메모·활성화·비활성화·대상 변경 — 한 큐 종류, 인스펙터 동작 탭에서 종류 선택
- **시퀀스 녹음**: 녹음 중 시작한 큐와 시각을 기록해 정지하면 타임라인 그룹(시작 제어 큐 + 프리웨이트)으로 만들어 줌
- **여러 큐 리스트 + 카트**: 표 위 탭. 카트 = 버튼 격자(1×1~15×15), 클릭하면 바로 재생(두 번째 클릭은 큐의 2차 트리거 규칙), 슬롯에 파일 드롭. 핫키·벽시계·팔로우·제어 대상은 모든 리스트를 넘나듦
- **마이크 큐**: 장치 입력 채널을 레벨 매트릭스·인서트·패치로 보냄(정지할 때까지). 프로젝트에 마이크 큐가 있으면 필요한 입력을 자동으로 엶
- 큐마다: 파형 위 **트림(시작/끝)**, **재생 횟수 / 무한 루프**, **속도**, **통합 페이드 엔벨로프**(파형 위에 점을 찍어 그리는 페이드), 정지 페이드(ms), 게인(dB, 재생 중에도 즉시 반영), 2차 트리거 규칙
- 여러 큐 동시 재생(믹서), 큐마다 독립 VST3 인서트 체인 + 마스터 버스 체인, 플러그인 에디터 창, 상태 저장/복원
- 일시정지/재개, 전체 페이드 정지(기본 1초), 더블 GO 방지, 실행 취소/다시 실행(200단계)
- 다음 큐 칸의 LUFS 미터: 장치 출력 1-2의 실시간(400 ms)·N초 평균(5~60초 선택, 무음 제외), 파형은 채널별(L/R) 표시
- **큐 리스트**(QLab식): 상태 아이콘 · 번호 · 이름 · 파일 · 프리웨이트 · 길이 · 포스트웨이트 · 진행 열, 큐 색, 깃발, 아밍(비활성이면 건너뛰기), 자동 로드, 메모. 다중 선택·드래그 순서 변경·셀 바로 편집·우클릭 메뉴·행 크기
- **진행(시퀀스)**: 프리웨이트/포스트웨이트(도는 동안 표의 칸이 카운트다운하며 채워지고 활성 큐 패널에 카드로 보임), 자동 계속 / 자동 팔로우, 플레이헤드(선택과 분리 또는 잠금). **트리거**: 큐 핫키, 시간(벽시계) 트리거, 시작 시 다른 큐 페이드 정지, 덕(-dB)
- 로드(L) / 시간으로 로드(Ctrl+T), 활성 큐 패널(Ctrl+L: 일시정지·스크럽·페이드 정지) + **[크게보기]**(활성 큐를 별도 창에 한 부 더, 보기 전용·창 크기에 맞춰 확대·다른 모니터용, 위치 기억), 쇼 모드(편집 잠금), 경고 목록 + 없어진 파일 다시 찾기
- 큐 복사/잘라내기/붙여넣기(플러그인 체인 포함), 큐 속성 붙여넣기(카테고리 선택), 찾기(Ctrl+F), 새 큐 기본값(템플릿), 자동 번호 / 재번호
- 프로젝트 파일 `.enqueue` (JSON v3, v1·v2와 예전 `.gocue` 파일도 읽음), 자동 백업(`<이름>.enqueue.backups`), 파일을 프로젝트 폴더로 복사 옵션
- 오디오 파일·폴더를 창 어디에나 끌어다 놓으면 큐로 추가(목록 위 = 그 자리에 삽입, 인스펙터 파일칸 = 파일 교체, `.gocue` = 열기)
- 단일 창 UI(한국어): 상단 GO / 중앙 큐 목록(재생 초록·일시정지 노랑·페이드 주황 + 진행바 + 남은 시간) / 하단 인스펙터 탭(기본 · 재생 · 트리거 · 플러그인)
- Inno Setup 인스톨러 + WinSparkle 자동 업데이트 (GitHub Releases의 `appcast.xml`)

## 기본 단축키

설정 → 프로젝트 설정 → 단축키·MIDI에서 명령 키를 변경할 수 있습니다. 현재 키는 메뉴와 단축키 탭에서 확인하세요. 아래 표는 기본값이며, 컴포넌트 자체 편집 키는 현재 고정입니다.

| 키 | 동작 |
|---|---|
| `Space` | GO — 선택 큐 재생 후 다음 큐 선택. **일시정지된 큐가 있으면 그 큐를 재개**. 설정 > **스페이스바 재생/일시정지**(이 PC, 기본 꺼짐)를 켜면 재생 중에는 재생 중인 큐를 모두 일시정지(GO 버튼·MIDI는 그대로 GO) |
| `P` | 일시정지 / 재개 (선택 큐가 재생 중이 아니면 가장 최근 재생 큐) |
| `F` | 페이드아웃 정지 (큐의 정지 페이드 시간, 위와 같은 대상 규칙) |
| `Esc` | 전체 페이드 정지 — 정해 둔 시간(기본 1초, 버튼 옆 톱니바퀴 또는 프로젝트 설정) 동안 페이드아웃 후 정지. **0.5초 안에 두 번 = 즉시 정지**. 입력창을 편집하는 중에도 동작 |
| `V` | 미리듣기 — 선택 큐를 재생하되 선택(플레이헤드)은 그대로 (프리웨이트·시퀀스 무시) |
| `Alt+Space` / `Alt+V` | 오디션 GO / 오디션 미리듣기 — 프로젝트 설정 > 오디오의 방식(그대로 / 출력 없음 / 대체 패치)으로. 재생 메뉴 "항상 오디션" |
| `L` / `Ctrl+T` | 로드(GO 지연 0) / 시간으로 로드(초 또는 m:ss.mmm, 음수 = 끝에서부터) |
| `Ctrl+L` | 활성 큐 패널 보이기/숨기기 |
| `Ctrl+F1` | 사용 설명서 (도움말 메뉴: 기능 설명·단축키, 탭별) |
| `Ctrl+I` | 인스펙터 접기 / 펴기 (큐 목록과 인스펙터, 활성 큐 패널 사이 구분선을 끌면 크기가 바뀌고, 구분선의 화살표나 더블클릭으로 접힙니다) |
| `Ctrl+Shift+M` | 쇼 모드 ↔ 편집 모드 (푸터 버튼과 같음) |
| `F11` | 전체 화면 (메뉴 줄 맨 오른쪽 [전체 화면] 버튼·편집 > 전체 화면과 같음, 전체 화면에서는 [전체 화면 종료]) — 메인 창이 작업표시줄까지 덮고 모니터를 꽉 채움. 다시 누르면 원래 창, 다른 앱으로 전환해도 유지, 다음 실행은 창으로. Esc로는 꺼지지 않음 |
| 큐 핫키 | 인스펙터 기본 탭에서 지정한 키(F1~F24(F3 제외), 숫자·글자 등 — 예약 키·Ctrl/Alt 조합 불가)로 그 큐 GO. 입력창 편집 중에는 무시. 전체 화면 단축키와 겹치면 큐 핫키가 우선(전체 화면은 메뉴 줄 버튼이나 편집 메뉴로) |
| `Ctrl+Z` / `Ctrl+Y` | 실행 취소 / 다시 실행 |
| `Insert` | 큐 추가 (파일 선택) |
| `Delete` / `Backspace`(큐 표) / `Ctrl+D` | 큐 삭제 / 큐 삭제(표 포커스) / 큐 복제(플러그인 체인 포함) |
| `Ctrl+↑` / `Ctrl+↓` | 큐 순서 변경 (여러 개 선택 시 함께) |
| `Ctrl+A` / `Shift+클릭` / `Ctrl+클릭` | 모두 선택 / 범위 선택 / 추가 선택 |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | 큐 복사 / 잘라내기 / 선택 큐 아래에 붙여넣기 (플러그인 체인 포함, 핫키는 제외) |
| `Ctrl+Shift+V` | 큐 속성 붙여넣기 — 기본 · 시간 · 트리거 · 재생 · 레벨 · 플러그인 중 골라서 선택 큐들에 적용 |
| `Ctrl+F` / `F3` | 찾기(번호·이름·파일 이름·메모) / 다음 찾기 |
| `Ctrl+R` | 선택 큐 재번호 (시작 · 증가 · 접두 · 접미). 번호를 바꾸면 그 번호 순서에 맞는 자리로 자동 이동 |
| `N` `Q` `E` `W` `C` `O` `D` | 목록에서 바로 편집: 번호 / 이름 / 프리웨이트 / 포스트웨이트 / 진행 모드 순환 / 메모 / 길이(끝 트림). 셀 더블클릭도 같음 |
| `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` | 새 프로젝트 / 열기 / 저장 / 다른 이름으로 저장 |
| `Ctrl+Shift+,` | 프로젝트 설정 (GO 간격, 전체 페이드 정지 시간, 백업 등) |
| `Ctrl+,` / `Ctrl+P` / `Ctrl+M` | 오디오 출력 설정 / 플러그인 관리(스캔·검색·사용 체크) / 마스터 버스 인서트 |
| `Ctrl+Shift+P` | 오디오 패치 편집기 |
| `Ctrl+7` / `Ctrl+Shift+7` / `Ctrl+Alt+7` / `Ctrl+8` | 페이드 인 큐 / 페이드 아웃 큐 / 볼륨 큐 / 디밴프 큐 추가 (선택한 오디오 큐가 대상) |
| `Ctrl+0` / `Ctrl+G` / `Ctrl+Shift+G` | 그룹 큐 추가 / 선택한 큐 그룹으로 묶기 / 그룹 해제. 그룹 행에서 `←`/`→` = 접기/펼치기 |
| `Ctrl+9` / `Ctrl+6` | 제어 큐(시작, 종류는 동작 탭) / 마이크 큐 추가 |
| `Ctrl+Shift+E` | 시퀀스 녹음 시작/정지 |
| `Ctrl+PageUp` / `Ctrl+PageDown` | 이전 / 다음 큐 리스트·카트 (탭 우클릭: 이름·카트 전환·격자·삭제) |
| `Ctrl+Shift+T` / `Ctrl+Shift+R` | 페이드 큐: 대상에서 레벨 가져오기 / 가장 최근 페이드 되돌리기 |

레벨 매트릭스(인스펙터 "레벨" 탭 / 패치 편집기 "패치 라우팅" 탭):

| 조작 | 동작 |
|---|---|
| 셀 세로 드래그 | 레벨 변경 (`Shift` = 0.1 dB 단위). 무음(-∞) 셀은 위로 끌어야 살아남 |
| 더블클릭 / `Alt`+더블클릭 | 기본값 (메인·입력·출력 = 0 dB, 크로스포인트 = 기본 라우팅) / 0 dB |
| 숫자 입력 후 `Enter` | 부호 없이 쓰면 음수(예: `6` = -6 dB), 빈칸 또는 `-inf` = 무음. `Delete` = 무음 |
| 우클릭 | 겡 1~8 지정 (같은 겡의 셀은 함께 움직임) · 기본값 · 무음 |
| 화살표 | 셀 이동 |

파형(재생 탭)에서:

| 키 / 마우스 | 동작 |
|---|---|
| 아래쪽 회색 삼각 핸들 드래그 | 시작 / 끝 트림 (재생 중이면 즉시 반영, 끝이 재생 위치보다 앞이면 바로 끝남) |
| 클릭 | 그 위치부터 재생 (재생 중이면 그 위치로 건너뜀), 커서 위치 지정 |
| `Shift+I` / `Shift+O` | 커서를 시작 / 끝으로 |
| 노란 엔벨로프 선 클릭 | 점 추가. 점 드래그 = 이동, `←`/`→` = 점 선택, `Alt+화살표` = 이동(`Shift` 더하면 미세), `Delete` = 점 삭제 |
| `M` / 초록 마커 | 커서에 슬라이스 마커 추가 / 마커 드래그 = 이동, 배지 더블클릭 = 재생 횟수(0 = 건너뜀, x = 무한), `Delete` = 삭제. 우클릭: 전부 삭제 · 파일 큐 마커 가져오기 |
| `Ctrl+휠` / `Ctrl+=` / `Ctrl+-` / 확대 +− | 시간축 줌 (휠 = 스크롤); 크기 +− = 파형 세로 크기. 파형 높이는 큐 레벨(게인·입력 레벨)을 따라감 |
| 우클릭 | 외부 편집기로 열기 · 탐색기에서 보기 · 표시 채널 · 줌 |

재생 동작 규칙:
- 같은 큐에 다시 GO가 오면 큐의 **2차 트리거** 설정대로: 무시 / 전체 페이드 정지 시간으로 페이드 정지 / 정지 페이드로 정지 / 즉시 정지 / 즉시 정지 후 재시작(기본) / 이번 반복만 마치고 끝(루프 큐). 서로 다른 큐는 동시에 재생된다.
- 프로젝트 설정의 "GO 사이 최소 시간"을 켜면 그 안에 들어온 GO는 무시되고 GO 버튼에 빨간 테두리가 깜빡인다. "큐 핫키·카트 클릭에도 적용"(기본 켬)이면 같은 큐의 핫키·카트 클릭도 그 시간 안에서는 무시된다(다른 큐는 바로 발사). "키를 뗀 뒤에만 다시 GO"는 키를 누르고 있는 동안의 반복을 막는다.
- 모든 정지·일시정지는 5 ms 램프로 클릭 노이즈를 막는다. 파일이 끝나거나 페이드아웃이 끝나면 체인의 플러그인들이 보고한 테일의 합(최대 10 s)만큼 체인을 더 돌린다. 즉시 정지는 테일을 건너뛴다.
- 일시정지 중에도 플러그인은 무음을 계속 처리한다(딜레이·리버브 시간 유지). 재개하면 멈춘 자리에서 이어진다.
- 엔벨로프는 트림 구간 기준이며 반복(루프)마다 다시 적용된다. "시작/끝에 잠금"을 켜면 구간을 바꿔도 모양이 따라 늘어나고, 끄면 초 단위로 고정된다. 엔벨로프 편집도 트림·속도·게인처럼 재생 중 즉시 반영된다.
- 바이패스(`B`)된 플러그인도 계속 돌아가되 출력만 버린다. 플러그인 에디터에서 노브를 움직이면 프로젝트가 수정됨(`*`)으로 표시된다.
- 파일의 모든 채널(최대 24)이 레벨 매트릭스의 행이 된다. 기본 라우팅: 모노 → 큐 출력 1·2, 그 외 채널 n → 큐 출력 n. VST3 큐 인서트는 스테레오(모노는 복제, 3채널 이상은 앞 2채널만 통과).
- 큐 출력(패치당 기본 16개, 1~128)은 패치의 라우팅 매트릭스로 장치 출력(최대 64채널, 오디오 출력 설정에서 채널 수 선택)에 보내진다. 큐 출력 인서트 → 라우팅 + 패치 메인 → 장치 출력 인서트 → 마스터 버스 인서트(장치 1-2) 순서.
- 장치 출력 인서트는 이미 쓰는 프로젝트에서만 표시.
- 매트릭스·트림·라우팅 변경은 재생 중에도 약 10 ms 램프로 즉시 반영된다.
- AAC/M4A는 Windows Media Foundation 디코더로 읽는다(인코더 프라이밍 프레임 제거, 샘플 정확한 시크 — 트림·루프 위치가 파형과 맞는다).

## 설정 메뉴

- 자동 레벨 맞추기 (프로젝트, 기본 꺼짐): 켜면 마스터 출력을 목표 LUFS로 천천히 맞춥니다. 페이드·볼륨 큐·덕킹으로 일부러 바꾸는 동안은 그대로 둡니다.

- 오디오 출력 설정(Ctrl+,) · 오디오 패치(Ctrl+Shift+P) · VST3 플러그인 관리(Ctrl+P) · 마스터 버스 인서트(Ctrl+M) · 글씨·화면 크기(이 PC, 100/110/125/150%, `AppSettings`에 저장) · 프로젝트 설정(Ctrl+Shift+,)
- **시작할 때 최근 프로젝트 (이 PC)**: 묻기(기본) / 항상 열기 / 열지 않음. 마지막으로 열거나 저장한 세션을 다시 엽니다.
- **스페이스바 재생/일시정지 (이 PC, 기본 꺼짐)**: 켜면 Space가 재생 중에는 일시정지, 일시정지 중에는 재개, 멈춰 있을 때는 GO (`AppSettings`의 `spaceBarPlayPause`).
- 저장 안 한 새 프로젝트는 대상이 아닙니다. 새 프로젝트로 바꾸면 이전 프로젝트를 다시 열지 않습니다.
- 명령줄로 연 파일·업데이트 재열기·안전 모드에서는 최근 프로젝트를 묻지 않습니다.
- 다시 열 때도 **프로젝트를 열 때 큐 시작**은 평소처럼 적용됩니다(장치 대체 등 조용한 시작 조건은 유지).

## 프로젝트 설정 (설정 > 프로젝트 설정)

- **단축키·MIDI(이 PC)**: 검색(기능명·설명·키 이름), 카테고리·상태 필터, 복수 키 추가·교체·삭제, 기능별·전체 기본값 복원. [학습]은 추가이며 키를 고른 뒤 [키 바꾸기]는 교체입니다. 후보와 충돌을 확인하고 [등록]합니다.
- 캡처 중 Space·Enter·Tab·Backspace·Delete는 후보만 수집하며 **Esc는 캡처 취소만** 합니다(패닉 아님). Esc는 [특수 키 선택]으로 지정합니다. Ctrl/Alt/Shift를 누른 채 클릭하면 조합도 지정할 수 있습니다. 포커스 상실·탭 전환·창 닫기도 취소하며, 누른 키를 모두 뗀 뒤 일반 입력으로 돌아갑니다.
- 명령 키는 **이 PC에**, 큐 핫키는 **프로젝트에** 저장됩니다. 명령과 겹치는 큐 핫키는 값을 보존한 채 비활성화하며 충돌이 사라지면 복구됩니다. 명령끼리는 확인 후 키를 이동합니다. 마지막 패닉 키 제거도 확인하며, 쇼 모드에서는 변경할 수 없습니다.
- **가져오기/내보내기**: UTF-8 `*.enqueue-shortcuts.xml`. 기본 v2 내보내기는 현재 전체 명령의 키·MIDI 목록(빈 목록·알 수 없는 명령 ID 포함)을 저장합니다. **키보드만 내보내기 — v1**도 선택할 수 있습니다. 가져오기는 변경·미지정·충돌·거부 사유 미리보기 후 적용합니다. v1은 **키보드만 교체, MIDI 유지**, v2는 양쪽을 교체합니다. 활성 입력·백그라운드 옵션은 유지하며 없는 장치의 매핑도 보존합니다. 특정 입력은 문서 내 장치 참조와 표시명·identifier 힌트를 포함하며 자동으로 활성화하지 않습니다. 실패하면 적용하지 않습니다. 프로젝트 큐 트리거와 오디오 장치는 포함하지 않습니다.
- **장치 입력**: F13~F24 지원. 넘패드는 JUCE가 구분하는 범위만 지원하고 NumLock에 따라 숫자가 이동 키로 바뀔 수 있습니다. 일반/넘패드 Enter와 좌우 modifier는 구분하지 않습니다. **Enqueue가 활성 상태여야** 하며 OS 전역 핫키·Win 조합·한/영·한자·IME·미디어 키는 지원하지 않습니다. 미디어 장치는 F13~F24 같은 키로 설정하세요. 외부 프로세스·별도 UI 스레드의 플러그인 창은 보장 범위 밖입니다.
- 일반: GO 사이 최소 시간(큐 핫키·카트 클릭에도 적용 여부), 키를 뗀 뒤에만 다시 GO, 큐 대기 상태(다음 큐 대기 / 지정 큐 대기 = GO 뒤에도 그 큐에 머묾), 전체 페이드 정지 시간(Esc), 페이드아웃 시간(F, 0 = 큐마다 정한 정지 페이드; 둘 다 트랜스포트 톱니바퀴 메뉴에서도), 새 큐 자동 번호·증가, 플레이헤드를 선택에 잠금, 열 때/닫을 때 큐 시작(번호로 지정; 닫을 때 큐는 끝난 뒤 종료, 최대 2분), 큐 리스트 행 크기
- 큐 메뉴 "선택 큐를 새 큐 기본값으로": 이후 추가하는 큐가 그 큐의 설정(페이드·게인·색·웨이트·트리거·플러그인 체인 등)을 물려받는다(이름·번호·파일·핫키·시계 제외). 프로젝트에 저장됨
- 파일: 큐 추가 시 오디오 파일을 프로젝트 폴더 `audio/`로 복사, 자동 백업(기본 5분 간격, 5~600초, 저장한 적 있는 프로젝트만), 저장 전 백업(1분 1회), 오래된 백업 정리(최근 15개만 보관)
- 오디오: 레벨 상한/하한(dB), 오디션 방식(그대로 / 출력 없음 / 대체 패치)과 대체 패치.
- 설정과 오디오 패치는 프로젝트 파일에 저장되며 실행 취소 대상이 아니다.

## MIDI 입력과 학습

1. **설정 → 프로젝트 설정 → 단축키·MIDI → MIDI 입력 — 이 PC**를 펼쳐 사용할 입력을 체크합니다. 기본값은 입력 미선택입니다. **모든 MIDI 입력 자동 사용**은 기본 꺼짐이며, 켜면 나중에 연결한 입력도 사용합니다. 이름이 같아도 identifier가 달라졌으면 **다시 연결**에서 새 장치를 직접 지정합니다.
2. 명령 행의 **학습** 또는 큐 인스펙터 기본 탭의 핫키 옆 **MIDI → 입력 추가**를 누르고 키나 MIDI를 보냅니다(좁은 창에서는 다음 줄). 첫 유효 후보는 고정됩니다. 바꾸려면 **다시 학습**을 누릅니다. 학습 중에는 키보드·MIDI 패닉을 포함한 실행을 억제하며 Esc는 취소만 합니다. 캡처 내부 규칙 필드로 포커스를 옮겨도 계속 학습하며 대상 큐 변경·탭 닫기·쇼 모드·위젯 파괴는 취소합니다. 후보 외 포트라도 연결이 끊기거나 입력이 유실되면 해제를 확인할 수 없으므로 학습을 취소합니다.
3. 장치 범위·종류·채널·번호·문턱·엣지·gate/pulse·바운스·최소 velocity를 확인합니다. 명령은 관측한 특정 입력, 큐는 **허용 장치 모두**, 채널은 관측 채널이 기본입니다. 노트 표시는 C4=60이며 실제 번호가 기준입니다.
4. CC는 같은 장치·채널·번호의 값 변화만 관측합니다. 0→127은 상승/high 64, 127→0은 하강, 연속 값은 노브·페이더, 좁은 범위는 중간 문턱을 제안합니다. 값이 하나면 **값 변화 미확인**입니다. 제안은 자동 확정이 아니므로 **페달·버튼 / 토글 / 노브·페이더**를 직접 선택한 뒤 조정합니다.
5. **등록**에서 충돌을 확인합니다. 키·Note·CC gate는 누른 입력을 놓아야 등록됩니다. 토글·노브는 등록 뒤 해당 흐름만 **움직임 종료 대기**로 격리하고, 200ms 동안 값 변화가 없으면 현재 값을 기준으로 다음 전환부터 실행합니다. 확인창과 저장 중에도 캡처를 유지하며 저장 실패는 후보를 보존합니다.
6. 장치가 열리면 매핑 유무와 관계없이 **연결**로 표시합니다. 포트의 **준비 대기**는 입력 손실 뒤 다음 메시지를 기다리는 상태입니다. **Note는 첫 누름부터 실행**하며 note-off 또는 velocity 0 note-on으로 해제합니다. 해제 없이 반복 on은 재실행하지 않습니다. **CC는 연결 뒤 첫 값은 기준값이라 실행되지 않음 — 페달·버튼은 노트 권장.** CC 기준값 대기는 해당 규칙의 상태·툴팁에서 확인합니다. 학습·매핑·프로젝트 경계를 눌린 채 넘긴 입력은 놓아야 다시 실행됩니다. 과부하는 손실·100ms 초과 누계입니다.

- 순간 CC 페달·버튼은 gate(상승 또는 하강), 0/127 토글은 pulse(양쪽), 절대값 노브·페이더는 pulse(보통 상승)를 사용합니다. high 진입·low 복귀 사이에서는 이전 상태를 유지합니다. 0 ≤ low < high ≤ 127, debounce 0~500ms, 최소 velocity 1~127입니다. 일반 페달의 양쪽 엣지는 누름과 놓음에서 각각 실행될 수 있습니다. 같은 값 반복은 실행하지 않습니다.
- **명령 키·MIDI와 입력 선택은 PC 설정**, **큐 핫키·MIDI는 프로젝트**에 저장됩니다. 큐 MIDI 추가는 기존 키 핫키를 지우지 않으며 목록의 변경·삭제는 Undo/Redo할 수 있습니다. 복제·붙여넣기·큐 템플릿은 MIDI를 복사하지 않습니다.
- 명령 MIDI와 충돌한 큐 바인딩은 **값 보존·전체 비활성·충돌 해소 시 자동 복구**입니다. 명령끼리 이동하면 기존 소유자의 겹치는 바인딩 전체를 제거하며 장치·채널 범위를 나누어 남기지 않습니다. 새 큐끼리의 충돌은 거부합니다. 파일/Undo에 이미 존재하는 큐끼리 충돌도 값은 보존하고 관련 바인딩을 비활성화합니다.
- **키보드는 앱 활성 필요**입니다. MIDI의 **백그라운드에서 재생 조작 허용**은 기본 켜짐이며 다른 앱·보조 창·플러그인 창에서도 재생 명령·큐를 실행하고 포커스를 빼앗지 않습니다. 편집·파일·설정 명령은 메인 화면의 기존 활성 조건을 따릅니다. 모달·파일 선택기에서는 일반 MIDI 실행을 억제하지만 선택된 입력의 패닉은 유지합니다. 쇼 모드는 장치 선택·재지정·매핑 편집을 잠그며 자동 재연결·상태 표시는 계속됩니다.
- MIDI 패닉이 있어도 마지막 키보드 패닉 키 제거 안내는 유지합니다. GO의 전체 해제·최소 시간과 패닉의 500ms 두 번 누름은 키보드·MIDI가 공유합니다. 메시지 스레드가 멈춘 동안에는 MIDI 패닉도 실행할 수 없습니다.
- 지원: MIDI 1.0 Note와 7비트 absolute CC. 제외: Program Change, relative/14비트 CC, NRPN/RPN, Pitch Bend, Aftertouch, SysEx, Clock, MMC, MIDI Thru, 프로젝트 논리 입력. MIDI를 플러그인으로 전달하는 기능이 아닙니다.
- 프로젝트 v7은 0.11.0에서 열 수 없습니다. 지원보다 높은 프로젝트 버전은 열기를 거부합니다.

## 빌드

요구 사항: Visual Studio 2022 (C++ 데스크톱 워크로드 또는 Build Tools), CMake 3.22+, git.
JUCE 8.0.15는 CMake `FetchContent`가 GitHub에서 자동으로 받는다.

```bat
cmake --preset vs2022
cmake --build --preset vs2022-release
ctest --preset vs2022-release -E EnqueueGateShortTests   :: 단위 테스트, load 제외 (VST3 설치 시 실물 검사 포함, 배포 관문용 짧은 묶음은 전체의 일부라 뺌). MIDI 부하: ctest --preset vs2022-release-midi-load
```

결과물: `build\vs2022\Enqueue_artefacts\Release\Enqueue.exe` (+ `WinSparkle.dll`)

### 별도로 받아야 하는 SDK (저장소에 포함하지 않음)

| 항목 | 받는 곳 | CMake 변수 | 없을 때 |
|---|---|---|---|
| ASIO SDK | https://www.steinberg.net/asiosdk | `ASIO_SDK_DIR` (`common/iasiodrv.h`가 있는 폴더) | 경고 후 WASAPI 전용 빌드 |
| WinSparkle 0.9.4 | https://github.com/vslavik/winsparkle/releases | `WINSPARKLE_DIR` (`include/winsparkle.h`, `x64/Release/WinSparkle.dll`) | 자동 업데이트 없이 빌드 |
| 로컬 JUCE 체크아웃(선택) | https://github.com/juce-framework/JUCE (태그 8.0.15) | `FETCHCONTENT_SOURCE_DIR_JUCE` | GitHub에서 자동 다운로드 |

JUCE에는 Enqueue 패치가 있다: `tools/juce-patches/0001-wasapi-exclusive-channel-masks.patch` (WASAPI exclusive 모드에서 표준 스피커 마스크로 다채널을 찾음), `tools/juce-patches/0003-kiosk-mode-survives-app-switch.patch` (전체 화면(키오스크) 창이 다른 앱으로 전환해도 풀리지 않음 — 없으면 Alt+Tab 때 전체 화면이 풀리고 `FullScreen windows` 테스트가 실패한다), `tools/juce-patches/0004-mp3-reservoir-seek-frame-length.patch` (MP3 디코더: 비트 저장소가 없는 프레임은 잡음 대신 제자리 무음, 위치 이동이 정확한 프레임에, MPEG-2(24 kHz 이하) 프레임은 576샘플 — 없으면 `MP3 decoder` 테스트가 실패한다). 로컬 체크아웃에 `git apply --ignore-whitespace`로 적용해 빌드한다(자동 다운로드 JUCE로 빌드하면 exclusive 모드가 스테레오로 제한된다).

LiveMix 맥판은 JUCE 태그 `8.0.15`를 기반으로 한 로컬 패치판을 쓴다. CMake가 자동으로 받는 원본에는 아래 수정이 빠져 있다.

- `0005-coreaudio-removed-device-stop.patch` — CoreAudio 장치가 사라졌음을 확인하면 정지 콜백을 기다리지 않고 장치를 닫는다.
- `0006-mac-file-short-writes.patch` — `JUCE_MAC`에서 파일에 일부만 기록되면 나머지를 이어 쓰고, 더 쓸 수 없으면 호출자에게 오류를 알린다.
- `0007-vst3-host-context-before-class-selection.patch` — VST3 셸에서 플러그인 번호가 바뀌어 다른 플러그인이 열리지 않도록 클래스 선택 전에 호스트 문맥을 지정한다.

JUCE 루트에서 이 저장소의 `tools/juce-patches/`에 있는 패치를 `0001`부터 `0007`까지 번호순으로 적용한다(`git apply --ignore-whitespace <패치 파일 경로>`). `FETCHCONTENT_SOURCE_DIR_JUCE`에는 패치한 JUCE 폴더를 지정한다.

로컬 JUCE의 Windows 전용 장치 코드(WASAPI·ASIO)는 `0001`·`0002` 이후에도 바뀌었으므로 일곱 패치만으로는 로컬 체크아웃 전체를 재현할 수 없다.

`CMakeUserPresets.json`(git 무시됨)에 `local` 프리셋으로 적어 두면 `cmake --preset local` 한 번으로 끝난다:

```json
{ "version": 3,
  "configurePresets": [{ "name": "local", "inherits": "vs2022",
    "cacheVariables": {
      "ASIO_SDK_DIR": "C:/SDKs/ASIOSDK",
      "WINSPARKLE_DIR": "C:/SDKs/WinSparkle-0.9.4",
      "GOCUE_APPCAST_URL": "https://github.com/<owner>/<repo>/releases/latest/download/appcast.xml" } }],
  "buildPresets": [{ "name": "local-release", "configurePreset": "local", "configuration": "Release" }],
  "testPresets":  [{ "name": "local-release", "configurePreset": "local", "configuration": "Release" }] }
```

`GOCUE_APPCAST_URL`이 비어 있으면 앱은 업데이트 확인을 하지 않는다(메뉴 항목 비활성).
`GOCUE_EDDSA_PUBLIC_KEY`(업데이트 서명 검증용 공개키)는 `CMakePresets.json`에 들어 있다.

GUI 스모크 테스트 도우미: `C:\Users\claude\tools\gocue_uitest.ps1` (launch / shot / click / drag / keys / hotkey / close). Ctrl+글자 단축키는 스캔코드를 넣는 `hotkey` 액션으로만 확인할 수 있다(`keys`의 SendKeys는 제어 문자로 들어가 JUCE 단축키에 안 잡힌다).

## VST3 플러그인

`플러그인 관리`(`Ctrl+P`)의 `VST3 스캔...`으로 스캔한다(0.9.8: 검색 칸, 플러그인마다 "사용" 체크 — 끄면 모든 `+ 추가` 메뉴에서 빠짐, 전부 사용/해제, 목록에서 빼기).
기본 검색 경로는 `C:\Program Files\Common Files\VST3`와 `%LOCALAPPDATA%\Programs\Common\VST3`.
바이패스한 플러그인의 드라이 신호는 그 플러그인의 지연(레이턴시)만큼 늦춰 내보내므로(0.9.8), 활성↔비활성 전환에 시간축이 움직이지 않는다(5 ms 크로스페이드).
스캔 결과는 사용자 설정(`%APPDATA%\Enqueue\Enqueue.settings`)에 저장된다.
인스펙터 플러그인 탭의 `+ 플러그인`으로 큐 체인에 추가하고, 슬롯의 `편집`(또는 더블클릭)으로 에디터 창을 연다. `활성`(초록) / `비활성`(주황) 버튼이 현재 상태이자 토글. 슬롯 추가/삭제/바이패스는 실행 취소된다(플러그인 안의 노브 값은 제외).
프로젝트를 저장하면 각 플러그인의 상태(`getStateInformation`)가 base64로 `.enqueue`에 들어간다.
플러그인이 없는 PC에서 열면 슬롯이 `[없음]`으로 남고 다시 저장해도 상태는 보존된다.

## 릴리스 (인스톨러 + 자동 업데이트)

한 번만 준비:
1. `winsparkle-tool generate-key --file eddsa_priv.pem` — 개인키는 저장소 밖에 보관하고 백업한다. 잃어버리면 기존 사용자에게 업데이트를 보낼 수 없다.
   공개키(`winsparkle-tool public-key -f eddsa_priv.pem`)를 `CMakePresets.json`의 `GOCUE_EDDSA_PUBLIC_KEY`에 넣는다.
2. GitHub 저장소(공개 — WinSparkle이 로그인 없이 받아야 한다)를 만들고 `GOCUE_APPCAST_URL`을 `https://github.com/<owner>/<repo>/releases/latest/download/appcast.xml`로 빌드한다. (현재 `CMakePresets.json`에 `dnakrhs2-crypto/enqueue`로 고정)
3. Inno Setup 6.3+ 설치 (`ISCC.exe`). 한국어 언어 파일(`Languages\Korean.isl`) 포함.

릴리스마다:
```bat
:: CMakeLists.txt의 project(Enqueue VERSION x.y.z)를 올린 뒤
python tools\release.py --repo <owner>/<repo> --key C:\keys\eddsa_priv.pem --notes notes.html --publish
```
`release.py`는 Release 빌드 → 테스트 → `installer\output\Enqueue-Setup-x.y.z.exe` → `winsparkle-tool sign` → `appcast.xml` 생성 → `gh release create vx.y.z`(설치 파일 + appcast 업로드)까지 수행한다.
버전은 오직 `CMakeLists.txt`의 `project(Enqueue VERSION x.y.z)`에서 읽으며, CI에서는 태그 `vx.y.z`와 다르면 중단한다(appcast가 404를 가리키는 사고 방지).
앱은 시작 시(하루 1회) 조용히 appcast를 확인하고, 새 버전이 있으면 WinSparkle 창으로 안내한 뒤 설치 파일을 받아 실행한다. 저장하지 않은 변경이 있으면 앱을 닫지 않는다.
appcast의 `sparkle:installerArguments="/SILENT /SP- /NORESTART"` 덕분에 업데이트 설치는 진행 표시만 보이고 클릭 없이 끝난다(기본 사용자별 설치 기준).

현재 저장소: https://github.com/dnakrhs2-crypto/enqueue (릴리스: https://github.com/dnakrhs2-crypto/enqueue/releases)

`.github/workflows/release.yml`은 같은 과정을 GitHub Actions에서 수행하려던 것인데(저장소 secret `GOCUE_EDDSA_PRIVATE_KEY` 필요) 호스트 러너에서 Visual Studio 생성기를 못 찾아 한 번도 성공하지 못했다. 태그마다 실패 메일이 와서 수동 실행(`workflow_dispatch`)으로만 남겨 두었다. 릴리스는 로컬 `tools/release.py`로 한다.

인스톨러는 사용자별 설치(`%LOCALAPPDATA%\Programs\Enqueue`, UAC 없음)만 한다 — 설치 모드를 묻지 않는다(명령줄 `/ALLUSERS`로만 전체 사용자 설치). `.gocue` 파일 연결을 등록한다.

## 구조

```
src/model    Cue / Envelope / LevelMatrix(+TrimLevels) / AudioPatch / CueList(선택·플레이헤드) / CueNumbering / CuePropertyPaste
             ProjectSerializer / WorkspaceSettings
src/audio    AudioEngine(패치 버스) / CuePlayer(N채널·매트릭스) / RegionLoopSource / FadeEnvelope   장치, 믹서, 재생 인스턴스
             PluginHost / PluginChain / MediaFoundationAudioFormat(AAC)                       VST3, 인서트 체인, AAC 리더
src/app      ProjectDocument / ProjectHistory(실행 취소) / CueController(GO·시퀀스·핫키·벽시계·덕·패닉 규칙) / Scheduler
             BackupManager / AppSettings / Updater / Commands
src/ui       MainComponent / TransportBar / CueTable / CueInspector(탭) / TimeLoopsPanel / WaveformView / ActiveCuesPanel / FooterBar
             LevelMatrixComponent / PatchEditorDialog / WorkspaceSettingsDialog / PastePropertiesDialog
             PluginChainComponent / PluginWindows / PluginDialogs / AudioSettingsDialog
tests        JUCE UnitTest 콘솔 (오프라인 렌더로 오디오 경로 검증, 컨트롤러 규칙, 직렬화, 백업, 실물 VST3 검사)
installer    Enqueue.iss (Inno Setup)
tools        release.py (릴리스 파이프라인), make_icon.py (아이콘)
```

신호 경로: 파일(N ch) → 구간/루프/엔벨로프(`RegionLoopSource`, 파일 시간축) → 디스크 선독 → 고품질 리샘플(r8brain, 파일 SR → 장치 SR) → 속도 리샘플(속도 1이면 무변환) → 정지 페이드·일시정지 게이트 → 큐 게인(메인)·덕 → 큐 VST3 체인(스테레오) → 레벨 매트릭스(N→K)·트림 → 패치 버스(K) → 큐 출력 인서트 → 라우팅(K→M)·패치 메인 → 장치 출력 인서트 → 마스터 VST3 체인(ch1-2) → 장치 출력(M)

## 프로젝트 파일 형식 (`.enqueue`, v3 — 예전 `.gocue`도 같은 형식)

```json
{ "app": "Enqueue", "version": 3, "name": "show",
  "cues": [ { "id": "uuid", "number": "1.5", "name": "Intro", "notes": "", "file": "C:/audio/intro.wav", "fileRelative": "audio/intro.wav",
              "color": 3, "secondColor": 0, "useSecondColor": false, "flagged": false, "armed": true, "skipIfDisarmed": false, "autoLoad": false,
              "preWait": 0, "postWait": 0, "continueMode": "none", "hotkey": "", "wallClock": { "enabled": false },
              "fadeStopOthers": { "enabled": false }, "duck": { "enabled": false },
              "fadeOutMs": 1500, "gainDb": -3.0, "durationSeconds": 12.3, "channels": 2, "patch": "patch-uuid",
              "levels": { "inputs": [0, 0], "outputs": [0, 0, 0, 0, 0, 0, 0, 0], "crosspoints": [[0, "-inf", "..."], ["-inf", 0, "..."]] },
              "trim": { "main": 0, "outputs": [0, 0] },
              "audio": { "start": 0.5, "end": -1, "playCount": 1, "infiniteLoop": false, "rate": 1.0, "preservePitch": false,
                         "envelope": { "enabled": true, "linear": false, "lockToTrim": true, "points": [[0, 0], [0.1, 1], [1, 0]] } },
              "secondTrigger": "hardStopRestart",
              "plugins": [ { "format": "VST3", "name": "3 Band EQ", "fileOrIdentifier": "C:/.../3BandEQ.vst3",
                             "uniqueId": 1662645128, "description": "<PLUGIN .../>", "state": "base64", "bypassed": false } ] } ],
  "master": { "plugins": [] },
  "patches": [ { "id": "patch-uuid", "name": "기본 패치", "cueOutputs": 16, "cueOutputNames": ["", "..."], "routing": [[0, "-inf"], ["-inf", 0]],
                 "mainDb": 0, "stereoPairs": [false, "..."], "cueOutputInserts": [[], "..."], "deviceOutputInserts": [] } ],
  "settings": { "doubleGoSeconds": 0, "doubleGoHotkeys": true, "requireKeyUp": false, "panicSeconds": 1, "autoNumber": true, "numberIncrement": 1,
                "lockPlayheadToSelection": true, "startOnOpen": false, "startOnCloseCue": "", "rowSize": 1,
                "hasCueTemplate": false, "cueTemplate": { "...": "큐 객체" },
                "autoBackup": true, "backupIntervalSeconds": 60, "...": "..." } }
```
- `end: -1`은 파일 끝. 엔벨로프 점의 x는 `lockToTrim`이면 구간의 0~1 비율, 아니면 구간 시작 기준 초.
- dB 값은 숫자 또는 `"-inf"`(무음). `patch`가 없거나 모르는 id면 첫 패치(기본). `patches`가 없는 파일은 기본 패치 하나를 만든다.
- v1 파일의 `fadeInMs`는 읽을 때 엔벨로프(0,0)→(fadeIn,1)로 바뀐다. `fadeOutMs`는 그대로 정지 페이드다.
- 절대 경로가 없으면 프로젝트 폴더 기준 `fileRelative`로 다시 찾는다. 모르는 필드는 무시하고, 앱이 지원하는 버전보다 높은 version은 열기를 거부한다. MIDI 큐 트리거를 저장하는 프로젝트 v7은 0.11.0에서 열 수 없다.
