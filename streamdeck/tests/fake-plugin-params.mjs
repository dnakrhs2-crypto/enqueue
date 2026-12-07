const uuid = id => typeof id === "string" && /^[0-9a-f]{32}$/.test(id) && /[1-9a-f]/.test(id);
const fraction = v => typeof v === "number" && v >= 0 && v <= 1;
const nameOK = ref => ref && (ref.name === undefined || typeof ref.name === "string");
const slotOK = ref => nameOK(ref) && uuid(ref.id);
const paramOK = ref => nameOK(ref) && typeof ref.id === "string" && ref.id.length > 0;
const chainOK = ref => nameOK(ref) && ["channel", "fx", "aux", "master"].includes(ref.kind) && (ref.kind === "master" ? ref.id === undefined : uuid(ref.id));
const targetOK = a => chainOK(a?.chain) && slotOK(a.slot) && paramOK(a.param);
const bounded = (text, max) => Array.from(text).slice(0, max).join("");
const defaultField = value => value === undefined ? {} : { defaultValue: value };

export function fixtureSlots(state) {
  const make = (id, name, steps, value, defaultValue, label = "") => ({ id, name, steps, value, ...defaultField(defaultValue), label });
  const params = [make("retune", "Retune Speed", 0, 0.2, 0.5, "ms"), make("scale", "Scale", 3, 0, 0.5),
    make("fine", "Fine steps", 256, 0, 1), ...Array.from({ length: 105 }, (_, i) => make(String(i), "Control " + (i + 1), 0, 0, 0))];
  const slots = new Map();
  slots.set(state.channels[0].id, [{ id: "88888888888848888888888888888888", name: "Auto-Tune Pro", index: 1, params }]);
  slots.set("master", [{ id: "99999999999949998999999999999999", name: "Master Gain", index: 2,
    params: [make("gain", "Gain", 0, 0.5, 1), make("trim", "Trim", 0, 0.3)] }]);
  return slots;
}
function chains(server) {
  const state = server.snapshot.state;
  return [...state.channels.map(c => ({ kind: "channel", id: c.id, name: c.name })),
    ...(state.auxes ?? []).map(c => ({ kind: "aux", id: c.id, name: c.name })),
    ...state.fx.map(c => ({ kind: "fx", id: c.id, name: c.name })), { kind: "master", name: "" }];
}
function lookup(items, ref) {
  const origin = items.find(i => i.id === ref.id);
  if (origin || !ref.name) return origin;
  const matches = items.filter(i => i.name === ref.name);
  return matches.length === 1 ? matches[0] : undefined;
}
function resolve(server, a) {
  const chain = lookup(chains(server).filter(c => c.kind === a.chain.kind), a.chain);
  if (!chain) return { code: { channel: "CHANNEL_NOT_FOUND", aux: "AUX_NOT_FOUND", fx: "FX_NOT_FOUND" }[a.chain.kind] };
  const slot = lookup(server.pluginSlots.get(chain.id ?? "master") ?? [], a.slot);
  if (!slot) return { code: "PLUGIN_NOT_FOUND" };
  const param = a.param && lookup(slot.params, a.param);
  return a.param && !param ? { code: "PARAM_NOT_FOUND" } : { chain, slot, param };
}
function format(p, v) {
  if (p.steps) {
    const step = Math.round(v * (p.steps - 1));
    return p.id === "scale" ? ["Major", "Minor", "Chromatic"][step] : String(step);
  }
  return String(Math.round(v * 100)) + (p.label ? " " + p.label : "%");
}
function summary(p) { return { id: p.id, name: bounded(p.name, 64), value: p.value, text: bounded(format(p, p.value), 32), steps: p.steps, label: bounded(p.label, 16) }; }
function publish(server, client, all = false) {
  const values = [];
  for (const target of client.watched) {
    const { chain, slot, param, code } = resolve(server, target), key = target.key;
    const value = code ? { key, found: false, code } : { key, found: true, value: param.value, text: format(param, param.value),
      name: bounded(param.name, 64), ...defaultField(param.defaultValue), steps: param.steps, label: param.label, plugin: slot.name, chainName: chain.name };
    const serialized = JSON.stringify(value);
    if (all || client.lastParams.get(key) !== serialized) values.push(value);
    client.lastParams.set(key, serialized);
  }
  if (all || values.length) server.send(client, { v: 1, type: "pluginParams", ...server.context(), values });
}
export function executeParams(server, client, m) {
  const a = m.args, cmd = m.command, fail = code => server.error(client, m.id, code);
  if (!server.pluginParams) return fail("UNKNOWN_COMMAND");
  if (server.behavior.sessionLoading) return fail("SERVER_BUSY");
  let result, changed = false;
  if (cmd === "listPluginChains") {
    result = { chains: chains(server).map(chain => ({ ...chain, plugins: (server.pluginSlots.get(chain.id ?? "master") ?? [])
      .map(({ id, name, index }) => ({ slotId: id, name, index })) })) };
  } else if (cmd === "watchPluginParams") {
    if (!Array.isArray(a?.params) || a.params.length > 64 || !a.params.every(p => targetOK(p) && typeof p.key === "string" && p.key && Array.from(p.key).length <= 64)
      || new Set(a.params.map(p => p.key)).size !== a.params.length) return fail("INVALID_ARGUMENT");
    result = { count: a.params.length };
  } else {
    if (!chainOK(a?.chain) || !slotOK(a.slot) || (cmd !== "listPluginParams" && !paramOK(a.param))) return fail("INVALID_ARGUMENT");
    const { chain, slot, param, code } = resolve(server, a);
    if (code) return fail(code);
    const resolved = { chain, slot: { id: slot.id, name: slot.name } };
    if (cmd === "listPluginParams") {
      if (!Number.isSafeInteger(a.offset) || a.offset < 0 || !Number.isInteger(a.limit) || a.limit < 1 || a.limit > 100) return fail("INVALID_ARGUMENT");
      result = { ...resolved, offset: a.offset, total: slot.params.length, params: slot.params.slice(a.offset, a.offset + a.limit).map(summary) };
    } else if (cmd === "getPluginParam") {
      if (a.textFor !== undefined && (!Array.isArray(a.textFor) || a.textFor.length > 64 || !a.textFor.every(fraction))) return fail("INVALID_ARGUMENT");
      result = { ...resolved, param: { ...summary(param), ...defaultField(param.defaultValue),
        ...(param.steps && param.steps <= 128 ? { choices: Array.from({ length: param.steps }, (_, i) => format(param, i / (param.steps - 1))) } : {}),
        ...(a.textFor ? { texts: a.textFor.map(v => format(param, v)) } : {}) } };
    } else {
      const steps = param.steps;
      let value;
      if (cmd === "setPluginParam") {
        if (!fraction(a.value)) return fail("INVALID_ARGUMENT");
        value = steps ? Math.round(a.value * (steps - 1)) / (steps - 1) : a.value;
      } else {
        if (!Number.isInteger(a.count) || a.count === 0 || Math.abs(a.count) > 20
          || (a.size !== undefined && (steps || !fraction(a.size) || !a.size))
          || (a.wrap !== undefined && (!steps || typeof a.wrap !== "boolean"))) return fail("INVALID_ARGUMENT");
        if (steps) {
          const next = Math.round(param.value * (steps - 1)) + a.count;
          value = (a.wrap ? ((next % steps) + steps) % steps : Math.min(steps - 1, Math.max(0, next))) / (steps - 1);
        } else value = Math.min(1, Math.max(0, param.value + a.count * (a.size ?? 0.01)));
      }
      changed = value !== param.value; param.value = value;
      if (changed) { server.snapshot.state.session.dirty = true; server.snapshot.revision++; }
      result = { value, text: format(param, value) };
    }
  }
  if (!server.behavior.omitAck) server.send(client, { v: 1, type: "ack", ...server.context(), id: m.id, changed, result });
  if (cmd === "watchPluginParams") {
    clearInterval(client.paramTimer); client.lastParams = new Map(); client.watched = a.params;
    publish(server, client, true);
    if (a.params.length) client.paramTimer = setInterval(() => publish(server, client), server.helloFixture.eventIntervalMs);
  }
  if (changed && !server.behavior.omitDelta) server.publishDelta();
  server.emit("command", m);
}
