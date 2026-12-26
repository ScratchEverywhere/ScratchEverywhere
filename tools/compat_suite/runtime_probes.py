#!/usr/bin/env python3
"""Generate offline SharpVox, JS and per-axis stretching probes; no
capability reporters required."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
from sb3_builder import (
    ProjectBuilder,
    write_project_archive,
    write_unpacked_project,
    c_if,
    c_ifelse,
    c_wait,
    c_wait_until,
    c_stop,
    dt_speak,
    dt_stop,
    e_broadcast,
    expr,
    join_many,
    l_say,
    l_set_size,
    m_gotoxy,
    m_point_dir,
    num,
    op_eq,
    op_gt,
    op_mul,
    op_not,
    op_or,
    p_clear,
    p_stamp,
    s_play_done,
    s_stop_all,
    s_reset_timer,
    s_timer,
    se_log,
    se_warn,
    set_var,
    stmt,
    text,
    validate_project,
)
import assets_gen

HERE = Path(__file__).resolve().parent
EXTENSION_SOURCE = HERE / "probes/runtime_probe.js"
AXES = [
    ("baseline", 100, 100),
    ("X-wide", 200, 100),
    ("reset-X", 100, 100),
    ("Y-tall", 100, 200),
    ("X-thin", 50, 100),
    ("Y-short", 100, 50),
    ("mixed", 200, 50),
    ("reset-both", 100, 100),
]


def costume(name: str, svg: str, width: int, height: int):
    data = svg.encode()
    digest = hashlib.md5(data).hexdigest()
    return {
        "name": name,
        "assetId": digest,
        "md5ext": digest + ".svg",
        "dataFormat": "svg",
        "bitmapResolution": 1,
        "rotationCenterX": width / 2,
        "rotationCenterY": height / 2,
    }, data


def base_probe(title: str, instructions: str):
    pb = ProjectBuilder()
    pb.stage.add_costume(
        *costume(
            "Instructions",
            '<svg xmlns="http://www.w3.org/2000/svg" width="480"'
            ' height="360"><rect width="480" height="360"'
            ' fill="#15243b"/><path d="M240 65V290M20 180H460"'
            ' stroke="#506078"/><text x="240" y="28" text-anchor="middle"'
            f' font-size="17" fill="white">{title}</text><text x="240" y="330"'
            ' text-anchor="middle" font-size="11"'
            f' fill="white">{instructions}</text><text x="90" y="70"'
            ' fill="white">STAMP</text><text x="350" y="70"'
            ' fill="white">LIVE</text></svg>',
            480,
            360,
        )
    )
    target = pb.add_sprite("Probe")
    target.add_costume(
        *costume(
            "Axis-square",
            '<svg xmlns="http://www.w3.org/2000/svg" width="40"'
            ' height="40"><path fill="#f44" d="M0 0H20V40H0Z"/><path'
            ' fill="#38f" d="M20 0H40V40H20Z"/><rect x="1" y="1" width="38"'
            ' height="38" fill="none" stroke="black" stroke-width="2"/></svg>',
            40,
            40,
        )
    )
    done = pb.stage.add_var("probe_finished", 0)
    status = pb.stage.add_var("probe_result", "NOT RUN")
    # A stalled/missing JS extension or blocking speech must not silently pass.
    pb.stage.add_hat(
        "event_whenflagclicked",
        body=[
            c_wait(num(55)),
            c_if(
                op_eq(done, num(0)),
                [
                    se_warn(
                        text(
                            "[PROBE_TIMEOUT] status=FAIL|detail=probe did not"
                            " finish within 55 seconds"
                        )
                    ),
                ],
            ),
        ],
    )
    return pb, target, done, status


def js_expr(op, inputs=None):
    return expr("secompatprobe_" + op, inputs)


def js_cmd(op, inputs=None):
    return stmt("secompatprobe_" + op, inputs)


def check(status, test_id, value, expected="PASS"):
    return [
        set_var(status, value),
        c_ifelse(
            op_eq(status, text(expected)),
            [
                se_log(
                    join_many(
                        text(
                            "[PROBE_RESULT] kind=AUTO|id="
                            + test_id
                            + "|status=PASS|actual="
                        ),
                        status,
                    )
                )
            ],
            [
                se_warn(
                    join_many(
                        text(
                            "[PROBE_RESULT] kind=AUTO|id="
                            + test_id
                            + "|status=FAIL|actual="
                        ),
                        status,
                    )
                )
            ],
        ),
    ]


def build_js_probe():
    pb, t, done, status = base_probe(
        "JavaScript runtime probe",
        "Automatic values, arguments, Promise and target checks",
    )
    pb.add_js_extension("secompatprobe", EXTENSION_SOURCE.read_text())
    body = [
        set_var(done, num(0)),
        l_say(text("Preparing JavaScript probe...")),
        c_wait(num(2)),
        se_log(text("[PROBE_START] schema=se-runtime-probe-v1|probe=js")),
    ]
    body += check(status, "JS-values", js_expr("values"))
    body += check(
        status,
        "JS-arguments",
        js_expr("arguments", {"VALUE": op_mul(num(6), num(7))}),
    )
    body += check(status, "JS-promise", js_expr("promise"))
    # A later command must still execute after yielding to a Promise.
    body += check(status, "JS-after-promise", js_expr("values"))
    body += [
        set_var(done, num(1)),
        l_say(
            text(
                "JS checks finished. Review every PROBE_RESULT; no aggregate"
                " PASS is assumed."
            )
        ),
        se_log(text("[PROBE_FINISHED] probe=js|review_each_result=true")),
    ]
    t.add_hat("event_whenflagclicked", body=body)
    return pb


def build_stretch_probe():
    pb, t, done, status = base_probe(
        "Independent X/Y sprite stretch",
        "Judge live/stamp footprints, not pen texture sharpness",
    )
    pb.extensions = ["pen"]
    pb.add_js_extension("secompatprobe", EXTENSION_SOURCE.read_text())
    body = [
        set_var(done, num(0)),
        c_wait(num(2)),
        se_log(text("[PROBE_START] schema=se-runtime-probe-v1|probe=stretch")),
    ]
    for phase, x, y in AXES:
        body += [
            js_cmd("axis", {"X": num(x), "Y": num(y)}),
            p_clear(),
            m_point_dir(num(90)),
            m_gotoxy(num(-100), num(0)),
            p_stamp(),
            m_gotoxy(num(100), num(0)),
            l_say(text(f"{phase}: X={x}% Y={y}%")),
        ]
        body += check(status, "STRETCH-" + phase, js_expr("scale"), f"{x},{y}")
        body += [
            se_log(
                text(
                    "[PROBE_MANUAL]"
                    f" id=STRETCH-{phase}|status=PENDING|"
                    f"expected={40 * x / 100:g}x{40 * y / 100:g} pixels,"
                    " equal stamp/live footprint"
                )
            ),
            c_wait(num(3)),
        ]
    body += [
        js_cmd("axis", {"X": num(200), "Y": num(100)}),
        l_set_size(num(150)),
    ]
    body += check(
        status, "STRETCH-size-composition", js_expr("scale"), "300,150"
    )
    body += [
        m_point_dir(num(45)),
        p_clear(),
        m_gotoxy(num(-100), num(0)),
        p_stamp(),
        m_gotoxy(num(100), num(0)),
        l_say(text("X-only stretch plus 150% size, rotated 45 degrees")),
        c_wait(num(3)),
        js_cmd("reset"),
    ]
    body += check(status, "STRETCH-restored", js_expr("scale"), "100,100")
    body += [
        p_clear(),
        m_point_dir(num(90)),
        set_var(done, num(1)),
        l_say(
            text("Stretch reset. Rendering checks require human confirmation.")
        ),
        se_log(text("[PROBE_FINISHED] probe=stretch|rendering_result=MANUAL")),
    ]
    t.add_hat("event_whenflagclicked", body=body)
    return pb


def build_speech_probe():
    pb, t, done, status = base_probe(
        "Local SharpVox / DECtalk probe",
        "Build manifest identifies backend. Audible quality is MANUAL.",
    )
    pb.extensions = ["nishiowoDectalk"]
    wav = assets_gen._wav_pcm16(False, 0.35, 440)
    md5 = hashlib.md5(wav).hexdigest()
    t.add_sound(
        {
            "name": "Control",
            "assetId": md5,
            "md5ext": md5 + ".wav",
            "dataFormat": "wav",
            "rate": 22050,
            "sampleCount": 7717,
        },
        wav,
    )
    returned = pb.stage.add_var("long_speech_returned", 0)
    bc = pb.add_broadcast("long_local_speech")
    t.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc.name, bc.id]},
        body=[
            dt_speak(
                text(
                    "This deliberately longer sentence should be interrupted"
                    " before it finishes. " * 3
                )
            ),
            set_var(returned, num(1)),
            se_log(
                text(
                    "[SPEECH_PROBE]"
                    " phase=long_call_returned|audible_result=MANUAL"
                )
            ),
        ],
    )
    body = [
        set_var(done, num(0)),
        set_var(returned, num(0)),
        c_wait(num(2)),
        se_log(
            text(
                "[PROBE_START]"
                " schema=se-runtime-probe-v1|probe=local-tts|"
                "backend=confirm_build_manifest"
            )
        ),
        l_say(text("WAV control, then local speech")),
        s_play_done("Control"),
    ]
    for phase, phrase in [
        ("short", "The quick brown fox jumps over the lazy dog."),
        (
            "numbers",
            (
                "One, two, three. Testing numbers 123, punctuation, and clear"
                " words."
            ),
        ),
        ("repeat", "This is a repeated local speech request."),
    ]:
        body += [
            l_say(text("Local speech: " + phase)),
            se_log(text("[SPEECH_PROBE] phase=" + phase + "_start")),
            dt_speak(text(phrase)),
            se_log(
                text(
                    "[SPEECH_PROBE] phase="
                    + phase
                    + "_returned|audible_result=MANUAL"
                )
            ),
            c_wait(num(0.3)),
        ]
    body += [
        l_say(text("Long speech: automatic stop after 0.75 seconds")),
        e_broadcast(bc),
        c_wait(num(0.75)),
        dt_stop(),
        s_stop_all(),
        se_log(text("[SPEECH_PROBE] phase=stop_requested")),
        s_reset_timer(),
        c_wait_until(op_or(op_eq(returned, num(1)), op_gt(s_timer(), num(8)))),
        c_if(
            op_not(op_eq(returned, num(1))),
            [
                se_warn(
                    text(
                        "[PROBE_RESULT]"
                        " id=TTS-stop-return|status=FAIL|detail=local speech"
                        " did not return after stop"
                    )
                ),
                c_stop("this script"),
            ],
        ),
        c_wait(num(0.5)),
        l_say(text("Speech must resume after stop")),
        dt_speak(text("Local speech has restarted after the stop request.")),
        s_play_done("Control"),
        set_var(done, num(1)),
        l_say(
            text(
                "Finished. Confirm clear words, interruption and restart by"
                " listening."
            )
        ),
        se_log(
            text(
                "[PROBE_FINISHED]"
                " probe=local-tts|audible_result=MANUAL|"
                "no_automatic_audio_PASS"
            )
        ),
    ]
    t.add_hat("event_whenflagclicked", body=body)
    return pb


def write_probes(out: Path):
    out.mkdir(parents=True, exist_ok=False)
    manifest = {}
    for name, builder in [
        ("SE-JS-Runtime-Probe", build_js_probe),
        ("SE-Axis-Stretch-Probe", build_stretch_probe),
        ("SE-Local-TTS-Probe", build_speech_probe),
    ]:
        pb = builder()
        project = pb.build_project_json()
        errors = validate_project(project, pb.assets)
        if errors:
            raise ValueError(errors)
        files = {
            "project.json": (
                json.dumps(
                    project, ensure_ascii=False, sort_keys=True
                ).encode()
            ),
            **pb.assets,
        }
        write_unpacked_project(out / name, files)
        write_project_archive(out / (name + ".sb3"), files)
        manifest[name] = {
            "sha256": (
                hashlib.sha256(
                    (out / (name + ".sb3")).read_bytes()
                ).hexdigest()
            ),
            "targets": len(project["targets"]),
            "files": len(files),
            "manual_acceptance": name != "SE-JS-Runtime-Probe",
        }
    (out / "PROBES.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    print(json.dumps(write_probes(parser.parse_args().out), indent=2))
