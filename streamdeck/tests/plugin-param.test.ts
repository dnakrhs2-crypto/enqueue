import test, { type TestContext } from "node:test";
import assert from "node:assert/strict";
import { setTimeout as delay } from "node:timers/promises";
import { alerts, commands, options, setupActions } from "./action-helpers.js";
import { until } from "./helpers.mjs";
import { displayName, keyImage, paramImage } from "../src/ui/key-renderer.js";
import { strings } from "../src/ui/strings.js";
import type { Snapshot } from "../src/livemix/protocol.js";

const keyKind = "plugin-param", dialKind = "plugin-param-dial";
// Retune Speed (continuous, "ms") and Scale (3 choices) as the fake server words them; up/down default to 1% (gom 2026-12-07).
const speed = (text: string, fraction: number, badge = "+1%") => paramImage(text, "ms", { kind: "step", text: badge }, fraction, 0, "en");
const scale = (text: string, fraction: number, badge?: string) => paramImage(text, "", badge ? { kind: "step", text: badge } : { kind: "next" }, fraction, 3, "en");
async function setup(t: TestContext, supported = true) {
  const { host, server, settings } = await setupActions(t, "en", { pluginParams: supported, auxOn: true });
  const target = { chain: { kind: "channel", id: settings.channelId, name: settings.channelName },
    slot: { id: "88888888888848888888888888888888", name: "Auto-Tune Pro" }, param: { id: "retune", name: "Retune Speed" } };
  const config = { chainKind: target.chain.kind, chainId: target.chain.id, chainName: target.chain.name,
    slotId: target.slot.id, slotName: target.slot.name, paramId: target.param.id, paramName: target.param.name };
  const edits = () => commands(server).filter(m => m.command === "setPluginParam" || m.command === "stepPluginParam");
  return { host, server, target, config, edits };
}

test("parameter PI lists ordered locations and slots, reads every 100-item page, and formats detail values", async t => {
  const { host, server, config, target } = await setup(t);
  host.appear("key", config, 0, keyKind);
  const { client, pi } = await options(host, "key");
  const latest = () => pi.messages.at(-1)!.payload;
  await until(host, "pi", () => latest().chains?.length > 0);
  const chains = latest().chains;
  assert.deepEqual(chains.map((c: any) => c.kind), ["channel", "channel", "channel", "aux", "aux", "fx", "fx", "master"]);
  assert.deepEqual(chains[0].plugins, [{ slotId: target.slot.id, index: 1, name: target.slot.name }]);
  assert.deepEqual(chains.at(-1), { kind: "master", name: "", plugins: [{ slotId: "99999999999949998999999999999999", name: "Master Gain", index: 2 }] });
  async function request(op: string, requestId: string, args: object) {
    client.send(JSON.stringify({ event: "sendToPlugin", context: pi.uuid, payload: { op, requestId, ...args } }));
    const reply = () => pi.messages.find(m => m.payload.requestId === requestId);
    await until(host, "pi", () => !!reply()); return reply()!.payload;
  }
  const { chain, slot } = target;
  const list = await request("getParams", "pages", { chain, slot });
  assert.equal(list.op, "params"); assert.equal(list.params.length, 108); assert.equal(list.params.at(-1).name, "Control 105");
  assert.deepEqual(commands(server, "listPluginParams").map(m => m.args), [{ chain, slot, offset: 0, limit: 100 }, { chain, slot, offset: 100, limit: 100 }]);
  const result = await request("getParamDetail", "detail", { ...target, textFor: [0.7, 0.1] });
  assert.equal(result.op, "paramDetail"); assert.equal(result.param.defaultValue, 0.5); assert.deepEqual(result.param.texts, ["70 ms", "10 ms"]);
  const scale = await request("getParamDetail", "discrete", { chain, slot, param: { id: "scale" } });
  assert.deepEqual(scale.param.choices, ["Major", "Minor", "Chromatic"]);
  server.mutate((s: Snapshot) => { s.state.channels[0]!.name = "Lead"; }, true);
  await until(host, "pi", () => latest().chains?.[0].name === "Lead");
  server.snapshot.sessionId = "cccccccccccc4ccc8ccccccccccccccc"; server.broadcastState("sessionChanged");
  await until(host, "pi", () => latest().sessionId === server.snapshot.sessionId);
  await host.closeInspector("key");
  const reopened = await options(host, "key");
  await until(host, "pi", () => reopened.pi.messages.at(-1)?.payload.chains?.length > 0);
  assert.equal(commands(server, "listPluginChains").length, 4);
});

test("an open parameter PI receives changed master slots within 1.5 seconds and stops polling when closed", async t => {
  const { host, server } = await setup(t);
  host.appear("key", { chainKind: "master" }, 0, keyKind);
  const { pi, request } = await options(host, "key");
  const latest = () => pi.messages.at(-1)!.payload;
  await until(host, "pi", () => latest().chains?.length > 0);
  const initial = latest(), reads = () => commands(server, "listPluginChains").length;
  const first = reads();
  await until(server, "command", () => reads() > first, 1500);
  request("unchanged");
  await until(host, "pi", () => latest().requestId === "unchanged");
  assert.equal(latest().chainListVersion, initial.chainListVersion);

  const id = "dddddddddddd4ddd8ddddddddddddddd";
  server.pluginSlots!.get("master").push({ id, name: "EQ", index: 3, params: [] });
  await until(host, "pi", () => latest().chains?.find((c: any) => c.kind === "master")?.plugins.some((p: any) => p.slotId === id), 1500);
  assert.equal(latest().chainListVersion, initial.chainListVersion + 1);
  assert.equal(latest().revision, initial.revision);
  await host.closeInspector("key");
  const closed = reads();
  await delay(1100);
  assert.equal(reads(), closed);
});

test("parameter key sends set/up/down for both kinds and wraps next for discrete values", async t => {
  const { host, server, target, config, edits } = await setup(t);
  host.appear("key", config, 0, keyKind);
  await host.wait(() => host.visual("key").image === speed("20 ms", 0.2));
  for (const param of [target.param, { id: "scale", name: "Scale" }]) {
    const discrete = param.id === "scale";
    for (const [mode, extra] of [
      ["set", { value: 0.9 }], ...(discrete ? [["next", { count: 1, wrap: true }]] as const : []),
      ["up", { count: 1, ...(discrete ? {} : { size: 0.1 }) }], ["down", { count: -1, ...(discrete ? {} : { size: 0.1 }) }]
    ] as const) {
      host.settings("key", { ...host.contexts.get("key")!.settings, mode, value: 0.9, stepPercent: 10, paramId: param.id, paramName: param.name });
      const count = edits().length + 1; host.keyDown("key");
      await until(server, "command", () => edits().length === count);
      const m = edits().at(-1);
      assert.equal(m.command, mode === "set" ? "setPluginParam" : "stepPluginParam");
      assert.deepEqual(m.args, { ...target, param, ...extra }); assert.equal(m.ifRevision, undefined);
      const ack = server.sent.find((a: any) => a.type === "ack" && a.id === m.id);
      if (discrete && mode === "set") assert.equal(ack.result.value, 1);
      if (mode === "next") assert.equal(ack.result.text, "Major");
    }
  }
  host.settings("key", { ...host.contexts.get("key")!.settings, ...config, mode: "next" }); host.keyDown("key");
  await host.wait(() => alerts(host, "key").length === 1 && host.visual("key").title?.replace(/\n/g, " ") === strings.en.invalidSettings);
  assert.equal(edits().length, 7);
});

test("set key shows its target in the badge and lights it while the parameter is there", async t => {
  const { host, config, edits } = await setup(t);
  const badge = (active: boolean) => ({ kind: "set", target: "70 ms", value: 0.7, active }) as const;
  host.appear("key", { ...config, mode: "set", value: 0.7, valueText: "70 ms" }, 0, keyKind);
  await host.wait(() => host.visual("key").image === paramImage("20 ms", "ms", badge(false), 0.2, 0, "en"));
  host.keyDown("key");
  await host.wait(() => edits().length === 1 && host.visual("key").image === paramImage("70 ms", "ms", badge(true), 0.7, 0, "en"));
});

test("successive presses on two keys share their target queue and render acknowledgements before another watch event", async t => {
  const { host, server, config, edits } = await setup(t);
  server.helloFixture.eventIntervalMs = 60000;
  host.appear("up", config, 0, keyKind); host.appear("down", { ...config, mode: "down", shortTitle: "Trim" }, 1, keyKind);
  await host.wait(() => host.visual("up").image === speed("20 ms", 0.2) && host.visual("down").image === speed("20 ms", 0.2, "−1%") && host.visual("down").title === "Trim");
  host.keyDown("up"); host.keyDown("up"); host.keyDown("down");
  await host.wait(() => host.visual("down").image === speed("21 ms", 0.21, "−1%"));
  await until(server, "command", () => edits().length === 3);
  await host.wait(() => host.visual("up").image === speed("21 ms", 0.21));
  assert.deepEqual(edits().map(m => m.args.count), [1, 1, -1]);
  assert.equal(server.sent.filter((m: any) => m.type === "pluginParams").length, 1);
});

test("one watch per appearance, settings burst, disappearance and reconnection includes only complete visible contexts", async t => {
  const { host, server, config, target } = await setup(t);
  const watches = () => commands(server, "watchPluginParams");
  async function watched(count: number, expected: object[]) {
    await until(server, "command", () => watches().length >= count);
    assert.equal(watches().length, count); assert.deepEqual(watches().at(-1).args.params, expected);
  }
  const k = { key: "key", ...target }, d = { key: "dial", ...target };
  host.appear("key", config, 0, keyKind); host.appear("dial", config, 0, dialKind, "Encoder");
  host.appear("incomplete", { ...config, slotId: "" }, 1, keyKind);
  await watched(1, [k, d]);
  const strict = { key: "key", chain: { kind: "channel", id: target.chain.id }, slot: { id: target.slot.id }, param: { id: "scale" } };
  host.settings("key", { ...config, nameFallback: false }); host.settings("key", { ...config, nameFallback: false, paramId: "scale" });
  await watched(2, [strict, d]);
  await host.disappear("key"); await host.disappear("incomplete"); await watched(3, [d]);
  await server.changePort(); await watched(4, [d]);
  await host.disappear("dial"); await watched(5, []);
  await delay(210); assert.equal(watches().length, 5);
});

test("external pluginParams notifications redraw key name, text, stepped badge and dial fields; missing reports all three reasons", async t => {
  const { host, server, config } = await setup(t);
  const settings = { ...config, paramId: "scale", paramName: "Scale", mode: "next" };
  host.appear("key", settings, 0, keyKind);
  host.appear("dial", { ...config, paramId: "scale", paramName: "Scale" }, 0, dialKind, "Encoder");
  await host.wait(() => host.visual("key").image === scale("Major", 0) && host.feedback("dial").value === "Major");
  const slots = server.pluginSlots!.get(config.chainId), param = slots[0].params[1];
  param.value = 0.5; param.name = "New scale <&>"; slots[0].name = "Tuner";
  await host.wait(() => host.visual("key").title === displayName(param.name) && host.visual("key").image === scale("Minor", 0.5) && host.feedback("dial").status === "Tuner");
  assert.deepEqual(host.feedback("dial"), { name: param.name, value: "Minor", level: 50, status: "Tuner" });
  host.settings("key", { ...settings, mode: "down", shortTitle: "Pitch" });
  await host.wait(() => host.visual("key").image === scale("Minor", 0.5, "−1"));
  slots[0].params.splice(1, 1);
  async function missing(reason: string) {
    await host.wait(() => host.visual("key").image === keyImage("missing", "en") && host.visual("key").title === "Pitch\n" + reason && host.feedback("dial").status === reason);
  }
  await missing(strings.en.paramMissing); slots.splice(0); await missing(strings.en.pluginMissing);
  server.mutate((s: Snapshot) => { s.state.channels.shift(); }, true); await missing(strings.en.missing);
});

test("missing command error uses the same second-line reason before the next watch update", async t => {
  const { host, server, config } = await setup(t);
  server.helloFixture.eventIntervalMs = 60000;
  host.appear("key", { ...config, shortTitle: "Speed" }, 0, keyKind);
  await host.wait(() => host.visual("key").title === "Speed");
  server.pluginSlots!.delete(config.chainId); host.keyDown("key");
  await host.wait(() => host.visual("key").title === "Speed\nPlugin missing" && alerts(host, "key").length === 1);
  assert.equal(host.visual("key").image, keyImage("missing", "en"));
});

test("parameter keys save renamed original chains, keep their value while rewatching, and preserve the binding after a name fallback", async t => {
  const { host, server, config } = await setup(t);
  const state = server.snapshot.state, slots = server.pluginSlots!.get(config.chainId);
  const origins = [
    { kind: "channel", chain: state.channels[0], name: "Lead" },
    { kind: "aux", chain: state.auxes[0], name: "Monitor" },
    { kind: "fx", chain: state.fx[0], name: "Room" }
  ];
  for (const [i, { kind, chain }] of origins.entries()) {
    if (kind !== "channel") server.pluginSlots!.set(chain.id, structuredClone(slots));
    host.appear(kind, { ...config, chainKind: kind, chainId: chain.id, chainName: chain.name }, i, keyKind);
  }
  await host.wait(() => origins.every(({ kind }) => host.visual(kind).image === speed("20 ms", 0.2)));
  const beforeRename = host.records.length;
  server.mutate(() => { for (const { chain, name } of origins) chain.name = name; });
  await host.wait(() => origins.every(({ kind, name }) => host.contexts.get(kind)!.settings.chainName === name));
  await until(server, "command", () => origins.every(({ kind, name }) => commands(server, "watchPluginParams").at(-1)?.args.params
    .some((p: any) => p.key === kind && p.chain.name === name)));
  assert.ok(!host.records.slice(beforeRename).some(r => r.event === "setImage" && r.payload.image === keyImage("checking", "en")));

  const replacement = "eeeeeeeeeeee4eee8eeeeeeeeeeeeeee";
  server.pluginSlots!.delete(config.chainId); server.pluginSlots!.set(replacement, slots);
  slots[0].params[0].value = 0.4;
  server.mutate((s: Snapshot) => { s.sessionId = "cccccccccccc4ccc8ccccccccccccccc"; s.state.channels[0]!.id = replacement; }, true);
  await host.wait(() => host.visual("channel").image === speed("40 ms", 0.4));
  server.mutate((s: Snapshot) => { s.state.channels[0]!.name = "Guest"; });
  await host.wait(() => host.visual("channel").image === keyImage("missing", "en"));
  assert.equal(host.contexts.get("channel")!.settings.chainId, config.chainId);
  assert.equal(host.contexts.get("channel")!.settings.chainName, "Lead");
});

test("a replacement session rebinds the chain, slot and parameter by unique names; strict PI reads use ids only", async t => {
  const { server, host, config, target, edits } = await setup(t);
  host.appear("key", config, 0, keyKind);
  await host.wait(() => host.visual("key").image === speed("20 ms", 0.2));
  const slots = server.pluginSlots!.get(config.chainId);
  const chainId = "eeeeeeeeeeee4eee8eeeeeeeeeeeeeee", slotId = "dddddddddddd4ddd8ddddddddddddddd";
  server.pluginSlots!.delete(config.chainId); server.pluginSlots!.set(chainId, slots);
  slots[0].id = slotId; slots[0].params[0].id = "new-speed"; slots[0].params[0].value = 0.4;
  server.mutate((s: Snapshot) => { s.sessionId = "cccccccccccc4ccc8ccccccccccccccc"; s.state.channels[0]!.id = chainId; }, true);
  await host.wait(() => host.visual("key").image === speed("40 ms", 0.4)); host.keyDown("key");
  await until(server, "command", () => edits().length === 1); assert.deepEqual(edits()[0].args, { ...target, count: 1, size: 0.01 });
  host.settings("key", { ...config, nameFallback: false }); await host.wait(() => host.visual("key").image === keyImage("missing", "en"));
  const { pi, client } = await options(host, "key");
  const current = { chain: { ...target.chain, id: chainId }, slot: { ...target.slot, id: slotId }, param: { ...target.param, id: "new-speed" } };
  for (const [op, reply] of [["getParams", "params"], ["getParamDetail", "paramDetail"]]) {
    client.send(JSON.stringify({ event: "sendToPlugin", context: pi.uuid, payload: { op, requestId: op, ...current } }));
    await until(host, "pi", () => pi.messages.some(m => m.payload.op === reply));
  }
  for (const m of [...commands(server, "listPluginParams"), ...commands(server, "getPluginParam")]) {
    assert.deepEqual(m.args.chain, { kind: "channel", id: chainId }); assert.deepEqual(m.args.slot, { id: slotId });
    if (m.args.param) assert.deepEqual(m.args.param, { id: "new-speed" });
  }
});

test("older LiveMix displays version on key and dial and receives no parameter commands or watches", async t => {
  const { host, server, config, target } = await setup(t, false);
  host.appear("key", config, 0, keyKind); host.appear("dial", { ...config, pressMode: "default" }, 0, dialKind, "Encoder");
  await host.wait(() => host.visual("key").image === keyImage("version", "en") && host.feedback("dial").status === strings.en.version);
  const { pi, client } = await options(host, "key"); assert.deepEqual(pi.messages.at(-1)!.payload.chains, []);
  for (const op of ["getParams", "getParamDetail"]) client.send(JSON.stringify({ event: "sendToPlugin", context: pi.uuid, payload: { op, requestId: op, ...target } }));
  host.keyDown("key"); host.dialRotate("dial", 1); host.dialDown("dial"); host.dialUp("dial");
  await host.wait(() => alerts(host, "key").length === 1 && alerts(host, "dial").length > 0);
  assert.deepEqual(commands(server), []);
});

test("dial coalesces signed ticks, clamps to 20, resets only on a short unrotated default press, and steps discrete values", async t => {
  const { host, server, config, target, edits } = await setup(t);
  host.appear("dial", config, 0, dialKind, "Encoder");
  await host.wait(() => host.feedback("dial").value === "20 ms");
  host.dialDown("dial"); host.dialUp("dial"); host.dialRotate("dial", 2); host.dialRotate("dial", 3);
  await host.wait(() => host.feedback("dial").value === "25 ms");
  assert.deepEqual(edits().map(m => m.args), [{ ...target, count: 5, size: 0.01 }]);
  host.settings("dial", { ...config, stepPercent: 5, pressMode: "default" });
  host.dialDown("dial"); host.dialRotate("dial", -47, true); host.dialUp("dial");
  await host.wait(() => host.feedback("dial").value === "0 ms"); assert.deepEqual(edits().at(-1).args, { ...target, count: -20, size: 0.05 });
  host.dialDown("dial"); await delay(650); host.dialUp("dial");
  host.dialDown("dial"); host.dialUp("dial");
  await host.wait(() => host.feedback("dial").value === "50 ms");
  assert.deepEqual(edits().filter(m => m.command === "setPluginParam").map(m => m.args), [{ ...target, value: 0.5 }]);
  host.settings("dial", { ...config, paramId: "scale", paramName: "Scale" });
  await host.wait(() => host.feedback("dial").value === "Major"); host.dialRotate("dial", 30);
  await host.wait(() => host.feedback("dial").value === "Chromatic");
  assert.deepEqual(edits().at(-1).args, { ...target, param: { id: "scale", name: "Scale" }, count: 20 });
  assert.ok(edits().every(m => m.ifRevision === undefined));
  server.mutate((s: Snapshot) => { s.state.audio.running = false; });
  await host.wait(() => host.feedback("dial").status === strings.en.audioStopped);
});

test("continuous parameter rotation keeps every tick and separates batches whose signed sum would exceed 20", async t => {
  const { host, server, config, edits } = await setup(t);
  host.appear("dial", config, 0, dialKind, "Encoder");
  await host.wait(() => host.feedback("dial").value === "20 ms");
  const ticks = 33;
  for (let i = 0; i < ticks; i++) {
    host.dialRotate("dial", 1);
    await delay(30);
  }
  await host.wait(() => host.feedback("dial").value === "53 ms");
  assert.equal(edits().reduce((sum, m) => sum + m.args.count, 0), ticks);
  const batches = edits().length;
  host.dialRotate("dial", -14); host.dialRotate("dial", -12);
  await until(server, "command", () => edits().length >= batches + 2);
  assert.deepEqual(edits().slice(batches).map(m => m.args.count), [-14, -12]);
  await host.wait(() => host.feedback("dial").value === "27 ms");
  assert.equal(alerts(host, "dial").length, 0);
});

test("a parameter without a default reports its value and alerts once on reset without sending an edit", async t => {
  const { host, edits } = await setup(t);
  const chain = { kind: "master" }, slot = { id: "99999999999949998999999999999999" }, param = { id: "trim" };
  host.appear("dial", { chainKind: chain.kind, slotId: slot.id, paramId: param.id, pressMode: "default" }, 0, dialKind, "Encoder");
  await host.wait(() => host.feedback("dial").value === "30%");
  const { client, pi } = await options(host, "dial");
  client.send(JSON.stringify({ event: "sendToPlugin", context: pi.uuid, payload: { op: "getParamDetail", requestId: "trim", chain, slot, param } }));
  const detail = () => pi.messages.find(m => m.payload.requestId === "trim")?.payload.param;
  await until(host, "pi", () => !!detail());
  assert.equal(detail().value, 0.3);
  assert.ok(!Object.hasOwn(detail(), "defaultValue"));
  host.dialDown("dial"); host.dialUp("dial");
  await host.wait(() => alerts(host, "dial").length === 1 && host.feedback("dial").status === strings.en.invalidSettings);
  assert.equal(edits().length, 0);
});

test("multi-action runs on appearance before the watch, with master id omitted and name fallback disabled", async t => {
  const { server, host, edits } = await setup(t);
  host.appear("status", {}, 0, "status");
  const { pi } = await options(host, "status");
  await until(host, "pi", () => pi.messages.at(-1)?.payload.connection === "ready");
  await host.closeInspector("status");
  host.appear("multi", { chainKind: "master", chainName: "", slotId: "99999999999949998999999999999999", slotName: "Master Gain",
    paramId: "gain", paramName: "Gain", nameFallback: false, mode: "set", value: 0.73 }, 0, keyKind, "Keypad", { isInMultiAction: true });
  host.keyDown("multi", { userDesiredState: 0 });
  await until(server, "command", () => edits().length === 1);
  const target = { chain: { kind: "master" }, slot: { id: "99999999999949998999999999999999" }, param: { id: "gain" } };
  assert.deepEqual(edits()[0].args, { ...target, value: 0.73 });
  assert.equal(commands(server, "getPluginParam").length, 0);
  await until(server, "command", () => commands(server, "watchPluginParams").length === 1);
  assert.deepEqual(commands(server, "watchPluginParams")[0].args.params, [{ key: "multi", ...target }]);
  assert.deepEqual(host.records.filter(r => r.context === "multi"), []);
  const settings = host.contexts.get("multi")!.settings;
  host.appear("first", { ...settings, mode: "up" }, 0, keyKind, "Keypad", { isInMultiAction: true });
  host.keyDown("first"); host.keyDown("multi");
  await until(server, "command", () => edits().length === 3);
  assert.deepEqual(edits().slice(1).map(m => [m.command, m.args]), [
    ["stepPluginParam", { ...target, count: 1, size: 0.01 }], ["setPluginParam", { ...target, value: 0.73 }]
  ]);
});
