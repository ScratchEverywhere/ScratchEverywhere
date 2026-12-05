import fs from "node:fs";
import fsp from "node:fs/promises";
import path from "node:path";
import { loadConfig } from "./config.js";
import { createGatewayServer } from "./http.js";
import { cleanStaleSessions } from "./project.js";
import { SessionManager } from "./sessions.js";

const webRoot = path.resolve(path.dirname(new URL(import.meta.url).pathname), "..", "..", "clients", "web");

async function main(): Promise<void> {
  const config = loadConfig();

  if (!fs.existsSync(config.nodeBinary)) {
    throw new Error(
      `scratch-cloud node not found at ${config.nodeBinary}. Build it with ` +
        "`cmake -S . -B build-cloud -DSE_CLOUD=ON && cmake --build build-cloud` " +
        "or set SE_CLOUD_NODE_BIN.",
    );
  }
  await fsp.access(config.nodeBinary, fs.constants.X_OK).catch(() => {
    throw new Error(`scratch-cloud node is not executable: ${config.nodeBinary}`);
  });

  await fsp.mkdir(config.sessionsDir, { recursive: true });
  if (!config.keepSessions) {
    // Orphaned directories only exist if a previous gateway crashed. Removing
    // them avoids unbounded disk growth across restarts.
    await cleanStaleSessions(config.sessionsDir);
  }

  const manager = new SessionManager(config);
  const gateway = createGatewayServer(manager, config);

  await new Promise<void>((resolve, reject) => {
    gateway.server.once("error", reject);
    gateway.server.listen(config.port, config.host, () => {
      gateway.server.removeListener("error", reject);
      resolve();
    });
  });

  const address = gateway.server.address();
  const port = typeof address === "object" && address !== null ? address.port : config.port;
  console.log("SE! Cloud gateway");
  console.log(`  listening        http://${config.host}:${port}`);
  console.log(`  node binary      ${config.nodeBinary}`);
  console.log(`  runtime dir      ${config.runtimeDir}`);
  console.log(`  sessions         ${config.sessionsDir}`);
  console.log(`  max sessions     ${config.maxSessions}`);
  console.log(`  web interface    http://${config.host}:${port}/`);
  if (config.token !== null) console.log("  auth             bearer token required");
  if (config.allowPrivateUrls) console.log("  warning          private project URLs are allowed");

  let shuttingDown = false;
  const shutdown = async (signal: string) => {
    if (shuttingDown) return;
    shuttingDown = true;
    console.log(`\n[gateway] ${signal}: stopping sessions...`);
    await manager.stopAll(`gateway ${signal}`);
    await gateway.close().catch(() => undefined);
    process.exit(0);
  };

  process.on("SIGINT", () => void shutdown("SIGINT"));
  process.on("SIGTERM", () => void shutdown("SIGTERM"));
  process.on("uncaughtException", (error) => {
    console.error("[gateway] uncaught exception:", error);
  });
  process.on("unhandledRejection", (error) => {
    console.error("[gateway] unhandled rejection:", error);
  });
}

main().catch((error) => {
  console.error("[gateway] fatal:", (error as Error).message);
  process.exit(1);
});