# Compatibility Suite & Capability Reporting

This document covers Scratch Everywhere!'s runtime capability registry, the
internal capability reporting blocks, and the Python-generated compatibility and
regression suite in `tools/compat_suite/`.

The suite is designed for bringing up new ports, validating backend changes, and
catching regressions in shared runtime behavior across platforms and build
configurations. It is **not** intended for verifying parity with the vanilla
Scratch VM.

---

## Runtime Capability Reporting

Capabilities are defined centrally in `include/platforms/capabilities.hpp` and
`source/platforms/capabilities.cpp`. Every registered capability evaluates to
one of three states:

- `available`: Compiled into the build, supported by the active backend, and
  available at runtime right now.
- `compiled_unavailable`: Compiled into the build and implemented by the active
  backend, but currently unavailable at runtime (for example, `net.online` when
  offline, `input.controller` with no connected controller, or `audio.music`
  when `scratch.sf2` is missing).
- `unsupported`: Disabled at compile time, unimplemented by the active backend,
  or an unknown capability key.

Capability invariants:

- Unknown capability keys deterministically return `known = false`,
  `compiled = false`, `available = false`, and state `unsupported`.
- Unknown metadata keys deterministically return `""`.
- Whenever `isAvailable(key)` is `true`, `isCompiled(key)` is guaranteed to be
  `true` and `query(key).state` is `CapabilityState::Available`.

### Capability Domains (41 Keys)

| Domain      | Keys                                                                                                                                                                                                 |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `runtime.*` | `runtime.bytecode`, `runtime.jit`, `runtime.jit_background`, `runtime.caching`, `runtime.threads`, `runtime.js_extensions`, `runtime.custom_extensions`, `runtime.inspector`                         |
| `ui.*`      | `ui.menu`, `ui.loadscreen`, `ui.pause_menu`                                                                                                                                                          |
| `display.*` | `display.dual_screen`, `display.bitmap_half_quality`, `display.window_framebuffer`                                                                                                                   |
| `gfx.*`     | `gfx.bitmap`, `gfx.svg`, `gfx.speech_bubbles`, `gfx.effect.ghost`, `gfx.effect.brightness`, `gfx.effect.color`, `gfx.effect.mosaic`, `gfx.effect.pixelate`, `gfx.effect.whirl`, `gfx.effect.fisheye` |
| `pen.*`     | `pen.draw`, `pen.stamp`, `pen.color_sensing`                                                                                                                                                         |
| `audio.*`   | `audio.output`, `audio.music`, `audio.dectalk`, `audio.tts_online`, `audio.microphone`                                                                                                               |
| `net.*`     | `net.online`, `net.download`, `net.translate`, `net.cloud`                                                                                                                                           |
| `input.*`   | `input.controller`, `input.mouse`, `input.touch`, `input.keyboard`, `input.software_keyboard`                                                                                                        |

### Metadata Keys (14 Keys)

`Capabilities::metadata(key)` exposes read-only environment and build strings:

- `platform.name`, `platform.enhanced`, `platform.build_config`
- `renderer.name`, `audio.backend`, `audio.local_tts_backend`
- `js.backend`, `jit.backend`, `execution.mode`
- `display.width`, `display.height`, `display.pixel_density`
- `stage.width`, `stage.height`

### Internal-Use Extension Blocks

`source/runtime/blocks/ScratchEverywhere.cpp` registers internal opcodes for
project-side capability queries (supported by both the bytecode VM and JIT):

- `SE_hasCapability(CAPABILITY)` -> Boolean (`Capabilities::isAvailable`)
- `SE_capabilityCompiled(CAPABILITY)` -> Boolean (`Capabilities::isCompiled`)
- `SE_capabilityState(CAPABILITY)` -> String (`"available"`,
  `"compiled_unavailable"`, or `"unsupported"`)
- `SE_metadata(KEY)` -> String (`Capabilities::metadata`)
- `SE_capabilitySnapshot()` -> String (`key=state;...` across all registered
  capabilities)

These opcodes are internal runtime blocks (not listed in public Scratch editor
extension palettes) and are emitted programmatically by `sb3_builder.py`.

---

## Generating the Test Suite

### Prerequisites

- Python 3.10+
- Pillow (`python3 -m pip install Pillow`)
- TrueType fonts for procedural UI asset generation (defaults to
  `/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf` and `DejaVuSans-Bold.ttf`;
  overrideable on non-Debian hosts via `--font-regular` and `--font-bold`)

### Main Compatibility Suite

Generate the 41-test suite (29 automated + 12 manual tests across Categories
`A`–`J`):

```bash
python3 -B tools/compat_suite/suite_scripts.py --out build/compat-suite
```

Optional flags:

- `--emit-smoke`: Also emit `ScratchEverywhereCompatSuite_smoke_autorun.sb3`,
  which runs all 29 automated tests immediately on project start and dumps the
  structured `se-compat-v1` log summary without requiring interactive menu
  input.
- `--font-regular PATH` / `--font-bold PATH`: Override the TrueType font paths
  used when rendering backdrop and banner assets.

Outputs written to `--out`:

- `ScratchEverywhereCompatSuite.sb3`: Reproducible, deterministic packed `.sb3`
  archive (fixed ZIP timestamps, sorted entries, validated MD5 asset names, and
  zero Scratch stage monitors).
- `ScratchEverywhereCompatSuite/`: Identical unpacked project directory for
  testing unpacked project boot (`J-MAN-2`) and console `romfs` workflows.
- `GENERATION.json`: SHA-256 digest and Python/Pillow/zlib/font metadata.

### Focused Runtime Probes

Generate the standalone probes for JavaScript extensions, per-axis sprite
stretching, and local SharpVox/DECtalk speech:

```bash
python3 -B tools/compat_suite/runtime_probes.py --out build/compat-probes
```

Outputs written to `--out` (both packed `.sb3` and unpacked directories, plus
`PROBES.json`):

- `SE-JS-Runtime-Probe`: Automated QuickJS extension checks (primitive/BigInt/
  TypedArray/UTF-8 values, numeric argument evaluation, `Promise` suspension and
  resumption, and VM target resolution).
- `SE-Axis-Stretch-Probe`: Automated native drawable scale checks paired with
  manual visual comparison of live and stamped sprites across independent X/Y
  stretch ratios and rotation.
- `SE-Local-TTS-Probe`: Local SharpVox/DECtalk playback, interruption via stop
  blocks within a bounded timeout, and post-stop speech recovery (audible
  clarity is always evaluated manually).

---

## Executing the Suite and Parsing Logs

### Interactive Execution

Load `ScratchEverywhereCompatSuite.sb3` (or the unpacked directory) in Scratch
Everywhere!:

- **Title / Category Menu**: Use mouse/touch clicks, keyboard (`Arrows` /
  `WASD`, `Enter` / `A` to select, `X` / `2` to run all automated tests, `Y` /
  `3` to open Summary, `0` / `B` to go back), or a gamepad.
- **Category View**: Opening a category runs that category's automated checks
  and starts its manual test scene. Record manual verdicts directly in-app:
  - `A` / `1` (or click `PASS`): Record `PASS`
  - `X` / `2` (or click `FAIL`): Record `FAIL`
  - `Y` / `3` (or click `SKIP`): Record `SKIP`
  - `Space` / `RT` (or click `ACTION`): Advance subtest / trigger manual action
  - `B` / `0` (or click `MENU`): Stop active workload and return to menu
- **Summary View**: Inspect per-test results across all 6 pages (`8` rows per
  page) and press `Y` / `3` (`Log Dump`) to emit a complete `se-compat-v1`
  structured log session.

### Automated Smoke Execution

Run the autorun smoke variant directly from the command line and capture stdout
/ stderr (or console UDP telemetry JSONL):

```bash
./scratch-pc build/compat-suite/ScratchEverywhereCompatSuite_smoke_autorun.sb3 > compat.log 2>&1
```

### Validating Logs (`parse_compat_logs.py`)

Parse plain engine logs or JSONL UDP telemetry packets with
`tools/compat_suite/parse_compat_logs.py`:

```bash
python3 -B tools/compat_suite/parse_compat_logs.py compat.log \
    --json report.json \
    --markdown report.md
```

Parser flags and verdicts:

- `--strict`: Exit `0` only when the overall verdict is `PASS` (all 41 tests
  resolved with zero `FAIL`, zero `PENDING`, and zero schema/integrity errors).
- `--require-manual`: Exit non-zero if any manual tests remain `PENDING`.
- Verdicts:
  - `PASS`: All 41 roster tests resolved (`PASS`, `SKIP`, or `N/A`), 0 failures,
    all capability snapshot parts and summary counts verified.
  - `INCOMPLETE`: Valid structured session with 0 failures, but one or more
    tests (such as manual checks during an automated smoke run) are `PENDING`.
  - `FAIL`: Valid structured session with one or more `FAIL` test results.
  - `INVALID` (exit code `2`): Missing `COMPAT_START`, missing/partial
    `COMPAT_CAPS` chunks, missing `COMPAT_SUMMARY`, unknown or missing roster
    test IDs, duplicate results, or summary tally mismatches.

---

## Adding New Capabilities or Tests

### Adding a Capability Key

1. Register the capability specification (`name`, `domain`, `description`,
   `isCompiled`, `isAvailable`) in `kRegistry` inside
   `source/platforms/capabilities.cpp` (update the `std::array` size).
2. Add the capability key to `CAPABILITY_KEYS` in
   `tools/compat_suite/schema.py`. The multipart `COMPAT_CAPS` logger in
   `suite_scripts.py` and validator in `parse_compat_logs.py` automatically
   chunk capabilities using `CAPABILITY_CHUNK_SIZE` so console UDP packets stay
   within the 1,024-byte limit.
3. Verify that `isAvailable` cannot return `true` when `isCompiled` is `false`.

### Adding a Test to the Compatibility Suite

1. **Register the test in `tools/compat_suite/schema.py`**: Append
   `(slot_index, test_id, kind, category, title)` to `TEST_ROSTER`, keeping
   `AUTO` entries first and `MANUAL` entries grouped afterward, with sequential
   1-based slot numbers.
2. **Add UI assets if needed (`tools/compat_suite/assets_gen.py`)**: If a manual
   test needs a new instruction banner or calibration costume, add it in
   `BANNER_SPECS` / `assets_gen.py` using procedural drawing so builds remain
   deterministic.
3. **Implement the test script (`tools/compat_suite/suite_scripts.py`)**:
   - Build block ASTs through the helpers in `tools/compat_suite/sb3_builder.py`
     rather than raw `project.json` dictionaries.
   - Gate optional or backend-dependent automated tests with `gated_auto(...)`
     (or `_gated_stamped_fx(...)` for shader + pen readback checks) so
     `compiled_unavailable` features report `SKIP` and `unsupported` features
     report `N/A` instead of false failures.
   - For manual tests, wire the category entry in `Start_Cat_Manual` (using
     `_gate_manual_cap(...)` when gated on a capability) and add applicability
     rules in `EvaluateManualApplicability` if the test is `N/A` on headless or
     unsupported builds.
4. **Regenerate and validate**:
   - Run `suite_scripts.py` twice into separate directories and confirm matching
     `GENERATION.json` SHA-256 digests (`validate_project` runs automatically
     during generation).
   - Run a smoke log through `parse_compat_logs.py` to confirm all roster IDs
     and summary counts match.
