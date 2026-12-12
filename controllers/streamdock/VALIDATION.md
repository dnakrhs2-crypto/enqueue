# LiveMix Stream Dock 1.0.0 검증 보고서

2026-12-12 Windows x64 작업 트리에서 확인했다. 실물 기기와 제조사 프로그램의 동작은 아직 확인하지 않았다.

## 배포 파일

| 항목 | 결과 |
|---|---|
| 파일 | `controllers/streamdock/dist/com.gomtwigim.streamdock.livemix.sdPlugin` |
| 바이트 | 압축 97,484 · 원본 합계 257,578 |
| SHA-256 | `7716bd51a3a969c4c730e00445345986cf2bac94456c2440bf2a93d9106025a4` |
| ZIP | 이름이 같은 최상위 폴더 1개와 파일 59개 |
| 대상 | Windows 10 이상 · Stream Dock 3.10.188.226 이상 · SDK 3 · 내장 Node 20 |
| 실행 파일 | `CodePathWin`이 가리키는 `plugin/index.js` |

파일명에는 판 번호를 넣지 않았다. 배포물의 판 정보는 manifest에 두고 LiveMix에 보내는 hello에는 같은 판을 넣었다. `plugin/package.json`은 모듈 형식만 지정한다. 압축 파일, 빌드 폴더, npm 의존성과 포터블 Node는 git에서 무시한다.

## 만든 파일

모든 경로는 `controllers/streamdock/` 기준이다.

| 경로 | 역할 |
|---|---|
| `.gitignore`, `package.json`, `package-lock.json`, `tsconfig.json` | npm 명령, 의존성 고정, 타입 검사와 로컬 출력 제외 |
| `src/dock.ts`, `src/json.d.ts` | Stream Dock WebSocket 대역, SDK 이벤트와 JSON 타입 |
| `src/images.ts` | SDK 3 그림 크기, SVG URL 인코딩, 노브 표시 |
| `scripts/project.mjs`, `scripts/build.mjs` | 경로와 UUID, 번들 별칭, hello 치환, manifest·번역·그림·설정 칸 생성 |
| `scripts/archive.mjs` | 배포 구조와 파일 검증, ZIP 작성 및 재검사 |
| `scripts/node20.mjs`, `scripts/test.mjs` | 포터블 Node 준비와 임시 시험 환경 |
| `tests/host.mjs`, `tests/dock.test.mjs`, `tests/inspector.test.mjs` | 가짜 Stream Dock, 실제 번들과 설정 칸의 통합 시험 |
| `README.md`, `VALIDATION.md` | 빌드 방법과 검증 기록 |

## 실행 결과

설치와 빌드 명령은 Node v24.13.0과 npm 11.6.2에서 실행했다. [공식 Windows x64 ZIP과 node.exe의 SHA-256](https://nodejs.org/en/blog/release/v20.8.1)을 대조했다. 시험 실행기와 가짜 호스트가 띄운 실제 플러그인 프로세스는 모두 **v20.8.1**을 사용했다. 빌드 스크립트 자체도 v20.8.1에서 별도로 실행해 확인했다.

| 순서 | 명령 | 결과 |
|---|---|---|
| 1 | `npm.cmd ci` | 성공 |
| 2 | `npm.cmd run build` | TypeScript 검사와 번들 생성 성공. hello 치환 1곳. 번들 외부 의존성은 Node 내장 모듈뿐 |
| 3 | `npm.cmd test` | 281개 통과, 실패·건너뜀·취소 0개 |
| 4 | `npm.cmd run validate` | manifest, 액션 17종, 그림 규격과 경로, 설정 칸 5개, 포장 전 ZIP 검사 통과 |
| 5 | `npm.cmd run pack` | ZIP 작성 및 다시 읽기 통과 |
| 6 | `npm.cmd run validate` | 저장한 ZIP의 최상위 폴더·전체 경로·파일 내용 대조 통과 |

Windows 기본 `tar.exe`로 목록을 확인했다. Python `zipfile`로 CRC 검사와 빌드 폴더의 59개 원본 대조도 통과했다. `git status --short -- streamdeck livemix`는 출력이 없었다. 작업 트리에만 변경을 남겼다.

### 기존 시험 261개

`streamdeck/tests/`의 시험 파일 18개를 모두 사용했다. 원본을 고치지 않고 시험 번들을 만들 때 `fake-host.mjs`를 `tests/host.mjs`로 연결했다. `dial.test.ts` 준비 단계의 Elgato 기기 열거형 확인은 실제 보낸 `Knob` 확인으로 바꿨다. `fake-livemix-server.mjs`와 `fake-plugin-params.mjs`는 원본을 그대로 읽었다.

- `actions`, `mic`, `fx`, `aux-channel`, `mute-all`, `multi-action`, `status`, `dial`, `fx-send-step`, `plugin-group-master`, `plugin-param`, `plugin-window`, `plugin-window-wait`의 호스트 시험은 실제 배포용 번들을 띄웠다. 호스트가 URL 인코딩된 SVG를 풀어 기존 그림과 비교하고, 노브 그림의 텍스트와 막대 폭, 제목에서 다이얼 값을 읽었다. 50 ms 합산, 양방향 회전, 600 ms 누름, 누른 채 돌리기, 명령 순서와 중복 방지, 장치·세션 변경, 연결 끊김도 포함한다.
- `real-check`의 점검 도구도 이 가짜 호스트로 묶었다. 도구가 읽은 discovery와 제어한 서버는 모두 시험용이다.
- `inspector`는 옮겨 온 설정 칸 스크립트를 실행했다. `bindings`, `connection`, `rendering`과 각 파일의 단위 시험은 기존 소스·프로토콜·그림에 대한 검사다. 기존 manifest·번역·레이아웃 검사에는 원본을 임시 복사했다. 이 단위 시험까지 261개에 포함된다. Stream Dock 고유 manifest와 실제 송신 hello는 별도 검사했다.

### 추가 시험 20개

- 액션 17종마다 `willAppear` 이후 상태·그림·제목을 검사하고 키를 눌렀다 뗄 때 명령 1건을 확인했다. 노브 두 종류는 연속 두 번의 회전을 명령 1건으로 묶고 짧은 누름 한 번에 명령 1건을 보내는지 확인했다. 상태 키의 명령은 `requestState`다.
- 마이크 키 2개와 FX 노브가 연결을 하나만 사용했다. 연결을 끊고 포트와 토큰을 바꿔 다시 연결했다. 두 hello 모두 `LiveMix Stream Dock`과 `1.0.0`을 보냈고 이전 입력의 재실행이나 토큰 노출이 없었다.
- 키 크기 변경 뒤 같은 그림을 새 크기로 전송하고 장치가 끊긴 뒤 기존 키에 출력을 중단하는지 확인했다.
- 배포 HTML이 가리키는 스크립트를 최소 DOM에서 실행했다. 별도 WebSocket으로 설정 칸을 등록하고 플러그인 목록·파라미터 108개 두 페이지·선택값 세부 정보를 조회했다. 선택을 저장한 뒤 설정 칸을 다시 열고 키를 눌러 그 값이 명령으로 전송되는지 확인했다. 실제 내장 브라우저의 화면 배치는 이 시험 범위 밖이다.

## SDK 대역과 자문안에서 달라진 점

- 지시대로 `streamdeck/src/plugin.ts`와 기존 액션을 그대로 묶었다. 자문안의 공통 함수 분리와 별도 액션 재구현은 생략했다. 실행 시 `@elgato/streamdeck`은 필요 없다. 기존 진입점의 최상위 `await`를 보존하기 위해 자문안의 CommonJS 대신 ES 모듈로 묶었다. `ws`는 번들에 포함했다.
- [공식 구조 설명](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-Builder/main/skills/streamdock-plugin-builder/references/architecture.md)에 맞춰 폴더와 액션의 앞부분은 `com.gomtwigim.streamdock.livemix`로 정했다. 뒤의 `mic`, `fx-send`, `plugin-param-dial` 등은 유지해 기존 설정 칸이 같은 분기로 들어간다. [V2 예제](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-SDK/main/SDNodeJsSDKV2/com.mirabox.streamdock.demo.sdPlugin/manifest.json)에 맞춰 최상위 UUID 없이 Windows용 경로를 썼다.
- `action`, `SingletonAction`, 이벤트 타입, `connect`, `actions.registerAction`, `info.application`, `logger`, `devices.onDeviceDidDisconnect`, `ui.action`, `ui.sendToPropertyInspector`를 옮겼다. 호스트 인수 3·5·7·9에서 포트, 런타임 UUID, 등록 이벤트, 앱 정보를 받고 context별로 `id`, `device.id`, `isKey()`, `isDial()`을 제공한다.
- 키 표시·제거, 설정 변경, 키 누름, 노브 회전과 누름·뗌, 설정 칸 열기·닫기·요청을 전달한다. `setState`, `setTitle`, `setImage`, `setSettings`, `showAlert`, `showOk`를 [Stream Dock 명령](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-Builder/main/skills/streamdock-plugin-builder/references/events.md)으로 보낸다. 일반 키 15종은 기존 다중 동작 지원을 유지했다. 키 뗌과 터치로 명령을 추가 실행하지 않는다.
- Elgato 터치 스트립의 전용 레이아웃과 `setFeedback` 명령을 그대로 전송할 수 없다. 노브 이름을 위쪽 제목으로 분리하고 나머지는 기존 JSON의 좌표·글자 크기·막대 색을 사용해 SVG로 그린다. 긴 노브 텍스트에는 줄임표를 쓴다. 별도 화면, 인접 키 대체 표시, 새 문구는 추가하지 않았다. 키 그림은 기존 SVG를 [공식 인코딩 방식](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-Builder/main/skills/streamdock-plugin-builder/references/recipes.md)으로 보낸다. 설정 칸은 5개 파일을 그대로 복사했다.
- 자문안에서 제안한 추가 키, 64개를 초과한 파라미터 감시 안내와 중복 제거는 이번 지시의 기존 동작 유지 범위에 따라 넣지 않았다. 기존 감시 목록은 한 연결에서 처음 64개 context까지다. 기존 코드에서 사용하지 않는 SDK의 다른 기능은 구현하지 않았다.

## 클로드가 실제 프로그램에서 확인할 사항

1. MiraBox Stream Dock과 MONSTAR DECK 각각에서 파일 열기 설치와 폴더 인식, 내장 Node 실행, 앱 재시작 후 재등록을 확인한다. 지클릭커는 해당 모델 전용 프로그램의 V2 플러그인 지원부터 확인한다.
2. 키 목록 15종과 노브 목록 2종, 한·영 이름과 도구 설명, 정적 아이콘, 상태 변경 후 SVG의 한글·기호·줄바꿈·제목 겹침을 확인한다. 노브 화면이 없는 모델과 좁은 화면, 100·125·150% 배율도 확인한다.
3. 설정 칸에서 채널·플러그인·긴 파라미터 목록을 바꾸고, 다른 키로 이동했다 돌아오거나 앱을 다시 연 뒤 선택이 유지되는지 확인한다.
4. 키 한 번에 명령 한 번, 다중 동작의 무표시, 노브의 양방향 회전·짧은 누름·길게 누름·누른 채 회전, 프리/포스트와 초기화, 표시 막대와 실제 값의 일치를 확인한다.
5. LiveMix 외부 제어를 끄고 다시 켜거나 세션을 바꾸고 앱과 기기를 다시 연결한다. 여러 키의 상태가 함께 갱신되고 이전 입력이 재실행되지 않는지 확인한다.

## 커밋 메시지 초안

`feat(streamdock): LiveMix 키 15종과 노브 2종을 지원하는 V2 플러그인 1.0.0 추가`

## ZIP 전체 목록

```text
com.gomtwigim.streamdock.livemix.sdPlugin/
com.gomtwigim.streamdock.livemix.sdPlugin/en.json
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/all-mics/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/all-mics/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/all-mics/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/aux-channel/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/aux-channel/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/aux-channel/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-all/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-all/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-all/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-group/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-group/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-mute-group/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-send-step/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-send-step/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-send/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx-send/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/fx/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-all/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-all/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-all/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-group/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-group/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic-mute-group/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/mic/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-all/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-all/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-all/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-master/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-master/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group-master/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-group/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-param-dial/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-param-dial/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-param/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-param/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-window/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/plugin-window/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/status/icon.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/status/off.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/actions/status/on.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/category.svg
com.gomtwigim.streamdock.livemix.sdPlugin/imgs/plugin.png
com.gomtwigim.streamdock.livemix.sdPlugin/ko.json
com.gomtwigim.streamdock.livemix.sdPlugin/manifest.json
com.gomtwigim.streamdock.livemix.sdPlugin/plugin/index.js
com.gomtwigim.streamdock.livemix.sdPlugin/plugin/package.json
com.gomtwigim.streamdock.livemix.sdPlugin/plugin/ws-LICENSE.txt
com.gomtwigim.streamdock.livemix.sdPlugin/ui/inspector.css
com.gomtwigim.streamdock.livemix.sdPlugin/ui/inspector.html
com.gomtwigim.streamdock.livemix.sdPlugin/ui/inspector.js
com.gomtwigim.streamdock.livemix.sdPlugin/ui/plugin-params.js
com.gomtwigim.streamdock.livemix.sdPlugin/ui/strings.js
```
