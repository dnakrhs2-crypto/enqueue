import assert from "node:assert/strict";
import { copyFileSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { isBuiltin } from "node:module";
import { dirname, resolve } from "node:path";
import { build } from "esbuild";
import { root, deck, source, original, entry, output, uuid, version, readJSON, ui } from "./project.mjs";

function write(name, contents) {
  const path = resolve(output, name);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, contents);
}
function json(name, value) { write(name, JSON.stringify(value, null, 2) + "\n"); }
function copy(name, from = name) {
  write(name, readFileSync(resolve(source, from)));
  return name;
}
const actionId = id => uuid + id.slice(original.UUID.length);
function dockAction(a) {
  const dial = a.Controllers.includes("Encoder");
  return {
    UUID: actionId(a.UUID), Name: a.Name, Tooltip: a.Tooltip,
    Icon: copy(a.Icon + ".svg", a.Icon + "@2x.svg"),
    PropertyInspectorPath: a.PropertyInspectorPath,
    Controllers: [dial ? "Knob" : "Keypad"],
    DisableAutomaticStates: true, UserTitleEnabled: false,
    SupportedInMultiActions: a.SupportedInMultiActions,
    States: a.States.map(s => ({
      Image: copy(s.Image + ".svg"), TitleAlignment: dial ? "top" : s.TitleAlignment, FontSize: String(s.FontSize)
    }))
  };
}

// Use the shipped entry point, decorators, actions and shared LiveMix connection unchanged on disk.
const connection = resolve(deck, "src/livemix/connection.ts");
const hello = /client:\s*\{\s*name:\s*"LiveMix Stream Deck",\s*version:\s*"[^"]+"\s*\}/g;
let substitutions = 0;
const result = await build({
  entryPoints: [resolve(deck, "src/plugin.ts")],
  alias: { "@elgato/streamdeck": resolve(root, "src/dock.ts") },
  tsconfig: resolve(root, "tsconfig.json"),
  bundle: true, platform: "node", target: "node20.8", format: "esm", write: false, metafile: true,
  charset: "utf8", minify: true,
  // ws is CommonJS. Use Node's built-ins, without optional native add-ons.
  banner: { js: 'import { createRequire } from "node:module"; const require = createRequire(import.meta.url);' },
  define: {
    DOCK_UUID: JSON.stringify(uuid),
    "process.env.WS_NO_BUFFER_UTIL": "true",
    "process.env.WS_NO_UTF_8_VALIDATE": "true"
  },
  plugins: [{
    name: "livemix-client",
    setup(builder) {
      builder.onLoad({ filter: /connection\.ts$/ }, ({ path }) => {
        if (path !== connection) return;
        const contents = readFileSync(path, "utf8").replace(hello, () => {
          substitutions++;
          return 'client: ' + JSON.stringify({ name: "LiveMix Stream Dock", version });
        });
        return { contents, loader: "ts" };
      });
    }
  }]
});
assert.equal(substitutions, 1, "Expected exactly one LiveMix hello client in connection.ts");
for (const { imports } of Object.values(result.metafile.outputs))
  for (const dep of imports) assert.ok(isBuiltin(dep.path), "Unbundled dependency " + dep.path);

// Run only the original icon functions. Bundling their TypeScript input also works on Node 20.
const icons = await build({
  stdin: { resolveDir: deck, contents: `
    export { brandPng } from "./tools/brand-png.mjs";
    export { categorySvg } from "./src/ui/artwork.ts";` },
  bundle: true, platform: "node", format: "esm", write: false, tsconfig: resolve(root, "tsconfig.json")
});
const { brandPng, categorySvg } = await import("data:text/javascript;base64," +
  Buffer.from(icons.outputFiles[0].contents).toString("base64"));

rmSync(output, { recursive: true, force: true });
write(entry, result.outputFiles[0].contents);
json("plugin/package.json", { type: "module" });
copyFileSync(resolve(root, "node_modules/ws/LICENSE"), resolve(output, "plugin/ws-LICENSE.txt"));
for (const file of ui) copy("ui/" + file);
const { Name, Description, Author, Category, Icon, CategoryIcon } = original;
write(Icon + ".png", brandPng(128));
write(CategoryIcon + ".svg", categorySvg(48) + "\n");
json("manifest.json", {
  SDKVersion: 3, Author, Name, Version: version, Description, Category,
  Icon: Icon + ".png", CategoryIcon: CategoryIcon + ".svg",
  CodePathWin: entry, Nodejs: { Version: "20" },
  Software: { MinimumVersion: "3.10.188.226" }, OS: [{ Platform: "windows", MinimumVersion: "10" }],
  Actions: original.Actions.map(dockAction)
});
for (const file of ["en.json", "ko.json"]) {
  const locale = readJSON(resolve(source, file));
  const actions = original.Actions.map(({ UUID }) => {
    const { Name, Tooltip } = locale[UUID];
    return [actionId(UUID), { Name, Tooltip }];
  });
  json(file, { Name: locale.Name, Category, ...Object.fromEntries(actions), Localization: locale.Localization });
}
console.log("Built", output, version);
