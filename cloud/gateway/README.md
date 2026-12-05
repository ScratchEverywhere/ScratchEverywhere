# secloud-gateway

The SE! Cloud gateway provides:

- HTTP, WebSocket, and SSE APIs for clients.
- Session management and reconnect grace periods.
- SB3 downloads, validation, and per-session storage.
- Asset serving from instance nodes.
- Transport support for browsers, Roku, and older devices.

The gateway never runs project code. Each session runs in a separate
`scratch-cloud` process with no network access.

Requires Node.js 20 or newer and a built `scratch-cloud` binary in
`build-cloud/`.

## Configuration

All settings are configured through environment variables.

| Variable | Default | Meaning |
| --- | --- | --- |
| `SE_CLOUD_HOST` | `0.0.0.0` | Listen address |
| `SE_CLOUD_PORT` | `5300` | Listen port |
| `SE_CLOUD_TOKEN` | Unset | Require `Authorization: Bearer <token>` or `?token=` |
| `SE_CLOUD_NODE_BIN` | `<repo>/build-cloud/scratch-cloud` | Instance node binary |
| `SE_CLOUD_RUNTIME_DIR` | `<repo>` | Node working directory; must contain `gfx/` |
| `SE_CLOUD_SESSIONS_DIR` | `<repo>/cloud/sessions` | Per-session directories |
| `SE_CLOUD_SANDBOX` | `strict` | `off`, `best-effort`, or `strict` |
| `SE_CLOUD_MAX_SESSIONS` | `16` | Maximum concurrent workers |
| `SE_CLOUD_MAX_PROJECT_MB` | `200` | Maximum download size |
| `SE_CLOUD_MAX_UNCOMPRESSED_MB` | `768` | Maximum SB3 expansion size |
| `SE_CLOUD_MAX_ZIP_ENTRIES` | `20000` | Maximum SB3 entries |
| `SE_CLOUD_MAX_PROJECT_JSON_MB` | `16` | Maximum `project.json` size |
| `SE_CLOUD_MAX_SECONDS` | `3600` | Maximum session runtime |
| `SE_CLOUD_DOWNLOAD_TIMEOUT_MS` | `30000` | Project download timeout |
| `SE_CLOUD_START_TIMEOUT_MS` | `30000` | Time allowed to reach `ready` |
| `SE_CLOUD_GRACE_MS` | `120000` | Worker lifetime after the last client disconnects |
| `SE_CLOUD_KEEP_SESSIONS` | `false` | Keep session directories after stopping |
| `SE_CLOUD_ALLOW_PRIVATE_URLS` | `false` | Allow private/loopback project hosts (development only) |
| `SE_CLOUD_ALLOW_FILE_URLS` | `false` | Allow `file://` projects (development only) |
| `SE_CLOUD_ALLOW_ORIGINS` | `*` | `Access-Control-Allow-Origin` value |

`strict` mode fails to start if Landlock or seccomp is unavailable. Use
`best-effort` only on development hosts without those kernel features.

## HTTP API

### `GET /healthz`

Returns the gateway status and number of active sessions.

```json
{ "ok": true, "sessions": 3 }
```

### `POST /api/sessions`

Creates or reuses a session for a client. The same `clientId` reuses its worker.
A different `projectUrl` or `restart: true` starts a new worker.

```json
{
  "clientId": "browser-8f2c",
  "projectUrl": "https://example.com/game.sb3",
  "restart": false,
  "maxSeconds": 600
}
```

The response includes the session status and its `wsUrl`, `sseUrl`, and
`messageUrl`.

```json
{
  "id": "browser-8f2c",
  "state": "running",
  "info": { "type": "ready", "width": 480, "height": 360, "fps": 30, "sprites": 1 },
  "project": { "targets": 2, "sprites": 1, "costumes": 2, "sounds": 0, "extensions": [] },
  "wsUrl": "/ws?session=browser-8f2c",
  "sseUrl": "/sessions/browser-8f2c/events",
  "messageUrl": "/api/sessions/browser-8f2c/message"
}
```

`clientId` must match `^[A-Za-z0-9_-]{1,64}$`. Omit it to generate a random
ID.

### `GET /api/sessions`

Lists active sessions, including their status, project summary, asset count,
and pen operation count.

### `GET /api/sessions/:id`

Returns the status of one session.

### `DELETE /api/sessions/:id`

Stops the session and removes its worker and directory.

### `POST /api/sessions/:id/message`

Sends a client message to a session. Use this endpoint when a client cannot
keep a WebSocket connection open.

```json
{ "type": "input", "keys": ["space"], "x": 240, "y": 180, "down": true }
```

Returns `202 { "ok": true }`.

## WebSocket

```text
GET /ws?session=<id>&client=<clientId>
```

Text frames are JSON messages in both directions. Binary frames from the server
contain mixed PCM16 audio (see the cloud node protocol).

Client messages:

- `input`: Full input snapshot (keys, buttons, pointer, and stick axes).
- `control`: `greenflag`, `stopall`, or `resync`.
- `answer`: Reply to an `ask`.
- `ping`: Kept for compatibility. The gateway sends its own WebSocket ping
  every 30 seconds and does not require client heartbeats.

When a client connects, the gateway sends the current state:

1. `session` and `ready`.
2. Every known `asset`, with a per-session `url`.
3. The latest `scene`.
4. The pen history (`reset: true`).
5. Any pending `ask`.

This lets clients reconnect without maintaining their own session state.

Audio binary frames use the node payload unchanged:

```text
[u32 LE rate][u16 channels][u16 reserved][PCM16 LE samples]
```

The gateway drops incoming audio when the socket queue exceeds 2 MiB. A slow
client therefore adds latency only to its own video stream.

## SSE

```text
GET /sessions/<id>/events?audio=base64
```

Events:

- `event: message`: JSON messages with the same format as WebSocket messages.
- `event: audio`: Base64-encoded binary audio payload. Sent only when
  `audio=base64`.

SSE is intended for older Roku firmware. It has more overhead than WebSockets
because of base64 encoding and HTTP chunking. Use `roWebSocket` when available.

## Assets

```text
GET /sessions/<id>/assets/<assetId>.png
GET /sessions/<id>/assets/<assetId>.wav
```

Assets are content-addressed and immutable, so they can be cached indefinitely.
The gateway serves only exact 16-character hexadecimal names with a `.png` or
`.wav` extension. Other paths return 404, which also prevents directory
traversal. `HEAD` is supported.

## Session Model

- Each `clientId` has one worker and one project.
- A new socket using the same `client` ID replaces the previous socket.
- When the last client disconnects, the worker stays alive for
  `SE_CLOUD_GRACE_MS`. Short network interruptions therefore do not reload the
  project.
- If a worker fails or exits, the gateway reports `state: "error"` with its
  exit code and reason before closing the socket.
- The gateway removes session directories when sessions end, unless
  `SE_CLOUD_KEEP_SESSIONS` is enabled.
- On startup, the gateway removes session directories left behind by a previous
  crash.
