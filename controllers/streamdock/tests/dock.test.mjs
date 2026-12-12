import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import test from "node:test";
import { setupActions } from "../../../streamdeck/tests/action-helpers.js";
import { until } from "../../../streamdeck/tests/helpers.mjs";
import { manifest } from "./host.mjs";

const cases = {
  mic: [1, "toggleChannel"],
  fx: [1, "toggleFx"],
  aux: [1, "toggleAux"],
  "all-mics": [0, "setAllChannelsOn"],
  "mic-mute-group": [0, "toggleMuteGroup"],
  "fx-mute-group": [0, "toggleMuteGroup"],
  "mic-mute-all": [0, "toggleMuteAll"],
  "fx-mute-all": [0, "toggleMuteAll"],
  "plugin-group": [1, "setPluginGroupOff"],
  "plugin-group-master": [1, "setMasterPluginGroupOff"],
  "plugin-group-all": [1, "setPluginGroupOffEverywhere"],
  "plugin-window": [0, "togglePluginGroupWindows"],
  "plugin-param": [0, "setPluginParam"],
  "plugin-param-dial": [0, "stepPluginParam", "setPluginParam"],
  "fx-send": [0, "setSend", "setSend"],
  "fx-send-step": [0, "setSend"],
  status: [1, "requestState"]
};

for (const [kind, [state, command, press]] of Object.entries(cases)) {
  test("Stream Dock " + kind + " draws the initial state and sends one command per gesture", async t => {
    const { host, server, settings } = await setupActions(t, "en", { masterPluginGroups: true, auxOn: true, pluginParams: true });
    const config = kind.startsWith("plugin-param") ? {
      chainKind: "channel", chainId: settings.channelId, chainName: settings.channelName,
      slotId: "88888888888848888888888888888888", slotName: "Auto-Tune Pro", paramId: "retune", paramName: "Retune Speed",
      ...(press ? { pressMode: "default" } : { mode: "set", value: 0.7 })
    } : kind === "fx-send-step" ? { ...settings, mode: "up" } : settings;
    host.appear(kind, config, 0, kind, press ? "Knob" : "Keypad");
    const c = host.contexts.get(kind);
    await host.wait(() => c.svg && c.title && !/LiveMix|Checking/.test(c.title) && c.state === state);
    const outputs = host.wire.filter(m => m.context === kind);
    assert.ok(outputs.some(m => m.event === "setState" && m.payload.state === state));
    assert.ok(outputs.some(m => m.event === "setTitle" && m.payload.title === c.title));
    assert.match(outputs.findLast(m => m.event === "setImage").payload.image, /^data:image\/svg\+xml;charset=utf8,%3Csvg%20/);
    assert.match(c.svg, press ? /width="200" height="100"/ : /width="144" height="144"/);
    assert.doesNotMatch(c.svg, /<(?:style|clipPath|mask|filter|script|foreignObject)\b/);

    const inputs = () => server.received.filter(m => m.type === "command" && m.command !== "watchPluginParams");
    if (press) {
      assert.match(c.svg, /id="level"/);
      host.dialRotate(kind, 2);
      host.dialRotate(kind, 3);
    } else {
      host.keyDown(kind);
      host.keyUp(kind);
    }
    await until(server, "message", () => inputs().length > 0);
    await host.fence();
    assert.deepEqual(inputs().map(m => m.command), [command]);
    if (press) {
      if (kind === "fx-send") assert.ok(Math.abs(inputs()[0].args.amount - 0.4) < 1e-8);
      else assert.equal(inputs()[0].args.count, 5);
      host.dialDown(kind);
      host.dialUp(kind);
      await until(server, "message", () => inputs().length >= 2);
      await host.wait(() => kind === "fx-send" ? host.feedback(kind).mode === "Pre" : host.feedback(kind).value === "50 ms");
      assert.deepEqual(inputs().map(m => m.command), [command, press]);
      if (kind === "fx-send") assert.equal(inputs()[1].args.pre, true);
      else assert.equal(inputs()[1].args.value, 0.5);
    }
    assert.equal(server.connections, 1);
    assert.equal(host.wire.some(m => m.event === "showAlert"), false);
  });
}

test("Stream Dock shares one hello and reconnects with the new discovery port and token", async t => {
  const { host, server, settings } = await setupActions(t, "en");
  host.appear("mic", settings);
  host.appear("copy", settings, 1);
  host.appearDial("send", settings);
  const ready = () => host.visual("mic").state === 1 && host.visual("copy").state === 1 && host.feedback("send").amount === "35%";
  await host.wait(ready);
  const hellos = () => server.received.filter(m => m.type === "hello");
  const expected = { name: "LiveMix Stream Dock", version: manifest.Version };
  assert.deepEqual(hellos().map(m => m.client), [expected]);
  assert.equal(server.connections, 1);
  const port = server.port, token = server.token;
  await server.setStatus("stopped");
  await host.wait(() => host.visual("mic").state === 0 && host.visual("copy").state === 0 && host.feedback("send").amount === "—");
  server.token = randomBytes(32).toString("base64url");
  server.discoveryState = "ready";
  await server.changePort();
  assert.notEqual(server.port, port);
  await host.wait(ready);
  assert.deepEqual(hellos().map(m => m.client), [expected, expected]);
  assert.equal(hellos()[1].token, server.token);
  assert.equal(server.connections, 2);
  assert.equal(server.clients.size, 1);
  assert.equal(server.received.some(m => m.type === "command"), false);
  host.keyDown("copy"); host.keyUp("copy");
  await host.wait(() => host.visual("mic").state === 0 && host.visual("copy").state === 0);
  assert.equal(server.received.filter(m => m.command === "toggleChannel").length, 1);
  for (const secret of [token, server.token]) assert.ok(!(host.output + JSON.stringify(host.wire)).includes(secret));
});

test("Stream Dock resizes a visible key and releases it on device disconnect", async t => {
  const { host, server, settings } = await setupActions(t);
  host.appear("key", settings);
  const c = host.contexts.get("key");
  await host.wait(() => c.title && c.state === 1);
  c.width = 96; c.height = 96;
  host.event("titleParametersDidChange", "key");
  await host.wait(() => c.svg.includes('width="96" height="96"'));
  assert.ok(c.svg.includes('viewBox="0 0 144 144"'));
  host.send({ event: "deviceDidDisconnect", device: "test-dock" });
  await host.fence();
  c.visible = false;
  server.mutate(s => { s.state.channels[0].on = false; });
  host.send({ event: "deviceDidConnect", device: "test-dock", deviceInfo: { name: "Stream Dock", type: 0, size: { columns: 5, rows: 3 } } });
  host.appear("fresh", settings);
  await host.wait(() => host.visual("fresh").title === settings.channelName && host.visual("fresh").state === 0);
});
