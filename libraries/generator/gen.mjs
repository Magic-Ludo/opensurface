// Regenerates ../openui-default.library.json from the upstream sources. See ../README.md.
// Bundles the upstream genui-lib schemas with every UI dependency stubbed, then runs toSpec().
// usage: node gen.mjs <upstream-repo> <out-dir>
import * as esbuild from "esbuild";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const [repo, out] = process.argv.slice(2).map((p) => path.resolve(p));
const here = path.dirname(fileURLToPath(import.meta.url));
const genui = path.join(repo, "packages/react-ui/src/genui-lib");
const core = path.join(repo, "packages/lang-core/src/index.ts");

const stubPlugin = {
  name: "stub",
  setup(b) {
    b.onResolve({ filter: /.*/ }, (a) => {
      if (a.kind === "entry-point" || a.namespace === "stub" || a.importer.includes("/node_modules/")) return null;
      if (a.path.endsWith("/_shared/icons/schema.ts")) return null;
      if (a.path === "@openuidev/react-lang") return { path: "react-lang", namespace: "shim" };
      if (a.path === "@openuidev/lang-core" || a.path === core) return { path: core };
      if (/^zod(\/|$)/.test(a.path)) return null;  // resolved normally, through nodePaths
      if (a.path.startsWith(".")) {
        const full = path.resolve(a.resolveDir, a.path);
        const fromCore = a.importer.startsWith(path.join(repo, "packages/lang-core"));
        if (full.startsWith(genui) || fromCore) return null;
        // The one schema that lives under components/: the Icon wire contract.
        if (full.endsWith("/components/_shared/icons")) return { path: full + "/schema.ts", namespace: "icons" };
        return { path: a.path.replace(/^(\.\.\/)+/, ""), namespace: "stub" };
      }
      if (a.path.startsWith("node:")) return { path: a.path, external: true };
      return { path: a.path, namespace: "stub" };
    });
    b.onLoad({ filter: /.*/, namespace: "icons" }, (a) => ({
      loader: "js",
      resolveDir: here,
      contents: `export { iconPropsSchema } from ${JSON.stringify(a.path)};
        export const IconWrapper = globalThis.__stub("icons").IconWrapper;`,
    }));
    b.onLoad({ filter: /.*/, namespace: "stub" }, (a) => ({
      loader: "js",
      contents: `module.exports = globalThis.__stub(${JSON.stringify(a.path)});`,
    }));
    b.onLoad({ filter: /.*/, namespace: "shim" }, () => ({
      loader: "js",
      resolveDir: here,
      contents: `export * from ${JSON.stringify(core)};
        import { markReactive } from ${JSON.stringify(core)};
        export function reactive(schema) { markReactive(schema); return schema; }
        const s = globalThis.__stub("react-lang-hooks");
        export const useFormName = s.useFormName, useSetFieldValue = s.useSetFieldValue,
          useTriggerAction = s.useTriggerAction, useGetFieldValue = s.useGetFieldValue,
          useStateField = s.useStateField, useFormValidation = s.useFormValidation,
          useIsQueryLoading = s.useIsQueryLoading, useIsStreaming = s.useIsStreaming,
          FormNameContext = s.FormNameContext, useCreateFormValidation = s.useCreateFormValidation,
          FormValidationContext = s.FormValidationContext;`,
    }));
  },
};

const prelude = `
globalThis.__log = new Set();
globalThis.__stub = (mod) => {
  const make = (p) => new Proxy(function(){}, {
    get(t, k) {
      if (k === "__esModule") return false;
      if (typeof k === "symbol") return k === Symbol.toPrimitive ? () => "" : undefined;
      if (k === "prototype") return t.prototype;
      if (k === "_zod") throw new Error("stubbed value used as a zod schema: " + mod + ":" + p);
      globalThis.__log.add(mod + ":" + p + k);
      return make(p + k + ".");
    },
    apply() { globalThis.__log.add(mod + ":" + p + "()"); return make(p + "()."); },
  });
  return Object.create(make(""));
};`;

const entry = `
import { openuiLibrary } from "./openuiLibrary";
import fs from "node:fs";
for (const [file, lib] of [["openui-default.library.json", openuiLibrary]])
  fs.writeFileSync(${JSON.stringify(out)} + "/" + file, JSON.stringify(lib.toSpec(), null, 1) + "\\n");
console.log([...globalThis.__log].sort().join("\\n"));
`;

await esbuild.build({
  stdin: { contents: entry, resolveDir: genui, loader: "ts" },
  bundle: true, platform: "node", format: "cjs", outfile: path.join(here, "bundle.cjs"),
  jsx: "automatic", banner: { js: prelude }, plugins: [stubPlugin], nodePaths: [path.join(here, "node_modules")],
  loader: { ".css": "empty", ".scss": "empty" }, logLevel: "warning",
});
