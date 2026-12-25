const CSS = `
:root{color-scheme:dark}
body{margin:0;min-height:100vh;display:grid;place-items:center;background:#17101f;color:#f6ecd6;
font:18px/1.5 -apple-system,system-ui,sans-serif;text-align:center}
main{max-width:22rem;padding:2rem 1.5rem}
h1{font-size:1.6rem;line-height:1.25;margin:1.5rem 0 .5rem}
p{margin:.5rem 0 1.5rem;color:#cfc2d6}
.disc{width:9rem;height:9rem;margin:auto;border-radius:50%;
background:radial-gradient(circle,#17101f 0 4%,transparent 4.5%),
radial-gradient(circle,transparent 0 19%,#262231 19.5%),
linear-gradient(#e65078 50%,#ffa03c 50%);
box-shadow:0 0 0 .4rem #3e3a4a inset,0 .5rem 2rem #0008}
button{width:100%;margin-top:1rem;min-height:3.25rem;border:0;border-radius:2rem;background:#ffe68c;color:#2a1a00;
font-family:inherit;font-size:1.15rem;font-weight:600;cursor:pointer}
button:focus-visible{outline:3px solid #fff;outline-offset:3px}
@media (prefers-reduced-motion:no-preference){.disc{animation:s 4s linear infinite}}
@keyframes s{to{transform:rotate(1turn)}}`;

/** Every argument is fixed text from this Worker, never visitor input. */
export function page(
	title: string,
	text: string,
	status = 200,
	button = "",
	headers: HeadersInit = {},
): Response {
	const form = button ? `<form method="post"><button>${button}</button></form>` : "";
	const body = text ? `<p>${text}</p>` : "";
	const response = new Response(
		`<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<meta name="robots" content="noindex"><title>${title}</title><style>${CSS}</style>
<main><div class="disc" aria-hidden="true"></div><h1>${title}</h1>${body}${form}</main></html>`,
		{ status, headers },
	);
	response.headers.set("Content-Type", "text/html; charset=utf-8");
	response.headers.set("Cache-Control", "no-store");
	response.headers.set("Referrer-Policy", "no-referrer");
	response.headers.set("X-Content-Type-Options", "nosniff");
	response.headers.set(
		"Content-Security-Policy",
		"default-src 'none'; style-src 'unsafe-inline'; form-action 'self' https://accounts.spotify.com; frame-ancestors 'none'; base-uri 'none'",
	);
	return response;
}
