import fsp from "node:fs/promises";
import path from "node:path";
import type { Config } from "./config.js";
import { NodeProcess } from "./node.js";
import { prepareProject, type ProjectSummary } from "./project.js";
import type {
  AssetMessage,
  AskMessage,
  ClientMessage,
  NodeMessage,
  PenMessage,
  ReadyMessage,
  SceneMessage,
} from "./protocol.js";

export type SessionState = "starting" | "running" | "stopping" | "stopped" | "error";

export interface ClientSink {
  readonly id: string;
  readonly kind: "ws" | "sse";
  isOpen(): boolean;
  sendJson(message: unknown): void;
  sendAudio(payload: Buffer): void;
  close(): void;
  bufferedAmount(): number;
}

export interface SessionStatus {
  id: string;
  state: SessionState;
  projectUrl: string;
  createdAt: number;
  clients: number;
  error: string | null;
  info: ReadyMessage | null;
  project: ProjectSummary | null;
  penOps: number;
  assets: number;
}

type NodeMessageWithAssets = AssetMessage | SceneMessage | PenMessage | AskMessage | ReadyMessage | NodeMessage;

export interface SessionOptions {
  config: Config;
  id: string;
  projectUrl: string;
  maxSeconds?: number;
  onStopped?: (session: Session) => void;
}

const MAX_PEN_OPS = 400_000;
const MAX_CLIENT_MESSAGE_BYTES = 1024 * 1024;
const MAX_AUDIO_BACKLOG = 2 * 1024 * 1024;

export class Session {
  readonly id: string;
  readonly projectUrl: string;
  readonly createdAt = Date.now();

  state: SessionState = "starting";
  info: ReadyMessage | null = null;
  project: ProjectSummary | null = null;
  error: string | null = null;
  lastSeen = Date.now();

  private readonly config: Config;
  private readonly maxSeconds: number;
  private readonly onStopped?: (session: Session) => void;
  private readonly sessionDir: string;
  private readonly assets = new Map<string, AssetMessage>();
  private readonly clients = new Map<string, ClientSink>();
  private readonly penOps: unknown[] = [];

  private lastScene: SceneMessage | null = null;
  private pendingAsk: AskMessage | null = null;
  private node: NodeProcess | null = null;
  private graceTimer: NodeJS.Timeout | null = null;
  private stopPromise: Promise<void> | null = null;
  private readyPromise: Promise<void> | null = null;
  private resolveReady: (() => void) | null = null;
  private rejectReady: ((error: Error) => void) | null = null;
  private finalReason = "";

  constructor(options: SessionOptions) {
    this.id = options.id;
    this.projectUrl = options.projectUrl;
    this.config = options.config;
    this.maxSeconds = Math.max(1, Math.min(options.maxSeconds ?? options.config.maxProjectSeconds, options.config.maxProjectSeconds));
    this.onStopped = options.onStopped;
    this.sessionDir = path.join(options.config.sessionsDir, options.id);
  }

  get directory(): string {
    return this.sessionDir;
  }

  get running(): boolean {
    return this.state === "running";
  }

  status(): SessionStatus {
    return {
      id: this.id,
      state: this.state,
      projectUrl: this.projectUrl,
      createdAt: this.createdAt,
      clients: this.clients.size,
      error: this.error,
      info: this.info,
      project: this.project,
      penOps: this.penOps.length,
      assets: this.assets.size,
    };
  }

  async start(): Promise<void> {
    await fsp.mkdir(this.sessionDir, { recursive: true });
    await fsp.mkdir(path.join(this.sessionDir, "assets"), { recursive: true });

    const prepared = await prepareProject(this.projectUrl, this.sessionDir, this.config);
    this.project = prepared.summary;

    this.readyPromise = new Promise<void>((resolve, reject) => {
      this.resolveReady = resolve;
      this.rejectReady = reject;
    });

    const args = [
      "--cloud-node",
      "--session-dir",
      this.sessionDir,
      "--project",
      prepared.path,
      "--runtime-dir",
      this.config.runtimeDir,
      "--parent-pid",
      String(process.pid),
      "--sandbox",
      this.config.sandbox,
      "--max-seconds",
      String(this.maxSeconds),
    ];

    this.node = new NodeProcess({
      binary: this.config.nodeBinary,
      args,
      cwd: this.config.runtimeDir,
      // Do not leak gateway secrets (tokens, credentials) into project code.
      env: {
        PATH: process.env.PATH ?? "/usr/bin:/bin",
        HOME: process.env.HOME ?? this.sessionDir,
        TMPDIR: process.env.TMPDIR ?? "/tmp",
        LANG: process.env.LANG ?? "C.UTF-8",
        LC_ALL: process.env.LC_ALL ?? "",
        MALLOC_ARENA_MAX: "2",
      },
    });

    this.node.on("message", (message: NodeMessage) => this.onNodeMessage(message));
    this.node.on("audio", (payload: Buffer) => this.broadcastAudio(payload));
    this.node.on("log", (line: string) => {
      console.log(`[node ${this.id}] ${line}`);
    });
    this.node.on("exit", (info: { code: number | null; signal: NodeJS.Signals | null }) => {
      void this.onNodeExit(info);
    });

    this.node.start();

    const timeout = new Promise<never>((_, reject) => {
      const timer = setTimeout(() => {
        reject(new Error("worker did not become ready in time"));
      }, this.config.startTimeoutMs);
      timer.unref?.();
    });

    try {
      await Promise.race([this.readyPromise, timeout]);
    } catch (error) {
      this.error = (error as Error).message;
      await this.stop("start failed");
      throw error;
    }
  }

  attach(sink: ClientSink): void {
    const existing = this.clients.get(sink.id);
    if (existing && existing !== sink) existing.close();
    this.clients.set(sink.id, sink);
    this.lastSeen = Date.now();

    if (this.graceTimer) {
      clearTimeout(this.graceTimer);
      this.graceTimer = null;
    }

    sink.sendJson({ type: "session", ...this.status() });
    if (this.info) sink.sendJson(this.info);

    for (const asset of this.assets.values()) sink.sendJson(this.assetForClient(asset));
    if (this.lastScene) sink.sendJson(this.lastScene);
    sink.sendJson({ type: "pen", reset: true, ops: this.penOps });
    if (this.pendingAsk) sink.sendJson(this.pendingAsk);
  }

  detach(sink: ClientSink): void {
    if (this.clients.get(sink.id) !== sink) return;
    this.clients.delete(sink.id);
    this.lastSeen = Date.now();

    if (this.clients.size === 0 && (this.state === "running" || this.state === "starting")) {
      this.scheduleGraceStop();
    }
  }

  // Handles one client JSON message (WS text frame or HTTP POST body).
  handleClientMessage(raw: Buffer | string): void {
    const text = Buffer.isBuffer(raw) ? raw.toString("utf8") : raw;
    if (Buffer.byteLength(text) > MAX_CLIENT_MESSAGE_BYTES) return;

    let message: ClientMessage;
    try {
      message = JSON.parse(text) as ClientMessage;
    } catch {
      return;
    }
    if (typeof message !== "object" || message === null) return;

    if (message.type === "input") {
      this.forward({
        type: "input",
        keys: stringList(message.keys, 32),
        buttons: stringList(message.buttons, 32),
        x: finite(message.x, 240),
        y: finite(message.y, 180),
        down: message.down === true,
        button: Math.max(0, Math.min(2, Math.trunc(finite(message.button, 0)))),
        scroll: Math.max(-1000, Math.min(1000, Math.trunc(finite(message.scroll, 0)))),
        lx: clamp(finite(message.lx, 0), -1, 1),
        ly: clamp(finite(message.ly, 0), -1, 1),
        rx: clamp(finite(message.rx, 0), -1, 1),
        ry: clamp(finite(message.ry, 0), -1, 1),
      });
      return;
    }

    if (message.type === "control") {
      if (message.action === "greenflag" || message.action === "stopall" || message.action === "resync") {
        this.forward({ type: "control", action: message.action });
      }
      return;
    }

    if (message.type === "resync") {
      this.forward({ type: "control", action: "resync" });
      return;
    }

    if (message.type === "answer") {
      if (!Number.isFinite(message.id) || typeof message.text !== "string") return;
      if (message.text.length > 20_000) return;
      if (this.pendingAsk && this.pendingAsk.id === message.id) this.pendingAsk = null;
      this.forward({ type: "answer", id: message.id, text: message.text });
      return;
    }

    if (message.type === "ping") {
      this.forward({ type: "ping", t: message.t });
    }
  }

  async stop(reason: string): Promise<void> {
    if (this.stopPromise) return this.stopPromise;
    this.stopPromise = this.stopInternal(reason);
    return this.stopPromise;
  }

  private async stopInternal(reason: string): Promise<void> {
    if (this.state === "stopped") return;
    this.state = "stopping";
    this.finalReason = reason;
    this.broadcastJson({ type: "session", state: "stopping", reason });
    this.broadcastJson({ type: "exit", reason });

    if (this.graceTimer) {
      clearTimeout(this.graceTimer);
      this.graceTimer = null;
    }

    if (this.node) await this.node.stop(reason);

    for (const sink of this.clients.values()) {
      try {
        sink.close();
      } catch {
        // already closed
      }
    }
    this.clients.clear();

    if (!this.config.keepSessions) {
      await fsp.rm(this.sessionDir, { recursive: true, force: true }).catch(() => undefined);
    }

    this.state = "stopped";
    this.rejectReady?.(new Error(reason));
    this.resolveReady = null;
    this.rejectReady = null;
    this.onStopped?.(this);
  }

  private scheduleGraceStop(): void {
    if (this.graceTimer) clearTimeout(this.graceTimer);
    this.graceTimer = setTimeout(() => {
      this.graceTimer = null;
      if (this.clients.size === 0) void this.stop("no clients connected");
    }, this.config.graceMs);
    this.graceTimer.unref?.();
  }

  private forward(message: unknown): void {
    this.node?.sendJson(message);
  }

  private onNodeMessage(message: NodeMessageWithAssets): void {
    switch (message.type) {
      case "ready": {
        this.info = message;
        this.state = "running";
        this.broadcastJson(message);
        this.resolveReady?.();
        this.resolveReady = null;
        this.rejectReady = null;
        break;
      }
      case "hello": {
        // Handshake metadata (pid, private paths) stays inside the gateway
        break;
      }
      case "asset": {
        this.assets.set(message.id, message);
        this.broadcastJson(this.assetForClient(message));
        break;
      }
      case "scene": {
        this.lastScene = message;
        this.broadcastJson(message);
        break;
      }
      case "pen": {
        this.applyPen(message);
        break;
      }
      case "ask": {
        this.pendingAsk = message;
        this.broadcastJson(message);
        break;
      }
      case "error": {
        this.error = message.message;
        if (message.fatal) this.state = "error";
        this.broadcastJson(message);
        this.rejectReady?.(new Error(message.message));
        this.rejectReady = null;
        break;
      }
      case "exit": {
        this.broadcastJson(message);
        break;
      }
      default: {
        this.broadcastJson(message);
        break;
      }
    }
  }

  private applyPen(message: PenMessage): void {
    if (message.reset === true) this.penOps.length = 0;
    if (Array.isArray(message.ops)) this.penOps.push(...message.ops);

    let reset = message.reset === true;
    if (this.penOps.length > MAX_PEN_OPS) {
      const keep = Math.trunc(MAX_PEN_OPS / 2);
      this.penOps.splice(0, this.penOps.length - keep);
      reset = true;
    }

    this.broadcastJson({ type: "pen", reset, ops: message.ops ?? [] });
  }

  private assetForClient(asset: AssetMessage): AssetMessage & { url: string } {
    return {
      ...asset,
      url: `/sessions/${encodeURIComponent(this.id)}/assets/${path.basename(asset.file)}`,
    };
  }

  private async onNodeExit(info: { code: number | null; signal: NodeJS.Signals | null }): Promise<void> {
    if (this.state === "stopped" || this.state === "stopping") {
      this.rejectReady?.(new Error(this.finalReason || "worker exited"));
      this.rejectReady = null;
      return;
    }

    const reason =
      info.signal !== null
        ? `worker terminated by ${info.signal}`
        : `worker exited with code ${info.code ?? "unknown"}`;
    if (info.code !== 0 || info.signal !== null) this.error ??= reason;
    const finalState: SessionState = this.error === null ? "stopped" : "error";
    this.rejectReady?.(new Error(reason));
    this.rejectReady = null;

    this.broadcastJson({ type: "session", ...this.status(), state: finalState, code: info.code, reason });
    for (const sink of this.clients.values()) {
      try {
        sink.close();
      } catch {
        // already closed
      }
    }
    this.clients.clear();

    if (!this.config.keepSessions) {
      await fsp.rm(this.sessionDir, { recursive: true, force: true }).catch(() => undefined);
    }

    this.state = finalState;
    this.onStopped?.(this);
  }

  private broadcastJson(message: unknown): void {
    for (const sink of this.clients.values()) {
      if (!sink.isOpen()) {
        this.clients.delete(sink.id);
        continue;
      }
      try {
        sink.sendJson(message);
      } catch {
        this.clients.delete(sink.id);
        try {
          sink.close();
        } catch {
          // already closed
        }
      }
    }
  }

  private broadcastAudio(payload: Buffer): void {
    if (this.clients.size === 0) return;
    for (const sink of this.clients.values()) {
      if (!sink.isOpen() || sink.bufferedAmount() > MAX_AUDIO_BACKLOG) continue;
      try {
        sink.sendAudio(payload);
      } catch {
        this.clients.delete(sink.id);
        try {
          sink.close();
        } catch {
          // already closed
        }
      }
    }
  }
}

function finite(value: unknown, fallback: number): number {
  return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function clamp(value: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, value));
}

function stringList(value: unknown, limit: number): string[] {
  if (!Array.isArray(value)) return [];
  const out: string[] = [];
  for (const entry of value) {
    if (typeof entry !== "string") continue;
    const text = entry.slice(0, 64);
    if (text !== "") out.push(text);
    if (out.length >= limit) break;
  }
  return out;
}
