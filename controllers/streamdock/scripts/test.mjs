import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { cpSync, mkdtempSync, readdirSync, readFileSync, rmSync } from "node:fs";
import { basename, resolve } from "node:path";
import { build } from "esbuild";
import { node20 } from "./node20.mjs";
import { deck, source, root, output } from "./project.mjs";

const tmp = mkdtempSync(resolve(root, ".test-"));
try {
  // The existing helpers resolve fixtures/assets and the checker from cwd. Keep that cwd disposable.
  cpSync(resolve(deck, "tests/fixtures"), resolve(tmp, "tests/fixtures"), { recursive: true });
  const fixtures = resolve(tmp, basename(source));
  for (const asset of ["imgs", "layouts", "manifest.json", "ko.json", "en.json"])
    cpSync(resolve(source, asset), resolve(fixtures, asset), { recursive: true });
  cpSync(resolve(output, "ui"), resolve(fixtures, "ui"), { recursive: true });

  const options = {
    bundle: true, platform: "node", target: "node20.8", format: "esm", packages: "external",
    tsconfig: resolve(root, "tsconfig.json"), sourcemap: "inline", define: { DOCK_ROOT: JSON.stringify(output) },
    plugins: [{
      name: "stream-dock-host",
      setup(builder) {
        builder.onResolve({ filter: /\/fake-host\.mjs$/ }, () => ({ path: resolve(root, "tests/host.mjs") }));
        builder.onLoad({ filter: /[\\/]dial\.test\.ts$/ }, ({ path }) => {
          // Only the Elgato device-enum assertion in setup is host-specific.
          const original = readFileSync(path, "utf8");
          const setup = 'assert.equal(result.host.info.devices.find(d => d.id === "fake-plus")!.type, DeviceType.StreamDeckPlus);';
          assert.ok(original.includes(setup));
          const contents = original.replace('import { DeviceType } from "@elgato/streamdeck";', "")
            .replace(setup, 'assert.equal(result.host.contexts.get("a").controller, "Knob");');
          return { contents, loader: "ts" };
        });
      }
    }]
  };
  await build({ ...options, entryPoints: [resolve(deck, "tools/real_livemix_check.mjs")],
    outfile: resolve(tmp, "tools/real_livemix_check.mjs") });

  const suites = [deck, root].flatMap(dir => readdirSync(resolve(dir, "tests"))
    .filter(file => /\.test\.(mjs|ts)$/.test(file)).map(file => resolve(dir, "tests", file)));
  // A small number of workers keeps the timing tests serial within each suite.
  const runners = [];
  for (let i = 0; i < 4; i++) {
    const runner = resolve(tmp, "tests-" + i + ".mjs");
    const inputs = suites.filter((_, index) => index % 4 === i);
    await build({ ...options, outfile: runner, stdin: { resolveDir: root,
      contents: inputs.map(path => "import " + JSON.stringify(path)).join(";\n") } });
    runners.push(runner);
  }
  const result = spawnSync(node20, ["--enable-source-maps", "--test", "--test-reporter=spec", ...process.argv.slice(2), ...runners], {
    cwd: tmp, windowsHide: true, stdio: "inherit",
    env: { ...process.env, APPDATA: tmp, TEMP: tmp, TMP: tmp }
  });
  if (result.error) throw result.error;
  process.exitCode = result.status ?? 1;
} finally {
  rmSync(tmp, { recursive: true, force: true });
}
