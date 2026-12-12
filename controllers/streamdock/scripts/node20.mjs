import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { resolve } from "node:path";
import { unzipSync } from "fflate";

// https://nodejs.org/dist/v20.8.1/SHASUMS256.txt
const zipHash = "90b27dab351a582edd3a8de2e8aaa80d95c41f19fe92ebbef83b9a45bac95d00";
const exeHash = "ccc62758d85434502141611b18af5fdbbc5c9087facaf4a7900d454f3d2fdd48";
const sha256 = bytes => createHash("sha256").update(bytes).digest("hex");
const base = "node-v20.8.1-win-x64";
const dir = resolve(".runtime", base);
export const node20 = resolve(dir, "node.exe");

if (!existsSync(node20)) {
  const url = "https://nodejs.org/dist/v20.8.1/" + base + ".zip";
  console.log("Downloading", url);
  const res = await fetch(url);
  assert.ok(res.ok, res.statusText);
  const archive = new Uint8Array(await res.arrayBuffer());
  assert.equal(sha256(archive), zipHash);
  const name = base + "/node.exe";
  const exe = unzipSync(archive, { filter: file => file.name === name })[name];
  assert.equal(sha256(exe), exeHash);
  mkdirSync(dir, { recursive: true });
  writeFileSync(dir + ".zip", archive);
  writeFileSync(node20, exe);
}
assert.equal(sha256(readFileSync(node20)), exeHash);
const version = execFileSync(node20, ["--version"], { windowsHide: true, encoding: "utf8" }).trim();
assert.equal(version, "v20.8.1");
console.log("Stream Dock runtime", version, node20);
