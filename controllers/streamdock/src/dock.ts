import { once } from "node:events";
import WebSocket from "ws";
import { KeyRenderer } from "../../../streamdeck/src/ui/key-renderer.js";
import { imageURL, knobVisual, type FeedbackPayload } from "./images.js";
export type { FeedbackPayload };

declare const DOCK_UUID: string; // supplied by the same build that writes manifest.json

type Device = { id: string };
type Controller = "Keypad" | "Knob";
type OutputOptions = { target?: 0 | 1 | 2; state?: number };
type ActionEvent<S, P = unknown> = { action: DockAction<S>; payload: P };
export type KeyAction<S> = DockAction<S>;
export type DialAction<S> = DockAction<S>;
export type WillAppearEvent<S> = ActionEvent<S, { settings: S; isInMultiAction?: boolean }>;
export type DidReceiveSettingsEvent<S> = WillAppearEvent<S>;
export type WillDisappearEvent<S> = ActionEvent<S>;
export type KeyDownEvent<S> = ActionEvent<S>;
export type DialDownEvent<S> = ActionEvent<S>;
export type DialUpEvent<S> = ActionEvent<S>;
export type DialRotateEvent<S> = ActionEvent<S, { ticks: number; pressed: boolean }>;
export type PropertyInspectorDidAppearEvent<S> = ActionEvent<S>;
export type PropertyInspectorDidDisappearEvent<S> = ActionEvent<S>;
export type SendToPluginEvent<P, S> = ActionEvent<S, P>;

export class SingletonAction<S> {
  onWillAppear?(ev: WillAppearEvent<S>): void;
  onWillDisappear?(ev: WillDisappearEvent<S>): void;
  onDidReceiveSettings?(ev: DidReceiveSettingsEvent<S>): void;
  onKeyDown?(ev: KeyDownEvent<S>): void;
  onDialDown?(ev: DialDownEvent<S>): void;
  onDialUp?(ev: DialUpEvent<S>): void;
  onDialRotate?(ev: DialRotateEvent<S>): void;
  onPropertyInspectorDidAppear?(ev: PropertyInspectorDidAppearEvent<S>): void;
  onPropertyInspectorDidDisappear?(ev: PropertyInspectorDidDisappearEvent<S>): void;
  onSendToPlugin?(ev: SendToPluginEvent<unknown, S>): void;
}

const ids = new WeakMap<Function, string>();
export function action({ UUID }: { UUID: string }) {
  return (ctor: Function): void => { ids.set(ctor, DOCK_UUID + UUID.slice(UUID.lastIndexOf("."))); };
}

const [, , , port, , uuid, , registerEvent, , rawInfo] = process.argv;
if (!port || !/^\d+$/.test(port) || Number(port) < 1 || Number(port) > 65535 || !uuid || !registerEvent || !rawInfo)
  throw new Error("Invalid Stream Dock launch arguments");
const info = JSON.parse(rawInfo);
if (typeof info?.application?.language !== "string") throw new Error("Missing Stream Dock application language");

let socket: WebSocket;
function send(event: string, context?: string, payload?: unknown, action?: string) {
  socket.send(JSON.stringify({ event, context, action, payload }));
}

class DockAction<S> {
  readonly device: Device;
  private width = 144;
  private height = 144;
  private svg = "";
  private readonly knob?: KeyRenderer;

  constructor(readonly id: string, readonly uuid: string, device: string, private readonly controller: Controller) {
    this.device = { id: device };
    if (this.isDial()) {
      this.width = 200;
      this.height = 100;
      // One setFeedback can require three Dock messages. Budget and deduplicate them like a key.
      this.knob = new KeyRenderer({
        setState: state => this.setState(state),
        setImage: svg => this.setImage(svg),
        setTitle: title => this.setTitle(title),
        showAlert: async () => send("showAlert", id)
      });
    }
  }
  isKey() { return this.controller === "Keypad"; }
  isDial() { return this.controller === "Knob"; }
  dispose() { this.knob?.dispose(); }

  resize(width: number, height: number) {
    if (Number.isInteger(width) && Number.isInteger(height) && width > 0 && height > 0 &&
        (width !== this.width || height !== this.height)) {
      this.width = width;
      this.height = height;
      if (this.svg) this.draw();
    }
  }
  private draw(options?: OutputOptions) {
    send("setImage", this.id, { target: 0, ...options, image: imageURL(this.svg, this.width, this.height) });
  }
  async setImage(image: string, options?: OutputOptions) {
    this.svg = this.isDial() ? image : Buffer.from(image.slice(image.indexOf(",") + 1), "base64").toString("utf8");
    this.draw(options);
  }
  async setTitle(title: string, options?: OutputOptions) { send("setTitle", this.id, { target: 0, ...options, title }); }
  async setState(state: 0 | 1) { send("setState", this.id, { state }); }
  async setSettings(settings: Partial<S>) { send("setSettings", this.id, settings); }
  async setFeedback(value: FeedbackPayload) { this.knob?.render(knobVisual(value)); }
  async showAlert() {
    if (this.knob) this.knob.alert();
    else send("showAlert", this.id);
  }
  async showOk() { send("showOk", this.id); }
}

const handlers = new Map<string, SingletonAction<unknown>>();
const visible = new Map<string, DockAction<unknown>>();
const disconnect = new Set<(ev: { device: Device }) => void>();
let inspector: DockAction<unknown> | undefined;

function closeInspector(action: DockAction<unknown>) {
  if (inspector !== action) return;
  inspector = undefined;
  handlers.get(action.uuid)?.onPropertyInspectorDidDisappear?.({ action, payload: {} });
}

function remove(action: DockAction<unknown>) {
  closeInspector(action);
  action.dispose();
  visible.delete(action.id);
}

// Only route the events the LiveMix actions consume. keyUp and touch never trigger a command.
function receive(raw: WebSocket.RawData) {
  const { event, context, action: id, device, payload = {} } = JSON.parse(raw.toString());
  if (event === "deviceDidDisconnect") {
    for (const a of visible.values()) if (a.device.id === device) remove(a);
    for (const listener of disconnect) listener({ device: { id: device } });
    return;
  }
  const handler = handlers.get(id);
  if (!handler || !context) return;
  let action = visible.get(context);
  if (event === "willAppear") {
    const controller = payload.controller;
    if (controller !== "Knob" && controller !== "Keypad") return;
    if (action) {
      handlers.get(action.uuid)?.onWillDisappear?.({ action, payload });
      remove(action);
    }
    action = new DockAction(context, id, device, controller);
    visible.set(context, action);
  }
  if (!action || action.uuid !== id) return;
  const ev = { action, payload };
  if (event === "willDisappear") {
    handler.onWillDisappear?.(ev);
    remove(action);
    return;
  }
  action.resize(payload.width, payload.height);
  switch (event) {
    case "willAppear": handler.onWillAppear?.(ev); break;
    case "didReceiveSettings": handler.onDidReceiveSettings?.(ev); break;
    case "keyDown": if (action.isKey()) handler.onKeyDown?.(ev); break;
    case "dialDown": if (action.isDial()) handler.onDialDown?.(ev); break;
    case "dialUp": if (action.isDial()) handler.onDialUp?.(ev); break;
    case "dialRotate": if (action.isDial()) handler.onDialRotate?.(ev); break;
    case "propertyInspectorDidAppear":
      if (inspector) closeInspector(inspector);
      inspector = action;
      handler.onPropertyInspectorDidAppear?.(ev);
      break;
    case "propertyInspectorDidDisappear": closeInspector(action); break;
    case "sendToPlugin": if (inspector === action) handler.onSendToPlugin?.(ev); break;
  }
}

let logInfo = true;
export default {
  info,
  logger: {
    setLevel(level: string) { logInfo = level === "info"; },
    info(message: string) { if (logInfo) send("logMessage", undefined, { message }); }
  },
  actions: {
    registerAction(handler: SingletonAction<unknown>) {
      const id = ids.get(handler.constructor);
      if (!id || handlers.has(id)) throw new Error("Missing or duplicate Stream Dock action " + id);
      handlers.set(id, handler);
    }
  },
  ui: {
    get action() { return inspector; },
    async sendToPropertyInspector(payload: { context: string; [key: string]: unknown }) {
      if (inspector && inspector.id === payload.context)
        send("sendToPropertyInspector", inspector.id, payload, inspector.uuid);
    }
  },
  devices: {
    onDeviceDidDisconnect(listener: (ev: { device: Device }) => void) { disconnect.add(listener); }
  },
  async connect() {
    socket = new WebSocket("ws://127.0.0.1:" + port);
    socket.on("message", receive);
    socket.on("close", () => process.exit(0));
    socket.on("error", () => process.exit(1));
    await once(socket, "open");
    socket.send(JSON.stringify({ event: registerEvent, uuid }));
  }
};
