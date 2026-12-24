// Lets a frame's owner text someone a link to renew their Spotify login.
//   GET/POST /f/<link>      the page they open; POST sends them to Spotify
//   GET /callback           Spotify sends them back here
//   GET /frame/<name>       the frame collects its new login (Bearer frame key)
//   /admin/frames[/<name>]  used by tools/renew.py (Bearer ADMIN_KEY)
// A login is kept encrypted, and only until the frame confirms it has saved it.
import { page } from "./page.ts";

interface Frame {
	name: string;
	link_hash: string;
	key_hash: string;
	token: string | null;
	auth_at: number;
	seen_at: number;
}

const LIFETIME_DAYS = 180;
const SCOPE = "user-read-currently-playing user-read-playback-state";
const COOKIE = "__Host-led";
const TABLE = `CREATE TABLE IF NOT EXISTS frames (name TEXT PRIMARY KEY, link_hash TEXT NOT NULL UNIQUE,
 key_hash TEXT NOT NULL, token TEXT, auth_at INTEGER NOT NULL DEFAULT 0, seen_at INTEGER NOT NULL DEFAULT 0)`;

const bytes = (s: string) => new TextEncoder().encode(s);
const now = () => Math.floor(Date.now() / 1000);
const sha = (s: string) => crypto.subtle.digest("SHA-256", bytes(s));
const hex = (b: ArrayBuffer) => new Uint8Array(b).toHex();
const plain = (text: string, status: number) =>
	new Response(text, { status, headers: { "Cache-Control": "no-store" } });

async function bearerMatches(request: Request, wantHash: ArrayBuffer): Promise<boolean> {
	const given = request.headers.get("Authorization")?.replace(/^Bearer /, "") ?? "";
	return crypto.subtle.timingSafeEqual(await sha(given), wantHash);
}

async function tokenKey(env: Env): Promise<CryptoKey> {
	return crypto.subtle.importKey("raw", await sha(`token:${env.ADMIN_KEY}`), "AES-GCM", false, [
		"encrypt",
		"decrypt",
	]);
}

async function seal(env: Env, name: string, text: string): Promise<string> {
	const iv = crypto.getRandomValues(new Uint8Array(12));
	const algorithm = { name: "AES-GCM", iv, additionalData: bytes(name) };
	const data = await crypto.subtle.encrypt(algorithm, await tokenKey(env), bytes(text));
	return `${iv.toBase64()}.${new Uint8Array(data).toBase64()}`;
}

async function open(env: Env, name: string, sealed: string): Promise<string> {
	const [iv = "", data = ""] = sealed.split(".");
	const algorithm = { name: "AES-GCM", iv: Uint8Array.fromBase64(iv), additionalData: bytes(name) };
	return new TextDecoder().decode(
		await crypto.subtle.decrypt(algorithm, await tokenKey(env), Uint8Array.fromBase64(data)),
	);
}

async function byLink(env: Env, link: string): Promise<Frame | null> {
	return env.DB.prepare("SELECT * FROM frames WHERE link_hash = ?")
		.bind(hex(await sha(link)))
		.first<Frame>();
}

const deadLink = () =>
	page("This link doesn't work", "Ask the person who gave you your frame for a new one.", 404);

async function invite(request: Request, env: Env, link: string): Promise<Response> {
	if (!(await byLink(env, link))) {
		return deadLink();
	}
	if (request.method !== "POST") {
		return page(
			"Connect your frame to Spotify",
			"Sign in with your own Spotify account. It takes about a minute, and lasts six months.",
			200,
			"Continue to Spotify",
		);
	}
	const state = crypto.randomUUID();
	const to = new URL("https://accounts.spotify.com/authorize");
	to.search = new URLSearchParams({
		client_id: env.SPOTIFY_CLIENT_ID,
		response_type: "code",
		redirect_uri: new URL("/callback", request.url).href,
		scope: SCOPE,
		state,
		show_dialog: "true",
	}).toString();
	return new Response(null, {
		status: 303,
		headers: {
			Location: to.href,
			"Cache-Control": "no-store",
			"Referrer-Policy": "no-referrer",
			// The cookie ties the reply to the browser that started, and carries the link across.
			"Set-Cookie": `${COOKIE}=${state}.${link}; Path=/; Max-Age=900; Secure; HttpOnly; SameSite=Lax`,
		},
	});
}

const retry = (title: string, text: string, status: number) => {
	console.warn(JSON.stringify({ message: "sign-in not finished", title }));
	return page(title, text, status);
};

async function callback(request: Request, env: Env): Promise<Response> {
	const url = new URL(request.url);
	const cookie = request.headers.get("Cookie")?.match(/(?:^|;\s*)__Host-led=([\w-]+)\.([\w-]+)/);
	const code = url.searchParams.get("code");
	if (!cookie || cookie[1] !== url.searchParams.get("state")) {
		return retry(
			"Let's try that again",
			"Open the link from your message once more, and stay in the same browser.",
			400,
		);
	}
	const frame = await byLink(env, cookie[2] ?? "");
	if (!frame) {
		return deadLink();
	}
	if (!code) {
		return retry(
			"Not connected",
			"Spotify wasn't given permission. Open the link from your message to try again.",
			400,
		);
	}

	const reply = await fetch("https://accounts.spotify.com/api/token", {
		method: "POST",
		headers: {
			Authorization: `Basic ${bytes(`${env.SPOTIFY_CLIENT_ID}:${env.SPOTIFY_CLIENT_SECRET}`).toBase64()}`,
		},
		body: new URLSearchParams({
			grant_type: "authorization_code",
			code,
			redirect_uri: `${url.origin}/callback`,
		}),
	});
	const token = reply.ok
		? await reply.json<{ access_token?: string; refresh_token?: string }>()
		: {};
	if (!token.access_token || !token.refresh_token) {
		console.error(
			JSON.stringify({ message: "token exchange failed", frame: frame.name, status: reply.status }),
		);
		return retry(
			"Spotify had a problem",
			"Wait a minute, then open the link from your message again.",
			502,
		);
	}
	// Someone not listed under User Management can sign in but gets 403 here.
	const check = await fetch("https://api.spotify.com/v1/me/player/currently-playing", {
		headers: { Authorization: `Bearer ${token.access_token}` },
	});
	await check.body?.cancel();
	if (check.status === 403) {
		console.error(JSON.stringify({ message: "not on the app's user list", frame: frame.name }));
		return retry(
			"Almost there",
			"Your Spotify account needs to be added first. Tell the person who gave you your frame which email you use for Spotify.",
			403,
		);
	}

	const at = now();
	await env.DB.prepare("UPDATE frames SET token = ?, auth_at = ? WHERE name = ?")
		.bind(await seal(env, frame.name, token.refresh_token), at, frame.name)
		.run();
	console.log(JSON.stringify({ message: "signed in", frame: frame.name }));
	const until = new Date((at + LIFETIME_DAYS * 86_400) * 1000).toLocaleDateString("en-US", {
		month: "long",
		day: "numeric",
		year: "numeric",
		timeZone: "UTC",
	});
	return page(
		"You're connected",
		`Your frame will pick this up on its own. If it has a red dot, that goes away in a minute or two. You're set until ${until}.`,
		200,
		"",
		{
			"Set-Cookie": `${COOKIE}=; Path=/; Max-Age=0; Secure; HttpOnly; SameSite=Lax`,
		},
	);
}

async function collect(request: Request, env: Env, name: string): Promise<Response> {
	const frame = await env.DB.prepare("SELECT * FROM frames WHERE name = ?")
		.bind(name)
		.first<Frame>();
	const want = frame ? Uint8Array.fromHex(frame.key_hash).buffer : await sha(crypto.randomUUID());
	if (!(await bearerMatches(request, want)) || !frame) {
		return plain("Unauthorized\n", 401);
	}

	// `have` is the sign-in time of the login the frame has saved.
	const have = Number(new URL(request.url).searchParams.get("have")) || 0;
	const saved = have >= frame.auth_at;
	await env.DB.prepare(
		"UPDATE frames SET seen_at = ?1, token = CASE WHEN auth_at <= ?2 THEN NULL ELSE token END WHERE name = ?3",
	)
		.bind(now(), have, name)
		.run();
	if (saved || !frame.token) {
		return new Response(null, { status: 204 });
	}
	return Response.json(
		{
			client_id: env.SPOTIFY_CLIENT_ID,
			client_secret: env.SPOTIFY_CLIENT_SECRET,
			refresh_token: await open(env, name, frame.token),
			auth_at: frame.auth_at,
		},
		{ headers: { "Cache-Control": "no-store" } },
	);
}

const isHash = (v: unknown): v is string => typeof v === "string" && /^[0-9a-f]{64}$/.test(v);

async function admin(request: Request, env: Env, name: string | undefined): Promise<Response> {
	if (!(await bearerMatches(request, await sha(env.ADMIN_KEY)))) {
		return plain("Unauthorized\n", 401);
	}
	await env.DB.exec(TABLE.replaceAll("\n", " "));
	if (!name && request.method === "GET") {
		const { results } = await env.DB.prepare(
			"SELECT name, auth_at, seen_at, token IS NOT NULL AS waiting FROM frames ORDER BY name",
		).all();
		return Response.json(results);
	}
	if (name && request.method === "PUT") {
		const body = await request
			.json<{ link_hash?: unknown; key_hash?: unknown }>()
			.catch(() => null);
		const link = body?.link_hash;
		const key = body?.key_hash;
		if (!isHash(link) || !isHash(key)) {
			return plain("Bad request\n", 400);
		}
		await env.DB.prepare(
			"INSERT INTO frames (name, link_hash, key_hash) VALUES (?, ?, ?) ON CONFLICT (name) DO UPDATE SET link_hash = excluded.link_hash, key_hash = excluded.key_hash",
		)
			.bind(name, link, key)
			.run();
		return plain("Saved\n", 200);
	}
	if (name && request.method === "DELETE") {
		await env.DB.prepare("DELETE FROM frames WHERE name = ?").bind(name).run();
		return plain("Removed\n", 200);
	}
	return plain("Not found\n", 404);
}

async function route(request: Request, env: Env): Promise<Response> {
	const { pathname } = new URL(request.url);
	const link = pathname.match(/^\/f\/([\w-]{20,64})$/)?.[1];
	if (link && ["GET", "POST"].includes(request.method)) {
		return invite(request, env, link);
	}
	if (pathname === "/callback" && request.method === "GET") {
		return callback(request, env);
	}
	const frame = pathname.match(/^\/frame\/([a-z0-9-]{1,20})$/)?.[1];
	if (frame && request.method === "GET") {
		return collect(request, env, frame);
	}
	const managed = pathname.match(/^\/admin\/frames(?:\/([a-z0-9-]{1,20}))?$/);
	if (managed) {
		return admin(request, env, managed[1]);
	}
	return deadLink();
}

export default {
	async fetch(request, env): Promise<Response> {
		try {
			return await route(request, env);
		} catch (error) {
			console.error(
				JSON.stringify({
					message: "unhandled",
					error: error instanceof Error ? error.message : String(error),
				}),
			);
			return page(
				"Something went wrong",
				"Wait a minute, then open the link from your message again.",
				500,
			);
		}
	},
} satisfies ExportedHandler<Env>;
