export function normalizeGatewayUrl(value) {
  const trimmed = (value || "").trim().replace(/\/+$/, "");
  if (trimmed === "") return "http://127.0.0.1:5300";
  if (!/^https?:\/\//i.test(trimmed)) return `http://${trimmed}`;
  return trimmed;
}

export function parseProjectUrlFromQuery() {
  const params = new URLSearchParams(location.search);
  const p = params.get("p");
  if (!p) return null;
  if (/^https?:\/\//i.test(p) || /^file:/i.test(p)) return p;
  // convert to scratchbox download link
  return `https://scratchbox.dev/api/project/${p}/download`;
}

export function buildWsUrl(gatewayUrl, sessionId, clientId, token) {
  const url = new URL("/ws", gatewayUrl);
  url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
  url.searchParams.set("session", sessionId);
  if (clientId) url.searchParams.set("client", clientId);
  if (token) url.searchParams.set("token", token);
  return url.toString();
}

export function buildAssetUrl(gatewayUrl, asset, token) {
  const url = new URL(asset.url, gatewayUrl);
  if (token) url.searchParams.set("token", token);
  return url.toString();
}

export async function createSession(gatewayUrl, token, request) {
  const response = await fetch(`${gatewayUrl}/api/sessions`, {
    method: "POST",
    headers: {
      "content-type": "application/json",
      ...(token ? { authorization: `Bearer ${token}` } : {}),
    },
    body: JSON.stringify(request),
  });
  const body = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(body?.error || `HTTP ${response.status}`);
  return body;
}

export async function deleteSession(gatewayUrl, token, id) {
  await fetch(`${gatewayUrl}/api/sessions/${encodeURIComponent(id)}`, {
    method: "DELETE",
    headers: token ? { authorization: `Bearer ${token}` } : {},
    keepalive: true,
  }).catch(() => undefined);
}

export function randomClientId() {
  const bytes = new Uint8Array(8);
  crypto.getRandomValues(bytes);
  return "web-" + Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}
