import { randomUUID } from "node:crypto";
import type { Config } from "./config.js";
import { Session } from "./session.js";

export interface CreateSessionRequest {
  clientId?: string;
  projectUrl: string;
  restart?: boolean;
  maxSeconds?: number;
}

export class SessionManager {
  readonly config: Config;
  private readonly sessions = new Map<string, Session>();
  private readonly locks = new Map<string, Promise<Session>>();

  constructor(config: Config) {
    this.config = config;
  }

  get(id: string): Session | undefined {
    return this.sessions.get(id);
  }

  list(): Session[] {
    return [...this.sessions.values()];
  }

  async create(request: CreateSessionRequest): Promise<Session> {
    const id = sanitizeId(request.clientId) ?? randomUUID();

    const previous = this.locks.get(id) ?? Promise.resolve();
    const task = previous
      .catch(() => undefined)
      .then(() => this.createLocked(id, request));
    this.locks.set(id, task);
    try {
      return await task;
    } finally {
      if (this.locks.get(id) === task) this.locks.delete(id);
    }
  }

  async stop(id: string, reason = "requested by API"): Promise<boolean> {
    const session = this.sessions.get(id);
    if (!session) return false;
    this.sessions.delete(id);
    await session.stop(reason);
    return true;
  }

  async stopAll(reason = "gateway shutting down"): Promise<void> {
    const sessions = [...this.sessions.values()];
    this.sessions.clear();
    await Promise.allSettled(sessions.map((session) => session.stop(reason)));
  }

  private async createLocked(id: string, request: CreateSessionRequest): Promise<Session> {
    const existing = this.sessions.get(id);
    if (existing) {
      if (!request.restart && existing.projectUrl === request.projectUrl) return existing;
      this.sessions.delete(id);
      await existing.stop(request.restart ? "restart requested" : "project URL changed");
    }

    if (this.sessions.size >= this.config.maxSessions) {
      throw new SessionLimitError(`gateway is running ${this.sessions.size} sessions (limit ${this.config.maxSessions})`);
    }

    const session = new Session({
      config: this.config,
      id,
      projectUrl: request.projectUrl,
      maxSeconds: request.maxSeconds,
      onStopped: (stopped) => {
        if (this.sessions.get(stopped.id) === stopped) this.sessions.delete(stopped.id);
      },
    });

    this.sessions.set(id, session);
    try {
      await session.start();
      return session;
    } catch (error) {
      this.sessions.delete(id);
      await session.stop("start failed");
      throw error;
    }
  }
}

export class SessionLimitError extends Error {}

export function sanitizeId(value: unknown): string | null {
  if (typeof value !== "string" || value === "") return null;
  if (value.length > 64) return null;
  if (!/^[A-Za-z0-9_-]+$/.test(value)) return null;
  return value;
}
