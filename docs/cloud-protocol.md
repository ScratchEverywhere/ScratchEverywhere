# SE! Cloud node protocol

`scratch-cloud` is a headless instance node. It runs one Scratch project and
communicates with `secloud-gateway` through a binary protocol over stdin/stdout.
It does not access the network.

The gateway handles HTTP, WebSockets, sessions, project downloads, validation,
asset serving, reconnects, and transport support for web and Roku clients.

```text
browser / Roku  <-- WS/SSE/HTTP -->  gateway  <-- stdio frames -->  scratch-cloud
```

Keeping the node network-free lets the sandbox disable networking entirely.

## Framing

Each message is sent as one frame:

```text
+----------------------+----------+---------------------+
| u32 LE payload length| u8 type  | payload (length B)  |
+----------------------+----------+---------------------+
```

- The length covers the payload, not the 5-byte header.
- Maximum payload size is 16 MiB. Larger payloads are dropped.
- Frame types:

| Type | Name | Payload |
| ---: | --- | --- |
| 1 | JSON | UTF-8 `nlohmann::json` object |
| 2 | binary | Reserved |
| 3 | audio | PCM chunk (see [Audio](#audio)) |

Frames are length-delimited, so JSON and binary data can interleave. Readers
skip unknown frame types.

## Startup

The node starts in this order:

1. Writes `hello`.
2. Runs `Scratch::initializeRuntime()`. Audio frames (type 3) start immediately
   and contain silence until the project makes noise.
3. Loads the project and registers each unique costume texture, sending one
   `asset` message per content hash.
4. Writes `ready`.
5. Streams scenes, pen updates, and audio until the project ends or the node
   receives `shutdown`, stdin closes, the parent exits, or `--max-seconds`
   expires.
6. Writes `exit` and closes stdio.

### `hello` (node → gateway)

```json
{
  "type": "hello",
  "protocol": 1,
  "name": "SE! Cloud",
  "pid": 12345,
  "session": "/path/to/session",
  "assets": "assets"
}
```

`session` is the node's private working directory. `assets` is relative to it.

### `ready` (node → gateway)

```json
{ "type": "ready", "width": 480, "height": 360, "fps": 30, "sprites": 2 }
```

The dimensions are project pixels; clients scale them to their viewport.
`fps` is the target framerate (`0` means unlimited).

## Assets

Assets are content-addressed. The node writes files to `<session>/assets/` and
announces them; it does not send asset bytes. Identical files are announced once.

```json
{
  "type": "asset",
  "id": "919e1af7a46c9453",
  "kind": "texture",
  "file": "assets/919e1af7a46c9453.png",
  "size": 930,
  "width": 80,
  "height": 80,
  "name": "d23c29f5b70997efe6a33266278427f3.svg"
}
```

- `id` is the 64-bit FNV-1a hash of the encoded file, in lowercase hex.
- `kind` is `texture` (PNG, RGBA) or `sound` (WAV, PCM16).
- Sound assets also include `rate`, `channels`, and `duration` (seconds).
- `file` is relative to the session directory. The gateway serves it at
  `/sessions/<clientId>/assets/<id>.png` (or `.wav`).
- On reconnect, the gateway sends `control/resync`. The node re-announces all
  assets; no asset bytes are transferred.

Scene items reference assets by `id`, not URL. This lets the gateway rewrite
asset URLs for each session.

## Scene

Scenes describe what to draw. Clients render them with their own compositor
(canvas, SDL, Roku SceneGraph, etc.).

```json
{
  "type": "scene",
  "seq": 42,
  "w": 480,
  "h": 360,
  "bg": [255, 255, 255],
  "items": [ ... ]
}
```

- `seq` increases monotonically. Each scene replaces the previous scene; clients
  do not need to apply deltas.
- `bg` is the stage clear colour (RGB `0..255`).
- `items` are drawn in array order. `layer` is informational and can help clients
  maintain persistent nodes or diff layers.
- Coordinates are stage pixels with a top-left origin: `x` increases right and
  `y` increases down. The stage is `w × h`.
- If a client is slow, the gateway or node may drop an older scene rather than
  queueing latency. Scenes are never reordered.

### `img`

A textured quad used for sprites, backdrops, speech bubbles, and nine-slice
pieces.

```json
{
  "t": "img",
  "id": "919e1af7a46c9453",
  "x": 240, "y": 180,
  "w": 80, "h": 80,
  "rot": 0,
  "centered": true,
  "flip": false,
  "opacity": 1.0,
  "bright": 0.0,
  "color": 0.0,
  "fisheye": 0.0,
  "whirl": 0.0,
  "pixelate": 0.0,
  "mosaic": 0.0,
  "blend": false,
  "uv": [0, 0, 1, 1],
  "layer": 1
}
```

- `x`/`y` is the centre when `centered` is true; otherwise it is the top-left.
- `rot` is clockwise degrees around the centre (`0` is upright).
- `w`/`h` are the destination size in stage pixels.
- `flip` mirrors horizontally before rotation.
- `opacity` is `0..1` (ghost effect).
- `bright` is `-100..100`; `color` is the Scratch colour effect (`0..200`).
- `fisheye`, `whirl`, `pixelate`, and `mosaic` are raw Scratch effect values.
  Clients may approximate or ignore them.
- `uv` is `[u0, v0, u1, v1]` in `0..1` texture space. It is used for
  sub-rectangle draws (such as nine-slice or cropped images); the default is the
  full texture.
- `blend` enables alpha blending. It defaults to `true`; clients may disable it
  for opaque full-screen quads.

### `rect`

A solid rectangle used for fast speech bubbles and debug overlays.

```json
{
  "t": "rect",
  "x": 10, "y": 20, "w": 100, "h": 40,
  "radius": 0,
  "color": [255, 255, 255, 255]
}
```

`x`/`y` are the top-left in stage pixels. `radius` is an optional corner radius.

### `text`

A text run used for speech bubbles, monitors, and `say`/`think`.

```json
{
  "t": "text",
  "x": 112, "y": 88,
  "text": "Hello from SE!\nCloud",
  "size": 16,
  "color": [0, 0, 0, 255],
  "align": "left",
  "w": 78.87,
  "h": 32.0
}
```

- `x`/`y` are the top-left of the text block.
- `size` is the requested font size in pixels. Clients should use the closest
  available font; exact glyph metrics are not part of the protocol.
- `align` is `left` or `center`.
- `w`/`h` are the measured bounds, used for layout and hit-testing.

### `pen` marker

A marker that places the pen layer in the scene's z-order: after the backdrop
and before every sprite.

```json
{ "t": "pen" }
```

Every scene contains exactly one `pen` marker. Clients keep their own pen canvas
and composite it at this marker.

## Pen

Pen operations are sent separately because strokes persist and can be much
larger than a scene.

```json
{ "type": "pen", "reset": true, "ops": [ ... ] }
{ "type": "pen", "ops": [ ... ] }
```

- `reset: true` clears the client's pen canvas before applying `ops`.
- Without `reset`, operations are appended.
- Pen updates are flushed once per scene, so multiple pen moves become one
  message.

### `line`

```json
{
  "k": "line",
  "x1": 0, "y1": 0, "x2": 10, "y2": 10,
  "size": 4,
  "color": [255, 0, 0, 255]
}
```

A round-capped line from `(x1,y1)` to `(x2,y2)`, `size` pixels wide.

### `dot`

```json
{ "k": "dot", "x": 10, "y": 10, "size": 4, "color": [255, 0, 0, 255] }
```

A filled circle with diameter `size` at the sprite position.

### `stamp`

```json
{
  "k": "stamp",
  "id": "919e1af7a46c9453",
  "x": 0, "y": 0, "w": 80, "h": 80,
  "rot": 0, "flip": false, "opacity": 1.0,
  "bright": 0.0, "color": 0.0
}
```

Draws the current costume into the pen canvas using the same semantics as an
`img` item. Stamps are not re-emitted when the sprite changes.

Pen colours are RGBA `0..255`; alpha includes pen transparency. Pen coordinates
use the same top-left stage space as scenes, so clients can size the pen canvas
to `w × h` and draw directly.

### Resync and overflow

The node keeps the full pen history so it can repair clients that miss frames.

- On `control/resync`, it re-announces all assets and sends
  `{ "type": "pen", "reset": true, "ops": [all ops] }`.
- If the history exceeds its cap, the node discards the oldest half and replays
  the remaining operations with `reset: true`.

## Audio

Type 3 frames contain already-mixed audio. Clients do not need a decoder;
music, pitch, pan, volume, and sound effects are included in the mix.

```text
+----------------+----------------+----------------+---------------------+
| u32 LE rate    | u16 channels   | u16 reserved   | PCM16 LE samples    |
+----------------+----------------+----------------+---------------------+
```

- PC builds mix at 48000 Hz stereo, but clients must read `rate` and `channels`.
- Samples are interleaved, signed 16-bit little-endian.
- Audio is realtime. If the writer queue backs up, frames are dropped rather than
  delayed. Clients should use a small jitter buffer (100–200 ms) and conceal
  gaps by repeating or fading the last samples.
- Audio may start before `ready`, as soon as the mixer is running.

## Control messages

### Gateway → node

| `type` | Fields | Meaning |
| --- | --- | --- |
| `input` | See below | Replace the current input snapshot |
| `answer` | `id`, `text` | Answer to an `ask` |
| `control` | `action`: `greenflag` \| `stopall` \| `resync` | Runtime action |
| `ping` | `t` | Echoed back as `pong` |
| `shutdown` | `reason` | Graceful stop |

`input` is a full snapshot, not a delta. This prevents lost messages from
leaving a key stuck.

```json
{
  "type": "input",
  "keys": ["a", "space", "up arrow"],
  "buttons": ["A", "Start"],
  "x": 240, "y": 180,
  "down": true,
  "button": 0,
  "scroll": 0,
  "lx": 0.0, "ly": 0.0,
  "rx": 0.0, "ry": 0.0
}
```

- `keys` use Scratch key names: lowercase characters, `space`, `enter`,
  `up arrow`, `down arrow`, `left arrow`, `right arrow`, or `any`.
- `buttons` are controller button names (`A`, `B`, `Start`, `LeftStickUp`, etc.).
  Analogue sticks are also converted to virtual `LeftStick*` and `RightStick*`
  button presses, matching the desktop backends.
- Mouse coordinates are stage pixels with a top-left origin.
- `button`: `0` is left, `1` is middle, `2` is right.
- Stick axes are normalised `-1..1` (Y increases down, matching the screen).

### Node → gateway

| `type` | Fields | Meaning |
| --- | --- | --- |
| `log` | `level`, `message` | Non-fatal diagnostic |
| `error` | `fatal`, `message` | Startup/load failure; node exits |
| `clipboard` | `text` | Project asked to set the clipboard |
| `ask` | `id`, `hint` | `ask and wait`: show a prompt |
| `pong` | `t` | Response to `ping` |
| `exit` | `code`, `reason` | Final message before process exit |

`ask` blocks the runtime thread until the gateway sends an `answer` with the
same `id`, or the session stops (300-second safety timeout). The gateway should
show the prompt as a modal input and send the text back.

## Node CLI

```text
scratch-cloud --cloud-node --session-dir DIR --project PATH [options]
```

| Option | Meaning |
| --- | --- |
| `--session-dir DIR` | Existing per-client scratch directory |
| `--project PATH` | `.sb3`, `.sb2`, `.sb`, or extracted project directory |
| `--runtime-dir DIR` | Directory containing `gfx/`; the node changes to this directory |
| `--parent-pid PID` | Exit when the gateway disappears |
| `--max-seconds N` | Hard runtime limit (`0` means unlimited) |
| `--sandbox MODE` | `off`, `best-effort` (default), or `strict` |
| `--no-sandbox` | Same as `--sandbox off` |
| `--dump-protocol` | Write outgoing JSON to `<session>/protocol.ndjson` |

stdout is reserved for protocol frames. Runtime logs are redirected to stderr
so the gateway can capture them as node logs.

## Sandbox

On Linux, the node applies these restrictions before parsing project data:

- `PR_SET_PDEATHSIG`: prevents a crashed gateway from orphaning instances.
- `PR_SET_NO_NEW_PRIVS`.
- `rlimits`: disables core dumps, limits file descriptors to 256, and address
  space to 1 GiB.
- **Landlock:** read-only access to `/usr`, `/lib*`, `/bin`, `/sbin`, `/etc`,
  `/proc`, `/sys`, the runtime directory, the project file, and
  `/dev/{null,random,urandom}`. Read/write access is limited to the session
  directory.
- **seccomp:** denies networking (`socket`, `connect`, `bind`, `listen`,
  `accept`, `send*`, `recv*`), process execution (`execve`, `execveat`),
  debugging (`ptrace`, `process_vm_*`), mount/namespace/`chroot`, `bpf`,
  `keyctl`, `perf_event_open`, `io_uring`, module loading, swap, and reboot
  syscalls. Violations return `EPERM`; an architecture mismatch kills the
  process.

`best-effort` logs and continues if a restriction is unavailable. `strict`
treats any failure as fatal. Production deployments should use `strict`;
`best-effort` is intended for development on non-Linux hosts.
