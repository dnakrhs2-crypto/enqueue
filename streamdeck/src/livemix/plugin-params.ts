import { ConnectionError, type LiveMixConnection } from "./connection.js";
import type { ChainRef, ParamDetail, ParamEvent, ParamValue, PluginParam, PluginRef, PluginTarget, WatchedParam } from "./protocol.js";

type ResolvedSlot = { chain: ChainRef & { name: string }; slot: PluginRef & { name: string } };
export async function listParams(connection: LiveMixConnection, chain: ChainRef, slot: PluginRef) {
  const params: PluginParam[] = [];
  for (;;) {
    const ack = await connection.command({ command: "listPluginParams", args: { chain, slot, offset: params.length, limit: 100 } });
    const page = ack.result as ResolvedSlot & { total: number; params: PluginParam[] };
    params.push(...page.params);
    if (params.length >= page.total) return { chain: page.chain, slot: page.slot, total: page.total, params };
  }
}
export async function paramDetail(connection: LiveMixConnection, target: PluginTarget, textFor?: number[]) {
  const ack = await connection.command({ command: "getPluginParam", args: { ...target, ...(textFor ? { textFor } : {}) } });
  return ack.result as ResolvedSlot & { param: ParamDetail };
}
export function paramQueueKey({ chain, slot, param }: PluginTarget): string {
  return JSON.stringify(["plugin-param", chain.kind, chain.id, slot.id, param.id]);
}

type Found = Extract<WatchedParam, { found: true }>;
type Entry = { target: PluginTarget; changed: () => void; value?: WatchedParam; reading?: Promise<Found> };

/** Both action types replace one watch list on the shared LiveMix connection. */
export class PluginParamWatch {
  private readonly entries = new Map<string, Entry>();
  private sent = new Map<string, Entry>();
  private watchFailed = false;
  private timer?: ReturnType<typeof setTimeout>;
  constructor(private readonly connection: LiveMixConnection) {
    connection.on("status", () => this.schedule());
    connection.store.on("change", () => { if (this.watchFailed) this.schedule(); });
    connection.store.on("boundary", () => {
      this.sent.clear(); this.watchFailed = false;
      for (const entry of this.entries.values()) { entry.value = undefined; entry.reading = undefined; }
      this.schedule();
    });
    connection.on("pluginParams", (values: ParamEvent["values"]) => {
      for (const value of values) {
        const entry = this.entries.get(value.key);
        if (entry && this.sent.get(value.key) === entry) { entry.value = value; entry.changed(); }
      }
    });
    connection.on("paramEdit", ({ chain, slot, param }: PluginTarget, value: ParamValue) => {
      const key = paramQueueKey({ chain, slot, param });
      for (const entry of this.entries.values()) {
        if (entry.value?.found && paramQueueKey(entry.target) === key) {
          entry.value = { ...entry.value, ...value }; entry.changed();
        }
      }
    });
  }
  configure(key: string, target: PluginTarget | undefined, changed: () => void): void {
    if (!target) { this.remove(key); return; }
    const previous = this.entries.get(key);
    if (!previous || JSON.stringify(target) !== JSON.stringify(previous.target)) {
      const value = previous && paramQueueKey(previous.target) === paramQueueKey(target) ? previous.value : undefined;
      this.entries.set(key, { target, changed, value });
    }
    this.schedule();
  }
  remove(key: string): void { if (this.entries.delete(key)) this.schedule(); }
  value(key: string): WatchedParam | undefined { return this.entries.get(key)?.value; }
  missing(key: string, code: string): void {
    const entry = this.entries.get(key);
    if (entry) entry.value = { found: false, code };
  }
  async read(key: string): Promise<Found> {
    const entry = this.entries.get(key);
    if (!entry) throw new ConnectionError("INVALID_SETTINGS");
    if (this.watchFailed) this.schedule();
    else if (entry.value) {
      if (!entry.value.found) throw new ConnectionError(entry.value.code);
      return entry.value;
    }
    // Multi-actions can execute immediately on appearance, before the first watch notification.
    entry.reading ??= paramDetail(this.connection, entry.target).then(({ chain, slot, param }) => {
      const value = { ...param, found: true as const, plugin: slot.name, chainName: chain.name };
      entry.value = value; entry.changed(); return value;
    }).finally(() => { entry.reading = undefined; });
    return entry.reading;
  }
  private schedule(): void {
    clearTimeout(this.timer);
    if ((!this.entries.size && !this.sent.size) || !this.connection.capabilities.includes("pluginParams")) return;
    this.timer = setTimeout(() => {
      if (!this.connection.ready) return;
      const sent = new Map([...this.entries].slice(0, 64));
      this.sent = sent; this.watchFailed = false;
      const params = Array.from(sent, ([key, entry]) => ({ key, ...entry.target }));
      void this.connection.command({ command: "watchPluginParams", args: { params } }).catch((error: unknown) => {
        if (this.sent !== sent || !this.connection.ready || error instanceof ConnectionError && error.code === "SESSION_CHANGED") return;
        this.watchFailed = true;
        for (const entry of sent.values()) {
          entry.value = { found: false, code: error instanceof ConnectionError ? error.code : "COMMAND_FAILED" }; entry.changed();
        }
      });
    }, 100);
  }
}
