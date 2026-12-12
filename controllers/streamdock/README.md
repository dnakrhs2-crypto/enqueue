# LiveMix Stream Dock

Windows 10 이상에서 같은 PC의 LiveMix를 제어한다. 대상은 [MiraBox Stream Dock V2](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-SDK/main/SDNodeJsSDKV2/com.mirabox.streamdock.demo.sdPlugin/readme.md) 3.10.188.226 이상과 이 실행 방식을 지원하는 OEM 프로그램이다. 키 15종과 노브 2종을 제공한다. OEM별 실제 지원 여부는 해당 프로그램에서 확인해야 한다.

## 빌드와 시험

저장소의 `controllers/streamdock/`에서 실행한다. 이 패키지의 npm 의존성만 설치하면 된다. `streamdeck/`은 소스와 이미 생성된 그림·번역·설정 칸, 시험 자료를 읽는 데 쓴다.

```powershell
npm.cmd ci
npm.cmd run build
npm.cmd test
npm.cmd run validate
npm.cmd run pack
```

- `build`는 타입을 검사하고 `build/com.gomtwigim.streamdock.livemix.sdPlugin/`을 만든다.
- `test`는 [Node 20.8.1 Windows x64 ZIP](https://nodejs.org/en/blog/release/v20.8.1)의 해시와 `node.exe`의 해시를 확인한다. 처음 실행할 때 `.runtime/`에 내려받고 이후 같은 실행 파일을 쓴다. 시험 프로세스와 배포용 번들이 모두 이 판으로 실행된다.
- 가짜 호스트와 가짜 LiveMix는 루프백 임시 포트를 쓴다. 시험용 `APPDATA`, `TEMP`, `TMP`는 매번 만드는 `.test-*` 아래에 두고 시험이 끝나면 지운다. 실사용 앱과 설치 프로그램은 실행하지 않는다.
- `validate`는 원본 17종과 컨트롤러·상태를 대조하고 그림, 설정 칸, 실행 파일, 판 표기, ZIP 구조와 파일 내용을 검사한다. 첫 포장 전에는 메모리에서 ZIP을 만들고 기존 배포 파일이 있으면 그것도 검사한다. 코드를 바꿔 기존 ZIP과 달라진 경우 `pack`으로 다시 만들 수 있다.
- `pack`은 `dist/com.gomtwigim.streamdock.livemix.sdPlugin`을 만들고 다시 열어 확인한다. ZIP 안에는 같은 이름의 폴더 하나만 있다. Node 실행 파일은 포함하지 않는다.

## 연결 방식

`scripts/build.mjs`는 `streamdeck/src/plugin.ts`를 진입점으로 삼고 `@elgato/streamdeck`을 `src/dock.ts`로 연결한다. 기존 액션과 LiveMix 연결·명령 대기열·파라미터 감시 코드를 함께 묶는다. 번들 안의 hello에서만 클라이언트를 `LiveMix Stream Dock`과 이 패키지의 판으로 바꾼다. 치환 대상이 한 곳이 아니면 빌드를 중단한다.

[공식 폴더 규칙](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-Builder/main/skills/streamdock-plugin-builder/references/architecture.md)에 맞춰 액션 UUID는 `com.gomtwigim.streamdock.livemix.<기존 액션 이름>`이다. 설정 칸은 마지막 이름으로 종류를 고른다. 설정 칸 파일 5개는 원본과 바이트 단위로 같다.

[Stream Dock 이벤트 규격](https://raw.githubusercontent.com/MiraboxSpace/StreamDock-Plugin-Builder/main/skills/streamdock-plugin-builder/references/events.md)에 맞춰 키 SVG를 URL 인코딩한다. 노브는 `src/images.ts`가 원래 다이얼 레이아웃 두 개를 읽어 이름은 위쪽 제목에, 값·모드·막대·상태는 SVG에 표시한다. 회전은 50 ms 동안 합산한다. 플러그인 값은 한 명령에 최대 ±20단계이고 FX 보내기는 대기 중 회전량의 절댓값 합계가 50을 넘으면 기존 동작대로 입력 지연을 표시한다. 회전 없이 600 ms 안에 뗀 누름만 설정에 따라 프리/포스트 전환이나 기본값 복원으로 이어진다.

시험 내역과 기기에서 확인할 사항은 [검증 보고서](VALIDATION.md)에 정리했다.
