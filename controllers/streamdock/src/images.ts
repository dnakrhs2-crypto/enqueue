import send from "../../../streamdeck/com.gomtwigim.livemix.sdPlugin/layouts/fx-send.json";
import param from "../../../streamdeck/com.gomtwigim.livemix.sdPlugin/layouts/plugin-param.json";
import { palette, xml } from "../../../streamdeck/src/ui/artwork.js";

export type FeedbackPayload = {
  name: string;
  amount?: string;
  value?: string;
  mode?: string;
  level: { value: number; enabled: boolean };
  status: { value: string; font: { size: number } };
};

export function imageURL(svg: string, width: number, height: number): string {
  // Preserve the source viewBox, including its aspect ratio on a non-square display.
  const sized = svg.replace(/^(<svg [^>]*?)width="\d+" height="\d+"/,
    `$1width="${width}" height="${height}"`);
  return "data:image/svg+xml;charset=utf8," + encodeURIComponent(sized);
}

// SVG Tiny has no CSS ellipsis. Reserve a full em for wide glyphs and the ellipsis itself.
function fit(text: string, ems: number): string {
  const chars = Array.from(text.replace(/[\x00-\x1f\x7f-\x9f]/g, " "));
  let end = 0;
  for (const [i, char] of chars.entries()) {
    ems -= /[ ilI.,:;'!|]/.test(char) ? 0.32 : /[WMwm@%]/.test(char) ? 1 : /[A-Z]/.test(char) ? 0.75 : /[ -~]/.test(char) ? 0.62 : 1;
    if (ems >= 1) end = i + 1;
    if (ems < 0) return chars.slice(0, end).join("") + "…";
  }
  return chars.join("");
}

// Keep the two 200×100 layouts as the source of the rectangles, fonts and bar colors.
// Stream Dock draws the name in the space at the top via setTitle.
export function knobVisual(data: FeedbackPayload) {
  const layout = data.amount === undefined ? param : send;
  const parts = [`<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 200 100">`,
    `<rect width="200" height="100" fill="${palette.background}"/>`];
  let title = "";
  for (const item of layout.items) {
    const [x, y, w, h] = item.rect as [number, number, number, number];
    if (item.key === "level") {
      const bar = (id: string, width: number, color: string) =>
        `<rect id="${id}" x="${x}" y="${y}" width="${width}" height="${h}" fill="${color}"/>`;
      parts.push(bar("track", w, item.bar_bg_c!));
      if (data.level.enabled) parts.push(bar("level", w * data.level.value / 100, item.bar_fill_c!));
      continue;
    }
    const font = item.key === "status" ? data.status.font : item.font!;
    if (item.key === "name") {
      title = fit(data.name, w / font.size);
      continue;
    }
    const value = item.key === "status" ? data.status.value : data[item.key as "amount" | "value" | "mode"];
    const center = item.alignment !== "left";
    const weight = item.font?.weight ?? 400;
    parts.push(`<text id="${item.key}" x="${center ? x + w / 2 : x}" y="${y + h / 2 + font.size * 0.34}"` +
      ` text-anchor="${center ? "middle" : "start"}" font-family="Segoe UI,Malgun Gothic,sans-serif"` +
      ` font-size="${font.size}" font-weight="${weight}" fill="${palette.text}">${xml(fit(value ?? "", w / font.size))}</text>`);
  }
  return { state: 0 as const, title, image: parts.join("") + "</svg>" };
}
