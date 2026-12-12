import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { fileURLToPath } from "node:url";

export const root = fileURLToPath(new URL("../", import.meta.url));
export const deck = resolve(root, "../../streamdeck");
export const source = resolve(deck, "com.gomtwigim.livemix.sdPlugin");
export const readJSON = path => JSON.parse(readFileSync(path, "utf8"));
export const original = readJSON(resolve(source, "manifest.json"));
export const { version } = readJSON(resolve(root, "package.json"));
export const uuid = "com.gomtwigim.streamdock.livemix";
export const folder = uuid + ".sdPlugin";
export const output = resolve(root, "build", folder);
export const archive = resolve(root, "dist", folder);
export const entry = "plugin/index.js";
export const ui = ["inspector.html", "inspector.css", "strings.js", "plugin-params.js", "inspector.js"];
