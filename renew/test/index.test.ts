import { env, exports } from "cloudflare:workers";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

const SITE = "https://led.example";
const LINK = "L".repeat(32);
const sha = async (s: string) =>
	new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s))).toHex();
const call = (path: string, init: RequestInit = {}) =>
	exports.default.fetch(new Request(SITE + path, { redirect: "manual", ...init }));
const as = (key: string, init: RequestInit = {}) => ({
	...init,
	headers: { Authorization: `Bearer ${key}` },
});
const row = () =>
	env.DB.prepare("SELECT * FROM frames WHERE name = 'mom'").first<{ token: string | null }>();

let tokenStatus = 200;
let checkStatus = 204;
let refresh = "REFRESH-1";
let sent: Array<{ url: string; body: string; auth: string | null }> = [];

beforeEach(async () => {
	tokenStatus = 200;
	checkStatus = 204;
	refresh = "REFRESH-1";
	sent = [];
	vi.spyOn(globalThis, "fetch").mockImplementation(async (input, init) => {
		const r = new Request(input, init);
		sent.push({ url: r.url, body: await r.text(), auth: r.headers.get("Authorization") });
		if (r.url === "https://accounts.spotify.com/api/token") {
			return Response.json(
				{ access_token: "ACCESS", refresh_token: refresh },
				{ status: tokenStatus },
			);
		}
		return new Response(null, { status: checkStatus });
	});
	await call("/admin/frames/mom", as("admin", { method: "DELETE" }));
	await call(
		"/admin/frames/mom",
		as("admin", {
			method: "PUT",
			body: JSON.stringify({ link_hash: await sha(LINK), key_hash: await sha("framekey") }),
		}),
	);
});
afterEach(() => vi.restoreAllMocks());

async function start() {
	const r = await call(`/f/${LINK}`, { method: "POST" });
	const to = new URL(r.headers.get("Location") ?? "");
	return {
		r,
		to,
		state: to.searchParams.get("state") ?? "",
		cookie: (r.headers.get("Set-Cookie") ?? "").split(";")[0] ?? "",
	};
}
async function signIn() {
	const s = await start();
	return call(`/callback?code=CODE&state=${s.state}`, {
		headers: { Cookie: `other=1; ${s.cookie}` },
	});
}

it("shows the page without contacting Spotify, so message previews are harmless", async () => {
	const r = await call(`/f/${LINK}`);
	expect(r.status).toBe(200);
	expect(await r.text()).toContain("Continue to Spotify");
	expect(r.headers.get("Set-Cookie")).toBeNull();
	expect(sent).toHaveLength(0);
});

it("carries a login from the page to the frame, then deletes it", async () => {
	const { r, to } = await start();
	expect(r.status).toBe(303);
	expect(to.origin + to.pathname).toBe("https://accounts.spotify.com/authorize");
	expect(to.searchParams.get("redirect_uri")).toBe(`${SITE}/callback`);
	expect(r.headers.get("Set-Cookie")).toMatch(/Secure; HttpOnly; SameSite=Lax/);

	expect((await call("/frame/mom?have=0", as("framekey"))).status).toBe(204);
	const done = await signIn();
	expect(done.status).toBe(200);
	expect(await done.text()).toContain("You're connected");
	expect(sent[0]?.auth).toBe(`Basic ${btoa("cid:csecret")}`);
	expect(new URLSearchParams(sent[0]?.body).get("code")).toBe("CODE");
	expect((await row())?.token).not.toContain("REFRESH"); // encrypted at rest

	const got = await (await call("/frame/mom?have=0", as("framekey"))).json<{ auth_at: number }>();
	expect(got).toMatchObject({
		client_id: "cid",
		client_secret: "csecret",
		refresh_token: "REFRESH-1",
	});
	// A frame that lost power before saving can ask again.
	expect((await call("/frame/mom?have=0", as("framekey"))).status).toBe(200);
	expect((await call(`/frame/mom?have=${got.auth_at}`, as("framekey"))).status).toBe(204);
	expect((await row())?.token).toBeNull();
	expect((await call("/frame/mom?have=0", as("framekey"))).status).toBe(204);
});

it("replaces an uncollected login with the newest one", async () => {
	await signIn();
	refresh = "REFRESH-2";
	await signIn();
	expect(await (await call("/frame/mom?have=5", as("framekey"))).json()).toMatchObject({
		refresh_token: "REFRESH-2",
	});
});

it("refuses wrong keys, unknown frames and dead links", async () => {
	await signIn();
	for (const [path, init] of [
		["/frame/mom", {}],
		["/frame/mom", as("nope")],
		["/frame/mom", as("admin")],
		["/frame/dad", as("framekey")],
		["/admin/frames", {}],
		["/admin/frames", as("framekey")],
		["/admin/frames/mom", as("x", { method: "DELETE" })],
	] as const) {
		expect((await call(path, init)).status, path).toBe(401);
	}
	expect((await call(`/f/${"M".repeat(32)}`)).status).toBe(404);
	expect((await call(`/f/${"M".repeat(32)}`, { method: "POST" })).status).toBe(404);
	expect((await call("/")).status).toBe(404);
	expect((await row())?.token).not.toBeNull();
});

it("rejects a callback that this browser did not start", async () => {
	const s = await start();
	expect((await call(`/callback?code=C&state=${s.state}`)).status).toBe(400);
	expect(
		(await call("/callback?code=C&state=other", { headers: { Cookie: s.cookie } })).status,
	).toBe(400);
	expect(
		(
			await call(`/callback?error=access_denied&state=${s.state}`, {
				headers: { Cookie: s.cookie },
			})
		).status,
	).toBe(400);
	expect(sent).toHaveLength(0);
	expect((await row())?.token).toBeNull();
});

it("explains Spotify failures and stores nothing", async () => {
	tokenStatus = 400;
	expect((await signIn()).status).toBe(502);
	tokenStatus = 200;
	checkStatus = 403;
	const r = await signIn();
	expect(r.status).toBe(403);
	expect(await r.text()).toContain("needs to be added first");
	expect((await row())?.token).toBeNull();
});

it("replaces the link on request and lists frames without secrets", async () => {
	await signIn();
	await call(
		"/admin/frames/mom",
		as("admin", {
			method: "PUT",
			body: JSON.stringify({
				link_hash: await sha("N".repeat(32)),
				key_hash: await sha("framekey"),
			}),
		}),
	);
	expect((await call(`/f/${LINK}`)).status).toBe(404);
	expect((await call(`/f/${"N".repeat(32)}`)).status).toBe(200);
	const list = await (
		await call("/admin/frames", as("admin"))
	).json<Array<{ name: string; waiting: number }>>();
	expect(Object.keys(list[0] ?? {}).sort()).toEqual(["auth_at", "name", "seen_at", "waiting"]);
	expect(list[0]?.waiting).toBe(1);
	expect((await call("/admin/frames/mom", as("admin", { method: "PUT", body: "{}" }))).status).toBe(
		400,
	);
});
