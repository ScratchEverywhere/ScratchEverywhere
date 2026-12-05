import { randomUUID } from "node:crypto";
import { fileURLToPath } from "node:url";
import fs from "node:fs";
import http, { type IncomingMessage, type ServerResponse } from "node:http";
import path from "node:path";
import { WebSocket, WebSocketServer } from "ws";
import type { Config } from "./config.js";
import type { ClientSink } from "./session.js";
import type { Session } from "./session.js";
import { SessionLimitError, type SessionManager } from "./sessions.js";

const WEB_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "public");

const MIME_TYPES: Record<string, string> = {
  ".html": "text/html; charset=utf-8",
  ".htm": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".mjs": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".png": "image/png",
  ".jpg": "image/jpeg",
  ".jpeg": "image/jpeg",
  ".gif": "image/gif",
  ".svg": "image/svg+xml",
  ".ico": "image/x-icon",
  ".wav": "audio/wav",
  ".woff": "font/woff",
  ".woff2": "font/woff2",
  ".ttf": "font/ttf",
  ".map": "application/json; charset=utf-8",
  ".txt": "text/plain; charset=utf-8",
};

function resolveWebPath(pathname: string): string | null {
  let decoded: string;
  try {
    decoded = decodeURIComponent(pathname);
  } catch {
    return null;
  }
  let relative = decoded.replace(/^\/+/, "");
  if (relative === "") relative = "index.html";
  const resolved = path.resolve(WEB_ROOT, relative);
  if (resolved !== WEB_ROOT && !resolved.startsWith(WEB_ROOT + path.sep)) return null;
  return resolved;
}

const MAX_JSON_BODY = 64 * 1024;
const MAX_MESSAGE_BODY = 1024 * 1024;
const ASSET_PATTERN = /^[a-f0-9]{16}\.(png|wav)$/;

export interface GatewayServer {
  server: http.Server;
  close(): Promise<void>;
}

export function createGatewayServer(manager: SessionManager, config: Config): GatewayServer {
  const server = http.createServer((request, response) => {
    void handleRequest(manager, config, request, response).catch((error) => {
      if (!response.headersSent) sendJson(response, 500, { error: (error as Error).message }, config);
      else response.end();
    });
  });

  const wss = new WebSocketServer({ noServer: true, maxPayload: MAX_MESSAGE_BODY, clientTracking: false });
  const sockets = new Set<WebSocket>();

  server.on("upgrade", (request, socket, head) => {
    const url = requestUrl(request);
    if (url === null || url.pathname !== "/ws") {
      rejectUpgrade(socket, 404, "not found");
      return;
    }
    if (!authorized(request, url, config)) {
      rejectUpgrade(socket, 401, "unauthorized");
      return;
    }

    const sessionId = url.searchParams.get("session") ?? "";
    const session = manager.get(sessionId);
    if (!session) {
      rejectUpgrade(socket, 404, "unknown session");
      return;
    }

    wss.handleUpgrade(request, socket, head, (ws) => {
      wss.emit("connection", ws, request, session);
    });
  });

  wss.on("connection", (ws: WebSocket, request: IncomingMessage, session: Session) => {
    const url = requestUrl(request);
    const clientId = sanitizeClientId(url?.searchParams.get("client")) ?? randomUUID();
    const sink = new WsSink(ws, clientId);
    sockets.add(ws);

    let alive = true;
    ws.on("pong", () => {
      alive = true;
    });

    ws.on("message", (data, isBinary) => {
      if (isBinary) return;
      session.handleClientMessage(Buffer.isBuffer(data) ? data : Buffer.from(data as ArrayBuffer));
    });

    ws.on("close", () => {
      sockets.delete(ws);
      session.detach(sink);
    });
    ws.on("error", () => {
      sockets.delete(ws);
      session.detach(sink);
    });

    session.attach(sink);

    const heartbeat = setInterval(() => {
      if (!alive) {
        ws.terminate();
        return;
      }
      alive = false;
      try {
        ws.ping();
      } catch {
        // socket is going away
      }
    }, 30_000);
    heartbeat.unref?.();
    ws.on("close", () => clearInterval(heartbeat));
    ws.on("error", () => clearInterval(heartbeat));
  });

  return {
    server,
    async close() {
      for (const ws of sockets) ws.close(1001, "gateway shutting down");
      await new Promise<void>((resolve) => wss.close(() => resolve()));
      await new Promise<void>((resolve) => server.close(() => resolve()));
    },
  };
}

async function handleRequest(
  manager: SessionManager,
  config: Config,
  request: IncomingMessage,
  response: ServerResponse,
): Promise<void> {
  const url = requestUrl(request);
  if (url === null) {
    sendJson(response, 400, { error: "bad request URL" }, config);
    return;
  }

  applyCors(response, config);

  if (request.method === "OPTIONS") {
    response.writeHead(204);
    response.end();
    return;
  }

  // Serve the web client's static assets (HTML, CSS, JS modules, ...).
  // These are public so the browser can bootstrap even when a token is set.
  if (request.method === "GET" || request.method === "HEAD") {
    const resolved = resolveWebPath(url.pathname);
    if (resolved !== null) {
      let filePath = resolved;
      let stat: fs.Stats | null = null;
      try {
        stat = await fs.promises.stat(filePath);
      } catch {
        stat = null;
      }
      if (stat?.isDirectory()) {
        filePath = path.join(filePath, "index.html");
        try {
          stat = await fs.promises.stat(filePath);
        } catch {
          stat = null;
        }
      }
      if (stat?.isFile()) {
        const ext = path.extname(filePath).toLowerCase();
        const type = MIME_TYPES[ext] ?? "application/octet-stream";
        response.writeHead(200, {
          "Content-Type": type,
          "Content-Length": String(stat.size),
          "Cache-Control": ext === ".html" ? "no-cache, no-store, must-revalidate" : "public, max-age=3600",
          "X-Content-Type-Options": "nosniff",
        });
        if (request.method === "HEAD") {
          response.end();
          return;
        }
        fs.createReadStream(filePath).pipe(response);
        return;
      }
    }
  }

  if (url.pathname === "/healthz") {
    sendJson(response, 200, { ok: true, sessions: manager.list().length }, config);
    return;
  }

  if (!authorized(request, url, config)) {
    sendJson(response, 401, { error: "unauthorized" }, config);
    return;
  }

  if (url.pathname === "/api/sessions" && request.method === "GET") {
    sendJson(response, 200, { sessions: manager.list().map((session) => session.status()) }, config);
    return;
  }

  if (url.pathname === "/api/sessions" && request.method === "POST") {
    await createSession(manager, config, request, response);
    return;
  }

  const messageMatch = url.pathname.match(/^\/api\/sessions\/([^/]+)\/message$/);
  if (messageMatch && request.method === "POST") {
    const session = manager.get(decodeURIComponent(messageMatch[1]!));
    if (!session) {
      sendJson(response, 404, { error: "unknown session" }, config);
      return;
    }
    const body = await readBody(request, MAX_MESSAGE_BODY);
    session.handleClientMessage(body);
    sendJson(response, 202, { ok: true }, config);
    return;
  }

  const sessionMatch = url.pathname.match(/^\/api\/sessions\/([^/]+)$/);
  if (sessionMatch) {
    const id = decodeURIComponent(sessionMatch[1]!);
    if (request.method === "GET") {
      const session = manager.get(id);
      if (!session) {
        sendJson(response, 404, { error: "unknown session" }, config);
        return;
      }
      sendJson(response, 200, session.status(), config);
      return;
    }
    if (request.method === "DELETE") {
      const removed = await manager.stop(id, "deleted by API");
      sendJson(response, removed ? 200 : 404, removed ? { ok: true } : { error: "unknown session" }, config);
      return;
    }
  }

  const assetMatch = url.pathname.match(/^\/sessions\/([^/]+)\/assets\/([^/]+)$/);
  if (assetMatch && (request.method === "GET" || request.method === "HEAD")) {
    await serveAsset(manager, config, decodeURIComponent(assetMatch[1]!), decodeURIComponent(assetMatch[2]!), request, response);
    return;
  }

  const eventsMatch = url.pathname.match(/^\/sessions\/([^/]+)\/events$/);
  if (eventsMatch && request.method === "GET") {
    const session = manager.get(decodeURIComponent(eventsMatch[1]!));
    if (!session) {
      sendJson(response, 404, { error: "unknown session" }, config);
      return;
    }
    attachSse(session, request, response, url.searchParams.get("audio") === "base64");
    return;
  }

  sendJson(response, 404, { error: "not found" }, config);
}

async function createSession(
  manager: SessionManager,
  config: Config,
  request: IncomingMessage,
  response: ServerResponse,
): Promise<void> {
  let body: unknown;
  try {
    body = JSON.parse(await readBody(request, MAX_JSON_BODY));
  } catch {
    sendJson(response, 400, { error: "body must be valid JSON" }, config);
    return;
  }
  if (typeof body !== "object" || body === null) {
    sendJson(response, 400, { error: "body must be a JSON object" }, config);
    return;
  }

  const record = body as Record<string, unknown>;
  const projectUrl = record.projectUrl;
  if (typeof projectUrl !== "string" || projectUrl.length < 8 || projectUrl.length > 4096) {
    sendJson(response, 400, { error: "projectUrl is required" }, config);
    return;
  }

  try {
    const session = await manager.create({
      clientId: typeof record.clientId === "string" ? record.clientId : undefined,
      projectUrl,
      restart: record.restart === true,
      maxSeconds: typeof record.maxSeconds === "number" ? record.maxSeconds : undefined,
    });

    const status = session.status();
    sendJson(response, 201, {
      ...status,
      wsUrl: `/ws?session=${encodeURIComponent(session.id)}`,
      sseUrl: `/sessions/${encodeURIComponent(session.id)}/events`,
      messageUrl: `/api/sessions/${encodeURIComponent(session.id)}/message`,
    }, config);
  } catch (error) {
    const message = (error as Error).message;
    if (error instanceof SessionLimitError) sendJson(response, 429, { error: message }, config);
    else sendJson(response, 400, { error: message }, config);
  }
}

async function serveAsset(
  manager: SessionManager,
  config: Config,
  sessionId: string,
  file: string,
  request: IncomingMessage,
  response: ServerResponse,
): Promise<void> {
  if (!ASSET_PATTERN.test(file)) {
    sendJson(response, 404, { error: "not found" }, config);
    return;
  }
  const session = manager.get(sessionId);
  if (!session) {
    sendJson(response, 404, { error: "unknown session" }, config);
    return;
  }

  const filePath = path.join(session.directory, "assets", file);
  let stat: fs.Stats;
  try {
    stat = await fs.promises.stat(filePath);
  } catch {
    sendJson(response, 404, { error: "not found" }, config);
    return;
  }
  if (!stat.isFile()) {
    sendJson(response, 404, { error: "not found" }, config);
    return;
  }

  const type = file.endsWith(".png") ? "image/png" : "audio/wav";
  response.writeHead(200, {
    "Content-Type": type,
    "Content-Length": String(stat.size),
    "Cache-Control": "public, max-age=31536000, immutable",
    "X-Content-Type-Options": "nosniff",
  });
  if (request.method === "HEAD") {
    response.end();
    return;
  }
  fs.createReadStream(filePath).pipe(response);
}

function attachSse(session: Session, request: IncomingMessage, response: ServerResponse, audio: boolean): void {
  response.writeHead(200, {
    "Content-Type": "text/event-stream; charset=utf-8",
    "Cache-Control": "no-store, no-transform",
    Connection: "keep-alive",
    "X-Accel-Buffering": "no",
  });
  response.flushHeaders?.();
  request.socket.setNoDelay(true);

  const sink = new SseSink(response, `sse-${randomUUID()}`, audio);
  session.attach(sink);

  const keepalive = setInterval(() => {
    if (!response.writableEnded) response.write(": keepalive\n\n");
  }, 15_000);
  keepalive.unref?.();

  const detach = () => {
    clearInterval(keepalive);
    session.detach(sink);
  };
  request.on("close", detach);
  request.on("aborted", detach);
  response.on("close", detach);
}

class WsSink implements ClientSink {
  readonly kind = "ws" as const;
  readonly id: string;
  private readonly ws: WebSocket;

  constructor(ws: WebSocket, id: string) {
    this.ws = ws;
    this.id = id;
  }

  isOpen(): boolean {
    return this.ws.readyState === WebSocket.OPEN;
  }

  sendJson(message: unknown): void {
    if (this.isOpen()) this.ws.send(JSON.stringify(message));
  }

  sendAudio(payload: Buffer): void {
    if (this.isOpen()) this.ws.send(payload, { binary: true });
  }

  close(): void {
    if (this.ws.readyState === WebSocket.OPEN) this.ws.close(1000, "session ended");
  }

  bufferedAmount(): number {
    return this.ws.bufferedAmount;
  }
}

class SseSink implements ClientSink {
  readonly kind = "sse" as const;
  readonly id: string;
  private readonly response: ServerResponse;
  private readonly audio: boolean;

  constructor(response: ServerResponse, id: string, audio: boolean) {
    this.response = response;
    this.id = id;
    this.audio = audio;
  }

  isOpen(): boolean {
    return !this.response.writableEnded && !this.response.destroyed;
  }

  sendJson(message: unknown): void {
    if (this.isOpen()) this.response.write(`event: message\ndata: ${JSON.stringify(message)}\n\n`);
  }

  sendAudio(payload: Buffer): void {
    if (!this.audio || !this.isOpen()) return;
    this.response.write(`event: audio\ndata: ${payload.toString("base64")}\n\n`);
  }

  close(): void {
    if (!this.response.writableEnded) this.response.end();
  }

  bufferedAmount(): number {
    return this.response.writableLength;
  }
}

function requestUrl(request: IncomingMessage): URL | null {
  try {
    return new URL(request.url ?? "/", `http://${request.headers.host ?? "localhost"}`);
  } catch {
    return null;
  }
}

function authorized(request: IncomingMessage, url: URL, config: Config): boolean {
  if (config.token === null) return true;
  const header = request.headers.authorization;
  if (header === `Bearer ${config.token}`) return true;
  return url.searchParams.get("token") === config.token;
}

function sanitizeClientId(value: string | null | undefined): string | null {
  if (value === null || value === undefined || value === "") return null;
  return /^[A-Za-z0-9_-]{1,64}$/.test(value) ? value : null;
}

function applyCors(response: ServerResponse, config: Config): void {
  response.setHeader("Access-Control-Allow-Origin", config.allowOrigins);
  response.setHeader("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
  response.setHeader("Access-Control-Allow-Headers", "content-type, authorization");
  response.setHeader("Vary", "Origin");
}

function sendJson(response: ServerResponse, status: number, body: unknown, config: Config): void {
  const payload = Buffer.from(JSON.stringify(body), "utf8");
  response.writeHead(status, {
    "Content-Type": "application/json; charset=utf-8",
    "Content-Length": String(payload.length),
    "Cache-Control": "no-store",
  });
  if (status !== 200 && config.logNon200) {
    console.error(`[gateway] ${status} ${status === 404 ? "not found" : status === 401 ? "unauthorized" : "error"}: ${JSON.stringify(body)}`);
  }
  response.end(payload);
}

function readBody(request: IncomingMessage, limit: number): Promise<string> {
  return new Promise((resolve, reject) => {
    const chunks: Buffer[] = [];
    let total = 0;
    request.on("data", (chunk: Buffer) => {
      total += chunk.length;
      if (total > limit) {
        reject(new Error("request body is too large"));
        request.destroy();
        return;
      }
      chunks.push(chunk);
    });
    request.on("end", () => resolve(Buffer.concat(chunks).toString("utf8")));
    request.on("error", reject);
    request.on("aborted", () => reject(new Error("request aborted")));
  });
}

function rejectUpgrade(socket: NodeJS.WritableStream & { destroy?: () => void }, status: number, message: string): void {
  const body = `${message}\n`;
  socket.write(
    `HTTP/1.1 ${status} ${status === 401 ? "Unauthorized" : status === 404 ? "Not Found" : "Bad Request"}\r\n` +
      "Content-Type: text/plain\r\n" +
      `Content-Length: ${Buffer.byteLength(body)}\r\n` +
      "Connection: close\r\n\r\n" +
      body,
  );
  socket.destroy?.();
}
