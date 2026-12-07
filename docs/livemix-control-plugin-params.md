# LiveMix 외부 제어 — 플러그인 파라미터 (LiveMix 0.26.0 · 스트림덱 플러그인 1.8.0)

## 통신 약속 — 플러그인 파라미터 (NDJSON v1에 더하는 것, 기능 이름 `pluginParams`)

LiveMix와 스트림덱 플러그인 두 쪽이 이 약속을 똑같이 지킨다. 기존 명령·메시지·필드는 바꾸지 않는다(더하기만).

### 기능 알림
- helloAck의 capabilities 끝에 `"pluginParams"`를 더한다. 이것이 없는 LiveMix(0.25.1 이하)에는 플러그인이 아래 명령을 보내지 않는다.

### 대상 지정 `chain` · `slot` · `param` (아래 명령들이 같이 쓴다)
```json
"chain": { "kind": "channel" | "aux" | "fx" | "master", "id": "<uuid — master는 빼기>", "name": "<있으면: 같은 이름 연결용>" },
"slot":  { "id": "<uuid = PluginSlotState::slotId>", "name": "<있으면: 같은 이름 연결용>" },
"param": { "id": "<문자열 = 플러그인 파라미터 ID>", "name": "<있으면: 같은 이름 연결용>" }
```
- `kind`: channel = 마이크 채널, aux = 억스, fx = FX 채널, master = 마스터 체인(하나뿐이라 id 없음).
- 찾는 순서(LiveMix가 한다): chain은 id → 없으면(name이 왔을 때만) 같은 kind 안에서 이름이 정확히 같은 것이 **하나뿐**이면 그것. slot은 그 체인 안에서 id → 없으면(name이 왔을 때만) 실제로 불러온 플러그인 중 이름(`AudioPluginInstance::getName()`)이 같은 것이 하나뿐이면 그것. param은 아래 '목록에 넣는 파라미터' 안에서 id → 없으면(name이 왔을 때만) 이름이 같은 것이 하나뿐이면 그것. 둘 이상이면 못 찾은 것으로 친다(기존 채널 연결 규칙과 같다).
- 못 찾으면 오류 코드: 체인 = 기존 `CHANNEL_NOT_FOUND`(channel) · `AUX_NOT_FOUND`(aux) · `FX_NOT_FOUND`(fx), 플러그인 = 새 `PLUGIN_NOT_FOUND`(이 PC에 없어 불러오지 못한 칸도 여기), 파라미터 = 새 `PARAM_NOT_FOUND`. 둘 다 retryable 아님.
- 파라미터 ID = JUCE `HostedAudioProcessorParameter::getParameterID()`(VST3는 파라미터 번호, VST2는 순번 문자열).

### 목록에 넣는 파라미터
- 사용자가 DAW 자동화 목록에서 보는 파라미터만: 자동화할 수 없는 것, 플러그인이 숨김·읽기 전용으로 표시한 것(미터 등), 플러그인 자체의 바이패스 파라미터(`getBypassParameter()`), JUCE로 만든 VST3가 내놓는 미디 흉내 파라미터('MIDI CC 0|1' 같은 것)는 뺀다. 무엇으로 가려내는지는 JUCE 소스(`C:\Users\claude\JUCE`)의 VST3·VST2 호스팅 코드로 확인해서 정한다.
- 순서는 플러그인이 내놓은 순서 그대로.
- 글자 길이: name 64자, text 32자, label 16자에서 자른다(유니코드 글자 단위). 한 줄 64KB(`maxLineBytes`)를 넘지 않게.
- `steps`: 연속값이면 0, 단계가 정해진 값(JUCE `isDiscrete()`·`isBoolean()`)이면 값의 개수(2 이상). `value`는 0~1 정규화 값, `text`는 그 값에 대해 플러그인이 내주는 글자(`getCurrentValueAsText()`/`getText`), `label`은 단위(`getLabel()`, 없으면 빈 글자), `defaultValue`는 플러그인 기본값(0~1).
- 플러그인이 기본값을 알려 주지 않으면 `getPluginParam`과 `pluginParams`에서 `defaultValue` 키를 생략한다. VST2 등에서 받은 0은 기본값을 모르는 경우와 구별할 수 없어 생략하고, VST3의 0은 그대로 보낸다.

### 명령 (type "command", 기존 봉투·id·sessionId 규칙 그대로. ifRevision은 쓰지 않는다 — 보내면 기존처럼 검사)
1. `listPluginChains` args `{}` → result `{ "chains": [ { "kind", "id"(master 없음), "name", "plugins": [ { "slotId", "name", "index" } ] } ] }`
   - 순서: 마이크 채널(카드 순서) → 억스 → FX → 마스터. 마스터 name은 빈 글자 `""`(플러그인 쪽이 '마스터'로 표시).
   - plugins는 실제로 불러온 플러그인만, `index`는 LiveMix 체인에 보이는 번호(1부터, 불러오지 못한 칸도 번호를 차지).
2. `listPluginParams` args `{ "chain", "slot", "offset": 0 이상 정수, "limit": 1~100 }` → `{ "chain": {"kind","id"?,"name"}, "slot": {"id","name"}, "total": 정수, "offset": 정수, "params": [ { "id","name","value","text","steps","label" } ] }`
   - 돌려주는 chain·slot은 실제로 찾은 것(이름 연결로 찾았으면 지금의 id).
3. `getPluginParam` args `{ "chain","slot","param", "textFor"?: [0~1 숫자, 최대 64개] }` → `{ "chain","slot", "param": { "id","name","value","text","steps","label", "defaultValue"?: 0~1, "choices"?: [글자…], "texts"?: [글자…] } }`
   - `choices`: 2 ≤ steps ≤ 128일 때만, 단계 k(0부터)의 값 k/(steps−1)에 대한 글자들.
   - `texts`: textFor가 왔을 때 같은 순서로 각 값에 대한 글자. 빈 글자 `""`는 플러그인이 그 값의 글자를 알려 주지 못한다는 뜻이다(VST2: JUCE 호스트가 지금 값이 아닌 값은 플러그인에 물을 수 없다). VST3는 모든 값의 글자를 플러그인이 직접 낸다.
4. `setPluginParam` args `{ "chain","slot","param","value": 0~1 }` → `{ "value","text" }`
   - 단계 값은 가장 가까운 단계로 맞춘다. ack의 `changed` = 값이 실제로 바뀌었는가.
   - VST3는 바뀐 값을 다음 오디오 처리에서 플러그인 처리 쪽(세션에 저장되는 쪽)에 넣는다. 꺼져서 체인을 건너뛰는 마이크·억스면
     LiveMix가 그 체인을 소리 없는 블록으로 한 번만 돌려, 마이크를 켜기 전에 저장해도 바뀐 값이 남는다(`stepPluginParam`도 같다).
5. `stepPluginParam` args `{ "chain","slot","param","count": −20~20 정수(0 아님), "size"?: 0 초과 1 이하(연속값에서만, 없으면 0.01), "wrap"?: 참/거짓(단계 값에서만, 없으면 거짓) }` → `{ "value","text" }`
   - 단계 값: 지금 단계 번호 + count. wrap이면 끝을 넘을 때 반대쪽 끝부터 이어서(나머지 연산), 아니면 끝에서 멈춤.
   - 연속값: value + count × size를 0~1로 자름.
6. `watchPluginParams` args `{ "params": [ { "key": 1~64자 글자(목록 안에서 유일), "chain","slot","param" } ] (0~64개) }` → `{ "count": 개수 }`
   - 이 연결의 지켜보기 목록을 통째로 바꾼다. 빈 목록 = 지우기. 연결이 끊기면 사라진다.

### 새 서버 메시지 `pluginParams` (지켜보기 결과)
```json
{ "v": 1, "type": "pluginParams", "instanceId": "…", "sessionId": "…", "revision": 0,
  "values": [
    { "key": "…", "found": true, "value": 0.25, "text": "20 ms", "steps": 0, "label": "ms", "defaultValue": 0.5,
      "name": "Retune Speed", "plugin": "Auto-Tune Pro", "chainName": "보컬" },
    { "key": "…", "found": false, "code": "PLUGIN_NOT_FOUND" }
  ] }
```
- watchPluginParams의 ack 바로 뒤에 그 목록 전부를 한 번 보낸다(ack가 먼저).
- 그다음은 값이 바뀐 항목만: found·value·text·steps·label·name·plugin·chainName·code 중 하나라도 달라진 항목을, 기존 상태 알림 간격(helloAck `eventIntervalMs`)보다 자주 보내지 않게 모아서 보낸다. 바뀐 게 없으면 보내지 않는다.
- 값이 바뀌는 경로는 전부 잡는다: 스트림덱 명령, LiveMix 플러그인 화면에서 손잡이를 돌림, 플러그인 프리셋·세트 불러오기, 세션 열기·새 세션, 플러그인 추가·삭제·교체·순서 바꾸기, 채널·억스·FX 추가·삭제·이름 바꾸기.
- 지켜보기 자체는 세션을 바꾸지 않는다(revision·dirty 그대로).
- `chainName`: 마스터는 빈 글자.

### 동작 규칙
- 값 바꾸기(set·step)는 LiveMix 플러그인 화면에서 손잡이를 돌린 것과 같은 경로를 탄다: 오디오 처리에 실제로 반영되고, 열려 있는 플러그인 화면이 따라 바뀌고, 세션 변경 표시(제목 `*`)와 종료 때 저장이 손잡이를 돌렸을 때와 같다.
- LiveMix가 세션을 적용하는 중이면(기존 플러그인 그룹 화면 명령이 `SERVER_BUSY`를 내는 그 조건) 플러그인 파라미터 명령도 `SERVER_BUSY`.
- 마이크가 꺼져 있거나 플러그인이 플러그인 그룹으로 꺼져 있어도(바이패스) 값은 바뀐다 — 플러그인 화면에서 손잡이를 돌릴 수 있는 것과 같다.
- LiveMix 화면(상태 줄 등)에는 아무것도 띄우지 않는다.
