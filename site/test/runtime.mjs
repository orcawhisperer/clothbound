import { readFileSync } from "node:fs";
import { Miniflare } from "miniflare";

const source = readFileSync(new URL("../src/worker.mjs", import.meta.url), "utf8");
export const salt = "local-test-key-only-no-production-data";

// Temporary D1 and Cache API storage. No requests may leave the simulator.
export function runtime(t, outbound = () => new Response(null, { status: 503 })) {
  const mf = new Miniflare({
    host: "127.0.0.1", port: 0, cf: false,
    workers: [{
      dev: { outboundService: { type: "fetcher", handler: outbound } },
      config: {
        name: "counter-test",
        compatibilityDate: "2026-11-19",
        manifest: {
          mainModule: "worker.mjs",
          modules: { "worker.mjs": { type: "esm", contents: source } },
        },
        env: {
          DB: { type: "d1", id: "local-counter-db" },
          VISITOR_HASH_SALT: { type: "text", value: salt },
        },
      },
    }],
  });
  t.after(() => mf.dispose());
  return mf;
}
