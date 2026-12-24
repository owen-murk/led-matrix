import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vite-plus";

export default defineConfig({
	plugins: [
		cloudflareTest({
			config: true,
			miniflare: {
				bindings: {
					ADMIN_KEY: "admin",
					SPOTIFY_CLIENT_ID: "cid",
					SPOTIFY_CLIENT_SECRET: "csecret",
				},
			},
		}),
	],
});
