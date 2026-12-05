// Frame codec and message "shapes" for the scratch-cloud stdio protocol

export const MAX_FRAME_PAYLOAD = 16 * 1024 * 1024;

export const FrameType = {
  Json: 1,
  Binary: 2,
  Audio: 3,
} as const;

export type FrameTypeValue = (typeof FrameType)[keyof typeof FrameType];

export interface Frame {
  type: number;
  payload: Buffer;
}

export interface AssetMessage {
  type: "asset";
  id: string;
  kind: "texture" | "sound";
  file: string;
  size: number;
  name?: string;
  width?: number;
  height?: number;
  rate?: number;
  channels?: number;
  duration?: number;
}

export interface SceneItem {
  t: "img" | "rect" | "text" | "pen";
  [key: string]: unknown;
}

export interface SceneMessage {
  type: "scene";
  seq: number;
  w: number;
  h: number;
  bg: [number, number, number];
  items: SceneItem[];
}

export interface PenMessage {
  type: "pen";
  reset?: boolean;
  ops: unknown[];
}

export interface ReadyMessage {
  type: "ready";
  width: number;
  height: number;
  fps: number;
  sprites: number;
}

export interface HelloMessage {
  type: "hello";
  protocol: number;
  name: string;
  pid: number;
  session: string;
  assets: string;
}

export interface AskMessage {
  type: "ask";
  id: number;
  hint: string;
}

export interface ErrorMessage {
  type: "error";
  fatal?: boolean;
  message: string;
}

export interface ExitMessage {
  type: "exit";
  code: number;
  reason?: string;
}

export type NodeMessage =
  | HelloMessage
  | AssetMessage
  | ReadyMessage
  | SceneMessage
  | PenMessage
  | AskMessage
  | ErrorMessage
  | ExitMessage
  | ({ type: "log"; level?: string; message?: string } & Record<string, unknown>)
  | ({ type: "clipboard"; text?: string } & Record<string, unknown>)
  | ({ type: "pong"; t?: unknown } & Record<string, unknown>);

export type ClientMessage =
  | {
      type: "input";
      keys?: string[];
      buttons?: string[];
      x?: number;
      y?: number;
      down?: boolean;
      button?: number;
      scroll?: number;
      lx?: number;
      ly?: number;
      rx?: number;
      ry?: number;
    }
  | { type: "control"; action: "greenflag" | "stopall" | "resync" }
  | { type: "answer"; id: number; text: string }
  | { type: "ping"; t?: unknown }
  | { type: "resync" };

export class FrameDecoder {
  private buffer: Buffer = Buffer.alloc(0);

  push(chunk: Buffer): Frame[] {
    if (chunk.length === 0) return [];
    this.buffer = this.buffer.length === 0 ? chunk : Buffer.concat([this.buffer, chunk]);

    const frames: Frame[] = [];
    while (this.buffer.length >= 5) {
      const length = this.buffer.readUInt32LE(0);
      if (length > MAX_FRAME_PAYLOAD) {
        throw new Error(`frame payload ${length} exceeds ${MAX_FRAME_PAYLOAD}`);
      }
      if (this.buffer.length < 5 + length) break;
      const type = this.buffer[4]!;
      const payload = this.buffer.subarray(5, 5 + length);
      frames.push({ type, payload });
      this.buffer = this.buffer.subarray(5 + length);
    }
    return frames;
  }
}

export function encodeFrame(type: number, payload: Buffer): Buffer {
  if (payload.length > MAX_FRAME_PAYLOAD) {
    throw new Error(`frame payload ${payload.length} exceeds ${MAX_FRAME_PAYLOAD}`);
  }
  const header = Buffer.allocUnsafe(5);
  header.writeUInt32LE(payload.length, 0);
  header[4] = type;
  return Buffer.concat([header, payload]);
}

export function encodeJsonFrame(message: unknown): Buffer {
  return encodeFrame(FrameType.Json, Buffer.from(JSON.stringify(message), "utf8"));
}

export function encodeAudioFrame(payload: Buffer): Buffer {
  return encodeFrame(FrameType.Audio, payload);
}

export function parseAudioPayload(payload: Buffer): {
  rate: number;
  channels: number;
  samples: Buffer;
} | null {
  if (payload.length < 8) return null;
  const rate = payload.readUInt32LE(0);
  const channels = payload.readUInt16LE(4);
  if (rate <= 0 || channels <= 0) return null;
  return { rate, channels, samples: payload.subarray(8) };
}
