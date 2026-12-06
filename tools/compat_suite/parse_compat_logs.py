#!/usr/bin/env python3
"""Strict parser for ScratchEverywhere Compatibility Suite structured logs (se-compat-v1).

Detects incomplete sessions, missing capability snapshots, missing summaries,
duplicate test IDs within a run, malformed records, and summary count mismatches
without ever synthesizing a false PASS.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys
from typing import Any

SCHEMA_VERSION = "se-compat-v1"
VALID_STATUSES = {"PASS", "FAIL", "SKIP", "N/A"}
VALID_KINDS = {"AUTO", "MANUAL"}

MARKER_RE = re.compile(r"\[COMPAT_(START|CAPS|RESULT|PENDING|SUMMARY)\]\s+(.*)$")
ANSI_ESCAPE_RE = re.compile(r"\x1b\[[0-9;]*m")


def _parse_kv_fields(payload: str) -> tuple[dict[str, str], list[str]]:
    fields: dict[str, str] = {}
    errors: list[str] = []
    for part in payload.strip().split("|"):
        if "=" not in part:
            errors.append(f"segment missing '=': {part!r}")
            continue
        k, v = part.split("=", 1)
        k = k.strip()
        if not k:
            errors.append(f"empty key in segment: {part!r}")
            continue
        if k in fields:
            errors.append(f"duplicate key {k!r} in record")
            continue
        fields[k] = v.strip()
    return fields, errors


def _new_run(run_id: str, line_no: int) -> dict[str, Any]:
    return {
        "run_id": run_id,
        "schema": None,
        "start_line": line_no,
        "metadata": {},
        "capabilities": {},
        "results": [],
        "pending": [],
        "seen_ids": set(),
        "summary_reported": None,
        "errors": [],
        "has_start": False,
        "has_caps": False,
        "has_summary": False,
    }


def _safe_int(val: str, field_name: str, errors: list[str]) -> int:
    try:
        n = int(val)
        if n < 0:
            errors.append(f"negative integer for {field_name}: {val}")
        return n
    except ValueError:
        errors.append(f"non-integer {field_name}: {val!r}")
        return -1


def parse_log_text(text: str) -> dict[str, Any]:
    runs: dict[str, dict[str, Any]] = {}
    run_order: list[str] = []
    global_errors: list[str] = []
    current_run_id: str | None = None

    for line_no, raw_line in enumerate(text.splitlines(), start=1):
        clean_line = ANSI_ESCAPE_RE.sub("", raw_line)
        m = MARKER_RE.search(clean_line)
        if not m:
            continue
        kind, payload = m.group(1), m.group(2)
        fields, kv_errs = _parse_kv_fields(payload)

        if kind == "START":
            rid = fields.get("run_id", "")
            schema = fields.get("schema", "")
            if not rid:
                global_errors.append(f"line {line_no}: COMPAT_START missing run_id")
                continue
            if rid in runs:
                runs[rid]["errors"].append(f"line {line_no}: duplicate COMPAT_START for run_id={rid}")
                continue
            run = _new_run(rid, line_no)
            run["has_start"] = True
            run["schema"] = schema
            if kv_errs:
                run["errors"].extend([f"line {line_no}: {e}" for e in kv_errs])
            if schema != SCHEMA_VERSION:
                run["errors"].append(f"line {line_no}: unsupported schema={schema!r}, expected {SCHEMA_VERSION!r}")
            required_meta = ("platform", "build", "renderer", "audio", "jit", "exec", "res", "fb")
            missing = [k for k in required_meta if k not in fields]
            if missing:
                run["errors"].append(f"line {line_no}: COMPAT_START missing fields: {','.join(missing)}")
            empty_meta = [k for k in ("platform", "build", "renderer", "audio", "exec") if k in fields and not fields[k]]
            if fields.get("res") in ("", "x", "0x0"):
                empty_meta.append("res")
            if empty_meta:
                run["errors"].append(f"line {line_no}: COMPAT_START empty/missing metadata API values for: {','.join(empty_meta)}")
            run["metadata"] = {k: v for k, v in fields.items() if k not in ("schema", "run_id")}
            runs[rid] = run
            run_order.append(rid)
            current_run_id = rid

        else:
            rid = fields.get("run_id", "")
            if not rid:
                err = f"line {line_no}: COMPAT_{kind} missing run_id"
                if current_run_id and current_run_id in runs:
                    runs[current_run_id]["errors"].append(err)
                else:
                    global_errors.append(err)
                continue
            if rid not in runs:
                run = _new_run(rid, line_no)
                run["errors"].append(f"line {line_no}: COMPAT_{kind} appeared without prior COMPAT_START for run_id={rid}")
                runs[rid] = run
                run_order.append(rid)
            run = runs[rid]
            if kv_errs:
                run["errors"].extend([f"line {line_no}: {e}" for e in kv_errs])

            if kind == "CAPS":
                if run["has_caps"]:
                    run["errors"].append(f"line {line_no}: duplicate COMPAT_CAPS for run_id={rid}")
                run["has_caps"] = True
                snap = fields.get("snapshot", "")
                if not snap:
                    run["errors"].append(f"line {line_no}: COMPAT_CAPS empty snapshot")
                else:
                    for item in snap.split(";"):
                        if "=" not in item:
                            run["errors"].append(f"line {line_no}: malformed capability item {item!r}")
                            continue
                        cname, cstate = item.split("=", 1)
                        cname, cstate = cname.strip(), cstate.strip()
                        if not cname:
                            run["errors"].append(f"line {line_no}: empty capability key in {item!r}")
                        if cstate not in ("available", "compiled_unavailable", "unsupported"):
                            run["errors"].append(f"line {line_no}: invalid capability state {cstate!r} for {cname!r}")
                        run["capabilities"][cname] = cstate

            elif kind == "RESULT":
                missing = [req for req in ("id", "cat", "kind", "status") if not fields.get(req)]
                if missing:
                    run["errors"].append(f"line {line_no}: COMPAT_RESULT missing fields {','.join(missing)}")
                    continue
                tid = fields["id"]
                tstatus = fields["status"]
                tkind = fields["kind"]
                if tid in run["seen_ids"]:
                    run["errors"].append(f"line {line_no}: duplicate test result for id={tid!r} in run_id={rid}")
                    continue
                if tstatus not in VALID_STATUSES:
                    run["errors"].append(f"line {line_no}: invalid status={tstatus!r} for id={tid!r}")
                    continue
                if tkind not in VALID_KINDS:
                    run["errors"].append(f"line {line_no}: invalid kind={tkind!r} for id={tid!r}")
                    continue
                run["seen_ids"].add(tid)
                run["results"].append({
                    "id": tid,
                    "cat": fields["cat"],
                    "kind": tkind,
                    "status": tstatus,
                    "expected": fields.get("expected", ""),
                    "actual": fields.get("actual", ""),
                    "detail": fields.get("detail", ""),
                })

            elif kind == "PENDING":
                missing = [req for req in ("id", "cat", "kind") if not fields.get(req)]
                if missing:
                    run["errors"].append(f"line {line_no}: COMPAT_PENDING missing fields {','.join(missing)}")
                    continue
                tid = fields["id"]
                tkind = fields["kind"]
                if tid in run["seen_ids"]:
                    run["errors"].append(f"line {line_no}: duplicate test record for id={tid!r} in run_id={rid}")
                    continue
                if tkind not in VALID_KINDS:
                    run["errors"].append(f"line {line_no}: invalid kind={tkind!r} for pending id={tid!r}")
                    continue
                run["seen_ids"].add(tid)
                run["pending"].append({
                    "id": tid,
                    "cat": fields["cat"],
                    "kind": tkind,
                    "status": "PENDING",
                })

            elif kind == "SUMMARY":
                if run["has_summary"]:
                    run["errors"].append(f"line {line_no}: duplicate COMPAT_SUMMARY for run_id={rid}")
                run["has_summary"] = True
                req_keys = ("auto_pass", "auto_fail", "auto_skip", "auto_na", "man_pass", "man_fail", "man_skip", "man_na", "total")
                missing = [rk for rk in req_keys if rk not in fields]
                if missing:
                    run["errors"].append(f"line {line_no}: COMPAT_SUMMARY missing keys {','.join(missing)}")
                    continue
                summary = {rk: _safe_int(fields[rk], rk, run["errors"]) for rk in req_keys}
                run["summary_reported"] = summary

    # Finalize validation and integrity per run
    final_runs: list[dict[str, Any]] = []
    for rid in run_order:
        run = runs[rid]
        if not run["has_start"]:
            run["errors"].append("missing COMPAT_START header")
        if not run["has_caps"]:
            run["errors"].append("missing COMPAT_CAPS capability snapshot")
        if not run["has_summary"]:
            run["errors"].append("missing COMPAT_SUMMARY footer (incomplete session)")

        tallied = {
            "auto_pass": 0, "auto_fail": 0, "auto_skip": 0, "auto_na": 0, "auto_pending": 0,
            "man_pass": 0, "man_fail": 0, "man_skip": 0, "man_na": 0, "man_pending": 0,
        }
        status_map = {"PASS": "pass", "FAIL": "fail", "SKIP": "skip", "N/A": "na"}
        for r in run["results"]:
            prefix = "auto_" if r["kind"] == "AUTO" else "man_"
            tallied[prefix + status_map[r["status"]]] += 1
        for p in run["pending"]:
            prefix = "auto_" if p["kind"] == "AUTO" else "man_"
            tallied[prefix + "pending"] += 1
        tallied["total"] = len(run["results"])

        if run["summary_reported"] is not None:
            for k, v in tallied.items():
                if k.endswith("_pending"):
                    continue
                if run["summary_reported"].get(k) != v:
                    run["errors"].append(
                        f"summary mismatch for {k}: reported={run['summary_reported'].get(k)} != tallied={v}"
                    )

        valid = len(run["errors"]) == 0
        total_fail = tallied["auto_fail"] + tallied["man_fail"]
        if not valid:
            verdict = "INVALID"
        elif total_fail > 0:
            verdict = "FAIL"
        else:
            verdict = "PASS"

        final_runs.append({
            "run_id": rid,
            "schema": run["schema"],
            "valid": valid,
            "verdict": verdict,
            "manual_complete": tallied["man_pending"] == 0,
            "metadata": run["metadata"],
            "capabilities": run["capabilities"],
            "tallied": tallied,
            "summary_reported": run["summary_reported"],
            "results": run["results"],
            "pending": run["pending"],
            "errors": run["errors"],
        })

    if not final_runs and not global_errors:
        global_errors.append("no COMPAT records found in log")

    overall_valid = bool(final_runs) and not global_errors and all(r["valid"] for r in final_runs)
    latest = final_runs[-1] if final_runs else None
    if not overall_valid or latest is None or not latest["valid"]:
        overall_verdict = "INVALID"
    else:
        overall_verdict = latest["verdict"]

    return {
        "schema": SCHEMA_VERSION,
        "valid": overall_valid,
        "verdict": overall_verdict,
        "global_errors": global_errors,
        "runs": final_runs,
        "latest_run": latest,
    }


def render_markdown(report: dict[str, Any]) -> str:
    lines = ["# ScratchEverywhere Compatibility & Regression Report", ""]
    lines.append(f"- **Schema**: `{report['schema']}`")
    lines.append(f"- **Overall Verdict**: **{report['verdict']}** (`valid={report['valid']}`)")
    if report["global_errors"]:
        lines.append("- **Global Errors**:")
        for err in report["global_errors"]:
            lines.append(f"  - {err}")
    lines.append("")

    for run in report["runs"]:
        m = run["metadata"]
        t = run["tallied"]
        lines.append(f"## Run `{run['run_id']}` — **{run['verdict']}** (`valid={run['valid']}`)")
        if m:
            lines.append(
                f"- **Environment**: platform=`{m.get('platform', '')}`, build=`{m.get('build', '')}`, "
                f"renderer=`{m.get('renderer', '')}`, audio=`{m.get('audio', '')}`, "
                f"jit=`{m.get('jit', '')}`, exec=`{m.get('exec', '')}`, "
                f"stage=`{m.get('res', '')}`, fb=`{m.get('fb', '')}`"
            )
        lines.append(
            f"- **Totals**: Auto=`{t['auto_pass']}P / {t['auto_fail']}F / {t['auto_skip']}S / {t['auto_na']} N/A` (`{t['auto_pending']} pending`) | "
            f"Manual=`{t['man_pass']}P / {t['man_fail']}F / {t['man_skip']}S / {t['man_na']} N/A` (`{t['man_pending']} pending`, resolved=`{t['total']}`)"
        )
        if run["errors"]:
            lines.append("- **Integrity / Format Errors**:")
            for err in run["errors"]:
                lines.append(f"  - `{err}`")
        lines.append("")
        if run["capabilities"]:
            lines.append("<details><summary>Capability Snapshot (" + str(len(run["capabilities"])) + ")</summary>\n")
            lines.append("| Capability | State |")
            lines.append("|---|---|")
            for ck, cv in sorted(run["capabilities"].items()):
                lines.append(f"| `{ck}` | `{cv}` |")
            lines.append("\n</details>\n")
        if run["results"]:
            lines.append("| ID | Cat | Kind | Status | Expected | Actual | Detail |")
            lines.append("|---|---|---|---|---|---|---|")
            for r in run["results"]:
                lines.append(
                    f"| `{r['id']}` | {r['cat']} | {r['kind']} | **{r['status']}** | {r['expected']} | {r['actual']} | {r['detail']} |"
                )
            lines.append("")
        if run["pending"]:
            pending_ids = ", ".join(f"`{p['id']}`" for p in run["pending"])
            lines.append(f"- **Pending / Not Run ({len(run['pending'])})**: {pending_ids}\n")

    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description="Parse ScratchEverywhere Compatibility Suite logs")
    ap.add_argument("logfile", type=pathlib.Path, help="Input engine log path")
    ap.add_argument("--json", type=pathlib.Path, help="Write JSON report")
    ap.add_argument("--markdown", type=pathlib.Path, help="Write Markdown report")
    ap.add_argument("--strict", action="store_true", help="Exit non-zero unless verdict == PASS")
    ap.add_argument("--require-manual", action="store_true", help="Exit non-zero if any manual tests remain PENDING")
    args = ap.parse_args()

    report = parse_log_text(args.logfile.read_text(encoding="utf-8", errors="replace"))
    md = render_markdown(report)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.markdown:
        args.markdown.write_text(md, encoding="utf-8")
    else:
        print(md)

    if args.strict and report["verdict"] != "PASS":
        return 1
    if args.require_manual and report["latest_run"] and not report["latest_run"]["manual_complete"]:
        return 1
    if report["verdict"] == "INVALID":
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
