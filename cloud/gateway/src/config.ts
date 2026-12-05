import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, "../../..");

function env(name: string, fallback: string): string {
  const value = process.env[name];
  return value === undefined || value === "" ? fallback : value;
}

function envInt(name: string, fallback: number): number {
  const raw = process.env[name];
  if (raw === undefined || raw === "") return fallback;
  const value = Number(raw);
  if (!Number.isFinite(value) || value < 0) {
    throw new Error(`${name} must be a non-negative number, got '${raw}'`);
  }
  return Math.trunc(value);
}

function envBool(name: string, fallback: boolean): boolean {
  const raw = process.env[name];
  if (raw === undefined || raw === "") return fallback;
  return raw === "1" || raw.toLowerCase() === "true" || raw.toLowerCase() === "yes";
}

export interface Config {
  host: string;
  port: number;
  /** Optional shared token. When set, every API/WS/SSE/asset request must present it. */
  token: string | null;
  nodeBinary: string;
  runtimeDir: string;
  sessionsDir: string;
  sandbox: "off" | "best-effort" | "strict";
  maxSessions: number;
  maxProjectBytes: number;
  maxProjectSeconds: number;
  maxUncompressedBytes: number;
  maxZipEntries: number;
  maxProjectJsonBytes: number;
  downloadTimeoutMs: number;
  startTimeoutMs: number;
  /** How long a worker survives after its last client disconnects. */
  graceMs: number;
  keepSessions: boolean;
  allowPrivateUrls: boolean;
  allowFileUrls: boolean;
  allowOrigins: string;
  logNon200: boolean;
}

export function loadConfig(): Config {
  const sandbox = env("SE_CLOUD_SANDBOX", "strict");
  if (sandbox !== "off" && sandbox !== "best-effort" && sandbox !== "strict") {
    throw new Error("SE_CLOUD_SANDBOX must be off, best-effort or strict");
  }

  return {
    host: env("SE_CLOUD_HOST", "0.0.0.0"),
    port: envInt("SE_CLOUD_PORT", 5300),
    token: process.env.SE_CLOUD_TOKEN || null,
    nodeBinary: path.resolve(env("SE_CLOUD_NODE_BIN", path.join(repoRoot, "build-cloud/scratch-cloud"))),
    runtimeDir: path.resolve(env("SE_CLOUD_RUNTIME_DIR", repoRoot)),
    sessionsDir: path.resolve(env("SE_CLOUD_SESSIONS_DIR", path.join(repoRoot, "cloud/sessions"))),
    sandbox,
    maxSessions: envInt("SE_CLOUD_MAX_SESSIONS", 16),
    maxProjectBytes: envInt("SE_CLOUD_MAX_PROJECT_MB", 200) * 1024 * 1024,
    maxProjectSeconds: envInt("SE_CLOUD_MAX_SECONDS", 60 * 60),
    maxUncompressedBytes: envInt("SE_CLOUD_MAX_UNCOMPRESSED_MB", 768) * 1024 * 1024,
    maxZipEntries: envInt("SE_CLOUD_MAX_ZIP_ENTRIES", 20_000),
    maxProjectJsonBytes: envInt("SE_CLOUD_MAX_PROJECT_JSON_MB", 16) * 1024 * 1024,
    downloadTimeoutMs: envInt("SE_CLOUD_DOWNLOAD_TIMEOUT_MS", 30_000),
    startTimeoutMs: envInt("SE_CLOUD_START_TIMEOUT_MS", 30_000),
    graceMs: envInt("SE_CLOUD_GRACE_MS", 120_000),
    keepSessions: envBool("SE_CLOUD_KEEP_SESSIONS", false),
    allowPrivateUrls: envBool("SE_CLOUD_ALLOW_PRIVATE_URLS", false),
    allowFileUrls: envBool("SE_CLOUD_ALLOW_FILE_URLS", false),
    allowOrigins: env("SE_CLOUD_ALLOW_ORIGINS", "*"),
    logNon200: envBool("SE_CLOUD_LOG_NON_200", false),
  };
}
