import { bindings, defineConfig } from "cf/config";
import * as entrypoint from "./src/index.ts" with { type: "cf-worker" };

export default defineConfig({
	worker: {
		name: "led-renew",
		compatibilityDate: "2026-12-17",
		entrypoint,
		workersDev: true,
		previewUrls: false,
		// Page addresses contain each frame's private link, so nothing that records
		// addresses is turned on. The Worker writes its own log lines without them.
		observability: {
			enabled: true,
			redactQueryString: true,
			logs: { enabled: true, invocationLogs: false },
			traces: { enabled: false },
			issues: { enabled: false },
		},
		env: {
			DB: bindings.d1({ name: "led-renew" }),
			ADMIN_KEY: bindings.secret(),
			SPOTIFY_CLIENT_ID: bindings.secret(),
			SPOTIFY_CLIENT_SECRET: bindings.secret(),
		},
	},
});
