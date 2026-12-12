import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import test from "node:test";
import { runInNewContext } from "node:vm";
import WebSocket from "ws";
import { setupActions } from "../../../streamdeck/tests/action-helpers.js";
import { until } from "../../../streamdeck/tests/helpers.mjs";
import { plugin } from "./host.mjs";

// Only the DOM is simulated. The shipped PI registers its own WebSocket and uses the real relay.
class Control {
  value = "";
  children = [];
  listeners = new Map();
  get options() { return this.children; }
  append(child) { this.children.push(child); }
  replaceChildren() { this.children = []; }
  addEventListener(name, callback) { this.listeners.set(name, callback); }
  choose(value) {
    assert.ok(!this.disabled);
    this.value = value;
    this.listeners.get("change")();
  }
}

function open(host, context) {
  const read = file => readFileSync(resolve(plugin, "ui", file), "utf8");
  const html = read("inspector.html");
  const controls = Object.fromEntries([...html.matchAll(/id="([^"]+)"/g)].map(([, id]) => [id, new Control()]));
  const document = { documentElement: {}, getElementById: id => controls[id], createElement: () => new Control() };
  const window = { addEventListener() {} };
  let client;
  class Socket extends WebSocket {
    constructor(url) { super(url); client = this; }
  }
  const env = { window, document, WebSocket: Socket, setTimeout, clearTimeout };
  for (const [, file] of html.matchAll(/<script src="([^"]+)"/g)) runInNewContext(read(file), env, { filename: file });
  const { action, controller, coordinates, settings, state } = host.contexts.get(context);
  const pi = host.prepareInspector(context);
  window.connectElgatoStreamDeckSocket(host.port, pi.uuid, "registerPropertyInspector", JSON.stringify(host.info),
    JSON.stringify({ action, context, payload: { controller, coordinates, settings, state, isInMultiAction: false } }));
  return { controls, wait: predicate => until(client, "message", predicate) };
}

test("Stream Dock shipped inspector lists chains, pages and detail, saves a choice and restores it", async t => {
  const { host, server, settings } = await setupActions(t, "ko", { pluginParams: true, auxOn: true });
  host.appear("param", {}, 0, "plugin-param");
  await host.wait(() => host.contexts.get("param").settings.settingsVersion === 1);
  const { controls: c, wait } = open(host, "param");
  await wait(() => c.chain.options.length > 1);
  c.chain.choose("channel/" + settings.channelId);
  assert.equal(c.plugin.options[1].textContent, "1. Auto-Tune Pro");
  c.plugin.choose(c.plugin.options[1].value);
  await wait(() => c.param.options.length === 109);
  assert.match(c.param.options.at(-1).textContent, /Control 105/);
  c.param.choose("scale");
  c.mode.choose("set");
  await wait(() => c["value-choices"].options.length === 3);
  assert.deepEqual(c["value-choices"].options.map(o => o.textContent), ["Major", "Minor", "Chromatic"]);
  c["value-choices"].choose("2");
  const saved = () => host.contexts.get("param").settings;
  await host.wait(() => saved().value === 1 && saved().valueText === "Chromatic");
  assert.equal(saved().paramId, "scale");
  assert.equal(saved().mode, "set");
  assert.ok(server.received.some(m => m.command === "getPluginParam" && m.args.param.id === "scale"));
  assert.ok(server.received.some(m => m.command === "listPluginParams" && m.args.offset === 100));
  await host.closeInspector("param");
  const reopened = open(host, "param");
  await reopened.wait(() => reopened.controls["value-choices"].value === "2");
  assert.equal(reopened.controls.param.value, "scale");
  assert.equal(reopened.controls.chain.value, "channel/" + settings.channelId);
  host.keyDown("param"); host.keyUp("param");
  await until(server, "command", () => server.received.some(m => m.command === "setPluginParam"));
  const edits = server.received.filter(m => m.command === "setPluginParam");
  assert.equal(edits.length, 1);
  assert.equal(edits[0].args.value, 1);
  assert.equal(edits[0].args.param.id, "scale");
  assert.equal(server.connections, 1);
  assert.ok(!JSON.stringify(host.wire).includes(server.token));
});
