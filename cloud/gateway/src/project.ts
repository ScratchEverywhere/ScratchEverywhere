import dns from "node:dns/promises";
import http from "node:http";
import https from "node:https";
import fsp from "node:fs/promises";
import net from "node:net";
import path from "node:path";
import { Transform } from "node:stream";
import { pipeline } from "node:stream/promises";
import { fileURLToPath } from "node:url";
import yauzl from "yauzl";
import type { Config } from "./config.js";

export interface ProjectSummary {
  targets: number;
  sprites: number;
  costumes: number;
  sounds: number;
  extensions: string[];
}

export interface PreparedProject {
  path: string;
  bytes: number;
  summary: ProjectSummary;
}

const MAX_REDIRECTS = 5;

function isPrivateIpv4(address: string): boolean {
  const parts = address.split(".").map((part) => Number(part));
  if (parts.length !== 4 || parts.some((part) => !Number.isInteger(part) || part < 0 || part > 255)) {
    return true;
  }
  const [a, b, c] = parts as [number, number, number, number];

  return (
    a === 0 ||
    a === 10 ||
    a === 127 ||
    (a === 100 && b >= 64 && b <= 127) ||
    (a === 169 && b === 254) ||
    (a === 172 && b >= 16 && b <= 31) ||
    (a === 192 && b === 0 && (c === 0 || c === 2)) ||
    (a === 192 && b === 168) ||
    (a === 198 && (b === 18 || b === 19)) ||
    (a === 198 && b === 51 && c === 100) ||
    (a === 203 && b === 0 && c === 113) ||
    a >= 224
  );
}

function isPrivateIpv6(address: string): boolean {
  const value = address.toLowerCase().split("%")[0]!;
  if (value === "::" || value === "::1") return true;

  // IPv4-mapped (::ffff:127.0.0.1) and NAT64 (64:ff9b::127.0.0.1).
  const mapped = value.match(/(?:^|:)((?:\d{1,3}\.){3}\d{1,3})$/);
  if (mapped) return isPrivateIpv4(mapped[1]!);

  if (value.startsWith("fc") || value.startsWith("fd")) return true; // unique local
  if (/^fe[89ab]/.test(value)) return true; // link-local
  if (value.startsWith("ff")) return true; // multicast
  if (value.startsWith("2001:db8")) return true; // documentation
  return false;
}

export function isPrivateAddress(address: string): boolean {
  const family = net.isIP(address);
  if (family === 4) return isPrivateIpv4(address);
  if (family === 6) return isPrivateIpv6(address);
  return true;
}

async function assertSafeUrl(url: URL, config: Config): Promise<void> {
  if (url.protocol !== "http:" && url.protocol !== "https:") {
    throw new Error(`unsupported project URL scheme '${url.protocol}'`);
  }
  if (url.username !== "" || url.password !== "") {
    throw new Error("project URLs must not contain credentials");
  }
  if (config.allowPrivateUrls) return;

  const host = url.hostname.replace(/^\[|\]$/g, "");
  if (host === "") throw new Error("project URL has no host");

  if (net.isIP(host)) {
    if (isPrivateAddress(host)) throw new Error(`project URL resolves to a private address: ${host}`);
    return;
  }

  let addresses: Array<{ address: string; family: number }>;
  try {
    addresses = await dns.lookup(host, { all: true, verbatim: true });
  } catch {
    throw new Error(`cannot resolve project host '${host}'`);
  }
  if (addresses.length === 0) throw new Error(`cannot resolve project host '${host}'`);
  for (const entry of addresses) {
    if (isPrivateAddress(entry.address)) {
      throw new Error(`project host '${host}' resolves to a private address`);
    }
  }
}

export async function downloadProject(urlString: string, destination: string, config: Config): Promise<number> {
  let current: URL;
  try {
    current = new URL(urlString);
  } catch {
    throw new Error("projectUrl is not a valid URL");
  }

  const temporary = `${destination}.part`;
  await fsp.rm(temporary, { force: true });

  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(new Error("project download timed out")), config.downloadTimeoutMs);

  try {
    for (let redirects = 0; redirects <= MAX_REDIRECTS; redirects++) {
      await assertSafeUrl(current, config);

      const { response } = await openRequest(current, config, controller.signal);

      if (response.statusCode !== undefined && response.statusCode >= 300 && response.statusCode < 400) {
        const location = response.headers.location;
        response.resume();
        if (typeof location !== "string" || location === "") {
          throw new Error(`redirect ${response.statusCode} without a Location header`);
        }
        if (redirects === MAX_REDIRECTS) throw new Error("too many project download redirects");
        current = new URL(location, current);
        continue;
      }

      if (response.statusCode !== 200) {
        response.resume();
        throw new Error(`project download failed with HTTP ${response.statusCode ?? "unknown"}`);
      }

      const declared = Number(response.headers["content-length"] ?? "0");
      if (Number.isFinite(declared) && declared > config.maxProjectBytes) {
        response.resume();
        throw new Error(`project is larger than ${config.maxProjectBytes} bytes`);
      }

      let total = 0;
      const counter = new Transform({
        transform(chunk, _encoding, callback) {
          total += chunk.length;
          if (total > config.maxProjectBytes) {
            callback(new Error(`project is larger than ${config.maxProjectBytes} bytes`));
            return;
          }
          callback(null, chunk);
        },
      });

      const handle = await fsp.open(temporary, "w");
      try {
        await pipeline(response, counter, handle.createWriteStream());
      } finally {
        await handle.close();
      }

      await fsp.rename(temporary, destination);
      return total;
    }
    throw new Error("too many project download redirects");
  } catch (error) {
    await fsp.rm(temporary, { force: true });
    throw error;
  } finally {
    clearTimeout(timer);
    controller.abort();
  }
}

async function openRequest(
  url: URL,
  config: Config,
  signal: AbortSignal,
): Promise<{ request: http.ClientRequest; response: http.IncomingMessage }> {
  return new Promise((resolve, reject) => {
    const mod = url.protocol === "https:" ? https : http;
    const request = mod.request(
      url,
      {
        method: "GET",
        headers: {
          accept: "application/octet-stream, application/zip;q=0.9, */*;q=0.1",
          "user-agent": "SE-Cloud/0.1 (+https://github.com/ScratchEverywhere)",
          host: url.host,
        },
        signal,
        lookup: (hostname, options, callback) => {
          void resolveAddress(hostname, config)
            .then((result) => {
              const entry = { address: result.address, family: result.family };
              if (options && (options as { all?: boolean }).all) {
                callback(null, [entry] as unknown as string, undefined as unknown as number);
              } else {
                callback(null, result.address, result.family);
              }
            })
            .catch((error: unknown) => {
              callback(error as Error, "", 4);
            });
        },
        servername: url.hostname,
      },
      (response) => resolve({ request, response }),
    );
    request.on("error", reject);
    request.end();
  });
}

async function resolveAddress(
  hostname: string,
  config: Config,
): Promise<{ address: string; family: number }> {
  if (net.isIP(hostname)) {
    if (!config.allowPrivateUrls && isPrivateAddress(hostname)) {
      throw new Error(`project URL resolves to a private address: ${hostname}`);
    }
    return { address: hostname, family: net.isIP(hostname) };
  }

  let addresses: Array<{ address: string; family: number }>;
  try {
    addresses = await dns.lookup(hostname, { all: true, verbatim: true });
  } catch {
    throw new Error(`cannot resolve project host '${hostname}'`);
  }
  if (addresses.length === 0) throw new Error(`cannot resolve project host '${hostname}'`);

  if (!config.allowPrivateUrls) {
    for (const entry of addresses) {
      if (isPrivateAddress(entry.address)) {
        throw new Error(`project host '${hostname}' resolves to a private address`);
      }
    }
  }

  const chosen = addresses.find((entry) => entry.family === 4) ?? addresses[0]!;
  return { address: chosen.address, family: chosen.family };
}

export async function copyLocalProject(urlString: string, destination: string, config: Config): Promise<number> {
  if (!config.allowFileUrls) throw new Error("file:// project URLs are disabled");
  const url = new URL(urlString);
  if (url.protocol !== "file:") throw new Error("not a file URL");
  const source = fileURLToPath(url);
  const info = await fsp.stat(source);
  if (!info.isFile()) throw new Error("local project is not a file");
  if (info.size > config.maxProjectBytes) throw new Error("local project is too large");
  await fsp.copyFile(source, destination);
  return info.size;
}

function openZip(filePath: string): Promise<yauzl.ZipFile> {
  return new Promise((resolve, reject) => {
    yauzl.open(filePath, { lazyEntries: true, autoClose: true, decodeStrings: true, validateEntrySizes: true }, (error, zip) => {
      if (error || !zip) reject(error ?? new Error("cannot open zip"));
      else resolve(zip);
    });
  });
}

function nextEntry(zip: yauzl.ZipFile): Promise<yauzl.Entry | null> {
  return new Promise((resolve, reject) => {
    const onEntry = (entry: yauzl.Entry) => {
      cleanup();
      resolve(entry);
    };
    const onEnd = () => {
      cleanup();
      resolve(null);
    };
    const onError = (error: Error) => {
      cleanup();
      reject(error);
    };
    const cleanup = () => {
      zip.removeListener("entry", onEntry);
      zip.removeListener("end", onEnd);
      zip.removeListener("error", onError);
    };

    zip.on("entry", onEntry);
    zip.on("end", onEnd);
    zip.on("error", onError);
    zip.readEntry();
  });
}

function readEntry(zip: yauzl.ZipFile, entry: yauzl.Entry, maxBytes: number): Promise<Buffer> {
  return new Promise((resolve, reject) => {
    zip.openReadStream(entry, (error, stream) => {
      if (error || !stream) {
        reject(error ?? new Error("cannot read zip entry"));
        return;
      }

      const chunks: Buffer[] = [];
      let total = 0;
      stream.on("data", (chunk: Buffer) => {
        total += chunk.length;
        if (total > maxBytes) {
          stream.destroy(new Error(`zip entry '${entry.fileName}' is larger than ${maxBytes} bytes`));
          return;
        }
        chunks.push(chunk);
      });
      stream.on("error", reject);
      stream.on("end", () => resolve(Buffer.concat(chunks)));
    });
  });
}

function assertSafeEntryName(name: string): void {
  const normalized = name.replaceAll("\\", "/");
  if (normalized.startsWith("/")) throw new Error(`zip entry has an absolute path: ${name}`);
  if (/^[A-Za-z]:/.test(normalized)) throw new Error(`zip entry has a drive letter: ${name}`);
  const segments = normalized.split("/");
  if (segments.some((segment) => segment === "..")) {
    throw new Error(`zip entry escapes the archive root: ${name}`);
  }
}

// sb3 validation
export async function inspectProject(filePath: string, config: Config): Promise<ProjectSummary> {
  const handle = await fsp.open(filePath, "r");
  try {
    const magic = Buffer.alloc(4);
    await handle.read(magic, 0, 4, 0);
    if (magic[0] !== 0x50 || magic[1] !== 0x4b) throw new Error("project is not a zip archive");
  } finally {
    await handle.close();
  }

  const zip = await openZip(filePath);
  try {
    let entries = 0;
    let uncompressed = 0;
    let projectJson: Buffer | null = null;

    for (;;) {
      const entry = await nextEntry(zip);
      if (entry === null) break;

      entries++;
      if (entries > config.maxZipEntries) throw new Error("project archive has too many entries");

      assertSafeEntryName(entry.fileName);

      if (entry.compressionMethod !== 0 && entry.compressionMethod !== 8) {
        throw new Error(`zip entry '${entry.fileName}' uses unsupported compression`);
      }

      uncompressed += entry.uncompressedSize;
      if (uncompressed > config.maxUncompressedBytes) {
        throw new Error("project expands to more than the allowed size");
      }
      if (
        entry.compressedSize > 0 &&
        entry.uncompressedSize > 1024 * 1024 &&
        entry.uncompressedSize / entry.compressedSize > 200
      ) {
        throw new Error(`zip entry '${entry.fileName}' looks like a zip bomb`);
      }

      if (entry.fileName === "project.json") {
        if (entry.uncompressedSize > config.maxProjectJsonBytes) {
          throw new Error("project.json is too large");
        }
        projectJson = await readEntry(zip, entry, config.maxProjectJsonBytes);
      }
    }

    if (projectJson === null) throw new Error("project.json is missing from the archive");

    let project: unknown;
    try {
      project = JSON.parse(projectJson.toString("utf8"));
    } catch {
      throw new Error("project.json is not valid JSON");
    }

    if (typeof project !== "object" || project === null) throw new Error("project.json is not an object");
    const targets = (project as { targets?: unknown }).targets;
    if (!Array.isArray(targets) || targets.length === 0) throw new Error("project has no targets");

    let stage = false;
    let costumes = 0;
    let sounds = 0;
    for (const target of targets) {
      if (typeof target !== "object" || target === null) continue;
      const record = target as Record<string, unknown>;
      if (record.isStage === true) stage = true;
      if (Array.isArray(record.costumes)) costumes += record.costumes.length;
      if (Array.isArray(record.sounds)) sounds += record.sounds.length;
    }
    if (!stage) throw new Error("project has no stage target");

    const extensions = (project as { extensions?: unknown }).extensions;
    return {
      targets: targets.length,
      sprites: Math.max(0, targets.length - 1),
      costumes,
      sounds,
      extensions: Array.isArray(extensions) ? extensions.filter((value): value is string => typeof value === "string") : [],
    };
  } finally {
    zip.close();
  }
}

export async function prepareProject(
  projectUrl: string,
  sessionDir: string,
  config: Config,
): Promise<PreparedProject> {
  const destination = path.join(sessionDir, "project.sb3");
  let bytes: number;

  if (projectUrl.startsWith("file:")) {
    bytes = await copyLocalProject(projectUrl, destination, config);
  } else {
    bytes = await downloadProject(projectUrl, destination, config);
  }

  try {
    const summary = await inspectProject(destination, config);
    return { path: destination, bytes, summary };
  } catch (error) {
    await fsp.rm(destination, { force: true });
    throw error;
  }
}

export async function cleanStaleSessions(root: string): Promise<void> {
  await fsp.mkdir(root, { recursive: true });
  const entries = await fsp.readdir(root, { withFileTypes: true });
  await Promise.all(
    entries.map(async (entry) => {
      if (!entry.isDirectory()) return;
      await fsp.rm(path.join(root, entry.name), { recursive: true, force: true });
    }),
  );
}
