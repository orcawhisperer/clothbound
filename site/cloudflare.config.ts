import { bindings, defineConfig, triggers } from "cf/config";

export default defineConfig({
  worker: {
    name: "clothbound-site",
    compatibilityDate: "2026-11-19",
    entrypoint: "./src/worker.mjs",
    domains: ["clothbound.app", "www.clothbound.app"],
    previewUrls: true,
    triggers: [
      // Daily deterministic cleanup of 3-day ephemeral daily_visitors hashes.
      triggers.scheduled({ schedule: "15 3 * * *" }),
    ],
    assets: {
      htmlHandling: "auto-trailing-slash",
      notFoundHandling: "none",
    },
    observability: {
      enabled: true,
      logs: {
        enabled: true,
        headSamplingRate: 1,
      },
      traces: {
        enabled: true,
        headSamplingRate: 0.1,
      },
    },
    env: {
      DB: bindings.d1({
        id: "d5f6fdf5-be0b-4b3d-b7c2-faf8a59ad205",
        name: "clothbound-site-stats",
      }),
      VISITOR_HASH_SALT: bindings.secret(),
    },
  },
});
