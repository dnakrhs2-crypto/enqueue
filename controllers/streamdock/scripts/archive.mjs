import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { basename, dirname, resolve, sep } from "node:path";
import { unzipSync, zipSync } from "fflate";
import { original, output, archive, entry, uuid, version, source, folder, readJSON, ui } from "./project.mjs";

const load = name => readJSON(resolve(output, name));
const m = load("manifest.json");
assert.equal(basename(output), uuid + ".sdPlugin");
assert.equal(basename(archive), basename(output));
assert.match(folder, /^com\.[a-z0-9]+\.streamdock\.[a-z0-9]+\.sdPlugin$/);
assert.equal(m.SDKVersion, 3);
assert.equal(m.Version, version);
assert.match(m.Version, /^\d+\.\d+\.\d+$/);
assert.deepEqual(m.Nodejs, { Version: "20" });
assert.deepEqual(m.Software, { MinimumVersion: "3.10.188.226" });
assert.deepEqual(m.OS, [{ Platform: "windows", MinimumVersion: "10" }]);
assert.equal(m.CodePathWin, entry);
assert.deepEqual(load("plugin/package.json"), { type: "module" });

const files = new Set(["manifest.json", "ko.json", "en.json", entry, "plugin/package.json", "plugin/ws-LICENSE.txt"]);
function image(path, size) {
  assert.match(path, /^imgs\/[a-z0-9/-]+\.(svg|png)$/);
  const bytes = readFileSync(resolve(output, path));
  if (path.endsWith(".png")) {
    assert.deepEqual([bytes.readUInt32BE(16), bytes.readUInt32BE(20)], [size, size], path);
  } else {
    assert.ok(bytes.toString().includes(`width="${size}" height="${size}"`), path);
  }
  files.add(path);
}
image(m.Icon, 128);
image(m.CategoryIcon, 48);
for (const path of ui) files.add("ui/" + path);

const expected = original.Actions.map(a => a.UUID.replace(original.UUID + ".", uuid + "."));
assert.equal(new Set(expected).size, 17);
assert.deepEqual(m.Actions.map(a => a.UUID), expected);
const translations = [load("ko.json"), load("en.json")];
for (const [i, action] of m.Actions.entries()) {
  const src = original.Actions[i];
  const dial = src.Controllers.includes("Encoder");
  assert.deepEqual(action.Controllers, [dial ? "Knob" : "Keypad"]);
  assert.equal(action.Encoder, undefined);
  assert.equal(action.Name, src.Name);
  assert.equal(action.DisableAutomaticStates, true);
  assert.equal(action.UserTitleEnabled, false);
  assert.equal(action.SupportedInMultiActions, !dial);
  assert.equal(action.PropertyInspectorPath, "ui/inspector.html");
  files.add(action.PropertyInspectorPath);
  for (const locale of translations) assert.ok(locale[action.UUID]?.Name && locale[action.UUID].Tooltip, action.UUID);
  image(action.Icon, 40);
  assert.equal(action.States.length, src.States.length);
  for (const state of action.States) {
    assert.match(state.FontSize, /^\d+$/);
    image(state.Image, 72);
  }
}
assert.equal(m.Actions.filter(a => a.Controllers[0] === "Knob").length, 2);
for (const name of ui) {
  const path = "ui/" + name;
  assert.ok(readFileSync(resolve(output, path)).equals(readFileSync(resolve(source, path))), path);
}
const names = [...files].sort();
const actual = readdirSync(output, { recursive: true })
  .filter(name => statSync(resolve(output, name)).isFile()).map(name => name.split(sep).join("/")).sort();
assert.deepEqual(actual, names);
const contents = {};
for (const name of names) {
  const bytes = readFileSync(resolve(output, name));
  assert.ok(bytes.length, "Empty file " + name);
  contents[name] = bytes;
}

function checkZip(bytes) {
  const entries = unzipSync(bytes);
  const prefix = folder + "/";
  assert.deepEqual(Object.keys(entries).sort(), [prefix, ...names.map(name => prefix + name)], "Unexpected ZIP structure");
  for (const name of names) assert.ok(contents[name].equals(entries[prefix + name]), name);
}

// On a clean checkout validate the exact ZIP that pack would write. Also check a saved package if present.
const candidate = zipSync({ [folder]: contents }, { level: 9, mtime: new Date(2000, 0, 1) });
checkZip(candidate);
if (process.argv[2] === "pack") {
  mkdirSync(dirname(archive), { recursive: true });
  writeFileSync(archive, candidate);
}
if (existsSync(archive)) {
  const bytes = readFileSync(archive);
  checkZip(bytes);
  console.log(archive, bytes.length, "bytes", createHash("sha256").update(bytes).digest("hex"));
}
console.log("Validated", folder, version, "SDK 3 / Node 20 / 15 Keypad / 2 Knob /", names.length, "files");
