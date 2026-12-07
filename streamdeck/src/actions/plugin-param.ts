import { isDeepStrictEqual } from "node:util";
import streamDeck, { action, type DialRotateEvent, type PropertyInspectorDidDisappearEvent } from "@elgato/streamdeck";
import type { JsonObject } from "@elgato/utils";
import { pluginTarget, type ActionSettings } from "../livemix/bindings.js";
import type { CommandQueue } from "../livemix/command-queue.js";
import { ConnectionError, type LiveMixConnection } from "../livemix/connection.js";
import { fxMuteCause, micMuteCause } from "../livemix/muted.js";
import { listParams, paramDetail, paramQueueKey, PluginParamWatch } from "../livemix/plugin-params.js";
import { isChainRef, isSlotRef, isPluginRef, isFraction, type PluginChain, type PluginTarget, type Snapshot, type WatchedParam } from "../livemix/protocol.js";
import { splitUnit, tidyNumber } from "../ui/artwork.js";
import type { Language, StringKey } from "../ui/i18n.js";
import { displayName, keyImage, paramImage, statusTitle, type Lamp, type ParamBadge } from "../ui/key-renderer.js";
import { LiveMixAction, type ActionContext } from "./base.js";

const missing: Record<string, StringKey> = { CHANNEL_NOT_FOUND: "missing", FX_NOT_FOUND: "missing", AUX_NOT_FOUND: "missing",
  PLUGIN_NOT_FOUND: "pluginMissing", PARAM_NOT_FOUND: "paramMissing" };
type Found = Extract<WatchedParam, { found: true }>;

abstract class ParamAction extends LiveMixAction {
  private catalogue?: { inspector: LiveMixAction["inspector"]; version: number; chains?: PluginChain[]; message?: string; timer?: ReturnType<typeof setTimeout> };
  private chainListVersion = 0;
  constructor(c: LiveMixConnection, q: CommandQueue, l: Language, protected readonly watch: PluginParamWatch, kind: "plugin-param" | "plugin-param-dial") {
    super(c, q, l, kind, "pluginParams");
  }
  protected override configureContext(c: ActionContext): void {
    this.watch.configure(c.id, c.valid ? pluginTarget(c.settings) : undefined, () => {
      if (this.contexts.get(c.id) !== c) return;
      c.error = undefined; this.render(c);
      if (this.inspector?.context === c.id) this.sendOptions();
    });
  }
  protected override removeContext(id: string): void {
    this.watch.remove(id);
    if (this.inspector?.context === id) this.clearCatalogue();
  }
  override onPropertyInspectorDidDisappear(ev: PropertyInspectorDidDisappearEvent<ActionSettings>): void {
    if (this.inspector?.context === ev.action.id) this.clearCatalogue();
    super.onPropertyInspectorDidDisappear(ev);
  }
  protected override errorKey(error: unknown): StringKey {
    if (error instanceof ConnectionError) {
      if (error.code === "UNSUPPORTED") return "version";
      if (missing[error.code]) return missing[error.code]!;
    }
    return super.errorKey(error);
  }
  protected override fail(c: ActionContext, error: unknown): void {
    if (error instanceof ConnectionError && missing[error.code]) this.watch.missing(c.id, error.code);
    super.fail(c, error);
  }
  protected override problem(c: ActionContext, title: string, lamp: Lamp): void {
    if (this.connection.ready && !this.connection.capabilities.includes("pluginParams")) {
      title = this.t("version"); lamp = "version";
    }
    c.problem = title;
    const name = c.settings.shortTitle || c.settings.paramName || "";
    const watched = this.watch.value(c.id);
    const reason = lamp === "missing" && watched?.found === false && missing[watched.code];
    c.key?.render({ state: 0, image: keyImage(lamp, this.language), title: reason && name ? displayName(name).split("\n")[0] + "\n" + title : statusTitle(title) });
    c.feedback?.render({ name: "LiveMix", value: "—", level: { value: 0, enabled: false }, status: { value: title, font: { size: 16 } } });
  }
  protected override draw(c: ActionContext, s: Snapshot): void {
    const { chainKind, chainId, chainName } = c.settings;
    const locations = chainKind === "channel" ? s.state.channels : chainKind === "aux" ? s.state.auxes : chainKind === "fx" ? s.state.fx : undefined;
    const origin = locations?.find(item => item.id === chainId);
    if (origin && origin.name !== chainName) {
      this.rename(c, { chainName: origin.name });
      this.configureContext(c);
    }
    const target = pluginTarget(c.settings);
    if (!target) throw new ConnectionError("INVALID_SETTINGS");
    const p = this.watch.value(c.id);
    if (!p) { this.problem(c, this.t("checking"), "checking"); return; }
    if (!p.found) throw new ConnectionError(p.code);
    if (c.key) {
      const { mode, shortTitle, stepPercent, value = 0, valueText = "" } = c.settings;
      if (mode === "next" && !p.steps) throw new ConnectionError("INVALID_SETTINGS");
      // A choice is at the target when it is the same step; a continuous value within half a percent (plugins round what they store).
      const step = (v: number): number => Math.round(v * (p.steps - 1));
      const badge: ParamBadge = mode === "set" ? { kind: "set", target: valueText, value, active: p.steps ? step(p.value) === step(value) : Math.abs(p.value - value) < 0.005 }
        : mode === "next" ? { kind: "next" } : { kind: "step", text: (mode === "down" ? "−" : "+") + (p.steps ? "1" : stepPercent + "%") };
      const fraction = p.steps ? step(p.value) / (p.steps - 1) : p.value;
      c.key.render({ state: 0, image: paramImage(p.text, p.label, badge, fraction, p.steps, this.language, !s.state.audio.running), title: displayName(shortTitle || p.name) });
    } else {
      const match = <T extends { id: string; name: string }>(items: T[]) => items.find(i => i.id === target.chain.id) ?? items.find(i => i.name === p.chainName);
      const channel = target.chain.kind === "channel" && match(s.state.channels);
      const fx = target.chain.kind === "fx" && match(s.state.fx);
      const cause = channel ? micMuteCause(s.state, channel) : fx ? fxMuteCause(s.state, fx) : undefined;
      const status = c.error ?? (cause ? this.t(cause === "all" ? "muteAllApplied" : "muteApplied") : !s.state.audio.running ? this.t("audioStopped") : p.plugin);
      const unit = splitUnit(p.text, p.label)[1], shown = tidyNumber(p.text.trim());
      const text = shown + (unit && !shown.endsWith(unit) ? " " + unit : "");   // "350.0" + ":ms" → "350.0 ms", "0.0000000" + "dB" → "0 dB"
      c.feedback!.render({ name: p.name, value: text, level: { value: p.value * 100, enabled: true }, status: { value: status, font: { size: 13 } } });
    }
  }
  protected async withParam(c: ActionContext, input: (target: PluginTarget, value: Found) => Promise<void>): Promise<void> {
    const target = pluginTarget(c.settings), generation = c.generation;
    if (!target) throw new ConnectionError("INVALID_SETTINGS");
    const current = this.watch.value(c.id);
    if (current?.found) return input(target, current);
    const p = await this.watch.read(c.id);
    if (this.contexts.get(c.id) === c && c.generation === generation) await input(target, p);
  }
  private clearCatalogue(): void {
    clearTimeout(this.catalogue?.timer);
    this.catalogue = undefined;
  }
  private async refreshCatalogue(catalogue: NonNullable<ParamAction["catalogue"]>): Promise<void> {
    const current = () => this.catalogue === catalogue && this.inspector === catalogue.inspector;
    if (!current()) return;
    let chains = catalogue.chains, message: string | undefined;
    try {
      const ack = await this.connection.command({ command: "listPluginChains", args: {} });
      chains = ack.result.chains as PluginChain[];
    } catch (error) { message = this.t(this.errorKey(error)); }
    if (!current()) return;
    const changed = !isDeepStrictEqual(chains, catalogue.chains);
    if (changed || message !== catalogue.message) {
      catalogue.chains = chains; catalogue.message = message;
      if (changed) this.chainListVersion++;
      this.sendOptions();
    }
    catalogue.timer = setTimeout(() => void this.refreshCatalogue(catalogue), 1000);
  }
  protected override inspectorOptions(ready: boolean): JsonObject | undefined {
    if (!ready || !this.connection.capabilities.includes("pluginParams")) { this.clearCatalogue(); return { chains: [] }; }
    const inspector = this.inspector, version = this.connection.store.structureVersion;
    if (!this.catalogue || this.catalogue.inspector !== inspector || this.catalogue.version !== version) {
      this.clearCatalogue();
      this.catalogue = { inspector, version };
      void this.refreshCatalogue(this.catalogue);
    }
    if (!this.catalogue.chains && !this.catalogue.message) return;
    return { chains: this.catalogue.chains ?? [], ...(this.catalogue.chains ? { chainListVersion: this.chainListVersion } : {}),
      ...(this.catalogue.message ? { message: this.catalogue.message } : {}) };
  }
  protected override async inspectorRequest(c: ActionContext, payload: JsonObject): Promise<void> {
    const { op, requestId, chain, slot, param, textFor } = payload;
    if ((op !== "getParams" && op !== "getParamDetail") || !this.connection.ready || !this.connection.capabilities.includes("pluginParams")) return;
    const inspector = this.inspector, version = this.connection.store.structureVersion;
    let result: JsonObject;
    try {
      if (!isChainRef(chain) || !isSlotRef(slot)) throw new ConnectionError("INVALID_SETTINGS");
      const location = c.settings.nameFallback ? chain : { kind: chain.kind, ...(chain.id ? { id: chain.id } : {}) };
      const plugin = c.settings.nameFallback ? slot : { id: slot.id };
      if (op === "getParams") result = await listParams(this.connection, location, plugin);
      else {
        if (!isPluginRef(param) || (textFor !== undefined && (!Array.isArray(textFor) || textFor.length > 64 || !textFor.every(isFraction)))) throw new ConnectionError("INVALID_SETTINGS");
        result = await paramDetail(this.connection, { chain: location, slot: plugin, param: c.settings.nameFallback ? param : { id: param.id } }, textFor);
      }
    } catch (error) { result = { message: this.t(this.errorKey(error)) }; }
    if (this.inspector === inspector && streamDeck.ui.action?.id === c.id && this.connection.store.structureVersion === version && this.connection.ready)
      await streamDeck.ui.sendToPropertyInspector({ ...result, op: op === "getParams" ? "params" : "paramDetail", context: c.id, requestId }).catch(() => {});
  }
}

@action({ UUID: "com.gomtwigim.livemix.plugin-param" })
export class PluginParamAction extends ParamAction {
  constructor(c: LiveMixConnection, q: CommandQueue, l: Language, w: PluginParamWatch) { super(c, q, l, w, "plugin-param"); }
  protected override pressKey(c: ActionContext): Promise<void> {
    const { mode, value, stepPercent } = c.settings, target = pluginTarget(c.settings);
    if (!target) throw new ConnectionError("INVALID_SETTINGS");
    const key = paramQueueKey(target);
    if (mode === "set") {
      const watched = this.watch.value(c.id);
      if (value === undefined) throw new ConnectionError("INVALID_SETTINGS");
      if (watched?.found === false && missing[watched.code]) throw new ConnectionError(watched.code);
      return this.queue.enqueue(key, c.id, () => ({ command: "setPluginParam", args: { ...target, value } }));
    }
    return this.queue.enqueue(key, c.id, async () => {
      const p = await this.watch.read(c.id);
      if (mode === "next" && !p.steps) throw new ConnectionError("INVALID_SETTINGS");
      const args = { ...target, count: mode === "down" ? -1 : 1, ...(mode === "next" ? { wrap: true } : p.steps ? {} : { size: stepPercent / 100 }) };
      return { command: "stepPluginParam", args };
    });
  }
}

@action({ UUID: "com.gomtwigim.livemix.plugin-param-dial" })
export class PluginParamDialAction extends ParamAction {
  constructor(c: LiveMixConnection, q: CommandQueue, l: Language, w: PluginParamWatch) { super(c, q, l, w, "plugin-param-dial"); }
  override onDialRotate(ev: DialRotateEvent<ActionSettings>): void {
    const c = this.contexts.get(ev.action.id); if (!c?.feedback) return;
    if (c.press) c.press.rotated = true;
    this.run(c, () => this.withParam(c, (target, p) => this.queue.rotateParam(paramQueueKey(target), c.id, target, ev.payload.ticks, p.steps ? undefined : c.settings.stepPercent / 100)));
  }
  protected override pressDial(c: ActionContext): Promise<void> {
    return this.withParam(c, (target, { defaultValue }) => {
      if (defaultValue === undefined) throw new ConnectionError("INVALID_SETTINGS");
      return this.queue.enqueue(paramQueueKey(target), c.id, () => ({ command: "setPluginParam", args: { ...target, value: defaultValue } }));
    });
  }
}
