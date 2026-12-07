import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { resolve } from "node:path";
import { runInNewContext } from "node:vm";
import { setTimeout as delay } from "node:timers/promises";
import { pluginRoot } from "./helpers.mjs";

// Minimal DOM surface for executing the shipped PI; text setters are safe sinks.
class Element {
  value = ""; checked = false; disabled = false; hidden = false; lang = ""; textContent = ""; title = ""; className = "";
  children: Element[] = []; listeners = new Map<string, () => void>();
  get options(): Element[] { return this.children; }
  set innerHTML(_: string) { throw new Error("Names must never use innerHTML"); }
  addEventListener(name: string, handler: () => void): void { this.listeners.set(name, handler); }
  append(child: Element): void { this.children.push(child); }
  replaceChildren(): void { this.children = []; }
}
class Socket {
  static OPEN = 1;
  static current: Socket;
  readyState = 1; sent: Record<string, any>[] = [];
  onopen = (): void => {}; onmessage = (_: { data: string }): void => {}; onclose = (): void => {};
  constructor(readonly url: string) { Socket.current = this; }
  send(value: string): void { this.sent.push(JSON.parse(value)); }
  close(): void { this.onclose(); }
  receive(value: unknown): void { this.onmessage({ data: JSON.stringify(value) }); }
}

for (const dial of [false, true]) test(`parameter ${dial ? "dial" : "key"} PI groups locations, filters without losing selection and refreshes the selected plugin`, async () => {
  const [html, strings, controls, script] = await Promise.all(["inspector.html", "strings.js", "plugin-params.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  const elements = Object.fromEntries([...html!.matchAll(/id="([^"]+)"/g)].map(m => [m[1]!, new Element()]));
  const get = (id: string) => elements[id]!;
  const window: Record<string, any> = { addEventListener() {} };
  const environment = { window, WebSocket: Socket, setTimeout, clearTimeout,
    document: { documentElement: new Element(), getElementById: get, createElement: () => new Element() } };
  for (const source of [strings!, controls!, script!]) runInNewContext(source, environment);
  const language = dial ? "ko" : "en", t = window.LiveMixStrings[language];
  window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }),
    JSON.stringify({ context: "context", action: "com.gomtwigim.livemix.plugin-param" + (dial ? "-dial" : ""), payload: { settings: {} } }));
  const socket = Socket.current; socket.onopen();
  const send = (payload: object) => socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { context: "context", ...payload } });
  const last = (op: string) => socket.sent.filter(m => m.payload?.op === op).at(-1)!.payload;
  const saved = () => socket.sent.filter(m => m.event === "setSettings").at(-1)!.payload;
  function change(id: string, value: string, event = "change") { get(id).value = value; get(id).listeners.get(event)!(); }
  const chains = [{ kind: "channel", id: "11111111a", name: "Lead", plugins: [{ slotId: "slot", name: "Tuner", index: 2 }] },
    { kind: "channel", id: "22222222b", name: "Lead", plugins: [] }, { kind: "aux", id: "aux", name: "Bus", plugins: [] },
    { kind: "fx", id: "fx", name: "FX", plugins: [] }, { kind: "master", name: "", plugins: [] }];
  const live = { op: "options", requestId: "pi1", sequence: 1, chainListVersion: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 1, message: t.connected, chains };
  send(live);
  assert.deepEqual(get("chain").children.map(el => Reflect.get(el, "label") ?? el.textContent), [t.chooseChain, t.micGroup, t.auxGroup, t.fxGroup, t.master]);
  assert.deepEqual(get("chain").children[1]!.children.map(el => el.textContent), ["Lead · 11111111", "Lead · 22222222"]);
  change("chain", "master"); assert.equal(get("plugin").options[0]!.textContent, t.noPlugins); assert.equal(get("plugin").options[0]!.disabled, true);
  change("chain", "channel/11111111a"); assert.equal(get("plugin").options[1]!.textContent, "2. Tuner");
  assert.equal(get("chain").title, "Lead · 11111111");   // a name cut at the arrow is whole in the tooltip
  change("plugin", "slot"); assert.equal(get("plugin").title, "2. Tuner");
  const list = last("getParams"); assert.deepEqual(list.chain, { kind: "channel", id: "11111111a", name: "Lead" }); assert.deepEqual(list.slot, { id: "slot", name: "Tuner" });
  const speed = { id: "r", name: "Retune <&>", text: "20 ms", steps: 0, value: 0.2, label: "ms" };
  const params = [speed, { id: "s", name: "Scale", text: "Major", steps: 3, value: 0, label: "" },
    { id: "g", name: "Gain", text: "27.0062809", steps: 0, value: 0.5, label: "dB" },   // G-ProQ4 sends bare numbers with seven decimals
    ...Array.from({ length: 100 }, (_, i) => ({ ...speed, id: String(i), name: "Control " + i }))];
  send({ op: "params", requestId: list.requestId, params });
  assert.equal(get("search-row").hidden, false); assert.equal(get("param").options[1]!.textContent, "Retune <&> · 20 ms");
  assert.equal(get("param").options[3]!.textContent, "Gain · 27.01");
  change("param", "r"); change("search", " CONTROL 99 ", "input");   // spaces around the search text are ignored
  assert.deepEqual(get("param").children.map(el => el.value), ["r", "99"]); assert.equal(get("param").value, "r");
  assert.equal(get("param").title, "Retune <&> · 20 ms");
  send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: { ...speed, defaultValue: 0.5 } });
  assert.equal(get("step-row").hidden, false); assert.deepEqual(get("step").options.map(el => el.value), dial ? ["1", "5"] : ["1", "5", "10"]);
  assert.equal(get("mode-row").hidden, dial); assert.equal(get("title-row").hidden, dial); assert.equal(get("press-row").hidden, !dial);
  if (dial) {
    assert.equal(get("note").textContent, t.paramDialNote);
    assert.deepEqual(get("press").options.map(el => [el.value, el.textContent]), [["none", t.pressNone], ["default", t.pressDefault]]);
    change("press", "default"); assert.equal(saved().pressMode, "default");
  } else {
    assert.deepEqual(get("mode").options.map(el => el.value), ["set", "up", "down"]);
    change("mode", "set"); send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: { ...speed, defaultValue: 0.5, texts: ["20 ms"] } });
    assert.equal(get("value-row").hidden, false); assert.equal(get("step-row").hidden, true);
    assert.equal(get("value-range").value, "200"); assert.equal(get("value-text").textContent, "20 ms");
    const before = socket.sent.length;
    change("value-range", "300", "input"); change("value-range", "410", "input");
    assert.equal(socket.sent.slice(before).some(m => m.payload?.op === "getParamDetail"), false);
    // While the slider moves the last text stays, dimmed, until the plugin names the new value.
    assert.equal(get("value-text").textContent, "20 ms"); assert.equal(get("value-text").className, "pending");
    await delay(180);
    assert.equal(socket.sent.slice(before).filter(m => m.payload?.op === "getParamDetail").length, 1);
    const preview = last("getParamDetail"); assert.deepEqual(preview.textFor, [0.41]);
    send({ op: "paramDetail", requestId: preview.requestId, param: { ...speed, texts: ["41 ms"] } }); assert.equal(saved().valueText, "41 ms");
    assert.equal(get("value-text").textContent, "41 ms"); assert.equal(get("value-text").className, "");
    get("use-current").listeners.get("click")!();
    const current = last("getParamDetail"); assert.equal(current.textFor, undefined);
    send({ op: "paramDetail", requestId: current.requestId, param: { ...speed, value: 0.6, text: "60 ms" } });
    assert.equal(saved().value, 0.6); assert.equal(saved().valueText, "60 ms");
    // A value the plugin cannot name (VST2: LiveMix sends "") reads as a percentage, like the key's badge.
    change("value-range", "750", "input"); await delay(180);
    send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: { ...speed, value: 0.6, text: "60 ms", texts: [""] } });
    assert.equal(saved().valueText, ""); assert.equal(get("value-text").textContent, "75%"); assert.equal(get("value-text").className, "");
    get("use-current").listeners.get("click")!();
    send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: { ...speed, value: 0.6, text: "60 ms" } });
    // Re-reading the lists (the PI reopened, a slot added) previews the target again: a VST2's "" keeps the text Use current value read.
    const sets = socket.sent.filter(m => m.event === "setSettings").length;
    send({ ...live, sequence: 2, chainListVersion: 2 });
    send({ op: "params", requestId: last("getParams").requestId, params });
    const again = last("getParamDetail"); assert.deepEqual(again.textFor, [0.6]);
    send({ op: "paramDetail", requestId: again.requestId, param: { ...speed, value: 0.6, text: "60 ms", texts: [""] } });
    assert.equal(socket.sent.filter(m => m.event === "setSettings").length, sets); assert.equal(get("value-text").textContent, "60 ms");
  }
  change("search", "", "input"); change("param", "s");
  const scale = { ...params[1], defaultValue: 0.5, choices: ["Major", "Minor", "Chromatic"], texts: ["Major"] };
  send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: scale });
  assert.equal(get("step-row").hidden, true);
  if (!dial) {
    assert.equal(get("mode").options.at(-1)!.value, "next"); assert.equal(get("value-choices").hidden, false);
    change("value-choices", "1"); assert.equal(saved().value, 0.5); assert.equal(saved().valueText, "Minor");
  } else {
    assert.equal(get("press").options[1]!.disabled, false);
    // LiveMix sends no default for a VST2 without VSTXML: reset cannot be chosen and a saved reset turns off.
    change("param", "g"); send({ op: "paramDetail", requestId: last("getParamDetail").requestId, param: params[2] });
    assert.equal(get("press").options[1]!.disabled, true); assert.equal(saved().pressMode, "none");
  }
  send({ ...live, sequence: 3, chainListVersion: 3, revision: 2 });
  const refreshed = last("getParams"); assert.notEqual(refreshed.requestId, list.requestId);
  send({ op: "params", requestId: refreshed.requestId, params: params.slice(0, 2) });
  assert.equal(get("search-row").hidden, true);
  // Stream Deck does not echo the PI's own setSettings back to it: the rows re-match on the change itself.
  get("fallback").checked = false; get("fallback").listeners.get("change")!();
  assert.deepEqual(last("getParams").slot, { id: "slot" }); assert.deepEqual(last("getParams").chain, { kind: "channel", id: "11111111a" });
  socket.receive({ event: "didReceiveSettings", context: "pi", payload: { settings: saved() } });
  send({ ...live, sequence: 4, connection: "disconnected", message: t.offlineHelp });
  for (const id of ["chain", "plugin", "param"]) assert.equal(get(id).disabled, true);
  // LiveMix closed: the rows keep showing what the key is set to.
  assert.deepEqual(["chain", "plugin", "param"].map(id => get(id).options[0]!.textContent), ["Lead", "Tuner", dial ? "Gain" : "Scale"]);
  assert.equal(get("status").textContent, t.offlineHelp); if (!dial) assert.equal(get("value-text").textContent, "Minor");
});


for (const language of ["ko", "en"] as const) test(`aux ${language} PI: localized row, channel list, saved selection and offline clearing`, async () => {
  const [strings, script] = await Promise.all(["strings.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  const fields = ["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"];
  const elements = Object.fromEntries([...fields.flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"].map(id => [id, new Element()]));
  const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
  const window: Record<string, any> = { addEventListener() {} }, environment = { window, document, WebSocket: Socket };
  runInNewContext(strings!, environment); runInNewContext(script!, environment);
  window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }),
    JSON.stringify({ context: "key", action: "com.gomtwigim.livemix.aux", payload: { settings: {} } }));
  const socket = Socket.current; socket.onopen(); const locale = window.LiveMixStrings[language];
  assert.deepEqual(fields.filter(id => !elements[`${id}-row`]!.hidden), ["aux", "mode", "fallback", "title"]);
  assert.equal(elements["aux-label"]!.textContent, locale.auxChannel);
  assert.equal(elements.aux!.children[0]!.textContent, locale.chooseAux); assert.equal(elements.aux!.disabled, true);
  assert.deepEqual(elements.mode!.children.map(e => [e.value, e.textContent]), [["toggle", locale.toggle], ["on", locale.on], ["off", locale.off]]);
  const name = "억스 <&>", auxes = [{ id: "66666666666646668666666666666666", name }, { id: "77777777777747778777777777777777", name }];
  const live = { op: "options", context: "key", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 1,
    message: locale.connected, auxes };
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: live });
  assert.equal(elements.aux!.disabled, false);
  assert.deepEqual(elements.aux!.children.map(e => e.textContent), [locale.chooseAux, name + " · 66666666", name + " · 77777777"]);
  elements.aux!.value = auxes[1]!.id; elements.aux!.listeners.get("change")!();
  assert.deepEqual(socket.sent.at(-1)!.payload, { settingsVersion: 1, auxId: auxes[1]!.id, auxName: name });
  elements.mode!.value = "off"; elements.mode!.listeners.get("change")!();
  elements.fallback!.checked = false; elements.fallback!.listeners.get("change")!();
  elements["short-title"]!.value = "Monitor <&>"; elements["short-title"]!.listeners.get("input")!();
  const saved = { settingsVersion: 1, auxId: auxes[1]!.id, auxName: name, mode: "off", nameFallback: false, shortTitle: "Monitor <&>" };
  assert.deepEqual(socket.sent.at(-1)!.payload, saved);
  socket.receive({ event: "didReceiveSettings", context: "pi", payload: { settings: saved } });
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 2, connection: "disconnected", message: locale.offlineHelp } });
  assert.equal(elements.aux!.disabled, true); assert.equal(elements.aux!.value, saved.auxId);
  assert.deepEqual(elements.aux!.children.map(e => [e.value, e.textContent]), [[saved.auxId, saved.auxName]]);
  assert.equal(elements.mode!.value, "off"); assert.equal(elements.fallback!.checked, false); assert.equal(elements["short-title"]!.value, saved.shortTitle);
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 3 } });
  assert.equal(elements.aux!.disabled, false); assert.equal(elements.aux!.children.length, 2);
  socket.close(); assert.equal(elements.aux!.disabled, true);
  assert.deepEqual(elements.aux!.children.map(e => [e.value, e.textContent]), [[saved.auxId, saved.auxName]]);
});

for (const language of ["ko", "en"] as const) test(`plugin-window ${language} PI: all-mics first, union/counts, per-mic groups, modes and fallback visibility`, async () => {
  const [strings, script] = await Promise.all(["strings.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  const fields = ["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"];
  const elements = Object.fromEntries([...fields.flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"].map(id => [id, new Element()]));
  const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
  const window: Record<string, any> = { addEventListener() {} }, environment = { window, document, WebSocket: Socket };
  runInNewContext(strings!, environment); runInNewContext(script!, environment);
  window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }),
    JSON.stringify({ context: "key", action: "com.gomtwigim.livemix.plugin-window", payload: { settings: {} } }));
  const socket = Socket.current; socket.onopen(); const locale = window.LiveMixStrings[language];
  assert.deepEqual(fields.filter(id => !elements[`${id}-row`]!.hidden), ["channel", "group", "mode", "title"]);
  assert.equal(elements.channel!.children[0]!.textContent, locale.allMicsShort); assert.equal(elements.channel!.value, "all");
  assert.equal(elements.group!.value, "1"); assert.equal(elements.mode!.value, "toggle");
  assert.equal(elements.channel!.disabled, true); assert.equal(elements.group!.disabled, true);
  assert.deepEqual(elements.mode!.children.map(e => [e.value, e.textContent]), [["toggle", locale.windowToggle], ["open", locale.windowOpen], ["close", locale.windowClose]]);
  assert.equal(elements.note!.textContent, locale.groupNote);
  const live = { op: "options", context: "key", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 1,
    message: locale.connected, channels: [{ id: "a", name: "A <&>", groupIndices: [1, 5] }, { id: "b", name: "B", groupIndices: [1, 2] }, { id: "c", name: "C", groupIndices: [] }], groupIndices: [] };
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: live });
  assert.equal(elements.channel!.disabled, false);
  assert.deepEqual(elements.channel!.children.map(e => e.value), ["all", "a", "b", "c"]);
  assert.deepEqual(elements.group!.children.map(e => e.value), ["1", "2", "5"]);
  assert.deepEqual(elements.group!.children.map(e => e.textContent), language === "ko"
    ? ["그룹 1 · 마이크 2개", "그룹 2 · 마이크 1개", "그룹 5 · 마이크 1개"] : ["Group 1 · 2 mics", "Group 2 · 1 mic", "Group 5 · 1 mic"]);
  elements.channel!.value = "b"; elements.channel!.listeners.get("change")!();
  assert.deepEqual(socket.sent.at(-1)!.payload, { settingsVersion: 1, channelId: "b", channelName: "B", windowTarget: "mic" });
  assert.equal(elements["fallback-row"]!.hidden, false); assert.equal(elements.channel!.children[0]!.value, "all");
  assert.deepEqual(elements.group!.children.map(e => e.textContent), [locale.group + " 1", locale.group + " 2"]);
  elements.group!.value = "2"; elements.group!.listeners.get("change")!();
  elements.mode!.value = "open"; elements.mode!.listeners.get("change")!();
  elements.fallback!.checked = false; elements.fallback!.listeners.get("change")!();
  elements["short-title"]!.value = "방송 <&>"; elements["short-title"]!.listeners.get("input")!();
  const saved = { settingsVersion: 1, channelId: "b", channelName: "B", windowTarget: "mic", groupIndex: 2, mode: "open", nameFallback: false, shortTitle: "방송 <&>" };
  assert.deepEqual(socket.sent.at(-1)!.payload, saved);
  elements.channel!.value = "all"; elements.channel!.listeners.get("change")!();
  assert.deepEqual(socket.sent.at(-1)!.payload, { ...saved, windowTarget: "all" });
  assert.equal(elements["fallback-row"]!.hidden, true); assert.equal(elements.group!.value, "2");
  assert.deepEqual(elements.group!.children.map(e => e.value), ["1", "2", "5"]);
  assert.equal(elements.note!.textContent, locale.groupNote);
  socket.receive({ event: "didReceiveSettings", context: "pi", payload: { settings: saved } });
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 2, channels: [live.channels[0]], groupIndices: [] } });
  assert.equal(elements.channel!.children[0]!.textContent, locale.allMicsShort); assert.equal(elements.channel!.value, "b");
  assert.equal(elements.channel!.children[1]!.textContent, "B"); assert.equal(elements.group!.children[0]!.disabled, true);
  assert.equal(elements["fallback-row"]!.hidden, false);
  socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 3, isInMultiAction: true, message: locale.emptyGroup } });
  assert.equal(elements.note!.textContent, locale.groupNote + "\n" + locale.multiActionNote); assert.equal(elements.status!.textContent, locale.emptyGroup);
  socket.close(); assert.equal(elements.channel!.disabled, true); assert.equal(elements.channel!.value, "b");
  assert.equal(elements.channel!.children[0]!.textContent, locale.allMicsShort); assert.equal(elements.group!.value, "2");
  assert.equal(elements.group!.children[0]!.textContent, locale.group + " 2"); assert.equal(elements.mode!.value, "open");
  elements.mode!.value = "close"; elements.mode!.listeners.get("change")!(); assert.equal(socket.sent.at(-1)!.payload.mode, "close");
});
test("multi-action PI appends the exact ko/en note for all twelve keys and preserves existing notes across updates/offline", async () => {
  const [strings, script] = await Promise.all(["strings.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  const notes = {
    ko: "다중 동작에서는 키 그림과 상태 표시가 없습니다. 위 ‘동작’ 설정이 그대로 실행됩니다.",
    en: "In a multi-action there is no key artwork or state. The Mode above is what runs."
  };
  for (const language of ["ko", "en"] as const) for (const kind of ["mic", "fx", "aux", "all-mics", "mic-mute-group", "fx-mute-group", "mic-mute-all", "fx-mute-all", "plugin-group", "plugin-group-all", "fx-send-step", "status"]) {
    const fields = ["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"];
    const elements = Object.fromEntries([...fields.flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"].map(id => [id, new Element()]));
    const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
    const window: Record<string, any> = { addEventListener() {} }, environment = { window, document, WebSocket: Socket };
    runInNewContext(strings!, environment); runInNewContext(script!, environment);
    const settings = { mode: kind === "fx-send-step" ? "down" : "off", groupIndex: 1 };
    window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }),
      JSON.stringify({ context: "key", action: `com.gomtwigim.livemix.${kind}`, payload: { settings } }));
    const socket = Socket.current; socket.onopen();
    const offlineNote = elements.note!.textContent;
    const dto = { op: "options", context: "key", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 1,
      language, message: window.LiveMixStrings[language].connected, isInMultiAction: false, muteGroupCounts: { mic: 2, fx: 1 } };
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: dto });
    const regularNote = elements.note!.textContent, mode = elements.mode!.value;
    assert.ok(!regularNote.includes(notes[language]));
    const expected = [regularNote, notes[language]].filter(Boolean).join("\n");
    for (const sequence of [2, 3]) {
      socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...dto, sequence, isInMultiAction: true } });
      assert.equal(elements.note!.textContent, expected); assert.equal(elements.note!.hidden, false);
      assert.equal(elements.status!.textContent, dto.message); assert.equal(elements.mode!.value, mode);
    }
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...dto, sequence: 2 } });
    assert.equal(elements.note!.textContent, expected, "A stale DTO cannot remove the note");
    socket.receive({ event: "didReceiveSettings", context: "pi", payload: { settings } });
    assert.equal(elements.note!.textContent, expected);
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...dto, sequence: 4, isInMultiAction: true,
      connection: "disconnected", message: window.LiveMixStrings[language].offlineHelp } });
    assert.equal(elements.note!.textContent, [offlineNote, notes[language]].filter(Boolean).join("\n"));
    socket.close();
    assert.equal(elements.note!.textContent, [offlineNote, notes[language]].filter(Boolean).join("\n"));
    assert.equal(elements.note!.hidden, false);
    assert.equal(socket.sent.filter(m => m.event === "setSettings").length, 0);
  }
});

test("shipped PI script: text-only names, offline preservation, auto-save, stale-response rejection and ko/en", async () => {
  const [strings, script, html] = await Promise.all(["strings.js", "inspector.js", "inspector.html"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  assert.ok(!html!.includes("https://"));
  for (const language of ["ko", "en", "fr"]) {
    const ids = [...["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"].flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"];
    const elements = Object.fromEntries(ids.map(id => [id, new Element()])); elements.mode!.append(new Element());
    const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
    const window: Record<string, any> = { addEventListener() {} };
    const environment = { window, document, WebSocket: Socket };
    runInNewContext(strings!, environment); runInNewContext(script!, environment);
    const channelId = "11111111111141118111111111111111", name = '<script>alert("곰")</script> & <img>';
    window.connectElgatoStreamDeckSocket(1234, "pi-key-a", "registerPropertyInspector", JSON.stringify({ application: { language } }), JSON.stringify({ context: "key-a", action: "com.gomtwigim.livemix.mic", payload: { settings: { channelId, channelName: name, mode: "off" } } }));
    const socket = Socket.current; socket.onopen();
    assert.equal(elements.channel!.disabled, true); assert.equal(elements.channel!.children[0]?.textContent, name);
    assert.equal(document.documentElement.lang, language === "ko" ? "ko" : "en");
    const reply = { op: "options", context: "key-a", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "a", sessionId: "b", revision: 1, message: "Connected", channels: [{ id: channelId, name }, { id: "second", name }] };
    socket.receive({ event: "sendToPropertyInspector", context: "pi-key-a", payload: reply });
    assert.equal(elements.channel!.disabled, false); assert.equal(elements.channel!.value, channelId);
    assert.equal(elements.channel!.children[0]?.textContent, name + " · " + channelId.slice(0, 8));
    elements.mode!.value = "on"; elements.mode!.listeners.get("change")!();
    const saved = socket.sent.at(-1)!; assert.equal(saved.event, "setSettings"); assert.equal(saved.payload.settingsVersion, 1); assert.equal(saved.payload.channelId, channelId);
    const count = socket.sent.length;
    socket.receive({ event: "didReceiveSettings", context: "pi-key-a", payload: { settings: saved.payload } }); assert.equal(socket.sent.length, count);
    socket.receive({ event: "sendToPropertyInspector", context: "pi-key-a", payload: { ...reply, sequence: 0, message: "STALE" } });
    assert.equal(elements.status!.textContent, "Connected");
    socket.receive({ event: "sendToPropertyInspector", context: "pi-key-a", payload: { ...reply, sequence: 2, connection: "disabled", channels: undefined, message: "Disabled" } });
    assert.equal(elements.channel!.disabled, true); assert.equal(elements.channel!.value, channelId); assert.equal(elements.mode!.value, "on");
    elements.mode!.value = "off"; elements.mode!.listeners.get("change")!(); assert.equal(socket.sent.at(-1)!.payload.mode, "off");
  }
});

test("shipped PI views expose only relevant fields, localized modes/notes and instant offline-safe settings", async () => {
  const [strings, script] = await Promise.all(["strings.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  for (const language of ["ko", "en"]) for (const kind of ["mic", "fx", "aux", "all-mics", "mic-mute-group", "fx-mute-group", "mic-mute-all", "fx-mute-all", "plugin-group", "plugin-group-all", "plugin-group-master", "fx-send", "fx-send-step", "status"]) {
    const fields = ["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"];
    const elements = Object.fromEntries([...fields.flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"].map(id => [id, new Element()]));
    const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
    const window: Record<string, any> = { addEventListener() {} }, environment = { window, document, WebSocket: Socket };
    runInNewContext(strings!, environment); runInNewContext(script!, environment);
    const settings = { channelId: "channel", channelName: "진행 <&>", fxId: "fx", fxName: "리버브 <&>", auxId: "aux", auxName: "억스 <&>", groupIndex: 2, nameFallback: true };
    window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }), JSON.stringify({ context: "key", action: `com.gomtwigim.livemix.${kind}`, payload: { settings } }));
    const socket = Socket.current; socket.onopen(); const locale = window.LiveMixStrings[language];
    const expected: Record<string, string[]> = {
      mic: ["channel", "mode", "fallback", "title"], fx: ["fx", "mode", "fallback", "title"], aux: ["aux", "mode", "fallback", "title"], "all-mics": ["mode", "title"],
      "mic-mute-group": ["mode", "title"], "fx-mute-group": ["mode", "title"],
      "mic-mute-all": ["mode", "title"], "fx-mute-all": ["mode", "title"],
      "plugin-group": ["channel", "group", "mode", "fallback", "title"],
      "plugin-group-all": ["group", "mode", "title"],
      "plugin-group-master": ["group", "mode", "title"],
      "fx-send": ["channel", "fx", "step", "press", "fallback"],
      "fx-send-step": ["channel", "fx", "mode", "step", "fallback"], status: ["display"] };
    assert.deepEqual(fields.filter(id => !elements[`${id}-row`]!.hidden), expected[kind], kind);
    for (const id of fields) assert.ok(elements[`${id}-label`]!.textContent);
    if (kind === "all-mics") assert.deepEqual(elements.mode!.children.map(c => c.textContent), [locale.toggle, locale.setAllOn, locale.setAllOff]);
    if (["mic", "fx", "aux", "plugin-group-all"].includes(kind)) assert.deepEqual(elements.mode!.children.map(c => c.textContent), [locale.toggle, locale.on, locale.off]);
    if (kind === "fx") { assert.equal(elements.note!.hidden, true); assert.equal(elements.fx!.value, settings.fxId); }
    if (kind === "aux") { assert.equal(elements.note!.hidden, true); assert.equal(elements.aux!.value, settings.auxId); }
    if (kind.endsWith("mute-group") || kind.endsWith("mute-all")) assert.deepEqual(elements.mode!.children.map(c => c.textContent), [locale.toggle, locale.mute, locale.unmute]);
    if (kind.endsWith("mute-all")) assert.equal(elements.note!.hidden, true);
    if (kind === "fx-send") assert.deepEqual(elements.step!.children.map(c => c.value), ["1", "5"]);
    if (kind === "fx-send-step") {
      assert.deepEqual(elements.mode!.children.map(c => c.value), ["up", "down", "set"]);
      assert.deepEqual(elements.mode!.children.map(c => c.textContent), language === "ko" ? ["올리기", "내리기", "값으로 설정"] : ["Increase", "Decrease", "Set value"]);
      assert.deepEqual(elements.step!.children.map(c => c.textContent), ["1%", "5%", "10%"]);
      assert.equal(elements.mode!.value, "up"); assert.equal(elements.step!.value, "5"); assert.equal(elements.target!.value, "50");
    }
    const live = { op: "options", context: "key", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 2,
      message: locale.connected, channels: [{ id: "channel", name: settings.channelName, groupIndices: [1, 2] }],
      fx: [{ id: "fx", name: settings.fxName }, { id: "fx2", name: settings.fxName }], groupIndices: [1, 2], muteGroupCounts: { mic: 2, fx: 1 } };
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: live });
    assert.equal(elements.fx!.children[0]!.textContent, settings.fxName + " · fx");
    assert.deepEqual(elements.group!.children.map(c => c.value), ["1", "2"]);
    if (kind.endsWith("mute-group")) assert.equal(elements.note!.textContent, locale.membershipNote + "\n" + locale.targets.replace("{count}", kind.startsWith("mic") ? "2" : "1"));
    if (kind.endsWith("mute-all")) { assert.equal(elements.note!.textContent, ""); assert.equal(elements.note!.hidden, true); }
    if (kind === "plugin-group") assert.equal(elements.note!.textContent, locale.groupNote);
    if (kind === "plugin-group-master") assert.equal(elements.note!.textContent, locale.groupMasterNote);
    if (kind === "plugin-group-all") assert.equal(elements.note!.textContent, locale.groupAllNote + "\n" + locale.groupNote);
    if (kind === "fx-send") assert.equal(elements.note!.textContent, locale.dialNote);
    socket.receive({ event: "sendToPropertyInspector", context: "wrong", payload: { ...live, sequence: 2, message: "WRONG" } });
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, revision: 1, sequence: 2, message: "STALE" } });
    assert.equal(elements.status!.textContent, locale.connected);
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 2, channels: [{ ...live.channels[0], groupIndices: [1] }], groupIndices: [1] } });
    assert.ok(elements.group!.children[0]!.textContent.includes(locale.missingGroup)); assert.equal(elements.group!.value, "2");
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 3, connection: "disabled", message: locale.disabledHelp } });
    for (const id of ["channel", "fx", "group"]) assert.equal(elements[id]!.disabled, true);
    assert.equal(elements.fx!.value, settings.fxId); assert.equal(elements.channel!.value, settings.channelId);
    const control = kind === "fx-send" ? "step" : kind === "status" ? "display" : "mode";
    elements[control]!.value = control === "step" ? "5" : control === "display" ? "audio" : kind === "fx-send-step" ? "set" : kind.endsWith("mute-group") || kind.endsWith("mute-all") ? "mute" : "on";
    elements[control]!.listeners.get("change")!();
    const saved = socket.sent.at(-1)!;
    assert.equal(saved.event, "setSettings"); assert.equal(saved.payload.channelId, settings.channelId); assert.equal(saved.payload.fxId, settings.fxId);
    assert.equal(saved.payload[control === "step" ? "stepPercent" : control], control === "step" ? 5 : elements[control]!.value);
    const count = socket.sent.length; socket.receive({ event: "didReceiveSettings", context: "pi", payload: { settings: saved.payload } }); assert.equal(socket.sent.length, count);
    if (kind.endsWith("mute-all")) {
      assert.equal(elements.mode!.value, "mute");
      elements.mode!.value = "unmute"; elements.mode!.listeners.get("change")!(); assert.equal(socket.sent.at(-1)!.payload.mode, "unmute");
      elements["short-title"]!.value = "방송 <&>"; elements["short-title"]!.listeners.get("input")!();
      assert.equal(socket.sent.at(-1)!.payload.shortTitle, "방송 <&>");
      assert.deepEqual(fields.filter(id => !elements[`${id}-row`]!.hidden), ["mode", "title"]);
    }
    if (kind === "fx-send") {
      elements.press!.value = "none"; elements.press!.listeners.get("change")!(); assert.equal(socket.sent.at(-1)!.payload.pressMode, "none");
    }
    if (kind === "fx-send-step") {
      assert.equal(elements["target-row"]!.hidden, false); assert.equal(elements["step-row"]!.hidden, true);
      for (const [value, expected] of [["72", 72], ["-10", 0], ["110", 100]] as const) {
        elements.target!.value = value; elements.target!.listeners.get("change")!();
        assert.equal(socket.sent.at(-1)!.payload.targetPercent, expected); assert.equal(elements.target!.value, String(expected));
      }
      const count = socket.sent.length;
      elements.target!.value = ""; elements.target!.listeners.get("change")!();
      assert.equal(socket.sent.length, count); assert.equal(elements.target!.value, "100");
      elements.mode!.value = "down"; elements.mode!.listeners.get("change")!();
      assert.equal(elements["target-row"]!.hidden, true); assert.equal(elements["step-row"]!.hidden, false);
      elements.step!.value = "10"; elements.step!.listeners.get("change")!(); assert.equal(socket.sent.at(-1)!.payload.stepPercent, 10);
      elements.mode!.value = "set"; elements.mode!.listeners.get("change")!(); assert.equal(elements.target!.value, "100");
    }
    socket.close(); assert.equal(elements.status!.textContent, locale.offlineHelp); assert.equal(elements.fx!.value, settings.fxId);
  }
});

test("plugin-group-all PI unions slots with per-channel counts, saves only its fields and preserves missing/offline selections", async () => {
  const [strings, script] = await Promise.all(["strings.js", "inspector.js"].map(file => readFile(resolve(pluginRoot, "ui", file), "utf8")));
  for (const language of ["ko", "en"]) {
    const fields = ["channel", "fx", "aux", "group", "mode", "step", "target", "press", "display", "fallback", "title"];
    const elements = Object.fromEntries([...fields.flatMap(id => [id, `${id}-row`, `${id}-label`]), "short-title", "status", "note"].map(id => [id, new Element()]));
    const document = { documentElement: new Element(), getElementById: (id: string) => elements[id], createElement: () => new Element() };
    const window: Record<string, any> = { addEventListener() {} }, environment = { window, document, WebSocket: Socket };
    runInNewContext(strings!, environment); runInNewContext(script!, environment);
    window.connectElgatoStreamDeckSocket(1234, "pi", "registerPropertyInspector", JSON.stringify({ application: { language } }),
      JSON.stringify({ context: "key", action: "com.gomtwigim.livemix.plugin-group-all", payload: { settings: { groupIndex: 2, mode: "toggle" } } }));
    const socket = Socket.current; socket.onopen(); const locale = window.LiveMixStrings[language];
    assert.equal(elements.group!.disabled, true); assert.equal(elements.group!.value, "2");
    assert.deepEqual(fields.filter(id => !elements[`${id}-row`]!.hidden), ["group", "mode", "title"]);
    const live = { op: "options", context: "key", requestId: "pi1", sequence: 1, connection: "ready", instanceId: "i", sessionId: "s", revision: 1,
      message: locale.connected, channels: [{ id: "a", groupIndices: [5, 1] }, { id: "b", groupIndices: [2, 1] }, { id: "c", groupIndices: [2] }], groupIndices: [4] };
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: live });
    assert.equal(elements.group!.disabled, false); assert.equal(elements.group!.value, "2");
    assert.deepEqual(elements.group!.children.map(c => c.value), ["1", "2", "5"]);
    assert.deepEqual(elements.group!.children.map(c => c.textContent), language === "ko"
      ? ["그룹 1 · 마이크 2개", "그룹 2 · 마이크 2개", "그룹 5 · 마이크 1개"] : ["Group 1 · 2 mics", "Group 2 · 2 mics", "Group 5 · 1 mic"]);
    assert.equal(elements.note!.textContent, locale.groupAllNote + "\n" + locale.groupNote); assert.equal(elements.note!.hidden, false);
    elements.group!.value = "5"; elements.group!.listeners.get("change")!();
    assert.deepEqual(socket.sent.at(-1)!.payload, { groupIndex: 5, mode: "toggle", settingsVersion: 1 });
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 2, channels: [{ id: "a", groupIndices: [1] }] } });
    assert.equal(elements.group!.value, "5"); assert.equal(elements.group!.children[0]!.disabled, true);
    assert.equal(elements.group!.children[0]!.textContent, locale.group + " 5 · " + locale.missingGroup);
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 3, connection: "disabled", channels: undefined, message: locale.disabledHelp } });
    assert.equal(elements.group!.disabled, true); assert.equal(elements.group!.value, "5");
    assert.equal(elements.group!.children[0]!.textContent, locale.group + " 5");
    elements.mode!.value = "off"; elements.mode!.listeners.get("change")!();
    elements["short-title"]!.value = "Live <&>"; elements["short-title"]!.listeners.get("input")!();
    assert.deepEqual(socket.sent.at(-1)!.payload, { groupIndex: 5, mode: "off", shortTitle: "Live <&>", settingsVersion: 1 });
    socket.receive({ event: "sendToPropertyInspector", context: "pi", payload: { ...live, sequence: 4 } });
    assert.equal(elements.group!.value, "5"); assert.equal(elements.group!.disabled, false);
    socket.close(); assert.equal(elements.group!.value, "5"); assert.equal(elements.group!.disabled, true);
  }
});
