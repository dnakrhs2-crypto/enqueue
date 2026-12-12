import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { EventEmitter, once } from "node:events";
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { WebSocket, WebSocketServer } from "ws";
import { until } from "../../../streamdeck/tests/helpers.mjs";

export const plugin = DOCK_ROOT;
export const manifest = JSON.parse(readFileSync(resolve(plugin, "manifest.json"), "utf8"));
const prefix = "com.gomtwigim.streamdock.livemix";
const device = "test-dock";
const svgPrefix = "data:image/svg+xml;charset=utf8,";

// Read what is actually drawn, so the existing dial tests can compare the same fields.
function readKnob(svg) {
  const fields = {};
  for (const [, key, text] of svg.matchAll(/<text id="(\w+)"[^>]*>(.*?)<\/text>/g)) {
    fields[key] = text.replace(/&(lt|gt|quot|apos|amp);/g, (_, name) =>
      ({ lt: "<", gt: ">", quot: '"', apos: "'", amp: "&" })[name]);
  }
  const width = id => svg.match(new RegExp('<rect id="' + id + '"[^>]* width="([.0-9]+)"'))?.[1];
  const level = width("level");
  fields.level = { enabled: !!level, value: level ? Math.round(Number(level) * 100 / Number(width("track"))) : 0 };
  return fields;
}

export class FakeHost extends EventEmitter {
  contexts = new Map();
  inspectors = new Map();
  records = [];
  wire = [];
  errors = [];
  output = "";
  runtimeUUID = "test-runtime-1";
  info = {
    application: { font: "Segoe UI", language: "ko", platform: "windows", platformVersion: "10", version: "3.10.188.226" },
    plugin: { uuid: prefix, version: manifest.Version }
  };

  async start(appdata, language = "ko") {
    assert.equal(process.versions.node, "20.8.1");
    assert.ok(appdata && appdata.startsWith(process.env.TEMP));
    this.info.application.language = language;
    this.server = new WebSocketServer({ host: "127.0.0.1", port: 0 });
    await once(this.server, "listening");
    const error = err => { this.errors.push(err); this.emit("record"); };
    this.server.on("connection", socket => {
      let registered = false;
      socket.on("error", error);
      socket.on("message", raw => {
        try {
          const m = JSON.parse(raw.toString());
          if (!registered) {
            registered = true;
            if (m.event === "registerPlugin") {
              assert.deepEqual(m, { event: "registerPlugin", uuid: this.runtimeUUID });
              assert.equal(this.registration, undefined);
              this.registration = m;
              this.socket = socket;
              socket.on("pong", data => { this.lastPong = data.toString(); });
            } else {
              assert.equal(m.event, "registerPropertyInspector");
              const pi = this.inspectors.get(m.uuid);
              pi.socket = socket;
              this.event("propertyInspectorDidAppear", pi.context);
            }
          } else if (socket === this.socket) this.fromPlugin(m);
          else this.fromInspector(socket, m);
          this.emit("record");
        } catch (err) { error(err); }
      });
    });
    this.port = this.server.address().port;
    this.child = spawn(process.execPath, [resolve(plugin, manifest.CodePathWin), "-port", String(this.port),
      "-pluginUUID", this.runtimeUUID, "-registerEvent", "registerPlugin", "-info", JSON.stringify(this.info)], {
      cwd: plugin, windowsHide: true, env: { ...process.env, APPDATA: appdata }, stdio: ["ignore", "pipe", "pipe"]
    });
    for (const pipe of [this.child.stdout, this.child.stderr]) pipe.on("data", data => { this.output += data; });
    this.child.once("error", error);
    this.child.once("exit", (code, signal) => { this.exit = { code, signal }; this.emit("record"); });
    await this.wait(() => this.registration);
    this.send({ event: "deviceDidConnect", device, deviceInfo: { name: "Stream Dock", type: 0, size: { columns: 5, rows: 3 } } });
    return this;
  }

  send(message) { this.socket.send(JSON.stringify(message)); }
  event(event, context, data = {}) {
    const { action, controller, coordinates, width, height, state, isInMultiAction, settings } = this.contexts.get(context);
    const payload = event.startsWith("propertyInspector") ? undefined :
      { controller, coordinates, settings, isInMultiAction, state, width, height, ...data };
    this.send({ event, action, context, device, payload });
  }
  appear(context, settings, column = 0, kind = "mic", input = "Keypad", { isInMultiAction = false } = {}) {
    const controller = input === "Encoder" ? "Knob" : input;
    const action = prefix + "." + kind;
    assert.deepEqual(manifest.Actions.find(a => a.UUID === action)?.Controllers, [controller]);
    const [width, height] = controller === "Knob" ? [200, 100] : [144, 144];
    this.contexts.set(context, { action, controller, width, height, settings, state: 0, isInMultiAction,
      coordinates: isInMultiAction ? undefined : { column, row: 0 }, visible: true });
    this.event("willAppear", context);
  }
  appearDial(id, settings, column) { this.appear(id, settings, column, "fx-send", "Knob"); }
  keyDown(id, data) { this.event("keyDown", id, data); }
  keyUp(id) { this.event("keyUp", id); }
  dialDown(id) { this.event("dialDown", id); }
  dialUp(id) { this.event("dialUp", id); }
  dialRotate(id, ticks, pressed = false) { this.event("dialRotate", id, { ticks, pressed }); }
  touch(id, hold = false) { this.event("touchTap", id, { hold, tapPos: [50, 40] }); }
  settings(id, settings) {
    this.contexts.get(id).settings = settings;
    this.event("didReceiveSettings", id);
  }
  async disappear(id) {
    const c = this.contexts.get(id);
    this.event("willDisappear", id);
    await this.fence();
    c.visible = false;
  }
  async fence() {
    const tag = String(++this.sequence);
    this.socket.ping(tag);
    await until(this.socket, "pong", () => this.lastPong === tag, 2000);
  }
  sequence = 0;

  fromPlugin(m) {
    const { event, context, payload } = m;
    this.wire.push(m);
    if (event === "logMessage") { this.output += payload.message; return; }
    const c = this.contexts.get(context);
    assert.ok(c?.visible, "Unknown or removed context " + context);
    const pi = this.inspectors.get("pi-" + context);
    if (event === "sendToPropertyInspector") {
      assert.equal(m.action, c.action);
      assert.equal(payload.context, context);
      assert.equal(pi?.socket.readyState, WebSocket.OPEN, "No reply to a closed inspector");
      pi.socket.send(JSON.stringify(m));
      return;
    }
    if (event === "setSettings") {
      this.settings(context, payload);
      pi?.socket?.send(JSON.stringify({ event: "didReceiveSettings", context: pi.uuid, payload: { settings: payload } }));
      return;
    }
    assert.ok(["setImage", "setTitle", "setState", "showAlert", "showOk"].includes(event), event);
    if (event === "setState") c.state = payload.state;
    if (event === "setTitle" || event === "setImage") assert.equal(payload.target, 0);
    if (event === "setTitle") c.title = payload.title;
    if (event === "setImage") {
      assert.ok(payload.image.startsWith(svgPrefix));
      const encoded = payload.image.slice(svgPrefix.length);
      const svg = decodeURIComponent(encoded);
      assert.equal(encoded, encodeURIComponent(svg));
      assert.ok(svg.startsWith("<svg ") && svg.endsWith("</svg>"));
      c.svg = svg;
      if (c.controller === "Knob") c.feedback = readKnob(svg);
      // The upstream assertions compare base64 images byte-for-byte.
      c.image = "data:image/svg+xml;base64," + Buffer.from(svg).toString("base64");
      m = { ...m, payload: { ...payload, image: c.image } };
    }
    this.records.push({ ...m, at: performance.now() });
  }
  visual(id) {
    const { state, image, title } = this.contexts.get(id);
    return { state, image, title };
  }
  feedback(id) {
    const { feedback, title } = this.contexts.get(id);
    return feedback && title ? { name: title, ...feedback, level: feedback.level.value } : {};
  }

  fromInspector(socket, m) {
    const pi = this.inspectors.get(m.context);
    assert.ok(pi?.socket === socket);
    const action = this.contexts.get(pi.context).action;
    if (m.event === "setSettings") this.settings(pi.context, m.payload);
    else {
      assert.equal(m.event, "sendToPlugin");
      if (m.action) assert.equal(m.action, action);
      this.send({ event: m.event, action, context: pi.context, payload: m.payload });
    }
  }
  prepareInspector(context) {
    const pi = { uuid: "pi-" + context, context, messages: [] };
    this.inspectors.set(pi.uuid, pi);
    return pi;
  }
  async openInspector(context) {
    const pi = this.prepareInspector(context);
    const client = new WebSocket("ws://127.0.0.1:" + this.port);
    client.on("message", raw => { pi.messages.push(JSON.parse(raw.toString())); this.emit("pi"); });
    await once(client, "open");
    client.send(JSON.stringify({ event: "registerPropertyInspector", uuid: pi.uuid }));
    await this.wait(() => pi.socket);
    const request = (requestId = "pi1") => client.send(JSON.stringify({ event: "sendToPlugin",
      action: this.contexts.get(context).action, context: pi.uuid, payload: { op: "getOptions", requestId } }));
    return { client, pi, request };
  }
  async closeInspector(id) {
    const pi = this.inspectors.get("pi-" + id);
    if (!pi) return;
    this.event("propertyInspectorDidDisappear", id);
    await this.fence();
    pi.socket?.close();
    this.inspectors.delete(pi.uuid);
  }

  async wait(condition, timeout = 4000) {
    await until(this, "record", () => {
      if (this.errors.length) throw this.errors[0];
      if (this.exit) throw new Error("Plugin exited " + JSON.stringify(this.exit) + this.output);
      return condition();
    }, timeout);
    // A knob's new value and name arrive in separate WebSocket frames.
    if ([...this.contexts.values()].some(c => c.controller === "Knob")) await this.fence();
  }
  assertBudget() {
    for (const r of this.records) {
      const batch = this.records.filter(x => x.context === r.context && x.at <= r.at && x.at > r.at - 1000);
      assert.ok(batch.length <= 10, r.context + " exceeded 10 calls/s: " + batch.map(x => x.event));
    }
  }
  async close() {
    if (this.socket?.readyState === WebSocket.OPEN) {
      for (const pi of this.inspectors.values()) await this.closeInspector(pi.context);
      this.send({ event: "deviceDidDisconnect", device });
      this.socket.close();
    }
    if (this.child && !this.exit) {
      try { await until(this, "record", () => this.exit, 2000); }
      catch { this.child.kill(); await once(this.child, "exit"); }
    }
    for (const s of this.server.clients) s.terminate();
    await new Promise(resolve => this.server.close(resolve));
    if (this.errors.length) throw this.errors[0];
    assert.deepEqual(this.exit, { code: 0, signal: null }, this.output);
    this.assertBudget();
  }
}
