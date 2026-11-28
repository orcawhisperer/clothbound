import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { Miniflare } from "miniflare";
import { loadAndParseConfig } from "@cloudflare/config";

const siteDir = path.dirname(fileURLToPath(import.meta.url));
const port = Number(process.env.PORT || 8787);
const stateDir = path.join(siteDir, ".cloudflare", "state", "v3");

const { result: parsed } = await loadAndParseConfig(
  path.join(siteDir, "cloudflare.config.ts"),
  {
    isPreview: false,
    mode: undefined,
  }
);
if (!parsed.success || !parsed.data.worker) {
  throw new Error("Failed to load cloudflare.config.ts");
}

const { entrypoint: _entrypoint, ...workerConfig } = parsed.data.worker;
const workerCode = fs.readFileSync(path.join(siteDir, "src", "worker.mjs"), "utf8");

const mf = new Miniflare({
  port,
  host: "127.0.0.1",
  resourcePersistencePath: stateDir,
  unsafeLocalExplorer: true,
  workers: [
    {
      config: {
        ...workerConfig,
        manifest: {
          mainModule: "worker.mjs",
          modules: {
            "worker.mjs": {
              type: "esm",
              contents: workerCode,
            },
          },
        },
        assets: {
          ...workerConfig.assets,
          directory: path.join(siteDir, "dist"),
          hasUserWorker: true,
        },
        env: {
          ...workerConfig.env,
          VISITOR_HASH_SALT: {
            type: "text",
            value:
              process.env.VISITOR_HASH_SALT ||
              "local-dev-clothbound-salt-do-not-use-in-prod",
          },
          ALLOW_LOCAL_TRACKING: {
            type: "text",
            value: "true",
          },
        },
      },
    },
  ],
});

const url = await mf.ready;
console.log(`Local clothbound.app Worker + D1 dev server listening at ${url.origin}`);

const shutdown = async () => {
  await mf.dispose();
  process.exit(0);
};
process.on("SIGINT", shutdown);
process.on("SIGTERM", shutdown);
