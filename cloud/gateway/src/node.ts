import { spawn, type ChildProcessWithoutNullStreams } from "node:child_process";
import { EventEmitter } from "node:events";
import { FrameDecoder, FrameType, encodeJsonFrame, type NodeMessage } from "./protocol.js";

export interface NodeProcessOptions {
  binary: string;
  args: string[];
  cwd: string;
  env?: NodeJS.ProcessEnv;
}

export interface NodeExit {
  code: number | null;
  signal: NodeJS.Signals | null;
}

/**
 * Owns one scratch-cloud child process: frame decoding, framed writes, stderr
 * capture and graceful shutdown. Emits `message`, `audio`, `log` and `exit`.
 */
export class NodeProcess extends EventEmitter {
  private readonly options: NodeProcessOptions;
  private child: ChildProcessWithoutNullStreams | null = null;
  private decoder = new FrameDecoder();
  private stderrBuffer = "";
  private exited = false;
  private exitInfo: NodeExit | null = null;
  private stopRequested = false;

  constructor(options: NodeProcessOptions) {
    super();
    this.options = options;
  }

  get pid(): number | null {
    return this.child?.pid ?? null;
  }

  get isRunning(): boolean {
    return this.child !== null && !this.exited;
  }

  start(): void {
    if (this.child) throw new Error("node process already started");

    const child = spawn(this.options.binary, this.options.args, {
      cwd: this.options.cwd,
      env: this.options.env ?? process.env,
      stdio: ["pipe", "pipe", "pipe"],
    });
    this.child = child;

    child.stdout.on("data", (chunk: Buffer) => this.onStdout(chunk));
    child.stderr.on("data", (chunk: Buffer) => this.onStderr(chunk));
    child.stdin.on("error", (error) => {
      if (!this.stopRequested) {
        this.emit("log", `node stdin error: ${error.message}`);
      }
    });
    child.on("error", (error) => {
      this.emit("log", `node spawn error: ${error.message}`);
      this.finish(null, null);
    });
    child.on("exit", (code, signal) => {
      if (this.stderrBuffer.trim() !== "") {
        this.emit("log", this.stderrBuffer.trimEnd());
        this.stderrBuffer = "";
      }
      this.finish(code, signal);
    });
  }

  sendJson(message: unknown): boolean {
    if (!this.child || this.exited) return false;
    try {
      this.child.stdin.write(encodeJsonFrame(message));
      return true;
    } catch (error) {
      this.emit("log", `cannot write to node: ${(error as Error).message}`);
      return false;
    }
  }

  /** Sends shutdown and waits for exit, escalating to SIGTERM/SIGKILL. */
  async stop(reason: string, timeoutMs = 4000): Promise<void> {
    if (this.exited) return;
    this.stopRequested = true;
    this.sendJson({ type: "shutdown", reason });

    const exited = await this.waitForExit(timeoutMs);
    if (exited || !this.child) return;

    this.child.kill("SIGTERM");
    const terminated = await this.waitForExit(1500);
    if (terminated || !this.child) return;

    this.child.kill("SIGKILL");
    await this.waitForExit(1500);
  }

  kill(signal: NodeJS.Signals = "SIGKILL"): void {
    if (this.child && !this.exited) this.child.kill(signal);
  }

  private waitForExit(timeoutMs: number): Promise<boolean> {
    if (this.exited) return Promise.resolve(true);
    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        this.removeListener("exit", onExit);
        resolve(false);
      }, timeoutMs);
      const onExit = () => {
        clearTimeout(timer);
        resolve(true);
      };
      this.once("exit", onExit);
    });
  }

  private finish(code: number | null, signal: NodeJS.Signals | null): void {
    if (this.exited) return;
    this.exited = true;
    this.exitInfo = { code, signal };
    this.child = null;
    this.emit("exit", this.exitInfo);
  }

  private onStdout(chunk: Buffer): void {
    let frames;
    try {
      frames = this.decoder.push(chunk);
    } catch (error) {
      this.emit("log", `protocol error: ${(error as Error).message}`);
      this.kill();
      return;
    }

    for (const frame of frames) {
      if (frame.type === FrameType.Json) {
        let message: NodeMessage;
        try {
          message = JSON.parse(frame.payload.toString("utf8")) as NodeMessage;
        } catch {
          this.emit("log", "node sent malformed JSON");
          continue;
        }
        if (typeof message !== "object" || message === null || typeof message.type !== "string") {
          this.emit("log", "node sent a JSON message without a type");
          continue;
        }
        this.emit("message", message);
      } else if (frame.type === FrameType.Audio) {
        this.emit("audio", frame.payload);
      }
    }
  }

  private onStderr(chunk: Buffer): void {
    this.stderrBuffer += chunk.toString("utf8");
    const lines = this.stderrBuffer.split("\n");
    this.stderrBuffer = lines.pop() ?? "";
    for (const line of lines) {
      const text = line.trimEnd();
      if (text !== "") this.emit("log", text);
    }
  }
}
