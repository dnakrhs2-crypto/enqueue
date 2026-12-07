/**
 * LiveMix's vector source, shared by runtime keys, generated assets and media.
 * Standalone so Node 24 can also import this file in the asset generators.
 * Coordinates: glyphs 24×24, keys/brand 144×144. Key titles belong below y=106.
 */
export const palette = {
  background: "#15171B", bar: "#1B1E24", card: "#1F2228", card2: "#272B32",
  line: "#2F343C", text: "#F1F2F4", dimText: "#98A0AB", accent: "#4C8DFF",
  lampOn: "#35D07F", lampOff: "#3A3F47", brand: "#E5302D", danger: "#FF5A5F",
  warning: "#FFB454", white: "#FFFFFF", auxOn: "#A78BFA"
} as const;
export type IconKind = "mic" | "fx" | "aux" | "all-mics" | "mic-mute-group" | "fx-mute-group" | "mic-mute-all" | "fx-mute-all" | "plugin-group" | "plugin-group-all" | "plugin-window" | "plugin-window-all" | "plugin-param" | "fx-send" | "fx-send-step" | "status";
export type Lamp = "on" | "off" | "muted-on" | "muted-off" | "disconnected" | "disabled" | "checking" | "version" | "missing" | "duplicate";
export type ActionLamp = "all-on" | "all-off" | "mixed" | "group-muted" | "group-clear" | "mute-every-muted" | "mute-every-clear" | "plugin-on" | "plugin-off" | "plugin-all-on" | "plugin-all-off" | "plugin-all-mixed" | "status-on" | "status-off";
export type Labels = { [key: string]: string };
/** Why a mic/FX/send is silent: its mute group, or the whole-mute switch (1.4.0 / LiveMix 0.18.0), named first. */
export type MuteCause = "group" | "all";
/** What a plugin-window key does when pressed (1.5.0 / LiveMix 0.22.0). */
export type WindowMode = "toggle" | "open" | "close";
export const xml = (s: string): string => s.replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&apos;" })[c]!);
export const svgDocument = (size: number, body: string, viewBox = 144): string =>
  '<svg xmlns="http://www.w3.org/2000/svg" width="' + size + '" height="' + size + '" viewBox="0 0 ' + viewBox + ' ' + viewBox + '">' + body + '</svg>';
const rect = (x: number, y: number, w: number, h: number, r: number, color: string): string =>
  '<rect x="' + x + '" y="' + y + '" width="' + w + '" height="' + h + '" rx="' + r + '" fill="' + color + '"/>';
const text = (label: string, y: number, size = 16, color: string = palette.text, x = 72): string =>
  '<text x="' + x + '" y="' + y + '" font-size="' + size + '" fill="' + color + '">' + xml(label) + '</text>';
const stroke = (body: string, color: string, width = 1.8): string =>
  '<g fill="none" stroke="' + color + '" stroke-width="' + width + '" stroke-linecap="round" stroke-linejoin="round">' + body + '</g>';
const mic = '<rect x="9" y="2" width="6" height="12" rx="3"/><path d="M6 10v2a6 6 0 0 0 12 0v-2M12 18v4M9 22h6"/>';
const fx = '<path d="M5 17V7h6M5 12h5M14 7l6 10M20 7l-6 10"/>';
const aux = '<path d="M1.4 17l3.7-10 3.7 10M2.7 13.6h4.8M10.4 7v7.3a2.7 2.7 0 0 0 5.4 0V7M17.6 7l5 10M22.6 7l-5 10"/>';
const brackets = '<path d="M6 2H3v20h3M18 2h3v20h-3"/>';
const digits = [
  "", "M10 9l2-2v10M10 17h4", "M9 9a3 3 0 0 1 6 0c0 2-6 5-6 8h6",
  "M9 7h6l-4 5h1a3 3 0 0 1 0 6H9", "M14 18V7l-6 7h9",
  "M15 7H9v5h3a3 3 0 0 1 0 6H9"
];
// A group number shrunk into a window's content area; the stroke is scaled back so it matches the frame.
const windowDigit = (index: number, cx: number, cy: number, scale: number): string =>
  '<g transform="translate(' + cx + ' ' + cy + ') scale(' + scale + ') translate(-12 -12.5)" stroke-width="' + (1.8 / scale).toFixed(2) + '"><path d="' + digits[Math.max(1, Math.min(5, index))] + '"/></g>';
export function glyph(kind: IconKind, color: string = palette.white, index = 1): string {
  let body: string;
  switch (kind) {
    case "mic": body = mic; break;
    case "fx": body = fx; break;
    case "aux": body = aux; break;
    case "all-mics": body = [4, 12, 20].map(x => '<rect x="' + (x - 2) + '" y="4" width="4" height="9" rx="2"/><path d="M' + (x - 3) + ' 11v2a3 3 0 0 0 6 0v-2M' + x + ' 16v4M' + (x - 2) + ' 20h4"/>').join(""); break;
    case "mic-mute-group": body = brackets + '<g transform="translate(4 3) scale(.667 .75)">' + mic + '</g>'; break;
    case "fx-mute-group": body = brackets + '<g transform="translate(2 2) scale(.833)">' + fx + '</g>'; break;
    case "mic-mute-all": body = '<g transform="translate(4 3) scale(.667 .75)">' + mic + '</g>'; break;
    case "fx-mute-all": body = '<g transform="translate(2 2) scale(.833)">' + fx + '</g>'; break;
    case "plugin-group": body = '<rect x="5" y="4" width="14" height="16" rx="3"/><path d="M2 8h3M2 16h3M19 8h3M19 16h3M9 1v3M15 1v3M9 20v3M15 20v3"/><path d="' + digits[Math.max(1, Math.min(5, index))] + '"/>'; break;
    case "plugin-group-all": body = '<path d="M7 2h11a3 3 0 0 1 3 3v13"/><rect x="4" y="5" width="14" height="16" rx="3"/><path d="M1 9h3M1 17h3M18 9h3M18 17h3M8 2v3M14 2v3"/><g transform="translate(-1 1)"><path d="' + digits[Math.max(1, Math.min(5, index))] + '"/></g>'; break;
    case "plugin-window": body = '<rect x="2.5" y="3" width="19" height="18" rx="3"/><path d="M2.5 7.5h19"/>' + windowDigit(index, 12, 14.3, 0.8); break;
    case "plugin-window-all": body = '<path d="M6 2.5h12.5a3 3 0 0 1 3 3v12"/><rect x="2.5" y="5.5" width="16" height="16" rx="3"/><path d="M2.5 9.5h16"/>' + windowDigit(index, 10.5, 15.6, 0.75); break;
    case "fx-send": body = '<path d="M5 16a8 8 0 1 1 14 0M12 12l4-5M9 21h6"/><circle cx="12" cy="12" r="1"/>'; break;
    // The plugin chip of plugin-group holding a turned knob: one parameter of one plugin (gom 2026-12-07: candidate 1).
    case "plugin-param": body = '<rect x="5" y="4" width="14" height="16" rx="3"/><path d="M2 8h3M2 16h3M19 8h3M19 16h3M9 1v3M15 1v3M9 20v3M15 20v3"/><circle cx="12" cy="12" r="3.8"/><path d="M12 12l2.7-2.7"/>'; break;
    case "fx-send-step": body = '<path d="M3 7h7M6.5 3.5v7M15 7h6M4 15h16v6H4zM8 16v4M12 16v4"/>'; break;
    case "status": body = '<circle cx="12" cy="12" r="9"/><path d="M12 3v8M6 10a6 6 0 1 0 12 0"/>'; break;
  }
  return stroke(body, color);
}
const placed = (body: string, x: number, y: number, size: number): string =>
  '<g transform="translate(' + x + ' ' + y + ') scale(' + size / 24 + ')">' + body + '</g>';
const pause = (stopped: boolean, labels: Labels): string => stopped
  ? '<path d="M123 9v12m8-12v12" stroke="' + palette.warning + '" stroke-width="3"><title>' + xml(labels.audioStopped!) + '</title></path>' : "";
const key = (body: string, size: number): string => svgDocument(size,
  rect(0, 0, 144, 144, 12, palette.background) + '<g text-anchor="middle" font-family="Segoe UI,Malgun Gothic,sans-serif" font-weight="600">' + body + '</g>');
const bounded = (value: number, max: number): number => Number.isFinite(value) ? Math.max(0, Math.min(max, Math.trunc(value))) : 0;

export function micSvg(lamp: Lamp, labels: Labels, stopped = false, unknownValue = false, size = 144, lampGlyph: "mic" | "fx" | "aux" = "mic", mutedBy: MuteCause = "group"): string {
  const on = lamp === "on" || lamp === "muted-on", muted = lamp.startsWith("muted-");
  let body: string, label = unknownValue ? "—" : "";
  if (["on", "off", "muted-on", "muted-off"].includes(lamp)) {
    // An ON FX lamp is the accent blue so an FX key never reads as a mic key (gom 2026-10-25: candidate 2).
    // An ON aux lamp is violet so it reads apart from mic and FX keys (gom 2026-11-14: candidate 1).
    const color = muted ? palette.danger : on ? lampGlyph === "fx" ? palette.accent : lampGlyph === "aux" ? palette.auxOn : palette.lampOn : palette.lampOff;
    body = '<circle cx="72" cy="39" r="30" fill="' + color + '"/>' + placed(glyph(lampGlyph), 51, 16, 42);
    if (muted) body += stroke('<path d="M49 18l46 43"/>', palette.white, 3);
    label = muted ? labels[on ? "originalOn" : "originalOff"]! : on ? labels.on! : labels.off!;
    if (muted) body += rect(22, 72, 100, 17, 5, palette.danger) + text(labels[mutedBy === "all" ? "mutedAll" : "muted"]!, 85, 12, palette.background);
  } else if (lamp === "disconnected") {
    body = stroke('<path d="M32 16v19l24 24 14-14-24-24H32M112 73V54L88 30 74 44l24 24h14M45 21l8-8M88 68l-8 8"/>', palette.dimText, 4)
      + stroke('<path d="M65 17l4 9M97 16l-7 7M34 65l8-3"/>', palette.danger, 3);
  } else if (lamp === "disabled") {
    body = rect(48, 37, 48, 38, 8, palette.lampOff)
      + stroke('<path d="M57 37V25a15 15 0 0 1 30 0v12M72 52v10"/>', palette.dimText, 4);
  } else if (lamp === "missing" || lamp === "duplicate") {
    body = '<rect x="43" y="13" width="58" height="58" rx="15" fill="none" stroke="' + palette.warning + '" stroke-width="3" stroke-dasharray="6 5"/>'
      + text(lamp === "duplicate" ? "!" : "?", 56, 37, palette.warning);
  } else if (lamp === "version") {
    body = stroke('<path d="M72 12l32 58H40zM72 32v17M72 59v1"/>', palette.warning, 4);
  } else {
    body = stroke('<path d="M95 28a27 27 0 1 0 2 30M95 14v16H79"/>', palette.accent, 4);
  }
  return key(body + pause(stopped, labels) + text(label, unknownValue ? 100 : muted ? 103 : 92, unknownValue ? 28 : muted ? 13 : 18), size);
}

export function actionSvg(lamp: ActionLamp, labels: Labels, count = 0, total = 0, stopped = false, group: "mic" | "fx" = "mic", size = 144, index = 1): string {
  count = bounded(count, 8); total = bounded(total, 8);
  index = Math.max(1, bounded(index, 5));
  const muteAll = lamp === "mute-every-muted" || lamp === "mute-every-clear";
  const muted = lamp === "group-muted" || lamp === "mute-every-muted", off = lamp.endsWith("off");
  const color = muted || lamp === "plugin-off" || lamp === "plugin-all-off" ? palette.danger : lamp === "mixed" || lamp === "plugin-all-mixed" ? palette.warning
    : lamp === "plugin-on" || lamp === "plugin-all-on" ? palette.accent : off ? palette.lampOff : palette.lampOn;
  let body: string, label = labels[off ? "off" : "on"]!, detail = "";
  if (lamp.startsWith("all") || lamp === "mixed") {
    body = [0, 1, 2].map(i => {
      const lit = lamp === "all-on" || (lamp === "mixed" && i < 2);
      return rect(21 + i * 36, 12, 30, 48, 12, lit ? palette.lampOn : palette.lampOff) + placed(glyph("mic"), 24 + i * 36, 22, 24);
    }).join("");
    if (lamp === "mixed") body += rect(55, 64, 34, 3, 1.5, palette.warning);
    label = labels[lamp === "mixed" ? "someOn" : off ? "allOff" : "allOn"]!; detail = count + "/" + total;
  } else if (lamp.startsWith("group") || muteAll) {
    body = placed(glyph(muteAll ? group === "mic" ? "mic-mute-all" : "fx-mute-all" : group === "mic" ? "mic-mute-group" : "fx-mute-group", color), 43, 7, 58);
    if (muted) body += stroke('<path d="M45 10l54 53"/>', palette.danger, 4);
    label = labels[muted ? "muteState" : "unmuteState"]!; detail = labels[muteAll ? "allTargets" : "targets"]!.replace("{count}", String(count));
  } else if (lamp.startsWith("plugin-all")) {
    body = placed(glyph("plugin-group", color, index), 43, 7, 58);
    label = labels[lamp === "plugin-all-mixed" ? "someOn" : off ? "allOff" : "allOn"]!; detail = count + "/" + total;
  } else if (lamp.startsWith("plugin")) {
    body = placed(glyph("plugin-group", color, count), 43, 7, 58);
  } else {
    body = placed(glyph("status", off ? palette.dimText : palette.lampOn), 43, 7, 58);
    label = labels[off ? "audioStopped" : "connected"]!;
  }
  return key(body + pause(stopped, labels) + text(label, 82, 16) + text(detail, 102, 13, palette.dimText), size);
}

/** Plugin-group window key: no on/off lamp (LiveMix does not publish window state), so the glyph stays neutral white.
 *  One window = one microphone, two stacked windows = every microphone, as the plugin-group / plugin-group-all keys. */
export function windowSvg(mode: WindowMode, all: boolean, index: number, labels: Labels, stopped = false, size = 144): string {
  index = Math.max(1, bounded(index, 5));
  const label = labels[mode === "open" ? "windowOpen" : mode === "close" ? "windowClose" : "windowToggle"]!;
  return key(placed(glyph(all ? "plugin-window-all" : "plugin-window", palette.white, index), 43, 7, 58) + pause(stopped, labels) + text(label, 82, 16), size);
}

export function sendSvg(percent: number, badge: string, labels: Labels, muted = false, stopped = false, size = 144, mutedBy: MuteCause = "group"): string {
  percent = Math.round(Math.max(0, Math.min(100, Number.isFinite(percent) ? percent : 0)));
  const color = muted ? palette.danger : percent > 0 ? palette.lampOn : palette.lampOff;
  const body = placed(glyph("fx-send-step", color), 15, 9, 28)
    + (muted ? text(labels[mutedBy === "all" ? "mutedAll" : "muted"]!, 48, 10, palette.danger, 34) : "")
    + rect(80, 12, 49, 25, 6, palette.card2) + text(badge, 30, 16, palette.white, 104.5)
    + text(percent + "%", 79, 34)
    + rect(18, 91, 108, 7, 3.5, palette.lampOff) + rect(18, 91, percent * 1.08, 7, 3.5, color);
  return key(body + pause(stopped, labels), size);
}
/** Width of a string in em for Segoe UI Semibold, estimated on the wide side (neither Node nor the host measures fonts). */
export function textEm(s: string): number {
  let w = 0;
  for (const ch of s) {
    const o = ch.codePointAt(0)!;
    if ((o >= 0x1100 && o <= 0x11FF) || (o >= 0x3000 && o <= 0x9FFF) || (o >= 0xAC00 && o <= 0xD7AF) || (o >= 0xF900 && o <= 0xFAFF) || (o >= 0xFF00 && o <= 0xFFEF)) w += 1;
    else if ("il.,:;'|!Ijft".includes(ch)) w += 0.3;
    else if (ch === " ") w += 0.27;
    else if ("mwMW%@".includes(ch)) w += 0.86;
    else if (ch === "-") w += 0.38;
    else if (/[A-Z0-9#+−=]/.test(ch)) w += 0.6;
    else w += 0.55;
  }
  return w;
}
/** A bare number a plugin sent unformatted (FabFilter in G-ProQ4: "0.0000000", "27.0062809") with two decimals at most; any other text as it is. */
export function tidyNumber(text: string): string {
  return /^[+\-]?\d+\.\d{4,}$/.test(text) ? String(Number(Number(text).toFixed(2))) : text;
}
/** A plugin value as number and unit: the unit is the plugin's label, or the trailing unit of a numeric text ("20 ms", "-3.5dB").
 *  Some plugins prefix their label with a colon (FabFilter: ":ms"); the key shows the unit alone. */
export function splitUnit(text: string, label: string): [string, string] {
  let value = text.trim(), unit = label.trim().replace(/^:\s*/, "");
  if (unit && value.length > unit.length && value.endsWith(unit)) value = value.slice(0, -unit.length).trimEnd();
  else if (!unit) {
    const m = /^([+\-−]?\d[\d.,]*)\s*([A-Za-zµ°%]+)$/.exec(value);
    if (m) { value = m[1]!; unit = m[2]!; }
  }
  value = tidyNumber(value);
  if (/^-\d/.test(value)) value = "−" + value.slice(1);
  return [value, unit];
}
/** The value: a big number and a small dimmed unit. With a unit the number is end-anchored and the unit start-anchored
 *  at one point, so a wrong width estimate shifts the pair but never overlaps it. Too long at the smallest size: cut with "…". */
function valueText(raw: string, label: string, cx: number, y: number, width: number, max: number, min = 15): string {
  let [value, unit] = splitUnit(raw, label);
  if (!value) { value = "—"; unit = ""; }
  const gap = 3, unitSize = (s: number): number => Math.max(11, Math.round(s / 2));
  const fits = (v: string, s: number): boolean => textEm(v) * s + (unit ? gap + textEm(unit) * unitSize(s) : 0) <= width;
  let size = max;
  while (size > min && !fits(value, size)) size--;
  for (let kept = Array.from(value); kept.length > 1 && !fits(value, size);) { kept = kept.slice(0, -1); value = kept.join("") + "…"; }
  if (!unit) return text(value, y, size, palette.text, cx);
  const us = unitSize(size), valueWidth = textEm(value) * size, x = cx - (valueWidth + gap + textEm(unit) * us) / 2 + valueWidth;
  return '<text x="' + x.toFixed(1) + '" y="' + y + '" font-size="' + size + '" fill="' + palette.text + '" text-anchor="end">' + xml(value) + '</text>'
    + '<text x="' + (x + gap).toFixed(1) + '" y="' + y + '" font-size="' + us + '" fill="' + palette.dimText + '" text-anchor="start">' + xml(unit) + '</text>';
}
/** Where the value sits: a filled bar (continuous), the lit one of 2-12 cells (choices), or a lit marker (more choices). */
function paramBar(fraction: number | undefined, steps: number, x: number, y: number, w: number, h: number): string {
  const track = rect(x, y, w, h, h / 2, palette.lampOff);
  if (fraction === undefined || !Number.isFinite(fraction)) return track;
  const f = Math.max(0, Math.min(1, fraction)), round = (n: number): number => Math.round(n * 100) / 100;
  if (steps >= 2 && steps <= 12) {
    const gap = 3, cell = (w - gap * (steps - 1)) / steps, current = Math.round(f * (steps - 1));
    return Array.from({ length: steps }, (_, i) => rect(round(x + i * (cell + gap)), y, round(cell), h, h / 2, i === current ? palette.accent : palette.lampOff)).join("");
  }
  if (steps > 12) return track + rect(round(x + f * (w - 12)), y, 12, h, h / 2, palette.accent);
  return track + (f > 0 ? rect(x, y, round(Math.max(h, f * w)), h, h / 2, palette.accent) : "");
}
/** What a press does, shown in the badge: set a target (lit while the value is there), step up or down, or go to the next choice. */
export type ParamBadge = { kind: "set"; target: string; value: number; active: boolean } | { kind: "step"; text: string } | { kind: "next" };
/** '=' and the target as the plugin writes it, short; the target in percent when the plugin gave no text. */
export function setBadgeLabel(target: string, value: number): string {
  const [number, unit] = splitUnit(target, "");
  const shown = "=" + (number ? number + (unit && Array.from(number + unit).length <= 5 ? unit : "") : Math.round(Math.max(0, Math.min(1, value)) * 100) + "%");
  const chars = Array.from(shown);
  return chars.length <= 6 ? shown : chars.slice(0, 5).join("") + "…";
}
/** Plugin parameter key (1.8.0 / LiveMix 0.26.0), laid out as the FX send step key (gom 2026-12-07: candidate 1):
 *  the glyph, the press badge, the plugin's value with its unit, and where the value sits. */
export function paramSvg(value: string, label: string, badge: ParamBadge, fraction: number | undefined, steps: number, labels: Labels, stopped = false, size = 144): string {
  const setLabel = badge.kind === "set" ? setBadgeLabel(badge.target, badge.value) : "";
  const width = setLabel && textEm(setLabel) * 15 > 43 ? Math.min(80, Math.ceil(textEm(setLabel) * 14 + 10)) : 49, cx = 129 - width / 2;
  let body = placed(glyph("plugin-param", palette.accent), 15, 9, 28)
    + rect(129 - width, 12, width, 25, 6, badge.kind === "set" && badge.active ? palette.accent : palette.card2);
  if (badge.kind === "set") body += text(setLabel, 30, textEm(setLabel) * 15 <= width - 6 ? 15 : 13, palette.white, cx);
  else if (badge.kind === "step") body += text(badge.text, 30, 16, palette.white, cx);
  else body += '<path d="M' + (cx - 4.2).toFixed(1) + ' 19.8l7.4 4.7-7.4 4.7z" fill="' + palette.white + '"/><path d="M' + (cx + 5.1).toFixed(1) + ' 19.8v9.3" stroke="' + palette.white + '" stroke-width="2.4" stroke-linecap="round"/>';
  body += valueText(value, label, 72, 79, 116, 34) + paramBar(fraction, steps, 18, 91, 108, 7);
  return key(body + pause(stopped, labels), size);
}
export function encoderSvg(size = 144, kind: IconKind = "fx-send"): string {
  return svgDocument(size, placed(glyph(kind), 24, 24, 96));
}

// Geometric ON lettering makes the brand independent of fonts, in SVG and PNG.
export type BrandShape = { fill: string } & (
  { kind: "rect"; x: number; y: number; w: number; h: number; r: number }
  | { kind: "polygon"; points: readonly (readonly [number, number])[] }
);
export const brandShapes: readonly BrandShape[] = [
  { kind: "rect", x: 0, y: 0, w: 144, h: 144, r: 0, fill: palette.background },
  { kind: "rect", x: 12, y: 12, w: 120, h: 120, r: 26, fill: palette.brand },
  { kind: "rect", x: 29, y: 49, w: 38, h: 46, r: 12, fill: palette.white },
  { kind: "rect", x: 39, y: 59, w: 18, h: 26, r: 4, fill: palette.brand },
  { kind: "polygon", points: [[78,95],[78,49],[88,49],[105,77],[105,49],[115,49],[115,95],[105,95],[88,67],[88,95]], fill: palette.white }
];
export function brandSvg(size = 512): string {
  return svgDocument(size, brandShapes.map(s => s.kind === "rect" ? rect(s.x, s.y, s.w, s.h, s.r, s.fill)
    : '<polygon points="' + s.points.map(p => p.join(",")).join(" ") + '" fill="' + s.fill + '"/>').join(""));
}
export function categorySvg(size = 28): string {
  return svgDocument(size, '<g fill="none" stroke="#FFFFFF" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="7" width="7" height="10" rx="2.5"/><path d="M14 17V7l7 10V7"/></g>', 24);
}
