/* The parameter rows use the inspector's existing Stream Deck socket. */
"use strict";
window.pluginParamInspector = function ({ dial, byId, option, choices, t, settings, save, requestParam }) {
  let chains = [], params = [], version, listKey, listRequest, detailKey, detail, detailRequest, previewTimer;
  let chain, slot, param, pending = false, shownText = "";
  const field = byId;
  const show = (id, visible) => { field(id + "-row").hidden = !visible; };
  const chainKey = c => c.kind === "master" ? "master" : c.kind + "/" + c.id;
  // A bare number a plugin sent unformatted (G-ProQ4: "0.0000000") with two decimals at most, as on the key.
  const tidy = text => /^[+\-]?\d+\.\d{4,}$/.test(text) ? String(Number(Number(text).toFixed(2))) : text;
  // A target the plugin cannot name (a VST2 has no call for it; LiveMix sends no text) reads as the key's badge does.
  const percent = value => Math.round(Math.max(0, Math.min(1, value)) * 100) + "%";
  function selected(items, id, name, idField = "id") {
    const origin = items.find(item => item[idField] === id);
    if (origin || settings().nameFallback === false || !name) return origin;
    const matches = items.filter(item => item.name === name);
    return matches.length === 1 ? matches[0] : undefined;
  }
  function refs() {
    const s = settings(), name = value => s.nameFallback !== false && value ? { name: value } : {};
    return { chain: { kind: s.chainKind, ...(s.chainKind === "master" ? {} : { id: s.chainId }), ...name(s.chainName) },
      slot: { id: s.slotId, ...name(s.slotName) }, ...(s.paramId ? { param: { id: s.paramId, ...name(s.paramName) } } : {}) };
  }
  for (const [id, label] of [["chain", t.chainLabel], ["plugin", t.pluginLabel], ["search", t.searchLabel], ["param", t.paramLabel], ["value", t.valueLabel]]) field(id + "-label").textContent = label;
  for (const id of ["chain", "plugin", "param", "fallback"]) show(id, true);
  show("mode", !dial); show("title", !dial); show("press", dial);
  field("use-current").textContent = t.useCurrent;
  choices("press", [["none", t.pressNone], ["default", t.pressDefault]]);
  choices("step", (dial ? [1, 5] : [1, 5, 10]).map(n => [n, n + "%"]));

  function renderParams() {
    const search = field("search").value.trim().toLocaleLowerCase(), select = field("param");
    const items = params.filter(p => p === param || p.name.toLocaleLowerCase().includes(search));
    const label = p => p.name + " · " + tidy(p.text);
    // Not in the list (loading, LiveMix closed, removed): the key's saved parameter, as the other rows show theirs.
    choices("param", [...(param ? [] : [["", settings().paramName || t.chooseParam]]), ...items.map(p => [p.id, label(p)])]);
    select.disabled = !params.length; select.value = param?.id ?? ""; select.title = param ? label(param) : "";
    show("search", params.length > 20);
  }
  function requestDetail(useCurrent = false) {
    clearTimeout(previewTimer);
    const s = settings(), preview = !dial && s.mode === "set" && !useCurrent ? s.value ?? 0 : undefined;
    const id = requestParam("getParamDetail", { ...refs(), ...(preview === undefined ? {} : { textFor: [preview] }) });
    detailRequest = { id, preview, useCurrent };
  }
  function render() {
    const s = settings(), select = field("chain");
    chain = s.chainKind === "master" ? chains.find(c => c.kind === "master")
      : selected(chains.filter(c => c.kind === s.chainKind), s.chainId, s.chainName);
    const chainLabel = c => c.kind === "master" ? t.master : c.name + (chains.filter(other => other.name === c.name).length > 1 ? " · " + c.id.slice(0, 8) : "");
    select.replaceChildren();
    if (!chain) select.append(option("", s.chainKind === "master" ? t.master : s.chainName || t.chooseChain));
    for (const [kind, label] of [["channel", t.micGroup], ["aux", t.auxGroup], ["fx", t.fxGroup]]) {
      const group = document.createElement("optgroup"); group.label = label;
      const items = chains.filter(c => c.kind === kind);
      for (const c of items) group.append(option(chainKey(c), chainLabel(c)));
      if (items.length) select.append(group);
    }
    if (chains.some(c => c.kind === "master")) select.append(option("master", t.master));
    // A long name is cut at the arrow: the whole of it is the tooltip.
    select.disabled = !chains.length; select.value = chain ? chainKey(chain) : ""; select.title = chain ? chainLabel(chain) : "";
    const slots = chain?.plugins ?? [], slotLabel = p => p.index + ". " + p.name;
    slot = selected(slots, s.slotId, s.slotName, "slotId");
    choices("plugin", [...(slot ? [] : [["", chain && !slots.length ? t.noPlugins : s.slotName || t.choosePlugin]]), ...slots.map(p => [p.slotId, slotLabel(p)])]);
    field("plugin").disabled = !slots.length; field("plugin").value = slot?.slotId ?? ""; field("plugin").title = slot ? slotLabel(slot) : "";
    if (chain && !slots.length) field("plugin").options[0].disabled = true;

    const { chain: location, slot: plugin } = refs();
    const nextList = slot ? JSON.stringify([version, location, plugin]) : undefined;
    if (nextList !== listKey) {
      listKey = nextList; params = []; field("search").value = "";
      listRequest = slot ? requestParam("getParams", { chain: location, slot: plugin }) : undefined;
    }
    param = selected(params, s.paramId, s.paramName);
    renderParams();
    const set = !dial && s.mode === "set";
    const nextDetail = param ? JSON.stringify([listKey, refs().param, set]) : undefined;
    if (nextDetail !== detailKey) {
      detailKey = nextDetail; detail = undefined; detailRequest = undefined; pending = false; clearTimeout(previewTimer);
      if (param) requestDetail();
    }
    const steps = param?.steps;
    choices("mode", [["set", t.setValue], ["up", t.increase], ["down", t.decrease], ...(steps ? [["next", t.nextValue]] : [])]);
    field("mode").value = s.mode ?? "up";
    show("step", steps === 0 && (dial || ["up", "down"].includes(s.mode ?? "up")));
    field("step").value = String(s.stepPercent ?? 1);
    field("press").value = s.pressMode ?? "none";
    // A plugin that does not report its default (a VST2 without VSTXML) has nothing to reset to.
    field("press").options[1].disabled = !!detail && detail.defaultValue === undefined;
    show("value", set);
    const labels = detail?.choices;
    field("value-choices").hidden = !labels; field("value-slider").hidden = !!labels;
    const value = s.value ?? 0;
    if (labels) {
      choices("value-choices", labels.map((label, index) => [index, label]));
      field("value-choices").value = String(Math.round(value * (steps - 1)));
    }
    const range = field("value-range");
    range.max = String(steps > 128 ? steps - 1 : 1000);
    range.value = String(Math.round(value * Number(range.max))); range.disabled = !param;
    // While the slider moves the last text stays, dimmed, until the plugin names the new value (no blank, no jump).
    if (!pending) shownText = s.valueText ? tidy(s.valueText) : param ? percent(value) : "";
    field("value-text").textContent = shownText; field("value-text").className = pending ? "pending" : "";
    field("use-current").hidden = !!labels; field("use-current").disabled = !param;
  }
  function change(patch) { save(patch); render(); }
  const resetParam = () => ({ paramId: "", paramName: "", ...(!dial ? { value: 0, valueText: "" } : {}) });
  field("chain").addEventListener("change", () => {
    const c = chains.find(item => chainKey(item) === field("chain").value);
    if (c) change({ chainKind: c.kind, chainId: c.id ?? "", chainName: c.name, slotId: "", slotName: "", ...resetParam() });
  });
  field("plugin").addEventListener("change", () => {
    const p = chain?.plugins.find(item => item.slotId === field("plugin").value);
    if (p) change({ slotId: p.slotId, slotName: p.name, ...resetParam() });
  });
  field("search").addEventListener("input", renderParams);
  field("param").addEventListener("change", () => {
    const p = params.find(item => item.id === field("param").value);
    if (p) change({ paramId: p.id, paramName: p.name, ...(!dial ? { value: p.value, valueText: p.text } : {}),
      ...(!dial && !p.steps && settings().mode === "next" ? { mode: "up" } : {}) });
  });
  field("value-choices").addEventListener("change", () => {
    const index = Number(field("value-choices").value);
    change({ value: index / (param.steps - 1), valueText: detail.choices[index] });
  });
  field("value-range").addEventListener("input", () => {
    const range = field("value-range");
    pending = true;
    change({ value: Number(range.value) / Number(range.max), valueText: "" });
    detailRequest = undefined; clearTimeout(previewTimer);
    previewTimer = setTimeout(() => requestDetail(), 150);
  });
  field("use-current").addEventListener("click", () => requestDetail(true));

  return {
    render,
    options(p) {
      if (version === p.chainListVersion) return;
      version = p.chainListVersion; chains = p.chains ?? []; render();
    },
    receive(p) {
      if (p.op === "params" && p.requestId === listRequest) {
        listRequest = undefined; params = p.params ?? []; render();
      } else if (p.op === "paramDetail" && p.requestId === detailRequest?.id) {
        const { preview, useCurrent } = detailRequest; detailRequest = undefined; detail = p.param; pending = false;
        if (detail) {
          param.text = detail.text; param.value = detail.value;
          if (useCurrent) save({ value: detail.value, valueText: detail.text });
          // A value the plugin cannot name (VST2: "") keeps the text read for it before (Use current value).
          else if (preview !== undefined && preview === (settings().value ?? 0) && detail.texts[0] && detail.texts[0] !== settings().valueText)
            save({ value: preview, valueText: detail.texts[0] });
          if (dial && detail.defaultValue === undefined && settings().pressMode === "default") save({ pressMode: "none" });
        }
        render();
      } else return;
      if (p.message) field("status").textContent = p.message;
    }
  };
};
