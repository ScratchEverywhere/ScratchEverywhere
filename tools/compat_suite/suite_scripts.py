#!/usr/bin/env python3
"""Generates the portable 480x360 ScratchEverywhere Compatibility &
Regression Suite (.sb3 & unpacked)."""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
import platform
import zlib
from pathlib import Path

import PIL

SUITE_DIR = Path(__file__).resolve().parent
ROOT = SUITE_DIR.parents[1]
OUT_DIR = ROOT / "build/compat-suite"
sys.path.insert(0, str(SUITE_DIR))

import assets_gen  # noqa: E402
from schema import (  # noqa: E402
    CAPABILITY_CHUNK_SIZE,
    CAPABILITY_KEYS,
    SCHEMA_VERSION,
    TEST_ROSTER,
)
from sb3_builder import (
    write_project_archive,
    write_unpacked_project,
)  # noqa: E402
from sb3_builder import (  # noqa: E402
    ProjectBuilder,
    Stmt,
    angle,
    c_clear_counter,
    c_clone,
    c_delete_clone,
    c_foreach,
    c_forever,
    c_get_counter,
    c_if,
    c_ifelse,
    c_incr_counter,
    c_repeat,
    c_repeat_until,
    c_stop,
    c_wait,
    c_wait_until,
    c_while,
    chg_var,
    dt_speak,
    dt_stop,
    e_broadcast,
    e_broadcast_wait,
    join_many,
    k_pressed,
    l_backdrop,
    l_backdrop_wait,
    l_chg_effect,
    l_chg_size,
    l_clear_effects,
    l_costume,
    l_front_back,
    l_hide,
    l_layers,
    l_next_costume,
    l_say,
    l_say_secs,
    l_set_effect,
    l_set_size,
    l_show,
    l_think,
    l_think_secs,
    list_add,
    list_clear,
    list_contains,
    list_contents,
    list_delete,
    list_insert,
    list_item,
    list_itemnum,
    list_len,
    list_replace,
    m_bounce,
    m_changex,
    m_changey,
    m_glideto,
    m_glide_xy,
    m_goto,
    m_gotoxy,
    m_move,
    m_point_dir,
    m_point_towards,
    m_rot_style,
    m_setx,
    m_sety,
    m_turn_left,
    m_turn_right,
    mu_chg_tempo,
    mu_drum,
    mu_inst,
    mu_note,
    mu_rest,
    mu_set_tempo,
    num,
    op_add,
    op_and,
    op_contains,
    op_div,
    op_eq,
    op_gt,
    op_join,
    op_len,
    op_letter,
    op_lt,
    op_math,
    op_mod,
    op_mul,
    op_not,
    op_or,
    op_rand,
    op_round,
    op_sub,
    p_chg_hue,
    p_chg_param,
    p_chg_size,
    p_chg_shade,
    p_clear,
    p_color,
    p_down,
    p_set_hue,
    p_set_param,
    p_set_shade,
    p_set_size,
    p_stamp,
    p_up,
    r_backdrop,
    r_costume,
    r_dir,
    r_size,
    r_tempo,
    r_vol,
    r_x,
    r_y,
    s_answer,
    s_ask,
    s_chg_fx,
    s_chg_vol,
    s_clear_fx,
    s_color_touch_color,
    s_current,
    s_days2000,
    s_dist,
    s_drag,
    s_loudness,
    s_mousedown,
    s_of,
    s_online,
    s_play,
    s_play_done,
    s_reset_timer,
    s_set_fx,
    s_set_vol,
    s_stop_all,
    s_timer,
    s_touching,
    s_touching_color,
    s_userid,
    s_username,
    se_cap_compiled,
    se_cap_snapshot,
    se_cap_state,
    se_error,
    se_has_cap,
    se_is_compiled,
    se_is_se,
    se_log,
    se_metadata,
    se_platform,
    se_warn,
    set_var,
    text,
    tr_get,
    tr_viewer_lang,
    tts_lang,
    tts_speak,
    tts_voice,
    validate_project,
)

# 41-test roster (29 Automated + 12 Manual; 6 pages x 8 rows on 480x360)

SLOT_BY_ID = {tid: slot for slot, tid, _, _, _ in TEST_ROSTER}
DESC_BY_ID = {tid: desc for _, tid, _, _, desc in TEST_ROSTER}
TOTAL_TESTS = len(TEST_ROSTER)
AUTO_COUNT = sum(1 for _, _, kind, _, _ in TEST_ROSTER if kind == "AUTO")
MAN_COUNT = sum(1 for _, _, kind, _, _ in TEST_ROSTER if kind == "MANUAL")
N_PAGES = (TOTAL_TESTS + 7) // 8

# 2x5 Category Grid on 480x360 stage
CATEGORIES = [
    ("A", "A: Motion & Bounds", "BG_CatA", -114, 88),
    ("B", "B: Looks & Shaders", "BG_CatB", 114, 88),
    ("C", "C: Pen & Color", "BG_CatC", -114, 44),
    ("D", "D: Audio & Speech", "BG_CatD", 114, 44),
    ("E", "E: Control & Clones", "BG_CatE", -114, 0),
    ("F", "F: Vars, Lists & Math", "BG_CatF", 114, 0),
    ("G", "G: Sensing & Input", "BG_CatG", -114, -44),
    ("H", "H: Net & Cloud", "BG_CatH", 114, -44),
    ("I", "I: VM, JIT & Stress", "BG_CatI", -114, -88),
    ("J", "J: Caps & Platform", "BG_CatJ", 114, -88),
]

BANNER_SPECS = [
    (
        "BAN_TITLE",
        "TITLE: [A/Enter] Categories | [X/2] Run All Auto | [Y/3] Summary",
        (22, 42, 34),
        (70, 210, 120),
    ),
    (
        "BAN_MENU",
        (
            "MENU: Select Category | [A/Enter] Open | [X/2] Run All | [Y/3]"
            " Summary"
        ),
        (24, 38, 62),
        (90, 165, 255),
    ),
    (
        "BAN_AUTO_RUN",
        "AUTO RUNNER: Executing capability-aware automated tests...",
        (20, 48, 62),
        (75, 200, 235),
    ),
    (
        "BAN_A_MAN",
        "A-MAN-1: Inspect centered vs off-center pivots & L-R mover",
        (26, 46, 36),
        (75, 205, 120),
    ),
    (
        "BAN_B_MAN",
        "B-MAN-1: SVG/PNG Alpha & Bubbles ([RT/Space] -> B-MAN-2 Effects Lab)",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_0",
        "B-MAN-2 (1/8): Baseline 0 — Clean Grid, Spokes & Rim [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_1",
        "B-MAN-2 (2/8): Whirl +150 — CCW Spiral Twist + Stable Rim [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_2",
        "B-MAN-2 (3/8): Whirl -150 — CW Spiral Twist + Stable Rim [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_3",
        "B-MAN-2 (4/8): Fisheye +150 — Center Bulge, Edge Shrink [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_4",
        "B-MAN-2 (5/8): Fisheye -60 — Center Pinch & Alpha Rim [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_5",
        "B-MAN-2 (6/8): Color +75 & Brightness +25 — Hue + Tint [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_6",
        "B-MAN-2 (7/8): Mosaic +15, Pixelate +24, Ghost +35 [RT=Next]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_B_MAN2_7",
        "B-MAN-2 (8/8): All 7 FX + Dir 125 + Scale 120% Combo [RT=Loop]",
        (48, 28, 62),
        (185, 105, 240),
    ),
    (
        "BAN_C_MAN",
        "C-MAN-1: Inspect pen curves, alpha strips & 1:1 stamp sharpness",
        (20, 48, 48),
        (65, 210, 195),
    ),
    (
        "BAN_D_MAN1",
        (
            "D-MAN-1: Playing WAV/MP3/OGG mix & cutoff ([RT/Space] = Speech"
            " D-MAN-2)"
        ),
        (60, 38, 20),
        (245, 160, 70),
    ),
    (
        "BAN_D_MAN2",
        "D-MAN-2: Running DECtalk / TTS speech mix ([A/X/Y] or click judge)",
        (60, 38, 20),
        (245, 160, 70),
    ),
    (
        "BAN_EF_READY",
        "Category Automated Suite Completed — [A] Re-Run or [Y] Summary",
        (36, 44, 62),
        (120, 180, 250),
    ),
    (
        "BAN_G_MAN1",
        (
            "G-MAN-1: Live inputs + Click/Drag Box ([RT/Space] = Software"
            " Keyboard)"
        ),
        (22, 46, 68),
        (85, 180, 255),
    ),
    (
        "BAN_G_MAN2",
        (
            "G-MAN-2: Press [RT/Space] to step 5 Ask prompts"
            " (ASCII/Num/Punct/UTF8/Cancel)"
        ),
        (22, 46, 68),
        (255, 210, 90),
    ),
    (
        "BAN_H_ONLINE",
        "H-MAN-1: Online! Press [RT/Space] to run Translate + Cloud ping",
        (20, 52, 46),
        (70, 220, 180),
    ),
    (
        "BAN_H_OFFLINE",
        "H-MAN-1: Network unavailable at runtime (SKIP) — press [Y/Back] Menu",
        (64, 48, 20),
        (245, 195, 70),
    ),
    (
        "BAN_I_LIGHT",
        (
            "I-MAN-1 [LIGHT]: Press [RT/Space] run/cycle Light->Med->Heavy"
            " ([0/Back]=Stop)"
        ),
        (58, 24, 44),
        (235, 95, 155),
    ),
    (
        "BAN_I_MEDIUM",
        (
            "I-MAN-1 [MEDIUM]: Mixed clones/motion/supported FX active"
            " ([0/Back]=Stop)"
        ),
        (72, 30, 30),
        (255, 120, 90),
    ),
    (
        "BAN_I_HEAVY",
        (
            "I-MAN-1 [HEAVY]: Heavy workload active! Press [0/Back] to test"
            " safe interrupt"
        ),
        (82, 20, 28),
        (255, 75, 95),
    ),
    (
        "BAN_J_MAN1",
        (
            "J-MAN-1 (1/2): Test PauseMenu open/resume/stop & control restore"
            " ([RT] Next)"
        ),
        (46, 26, 62),
        (185, 110, 245),
    ),
    (
        "BAN_J_MAN2",
        "J-MAN-2 (2/2): Verify Packed .sb3 & Unpacked folder load ([RT] Next)",
        (46, 26, 62),
        (185, 110, 245),
    ),
    (
        "BAN_MAN_NA",
        "Manual test N/A — capability unsupported on this platform/renderer",
        (44, 50, 64),
        (165, 182, 208),
    ),
    (
        "BAN_REC_PASS",
        "Recorded PASS — [RT/Space] Next Subtest | [Back/B] Menu",
        (20, 58, 30),
        (80, 235, 125),
    ),
    (
        "BAN_REC_FAIL",
        "Recorded FAIL — [RT/Space] Next Subtest | [Back/B] Menu",
        (68, 22, 22),
        (255, 95, 95),
    ),
    (
        "BAN_REC_SKIP",
        "Recorded SKIP — [RT/Space] Next Subtest | [Back/B] Menu",
        (66, 48, 18),
        (245, 195, 70),
    ),
    (
        "BAN_SUMMARY",
        (
            "SUMMARY: U/D Row | L/R Page | [A/Enter] Open | [X] Run Auto | [Y]"
            " Dump Log"
        ),
        (20, 44, 34),
        (80, 225, 130),
    ),
]


def nav_any_key(*keys: str):
    acc = k_pressed(keys[0])
    for k in keys[1:]:
        acc = op_or(acc, k_pressed(k))
    return acc


def build_suite(
    autorun_on_start: bool = False,
) -> tuple[dict, dict[str, bytes]]:
    pb = ProjectBuilder()
    pb.extensions = [
        "pen",
        "music",
        "text2speech",
        "nishiowoDectalk",
        "translate",
        "makeymakey",
    ]
    # NOTE: Strictly standard Scratch 480x360 stage coordinates (NO _twconfig_
    # override!).
    pb.monitors = []

    for meta, data in assets_gen.make_backdrops():
        pb.stage.add_costume(meta, data)

    test_sprites = {
        m["name"]: (m, d) for m, d in assets_gen.make_test_png_sprites()
    }
    sounds = assets_gen.make_audio_assets()
    sum_assets = assets_gen.make_summary_assets(TEST_ROSTER)
    led_costumes = assets_gen.make_led_costumes()

    # Global variables (zero on-screen monitors)
    v_mode = pb.stage.add_var("suite_mode", "TITLE")
    v_cat_idx = pb.stage.add_var("menu_idx", 1)
    v_cur_cat = pb.stage.add_var("current_cat", "A")
    v_sum_page = pb.stage.add_var("summary_page", 1)
    v_sum_row = pb.stage.add_var("summary_row", 1)
    v_sum_slot = pb.stage.add_var("summary_slot", 1)
    v_banner_id = pb.stage.add_var("banner_id", "BAN_TITLE")
    v_top_state = pb.stage.add_var("top_state", "TS_READY")
    v_man_overlay = pb.stage.add_var("man_overlay", "NONE")
    v_stress_tier = pb.stage.add_var("stress_tier", "LIGHT")
    v_b_pass_done = pb.stage.add_var("g_b_pass_done", 0)
    v_run_seq = pb.stage.add_var("run_seq", 0)
    v_run_id = pb.stage.add_var("run_id", "compat-0")

    v_ap = pb.stage.add_var("auto_pass", 0)
    v_af = pb.stage.add_var("auto_fail", 0)
    v_as = pb.stage.add_var("auto_skip", 0)
    v_ana = pb.stage.add_var("auto_na", 0)
    v_mp = pb.stage.add_var("man_pass", 0)
    v_mf = pb.stage.add_var("man_fail", 0)
    v_ms = pb.stage.add_var("man_skip", 0)
    v_mna = pb.stage.add_var("man_na", 0)

    v_busy = pb.stage.add_var("test_busy", 0)
    v_abort = pb.stage.add_var("abort_flag", 0)
    v_kb_step = pb.stage.add_var("kb_step", 0)
    v_fx_mode = pb.stage.add_var("fx_lab_mode", 0)
    v_man_active_slot = pb.stage.add_var("man_slot", SLOT_BY_ID["A-MAN-1"])
    v_auto_autorun_flag = pb.stage.add_var(
        "autorun_smoke", 1 if autorun_on_start else 0
    )

    v_global_x = pb.stage.add_var("g_test_val", 0)
    v_sync_a = pb.stage.add_var("g_sync_a", 0)
    v_sync_b = pb.stage.add_var("g_sync_b", 0)
    v_hat_bd_hits = pb.stage.add_var("g_bd_hat_hits", 0)
    v_click_hits = pb.stage.add_var("g_click_hits", 0)
    v_clone_done = pb.stage.add_var("g_clone_done", 0)
    v_clone_sum = pb.stage.add_var("g_clone_sum", 0)
    v_tmp_i = pb.stage.add_var("g_tmp_i", 0)
    v_tmp_acc = pb.stage.add_var("g_tmp_acc", 0)
    v_tmp_flag = pb.stage.add_var("g_tmp_flag", 0)
    v_cloud_ping = pb.stage.add_var("\u2601 compat_ping", 0, cloud=True)

    # Internal lists (never displayed as monitors)
    l_status_codes = pb.stage.add_list(
        "Test_Codes", ["NONE" for _ in TEST_ROSTER]
    )
    l_expected = pb.stage.add_list(
        "Test_Expected", [desc for _, _, _, _, desc in TEST_ROSTER]
    )
    l_actual = pb.stage.add_list("Test_Actual", ["" for _ in TEST_ROSTER])
    l_detail = pb.stage.add_list("Test_Detail", ["" for _ in TEST_ROSTER])
    l_work = pb.stage.add_list("Work_List", [])
    l_clones = pb.stage.add_list("Clone_Trace", [])

    # Broadcasts
    bc_reset_all = pb.add_broadcast("compat_reset_all")
    bc_refresh_ui = pb.add_broadcast("compat_refresh_ui")
    bc_refresh_summary = pb.add_broadcast("compat_refresh_summary")
    bc_open_cat = pb.add_broadcast("compat_open_cat")
    bc_run_all_auto = pb.add_broadcast("compat_run_all_auto")
    bc_run_cat_auto = pb.add_broadcast("compat_run_cat_auto")
    bc_run_cat_man = pb.add_broadcast("compat_run_cat_man")
    bc_man_next = pb.add_broadcast("compat_man_next")
    bc_stress_step = pb.add_broadcast("compat_stress_step")
    bc_dump_summary_log = pb.add_broadcast("compat_dump_summary")

    bc_sync_wait = pb.add_broadcast("test_sync_wait")
    bc_stop_other_test = pb.add_broadcast("test_stop_other")
    bc_clone_spawn = pb.add_broadcast("test_clone_spawn")
    bc_prep_G1 = pb.add_broadcast("prep_G1")
    bc_run_G1 = pb.add_broadcast("exec_G1")
    bc_open_cat_G_live = pb.add_broadcast("open_cat_G_live")
    bc_stop_B1_man = pb.add_broadcast("stop_B1_man")
    bc_run_B_man2 = pb.add_broadcast("exec_B_man2")
    fx_bcs = {
        f"B-AUTO-{n}": pb.add_broadcast(f"exec_B{n}") for n in range(3, 11)
    }

    pb.stage.add_hat(
        "event_whenbackdropswitchesto",
        fields={"BACKDROP": ["BG_CatB", None]},
        body=[
            chg_var(v_hat_bd_hits, num(1)),
        ],
        x=20,
        y=20,
    )

    # Reusable test actors positioned cleanly inside 480x360 stage
    def make_actor(
        name: str, costume_names: list[str], layer: int
    ) -> TargetBuilder:
        sp = pb.add_sprite(name, layer_order=layer)
        sp.visible = False
        for cn in costume_names:
            sp.add_costume(*test_sprites[cn])
        sp.add_hat(
            "event_whenbroadcastreceived",
            fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
            body=[
                c_stop("other scripts in sprite"),
                c_if(
                    se_has_cap(text("gfx.speech_bubbles")),
                    [l_say(text("")), l_think(text(""))],
                ),
                l_clear_effects(),
                l_set_size(num(100)),
                m_rot_style("all around"),
                m_point_dir(angle(90)),
                l_hide(),
            ],
            x=20,
            y=20,
        )
        return sp

    spr_hero = make_actor(
        "MotionHero", ["SVG_ArrowCentered", "SVG_PivotOffcenter"], 10
    )
    spr_target = make_actor(
        "MotionTarget", ["SVG_PivotOffcenter", "PNG_SolidRed"], 11
    )
    v_target_loop = spr_target.add_var("t_loop_ticks", 0)
    v_target_local = spr_target.add_var("t_local_const", 42)
    spr_lf = make_actor("LayerFront", ["PNG_SolidRed"], 12)
    spr_lb = make_actor("LayerBack", ["PNG_GreenPatch"], 9)
    spr_svg = make_actor(
        "EffectsSVG", ["SVG_EffectWheel", "SVG_ArrowCentered"], 13
    )
    spr_png = make_actor(
        "EffectsPNG", ["PNG_AlphaCal", "PNG_SolidRed", "PNG_GreenPatch"], 14
    )
    spr_fx = make_actor(
        "EffectsTarget",
        [
            "PNG_FxQuad",
            "PNG_FxSplitBand",
            "PNG_FxRadial",
            "PNG_SolidRed",
            "PNG_SolidGray",
            "PNG_SolidBlue",
            "PNG_FxProbe",
            "SVG_FxRefGrid",
        ],
        19,
    )

    spr_pen = pb.add_sprite("PenActor", layer_order=15)
    spr_pen.visible = False
    for cn in ["PNG_GreenPatch", "PNG_AlphaCal", "PNG_SolidRed"]:
        spr_pen.add_costume(*test_sprites[cn])
    spr_pen.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
        body=[
            c_stop("other scripts in sprite"),
            c_if(se_has_cap(text("pen.draw")), [p_up(), p_clear()]),
            l_hide(),
        ],
        x=20,
        y=20,
    )

    spr_sound = pb.add_sprite("SoundActor", layer_order=16)
    spr_sound.visible = False
    spr_sound.add_costume(*test_sprites["PNG_GreenPatch"])
    for smeta, sdata in sounds:
        spr_sound.add_sound(smeta, sdata)
    spr_sound.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
        body=[
            c_stop("other scripts in sprite"),
            s_stop_all(),
            c_if(
                se_has_cap(text("audio.output")),
                [s_clear_fx(), s_set_vol(num(100))],
            ),
            c_if(se_has_cap(text("audio.dectalk")), [dt_stop()]),
            l_hide(),
        ],
        x=20,
        y=20,
    )

    spr_sync = pb.add_sprite("SyncListener", layer_order=17)
    spr_sync.visible = False
    spr_sync.add_costume(*test_sprites["PNG_GreenPatch"])
    spr_sync.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_sync_wait.name, bc_sync_wait.id]},
        body=[
            c_wait(num(0.06)),
            set_var(v_sync_b, num(1)),
        ],
        x=20,
        y=20,
    )

    spr_click = pb.add_sprite("DragClickBox", layer_order=22)
    spr_click.visible = False
    spr_click.add_costume(*test_sprites["SVG_DragClickBox"])
    spr_click.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
        body=[
            s_drag("not draggable"),
            l_hide(),
        ],
        x=20,
        y=20,
    )
    spr_click.add_hat(
        "event_whenthisspriteclicked",
        body=[
            chg_var(v_click_hits, num(1)),
            se_log(
                op_join(text("[INPUT] Pointer/Click box hit #"), v_click_hits)
            ),
        ],
        x=20,
        y=160,
    )

    spr_clone = pb.add_sprite("CloneWorker", layer_order=18)
    spr_clone.visible = False
    spr_clone.add_costume(*test_sprites["SVG_ArrowCentered"])
    v_clone_local = spr_clone.add_var("c_local_id", 0)
    v_clone_is = spr_clone.add_var("c_is_clone", 0)

    spr_target.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [
                bc_stop_other_test.name,
                bc_stop_other_test.id,
            ]
        },
        body=[
            set_var(v_target_loop, num(0)),
            c_forever([chg_var(v_target_loop, num(1)), c_wait(num(0.02))]),
        ],
        x=20,
        y=380,
    )

    spr_clone.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
        body=[
            c_if(op_eq(v_clone_is, num(1)), [c_delete_clone()]),
            set_var(v_clone_local, num(0)),
            l_clear_effects(),
            l_hide(),
        ],
        x=20,
        y=20,
    )
    spr_clone.add_hat(
        "control_start_as_clone",
        body=[
            set_var(v_clone_is, num(1)),
            c_ifelse(
                op_eq(v_mode, text("CATEGORY")),
                [
                    l_show(),
                    l_costume("SVG_ArrowCentered"),
                    m_gotoxy(
                        op_rand(num(-180), num(180)),
                        op_rand(num(-80), num(90)),
                    ),
                    c_repeat_until(
                        op_eq(v_abort, num(1)),
                        [
                            m_turn_right(num(12)),
                            c_if(
                                se_has_cap(text("gfx.effect.color")),
                                [l_chg_effect("COLOR", num(8))],
                            ),
                            c_wait(num(0.03)),
                        ],
                    ),
                    c_delete_clone(),
                ],
                [
                    chg_var(v_clone_local, num(10)),
                    chg_var(v_clone_sum, v_clone_local),
                    list_add(l_clones, v_clone_local),
                    chg_var(v_clone_done, num(1)),
                    c_delete_clone(),
                ],
            ),
        ],
        x=20,
        y=320,
    )

    spr_clone.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_clone_spawn.name, bc_clone_spawn.id]},
        body=[
            set_var(v_clone_is, num(0)),
            set_var(v_clone_done, num(0)),
            set_var(v_clone_sum, num(0)),
            list_clear(l_clones),
            set_var(v_clone_local, num(1)),
            c_repeat(
                num(5),
                [
                    c_clone("_myself_"),
                    chg_var(v_clone_local, num(1)),
                ],
            ),
        ],
        x=320,
        y=20,
    )

    # Live input LEDs on Cat G (Controller + Keyboard + Pointer)
    led_key_map = [
        ("A", "a"),
        ("B", "b"),
        ("X", "x"),
        ("Y", "y"),
        ("LB", "l"),
        ("RB", "r"),
        ("ANY", "any"),
        ("UP", "up arrow"),
        ("DN", "down arrow"),
        ("LT", "left arrow"),
        ("RT", "right arrow"),
        ("SPC", "space"),
        ("ENT", "enter"),
        ("PTR", "__mouse__"),
    ]
    for (lx, ly, lbl), (_, keyname) in zip(assets_gen.CAT_G_LEDS, led_key_map):
        sp_led = pb.add_sprite(f"InputLED_{lbl}", layer_order=26)
        sp_led.x = lx
        sp_led.y = ly
        sp_led.visible = False
        for m, d in led_costumes:
            sp_led.add_costume(m, d)
        sp_led.add_hat(
            "event_whenbroadcastreceived",
            fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
            body=[l_hide()],
            x=20,
            y=20,
        )
        cond_expr = (
            s_mousedown() if keyname == "__mouse__" else k_pressed(keyname)
        )
        sp_led.add_hat(
            "event_whenbroadcastreceived",
            fields={
                "BROADCAST_OPTION": [
                    bc_open_cat_G_live.name,
                    bc_open_cat_G_live.id,
                ]
            },
            body=[
                l_show(),
                m_gotoxy(num(lx), num(ly)),
                c_repeat_until(
                    op_eq(v_abort, num(1)),
                    [
                        c_ifelse(
                            cond_expr,
                            [l_costume("LED_On")],
                            [l_costume("LED_Off")],
                        ),
                        c_wait(num(0.03)),
                    ],
                ),
                l_hide(),
            ],
            x=20,
            y=140,
        )

    # Banner, TopRightState & ManualOverlay
    spr_banner = pb.add_sprite("StatusBanner", layer_order=35)
    spr_banner.x = 0
    spr_banner.y = -122
    spr_banner.visible = True
    for bname, btext, bbg, bborder in BANNER_SPECS:
        spr_banner.add_costume(
            *assets_gen.make_banner_png(bname, btext, bg=bbg, border=bborder)
        )
    spr_banner.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=[
            l_show(),
            m_gotoxy(num(0), num(-122)),
            l_costume(v_banner_id),
        ],
        x=20,
        y=20,
    )

    spr_top_state = pb.add_sprite("TopRightState", layer_order=38)
    spr_top_state.x = 188
    spr_top_state.y = 158
    spr_top_state.visible = True
    for m, d in assets_gen.make_top_state_badges():
        spr_top_state.add_costume(m, d)
    spr_top_state.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=[
            l_show(),
            m_gotoxy(num(188), num(158)),
            l_costume(v_top_state),
        ],
        x=20,
        y=20,
    )

    spr_man_overlay = pb.add_sprite("ManualOverlay", layer_order=39)
    spr_man_overlay.x = 0
    spr_man_overlay.y = 12
    spr_man_overlay.visible = False
    for m, d in assets_gen.make_manual_overlays():
        spr_man_overlay.add_costume(m, d)
    spr_man_overlay.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_reset_all.name, bc_reset_all.id]},
        body=[
            set_var(v_man_overlay, text("NONE")),
            l_hide(),
        ],
        x=20,
        y=20,
    )
    spr_man_overlay.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=[
            c_ifelse(
                op_and(
                    op_eq(v_mode, text("CATEGORY")),
                    op_not(op_eq(v_man_overlay, text("NONE"))),
                ),
                [
                    m_gotoxy(num(0), num(12)),
                    l_costume(v_man_overlay),
                    l_show(),
                ],
                [l_hide()],
            ),
        ],
        x=20,
        y=180,
    )

    # Interactive Clickable Buttons across Title / Menu / Category / Summary
    # (Mouse, Touch & Controller friendly)
    def make_ui_btn(
        sp_name: str,
        costume_name: str,
        label: str,
        x: int,
        y: int,
        w: int,
        h: int,
        bg,
        show_cond,
        click_body: list[Stmt],
        layer=20,
        font_size=11,
    ):
        sp = pb.add_sprite(sp_name, layer_order=layer)
        sp.x = x
        sp.y = y
        sp.visible = False
        sp.add_costume(
            *assets_gen.make_button_png(
                costume_name, label, w, h, bg=bg, font_size=font_size
            )
        )
        sp.add_hat(
            "event_whenbroadcastreceived",
            fields={
                "BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]
            },
            body=[
                c_ifelse(
                    show_cond, [l_show(), m_gotoxy(num(x), num(y))], [l_hide()]
                ),
            ],
            x=20,
            y=20,
        )
        sp.add_hat("event_whenthisspriteclicked", body=click_body, x=20, y=180)
        return sp

    make_ui_btn(
        "Btn_Title_Menu",
        "btn_title_menu",
        "Categories [A/Enter]",
        -112,
        -52,
        200,
        38,
        (16, 124, 16),
        op_eq(v_mode, text("TITLE")),
        [
            set_var(v_mode, text("MENU")),
            l_backdrop("BG_Menu"),
            set_var(v_banner_id, text("BAN_MENU")),
            set_var(v_top_state, text("TS_READY")),
            set_var(v_man_overlay, text("NONE")),
            e_broadcast(bc_refresh_ui),
        ],
        font_size=13,
    )
    make_ui_btn(
        "Btn_Title_RunAll",
        "btn_title_run",
        "Run All Auto [X/2]",
        112,
        -52,
        200,
        38,
        (0, 120, 212),
        op_eq(v_mode, text("TITLE")),
        [e_broadcast(bc_run_all_auto)],
        font_size=13,
    )

    for idx, (cid, cname, _, cx, cy) in enumerate(CATEGORIES, start=1):
        make_ui_btn(
            f"CatBtn_{cid}",
            f"btn_cat_{cid}",
            cname,
            cx,
            cy,
            208,
            36,
            (38, 52, 74),
            op_eq(v_mode, text("MENU")),
            [
                set_var(v_cat_idx, num(idx)),
                set_var(v_cur_cat, text(cid)),
                e_broadcast(bc_open_cat),
            ],
            layer=21,
            font_size=11,
        )

    spr_cursor = pb.add_sprite("MenuCursor", layer_order=25)
    spr_cursor.x = -114
    spr_cursor.y = 88
    spr_cursor.visible = False
    spr_cursor.add_costume(*assets_gen.make_cursor_png("menu_cursor", 214, 40))
    cur_pos_stmts: list[Stmt] = []
    for idx, (_, _, _, cx, cy) in enumerate(CATEGORIES, start=1):
        cur_pos_stmts.append(
            c_if(op_eq(v_cat_idx, num(idx)), [m_gotoxy(num(cx), num(cy))])
        )
    spr_cursor.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=[
            c_ifelse(
                op_eq(v_mode, text("MENU")),
                [l_show()] + cur_pos_stmts,
                [l_hide()],
            ),
        ],
        x=20,
        y=20,
    )

    # Category action buttons (bottom toolbar on CATEGORY)
    is_cat_man = op_and(
        op_eq(v_mode, text("CATEGORY")),
        op_not(
            op_or(op_eq(v_cur_cat, text("E")), op_eq(v_cur_cat, text("F")))
        ),
    )
    is_cat_ef = op_and(
        op_eq(v_mode, text("CATEGORY")),
        op_or(op_eq(v_cur_cat, text("E")), op_eq(v_cur_cat, text("F"))),
    )
    make_ui_btn(
        "Btn_Pass",
        "btn_pass",
        "PASS [A]",
        -178,
        -94,
        82,
        24,
        (28, 128, 52),
        is_cat_man,
        [e_broadcast(bc_run_cat_auto)],
        font_size=10,
    )
    make_ui_btn(
        "Btn_Fail",
        "btn_fail",
        "FAIL [X]",
        -90,
        -94,
        82,
        24,
        (165, 38, 38),
        is_cat_man,
        [e_broadcast(bc_run_cat_man)],
        font_size=10,
    )
    make_ui_btn(
        "Btn_Skip",
        "btn_skip",
        "SKIP [Y]",
        -2,
        -94,
        82,
        24,
        (150, 102, 24),
        is_cat_man,
        [e_broadcast(bc_dump_summary_log)],
        font_size=10,
    )  # Wired cleanly in nav handler or dedicated manual skip below!
    make_ui_btn(
        "Btn_Next",
        "btn_next",
        "Action [RT]",
        92,
        -94,
        92,
        24,
        (36, 95, 165),
        is_cat_man,
        [e_broadcast(bc_man_next)],
        font_size=10,
    )
    make_ui_btn(
        "Btn_MenuCat",
        "btn_menucat",
        "Menu [B]",
        186,
        -94,
        82,
        24,
        (74, 46, 108),
        op_eq(v_mode, text("CATEGORY")),
        [
            set_var(v_abort, num(1)),
            set_var(v_mode, text("MENU")),
            l_backdrop("BG_Menu"),
            set_var(v_banner_id, text("BAN_MENU")),
            set_var(v_top_state, text("TS_READY")),
            set_var(v_man_overlay, text("NONE")),
            e_broadcast_wait(bc_reset_all),
            e_broadcast(bc_refresh_ui),
        ],
        font_size=10,
    )
    make_ui_btn(
        "Btn_RerunEF",
        "btn_rerunef",
        "Re-Run [A]",
        -80,
        -94,
        120,
        24,
        (26, 118, 175),
        is_cat_ef,
        [e_broadcast(bc_run_cat_auto)],
        font_size=10,
    )
    make_ui_btn(
        "Btn_SumEF",
        "btn_sumef",
        "Summary [Y]",
        60,
        -94,
        120,
        24,
        (36, 130, 72),
        is_cat_ef,
        [
            set_var(v_mode, text("SUMMARY")),
            l_backdrop("BG_Summary"),
            set_var(v_banner_id, text("BAN_SUMMARY")),
            e_broadcast_wait(bc_reset_all),
            e_broadcast(bc_refresh_summary),
        ],
        font_size=10,
    )

    # Fix Btn_Skip click to call bc_skip_man instead of dump log!
    bc_skip_man = pb.add_broadcast("compat_skip_man")
    # Update Btn_Skip click script directly in its blocks later or build
    # cleanly with bc_skip_man!
    sp_skip = next(t for t in pb.targets if t.name == "Btn_Skip")
    sp_skip.blocks.clear()
    sp_skip.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=[
            c_ifelse(
                is_cat_man, [l_show(), m_gotoxy(num(-2), num(-94))], [l_hide()]
            ),
        ],
        x=20,
        y=20,
    )
    sp_skip.add_hat(
        "event_whenthisspriteclicked",
        body=[e_broadcast(bc_skip_man)],
        x=20,
        y=180,
    )

    # Summary clickable page/dump/menu buttons so Mouse/Touch can navigate
    # Summary too!
    is_sum = op_eq(v_mode, text("SUMMARY"))
    last_page_rows = TOTAL_TESTS - (N_PAGES - 1) * 8
    max_row_on_page = op_add(
        op_mul(op_eq(v_sum_page, num(N_PAGES)), num(last_page_rows)),
        op_mul(op_not(op_eq(v_sum_page, num(N_PAGES))), num(8)),
    )
    clamp_sum_row = c_if(
        op_gt(v_sum_row, max_row_on_page),
        [set_var(v_sum_row, max_row_on_page)],
    )
    make_ui_btn(
        "Btn_SumPrev",
        "btn_sprev",
        "< Pg",
        122,
        -124,
        48,
        18,
        (40, 62, 92),
        is_sum,
        [
            c_ifelse(
                op_gt(v_sum_page, num(1)),
                [chg_var(v_sum_page, num(-1))],
                [set_var(v_sum_page, num(N_PAGES))],
            ),
            clamp_sum_row,
            e_broadcast(bc_refresh_summary),
        ],
        font_size=9,
    )
    make_ui_btn(
        "Btn_SumNext",
        "btn_snext",
        "Pg >",
        174,
        -124,
        48,
        18,
        (40, 62, 92),
        is_sum,
        [
            set_var(
                v_sum_page, op_add(op_mod(v_sum_page, num(N_PAGES)), num(1))
            ),
            clamp_sum_row,
            e_broadcast(bc_refresh_summary),
        ],
        font_size=9,
    )
    make_ui_btn(
        "Btn_SumMenu",
        "btn_smenu",
        "Menu",
        -176,
        -124,
        58,
        18,
        (74, 46, 108),
        is_sum,
        [
            set_var(v_mode, text("MENU")),
            l_backdrop("BG_Menu"),
            set_var(v_banner_id, text("BAN_MENU")),
            set_var(v_top_state, text("TS_READY")),
            set_var(v_man_overlay, text("NONE")),
            e_broadcast(bc_refresh_ui),
        ],
        font_size=9,
    )

    # ------------------------------------------------------------------
    # Rendered Summary Table: 8 Rows x N_PAGES Pages (480x360) + 16 Digit
    # Counters
    # ------------------------------------------------------------------
    ROW_YS = [94, 70, 46, 22, -2, -26, -50, -74]
    spr_sum_cur = pb.add_sprite("SumRowCursor", layer_order=24)
    spr_sum_cur.visible = False
    spr_sum_cur.add_costume(
        *assets_gen.make_cursor_png("sum_row_cur", 444, 24)
    )
    sum_cur_pos: list[Stmt] = []
    for r_i, ry in enumerate(ROW_YS, start=1):
        sum_cur_pos.append(
            c_if(op_eq(v_sum_row, num(r_i)), [m_gotoxy(num(0), num(ry))])
        )

    refresh_sum_body = [
        c_ifelse(
            op_eq(v_mode, text("SUMMARY")),
            [l_show()] + sum_cur_pos,
            [l_hide()],
        )
    ]
    spr_sum_cur.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=refresh_sum_body,
        x=20,
        y=20,
    )
    spr_sum_cur.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [
                bc_refresh_summary.name,
                bc_refresh_summary.id,
            ]
        },
        body=[
            c_ifelse(
                op_eq(v_mode, text("SUMMARY")),
                [l_show()] + sum_cur_pos,
                [l_hide()],
            )
        ],
        x=20,
        y=220,
    )

    spr_sum_page = pb.add_sprite("SumPageBadge", layer_order=32)
    spr_sum_page.visible = False
    for m, d in sum_assets["pages"]:
        spr_sum_page.add_costume(m, d)
    page_body = [
        c_ifelse(
            op_eq(v_mode, text("SUMMARY")),
            [
                l_show(),
                m_gotoxy(num(68), num(-124)),
                l_costume(op_join(text("Page_"), v_sum_page)),
            ],
            [l_hide()],
        )
    ]
    spr_sum_page.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]},
        body=page_body,
        x=20,
        y=20,
    )
    spr_sum_page.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [
                bc_refresh_summary.name,
                bc_refresh_summary.id,
            ]
        },
        body=[
            c_ifelse(
                op_eq(v_mode, text("SUMMARY")),
                [
                    l_show(),
                    m_gotoxy(num(68), num(-124)),
                    l_costume(op_join(text("Page_"), v_sum_page)),
                ],
                [l_hide()],
            )
        ],
        x=20,
        y=180,
    )

    for r_i, ry in enumerate(ROW_YS, start=1):
        sp_row = pb.add_sprite(f"SumRow_{r_i}", layer_order=22)
        sp_row.x = -36
        sp_row.y = ry
        sp_row.visible = False
        for m, d in sum_assets["rows"]:
            sp_row.add_costume(m, d)

        sp_badge = pb.add_sprite(f"SumBadge_{r_i}", layer_order=23)
        sp_badge.x = 186
        sp_badge.y = ry
        sp_badge.visible = False
        for m, d in sum_assets["badges"]:
            sp_badge.add_costume(m, d)

        slot_expr = op_add(
            op_mul(op_sub(v_sum_page, num(1)), num(8)), num(r_i)
        )
        slot_vis = op_and(
            op_eq(v_mode, text("SUMMARY")),
            op_not(op_gt(slot_expr, num(TOTAL_TESTS))),
        )
        for sp_obj, cx_pos, cos_expr in [
            (sp_row, -36, op_join(text("Row_"), slot_expr)),
            (
                sp_badge,
                186,
                op_join(text("Badge_"), list_item(l_status_codes, slot_expr)),
            ),
        ]:
            b1 = [
                c_ifelse(
                    slot_vis,
                    [
                        m_gotoxy(num(cx_pos), num(ry)),
                        l_costume(cos_expr),
                        l_show(),
                    ],
                    [l_hide()],
                )
            ]
            sp_obj.add_hat(
                "event_whenbroadcastreceived",
                fields={
                    "BROADCAST_OPTION": [bc_refresh_ui.name, bc_refresh_ui.id]
                },
                body=b1,
                x=20,
                y=20,
            )
            b2 = [
                c_ifelse(
                    slot_vis,
                    [
                        m_gotoxy(num(cx_pos), num(ry)),
                        l_costume(cos_expr),
                        l_show(),
                    ],
                    [l_hide()],
                )
            ]
            sp_obj.add_hat(
                "event_whenbroadcastreceived",
                fields={
                    "BROADCAST_OPTION": [
                        bc_refresh_summary.name,
                        bc_refresh_summary.id,
                    ]
                },
                body=b2,
                x=20,
                y=180,
            )

    counter_specs = [
        ("AP", v_ap, -164, 124),
        ("AF", v_af, -120, 124),
        ("AS", v_as, -76, 124),
        ("ANA", v_ana, -24, 124),
        ("MP", v_mp, 88, 124),
        ("MF", v_mf, 132, 124),
        ("MS", v_ms, 176, 124),
        ("MNA", v_mna, 218, 124),
    ]
    for cname, cvar, cx, cy in counter_specs:
        for place, dx in [("T", -7), ("O", 7)]:
            sp_d = pb.add_sprite(f"Cnt_{cname}_{place}", layer_order=30)
            sp_d.x = cx + dx
            sp_d.y = cy
            sp_d.visible = False
            for m, d in sum_assets["digits"]:
                sp_d.add_costume(m, d)
            digit_val = (
                op_math("floor", op_div(cvar, num(10)))
                if place == "T"
                else op_mod(cvar, num(10))
            )
            for idx_b, bc_obj in enumerate(
                [bc_refresh_ui, bc_refresh_summary]
            ):
                sp_d.add_hat(
                    "event_whenbroadcastreceived",
                    fields={"BROADCAST_OPTION": [bc_obj.name, bc_obj.id]},
                    body=[
                        c_ifelse(
                            op_eq(v_mode, text("SUMMARY")),
                            [
                                m_gotoxy(num(cx + dx), num(cy)),
                                l_costume(op_join(text("D_"), digit_val)),
                                l_show(),
                            ],
                            [l_hide()],
                        )
                    ],
                    x=20,
                    y=20 + idx_b * 160,
                )

    # ------------------------------------------------------------------
    # Suite Controller Sprite
    # ------------------------------------------------------------------
    ctrl = pb.add_sprite("SuiteController", layer_order=1)
    ctrl.visible = False
    ctrl.add_costume(*test_sprites["PNG_GreenPatch"])

    ctrl.define_proc(
        "RecomputeCounts",
        [],
        [],
        warp=True,
        body=[
            set_var(v_ap, num(0)),
            set_var(v_af, num(0)),
            set_var(v_as, num(0)),
            set_var(v_ana, num(0)),
            set_var(v_mp, num(0)),
            set_var(v_mf, num(0)),
            set_var(v_ms, num(0)),
            set_var(v_mna, num(0)),
            set_var(v_tmp_i, num(1)),
            c_repeat(
                num(AUTO_COUNT),
                [
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("PASS")
                        ),
                        [chg_var(v_ap, num(1))],
                    ),
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("FAIL")
                        ),
                        [chg_var(v_af, num(1))],
                    ),
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("SKIP")
                        ),
                        [chg_var(v_as, num(1))],
                    ),
                    c_if(
                        op_eq(list_item(l_status_codes, v_tmp_i), text("NA")),
                        [chg_var(v_ana, num(1))],
                    ),
                    chg_var(v_tmp_i, num(1)),
                ],
            ),
            c_repeat(
                num(MAN_COUNT),
                [
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("PASS")
                        ),
                        [chg_var(v_mp, num(1))],
                    ),
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("FAIL")
                        ),
                        [chg_var(v_mf, num(1))],
                    ),
                    c_if(
                        op_eq(
                            list_item(l_status_codes, v_tmp_i), text("SKIP")
                        ),
                        [chg_var(v_ms, num(1))],
                    ),
                    c_if(
                        op_eq(list_item(l_status_codes, v_tmp_i), text("NA")),
                        [chg_var(v_mna, num(1))],
                    ),
                    chg_var(v_tmp_i, num(1)),
                ],
            ),
        ],
        x=20,
        y=20,
    )

    ctrl.define_proc(
        "RecordResult",
        ["slot", "tid", "status", "expected", "actual", "detail"],
        ["1", "X", "PASS", "", "", ""],
        warp=True,
        body=[
            list_replace(l_status_codes, ctrl.arg("slot"), ctrl.arg("status")),
            list_replace(l_expected, ctrl.arg("slot"), ctrl.arg("expected")),
            list_replace(l_actual, ctrl.arg("slot"), ctrl.arg("actual")),
            list_replace(l_detail, ctrl.arg("slot"), ctrl.arg("detail")),
            ctrl.call_proc("RecomputeCounts", []),
        ],
        x=20,
        y=300,
    )

    v_fact_res = ctrl.add_var("fact_res", 1)
    ctrl.declare_proc("CalcFactorial", ["n"], ["1"], warp=False)
    ctrl.define_proc(
        "CalcFactorial",
        ["n"],
        ["1"],
        warp=False,
        body=[
            c_ifelse(
                op_lt(ctrl.arg("n"), num(2)),
                [set_var(v_fact_res, num(1))],
                [
                    ctrl.call_proc(
                        "CalcFactorial", [op_sub(ctrl.arg("n"), num(1))]
                    ),
                    set_var(v_fact_res, op_mul(v_fact_res, ctrl.arg("n"))),
                ],
            ),
        ],
        x=20,
        y=620,
    )

    v_chk_ok = ctrl.add_var("chk_ok", 1)
    v_chk_exp = ctrl.add_var("chk_exp", "")
    v_chk_act = ctrl.add_var("chk_act", "")
    v_chk_err = ctrl.add_var("chk_err", "")

    def chk_reset(exp_desc: str = "checks pass"):
        return [
            set_var(v_chk_ok, num(1)),
            set_var(v_chk_exp, text(exp_desc)),
            set_var(v_chk_act, text("ok")),
            set_var(v_chk_err, text("all ok")),
        ]

    def chk_true(cond, err_label: str):
        return c_if(
            op_not(cond),
            [
                set_var(v_chk_ok, num(0)),
                set_var(v_chk_act, text("false")),
                set_var(v_chk_err, text(err_label)),
            ],
        )

    def chk_near(actual_expr, expected_expr, tol: float, err_label: str):
        return c_if(
            op_gt(
                op_math("abs", op_sub(actual_expr, expected_expr)), num(tol)
            ),
            [
                set_var(v_chk_ok, num(0)),
                set_var(v_chk_act, actual_expr),
                set_var(
                    v_chk_err,
                    join_many(text(err_label), text(" got="), actual_expr),
                ),
            ],
        )

    def finalize_auto(slot: int, tid: str):
        return c_ifelse(
            op_eq(v_chk_ok, num(1)),
            [
                ctrl.call_proc(
                    "RecordResult",
                    [
                        num(slot),
                        text(tid),
                        text("PASS"),
                        v_chk_exp,
                        v_chk_act,
                        v_chk_err,
                    ],
                )
            ],
            [
                ctrl.call_proc(
                    "RecordResult",
                    [
                        num(slot),
                        text(tid),
                        text("FAIL"),
                        v_chk_exp,
                        v_chk_act,
                        v_chk_err,
                    ],
                )
            ],
        )

    def gated_auto(
        cap_key: str,
        slot: int,
        tid: str,
        exp_desc: str,
        test_stmts: list[Stmt],
    ):
        # Strict contract: available -> run; unsupported -> NA;
        # compiled_unavailable -> SKIP; empty/unknown/malformed -> FAIL.
        v_cs = se_cap_state(text(cap_key))
        return [
            c_ifelse(
                op_eq(v_cs, text("available")),
                test_stmts,
                [
                    c_ifelse(
                        op_eq(v_cs, text("unsupported")),
                        [
                            ctrl.call_proc(
                                "RecordResult",
                                [
                                    num(slot),
                                    text(tid),
                                    text("NA"),
                                    text(exp_desc),
                                    text("unsupported"),
                                    text(
                                        f"{cap_key} unsupported by"
                                        " build/backend"
                                    ),
                                ],
                            )
                        ],
                        [
                            c_ifelse(
                                op_eq(v_cs, text("compiled_unavailable")),
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("SKIP"),
                                            text(exp_desc),
                                            text("compiled_unavailable"),
                                            text(
                                                f"{cap_key} unavailable at"
                                                " runtime"
                                            ),
                                        ],
                                    )
                                ],
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("FAIL"),
                                            text(exp_desc),
                                            v_cs,
                                            text(
                                                "invalid or missing"
                                                " capability state for"
                                                f" {cap_key}"
                                            ),
                                        ],
                                    )
                                ],
                            )
                        ],
                    )
                ],
            )
        ]

    v_actor_done = pb.stage.add_var("g_actor_done", 0)
    v_actor_val1 = pb.stage.add_var("g_actor_val1", 0)
    v_actor_val2 = pb.stage.add_var("g_actor_val2", 0)
    v_actor_val3 = pb.stage.add_var("g_actor_val3", 0)
    v_actor_str1 = pb.stage.add_var("g_actor_str1", "")
    v_actor_str2 = pb.stage.add_var("g_actor_str2", "")
    v_fx_ok = pb.stage.add_var("g_fx_ok", 1)
    v_fx_err = pb.stage.add_var("g_fx_err", "all ok")

    def _any_cap_state(cap_keys: list[str], state_name: str):
        expr = op_eq(se_cap_state(text(cap_keys[0])), text(state_name))
        for k in cap_keys[1:]:
            expr = op_or(expr, op_eq(se_cap_state(text(k)), text(state_name)))
        return expr

    def _all_cap_state(cap_keys: list[str], state_name: str):
        expr = op_eq(se_cap_state(text(cap_keys[0])), text(state_name))
        for k in cap_keys[1:]:
            expr = op_and(expr, op_eq(se_cap_state(text(k)), text(state_name)))
        return expr

    def _cap_is_invalid(cap_key: str):
        v_cs = se_cap_state(text(cap_key))
        return op_not(
            op_or(
                op_eq(v_cs, text("available")),
                op_or(
                    op_eq(v_cs, text("compiled_unavailable")),
                    op_eq(v_cs, text("unsupported")),
                ),
            )
        )

    def _any_cap_invalid(cap_keys: list[str]):
        expr = _cap_is_invalid(cap_keys[0])
        for k in cap_keys[1:]:
            expr = op_or(expr, _cap_is_invalid(k))
        return expr

    def _gated_stamped_fx(
        eff_caps: list[str], tid: str, exp_desc: str, fx_bc: Broadcast
    ):
        # Automated GPU effect readback executes ONLY when EVERY required
        # capability is explicitly "available".
        # Empty, unknown, or malformed capability states fail loudly as
        # integrity errors.
        req_caps = eff_caps + ["pen.stamp", "pen.color_sensing"]
        eff_label = eff_caps[0] if len(eff_caps) == 1 else "gfx.effect.* (7x)"
        slot = SLOT_BY_ID[tid]
        return [
            c_ifelse(
                _all_cap_state(req_caps, "available"),
                [
                    chk_reset(exp_desc),
                    set_var(v_fx_ok, num(1)),
                    set_var(v_fx_err, text("all ok")),
                    set_var(v_actor_done, num(0)),
                    e_broadcast(fx_bc),
                    c_wait_until(op_eq(v_actor_done, num(1))),
                    c_if(
                        op_eq(v_fx_ok, num(0)),
                        [
                            set_var(v_chk_ok, num(0)),
                            set_var(v_chk_act, text("false")),
                            set_var(v_chk_err, v_fx_err),
                        ],
                    ),
                    finalize_auto(slot, tid),
                ],
                [
                    c_ifelse(
                        _any_cap_invalid(req_caps),
                        [
                            ctrl.call_proc(
                                "RecordResult",
                                [
                                    num(slot),
                                    text(tid),
                                    text("FAIL"),
                                    text(exp_desc),
                                    text("invalid_capability_state"),
                                    text(
                                        "invalid or missing capability state"
                                        f" for {eff_label} + pen readback"
                                    ),
                                ],
                            )
                        ],
                        [
                            c_ifelse(
                                _any_cap_state(req_caps, "unsupported"),
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("NA"),
                                            text(exp_desc),
                                            text("unsupported"),
                                            text(
                                                f"{eff_label} + pen readback"
                                                " unsupported by backend"
                                            ),
                                        ],
                                    )
                                ],
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("SKIP"),
                                            text(exp_desc),
                                            text("compiled_unavailable"),
                                            text(
                                                f"{eff_label} + pen readback"
                                                " unavailable at runtime"
                                            ),
                                        ],
                                    )
                                ],
                            )
                        ],
                    )
                ],
            )
        ]

    # --- A actor scripts (standard 480x360 coordinates + portable stage
    # metadata fencing check) ---
    bc_run_A1 = pb.add_broadcast("exec_A1")
    bc_run_A2 = pb.add_broadcast("exec_A2")
    bc_prep_A3 = pb.add_broadcast("prep_A3")
    bc_run_A3 = pb.add_broadcast("exec_A3")
    bc_run_A_man = pb.add_broadcast("exec_A_man")

    spr_hero.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A1.name, bc_run_A1.id]},
        body=[
            l_show(),
            l_costume("SVG_ArrowCentered"),
            m_gotoxy(num(75), num(-85)),
            set_var(v_actor_val1, r_x()),
            set_var(v_actor_val2, r_y()),
            m_setx(num(-110)),
            m_sety(num(95)),
            m_changex(num(35)),
            m_changey(num(-25)),
            set_var(v_actor_val3, op_join(op_join(r_x(), text(",")), r_y())),
            # Dynamic stage bounds check from
            # SE_metadata("stage.width"/"stage.height")
            m_gotoxy(num(999), num(999)),
            set_var(
                v_actor_str1,
                op_and(
                    op_lt(
                        r_x(),
                        op_add(
                            op_div(se_metadata(text("stage.width")), num(2)),
                            num(120),
                        ),
                    ),
                    op_lt(
                        r_y(),
                        op_add(
                            op_div(se_metadata(text("stage.height")), num(2)),
                            num(120),
                        ),
                    ),
                ),
            ),
            m_gotoxy(num(0), num(0)),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=20,
    )

    spr_hero.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A2.name, bc_run_A2.id]},
        body=[
            l_show(),
            l_costume("SVG_ArrowCentered"),
            m_gotoxy(num(0), num(0)),
            m_point_dir(angle(0)),
            m_move(num(50)),
            set_var(v_actor_val1, r_y()),
            m_turn_right(num(90)),
            m_move(num(35)),
            set_var(v_actor_val2, r_x()),
            m_turn_left(num(180)),
            set_var(v_actor_val3, r_dir()),
            m_rot_style("left-right"),
            m_rot_style("don't rotate"),
            m_rot_style("all around"),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=280,
    )

    spr_target.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_prep_A3.name, bc_prep_A3.id]},
        body=[
            l_show(),
            m_gotoxy(num(90), num(90)),
        ],
        x=320,
        y=220,
    )

    spr_hero.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A3.name, bc_run_A3.id]},
        body=[
            l_show(),
            l_costume("SVG_ArrowCentered"),
            m_gotoxy(num(0), num(0)),
            m_glide_xy(num(0.10), num(110), num(75)),
            set_var(v_actor_val1, r_x()),
            set_var(v_actor_val2, r_y()),
            m_goto("_random_"),
            m_gotoxy(num(0), num(0)),
            m_point_towards("MotionTarget"),
            set_var(v_actor_val3, r_dir()),
            m_glideto(num(0.08), "MotionTarget"),
            set_var(
                v_actor_str1,
                op_and(
                    op_lt(op_math("abs", op_sub(r_x(), num(90))), num(1)),
                    op_lt(op_math("abs", op_sub(r_y(), num(90))), num(1)),
                ),
            ),
            m_gotoxy(op_div(se_metadata(text("stage.width")), num(2)), num(0)),
            m_point_dir(angle(90)),
            m_bounce(),
            set_var(v_actor_str2, op_lt(r_dir(), num(0))),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=540,
    )

    spr_lf.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A3.name, bc_run_A3.id]},
        body=[
            l_show(),
            m_gotoxy(num(-150), num(75)),
            l_front_back("front"),
            l_layers("backward", num(1)),
        ],
        x=320,
        y=20,
    )
    spr_lb.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A3.name, bc_run_A3.id]},
        body=[
            l_show(),
            m_gotoxy(num(-135), num(65)),
            l_front_back("back"),
            l_layers("forward", num(1)),
        ],
        x=320,
        y=20,
    )

    spr_hero.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A_man.name, bc_run_A_man.id]},
        body=[
            l_show(),
            l_costume("SVG_ArrowCentered"),
            m_gotoxy(num(-120), num(20)),
            m_rot_style("all around"),
            c_repeat_until(
                op_eq(v_abort, num(1)),
                [m_turn_right(num(6)), c_wait(num(0.03))],
            ),
        ],
        x=640,
        y=20,
    )
    spr_target.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A_man.name, bc_run_A_man.id]},
        body=[
            l_show(),
            l_costume("SVG_PivotOffcenter"),
            m_gotoxy(num(0), num(20)),
            m_rot_style("all around"),
            c_repeat_until(
                op_eq(v_abort, num(1)),
                [m_turn_right(num(5)), c_wait(num(0.03))],
            ),
        ],
        x=640,
        y=20,
    )
    spr_lf.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_A_man.name, bc_run_A_man.id]},
        body=[
            l_show(),
            m_gotoxy(num(120), num(20)),
            m_rot_style("left-right"),
            m_point_dir(angle(90)),
            c_repeat(
                num(35),
                [
                    c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
                    m_move(num(4)),
                    m_bounce(),
                    c_wait(num(0.03)),
                ],
            ),
            c_if(
                op_and(
                    op_eq(v_abort, num(0)),
                    op_and(
                        op_eq(v_mode, text("CATEGORY")),
                        op_eq(v_man_overlay, text("NONE")),
                    ),
                ),
                [
                    set_var(v_top_state, text("TS_DONE")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
            c_repeat_until(
                op_eq(v_abort, num(1)),
                [m_move(num(4)), m_bounce(), c_wait(num(0.03))],
            ),
        ],
        x=640,
        y=20,
    )

    # --- B actor scripts ---
    bc_run_B1 = pb.add_broadcast("exec_B1")
    bc_run_B2 = pb.add_broadcast("exec_B2")
    bc_run_B_man = pb.add_broadcast("exec_B_man")

    spr_png.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_B1.name, bc_run_B1.id]},
        body=[
            l_show(),
            m_gotoxy(num(0), num(0)),
            l_costume("PNG_SolidRed"),
            set_var(v_actor_val1, r_costume("number")),
            set_var(v_actor_str1, r_costume("name")),
            l_costume(num(1)),
            l_next_costume(),
            set_var(v_actor_val2, r_costume("number")),
            l_set_size(num(120)),
            l_chg_size(num(-20)),
            set_var(v_actor_val3, r_size()),
            set_var(v_hat_bd_hits, num(0)),
            l_backdrop_wait("BG_CatA"),
            l_backdrop_wait("BG_CatB"),
            set_var(
                v_actor_str2,
                op_and(
                    op_eq(r_backdrop("name"), text("BG_CatB")),
                    op_gt(v_hat_bd_hits, num(0)),
                ),
            ),
            l_hide(),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=20,
    )

    spr_svg.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_B2.name, bc_run_B2.id]},
        body=[
            l_show(),
            m_gotoxy(num(0), num(20)),
            s_reset_timer(),
            l_say_secs(text("Bubble timing test"), num(0.14)),
            set_var(v_actor_val1, s_timer()),
            l_think_secs(text("Thought check"), num(0.08)),
            l_think(text("")),
            l_say(text("")),
            l_set_effect("GHOST", num(40)),
            l_set_effect("COLOR", num(50)),
            l_clear_effects(),
            l_hide(),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=20,
    )

    # Capability-aware manual Looks showcase
    spr_svg.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_B_man.name, bc_run_B_man.id]},
        body=[
            set_var(v_b_pass_done, num(0)),
            l_show(),
            m_gotoxy(num(-110), num(15)),
            l_set_size(num(120)),
            c_if(
                se_has_cap(text("gfx.speech_bubbles")),
                [l_say(text("SVG + Speech Bubble"))],
            ),
            c_repeat_until(
                op_eq(v_abort, num(1)),
                [
                    l_clear_effects(),
                    c_wait(num(0.9)),
                    c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
                    c_if(
                        se_has_cap(text("gfx.effect.color")),
                        [
                            l_set_effect("COLOR", num(75)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.mosaic")),
                        [
                            l_clear_effects(),
                            l_set_effect("MOSAIC", num(20)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.pixelate")),
                        [
                            l_clear_effects(),
                            l_set_effect("PIXELATE", num(20)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.whirl")),
                        [
                            l_clear_effects(),
                            l_set_effect("WHIRL", num(120)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.fisheye")),
                        [
                            l_clear_effects(),
                            l_set_effect("FISHEYE", num(90)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.ghost")),
                        [
                            l_clear_effects(),
                            l_set_effect("GHOST", num(55)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.brightness")),
                        [
                            l_clear_effects(),
                            l_set_effect("BRIGHTNESS", num(55)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        op_and(
                            op_eq(v_b_pass_done, num(0)),
                            op_and(
                                op_eq(v_abort, num(0)),
                                op_and(
                                    op_eq(v_mode, text("CATEGORY")),
                                    op_eq(v_man_overlay, text("NONE")),
                                ),
                            ),
                        ),
                        [
                            set_var(v_b_pass_done, num(1)),
                            set_var(v_top_state, text("TS_DONE")),
                            e_broadcast(bc_refresh_ui),
                        ],
                    ),
                ],
            ),
            c_if(se_has_cap(text("gfx.speech_bubbles")), [l_say(text(""))]),
            l_clear_effects(),
        ],
        x=640,
        y=20,
    )

    spr_png.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_B_man.name, bc_run_B_man.id]},
        body=[
            l_show(),
            l_costume("PNG_AlphaCal"),
            m_gotoxy(num(110), num(15)),
            l_set_size(num(120)),
            c_if(
                se_has_cap(text("gfx.speech_bubbles")),
                [l_think(text("PNG Alpha + Thought"))],
            ),
            c_repeat_until(
                op_eq(v_abort, num(1)),
                [
                    l_clear_effects(),
                    c_wait(num(0.9)),
                    c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
                    c_if(
                        se_has_cap(text("gfx.effect.ghost")),
                        [
                            l_set_effect("GHOST", num(50)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.brightness")),
                        [
                            l_clear_effects(),
                            l_set_effect("BRIGHTNESS", num(-45)),
                            c_wait(num(0.9)),
                            c_if(
                                op_eq(v_abort, num(1)), [c_stop("this script")]
                            ),
                        ],
                    ),
                ],
            ),
            c_if(se_has_cap(text("gfx.speech_bubbles")), [l_think(text(""))]),
            l_clear_effects(),
        ],
        x=640,
        y=20,
    )

    for sp_b1 in (spr_svg, spr_png):
        sp_b1.add_hat(
            "event_whenbroadcastreceived",
            fields={
                "BROADCAST_OPTION": [bc_stop_B1_man.name, bc_stop_B1_man.id]
            },
            body=[
                c_stop("other scripts in sprite"),
                c_if(
                    se_has_cap(text("gfx.speech_bubbles")),
                    [l_say(text("")), l_think(text(""))],
                ),
                l_clear_effects(),
                l_set_size(num(100)),
                l_hide(),
            ],
            x=960,
            y=20,
        )

    def _fx_stamp_step(
        costume: str,
        fx: list[tuple[str, float]],
        probes: list[tuple[float, float, list[tuple[str, bool, str]]]],
        size: float = 100,
        direction: float = 90,
        pos: tuple[float, float] = (0, 0),
        clear_first: bool = True,
    ) -> list[Stmt]:
        stmts: list[Stmt] = []
        if clear_first:
            stmts.append(p_clear())
        stmts.extend(
            [
                l_costume(costume),
                l_clear_effects(),
                l_set_size(num(size)),
                m_rot_style("all around"),
                m_point_dir(angle(direction)),
                m_gotoxy(num(pos[0]), num(pos[1])),
            ]
        )
        for eff_name, eff_val in fx:
            stmts.append(l_set_effect(eff_name, num(eff_val)))
        stmts.extend([l_show(), p_stamp(), l_hide()])
        if probes:
            stmts.extend(
                [
                    l_clear_effects(),
                    l_set_size(num(100)),
                    m_point_dir(angle(90)),
                    l_costume("PNG_FxProbe"),
                    l_show(),
                ]
            )
            for px, py, conds in probes:
                stmts.append(m_gotoxy(num(px), num(py)))
                for hex_col, expect_match, label in conds:
                    cond = (
                        s_touching_color(hex_col)
                        if expect_match
                        else op_not(s_touching_color(hex_col))
                    )
                    stmts.append(
                        c_if(
                            op_not(cond),
                            [
                                c_if(
                                    op_eq(v_fx_ok, num(1)),
                                    [set_var(v_fx_err, text(label))],
                                ),
                                set_var(v_fx_ok, num(0)),
                            ],
                        )
                    )
            stmts.append(l_hide())
        return stmts

    fx_auto_cases = {
        "B-AUTO-3": (
            _fx_stamp_step(
                "PNG_SolidRed",
                [],
                [(0, 0, [("#ff0000", True, "ghost=0 red")])],
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("GHOST", 70)],
                [
                    (
                        0,
                        0,
                        [
                            ("#ffb2b2", True, "ghost=70 blend"),
                            ("#ff0000", False, "ghost=70 not solid"),
                        ],
                    )
                ],
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("GHOST", 100)],
                [
                    (
                        0,
                        0,
                        [
                            ("#ffffff", True, "ghost=100 invisible"),
                            ("#ff0000", False, "ghost=100 not red"),
                        ],
                    )
                ],
            )
            + _fx_stamp_step("PNG_SolidBlue", [], [], clear_first=True)
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("GHOST", 70)],
                [
                    (
                        0,
                        0,
                        [
                            ("#4c00b2", True, "ghost=70 red-on-blue"),
                            ("#0000ff", False, "ghost=70 obscured blue"),
                            ("#ff0000", False, "ghost=70 not solid red"),
                        ],
                    )
                ],
                clear_first=False,
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [],
                [(0, 0, [("#ff0000", True, "ghost reset")])],
            )
        ),
        "B-AUTO-4": (
            _fx_stamp_step(
                "PNG_SolidGray",
                [],
                [(0, 0, [("#808080", True, "bright=0 gray")])],
            )
            + _fx_stamp_step(
                "PNG_SolidGray",
                [("BRIGHTNESS", 100)],
                [
                    (
                        0,
                        0,
                        [
                            ("#ffffff", True, "bright=+100 white"),
                            ("#808080", False, "bright=+100 not gray"),
                        ],
                    )
                ],
            )
            + _fx_stamp_step(
                "PNG_SolidGray",
                [],
                [(0, 0, [("#808080", True, "bright=+100 reset")])],
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("BRIGHTNESS", -40)],
                [
                    (
                        0,
                        0,
                        [
                            ("#990000", True, "bright=-40 dark red"),
                            ("#ff0000", False, "bright=-40 not pure red"),
                        ],
                    )
                ],
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [],
                [(0, 0, [("#ff0000", True, "bright=-40 reset")])],
            )
        ),
        "B-AUTO-5": (
            _fx_stamp_step(
                "PNG_SolidRed",
                [],
                [
                    (0, 0, [("#ff0000", True, "color=0 red")]),
                    (20, 0, [("#ff0000", True, "scale=150% red")]),
                ],
                size=150,
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("COLOR", 100)],
                [
                    (
                        0,
                        0,
                        [
                            ("#00ffff", True, "color=100 cyan"),
                            ("#ff0000", False, "color=100 not red"),
                        ],
                    )
                ],
                size=150,
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("COLOR", 66.6667)],
                [
                    (
                        0,
                        0,
                        [
                            ("#00ff00", True, "color=66.7 green"),
                            ("#ff0000", False, "color=66.7 not red"),
                        ],
                    )
                ],
                size=150,
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [],
                [
                    (0, 0, [("#ff0000", True, "color reset")]),
                    (20, 0, [("#ffffff", True, "size=100 reset")]),
                ],
                size=100,
            )
        ),
        "B-AUTO-6": (
            _fx_stamp_step(
                "PNG_FxQuad",
                [],
                [
                    (-8, -8, [("#0000ff", True, "mosaic=0 BL blue")]),
                    (-12, 4, [("#ff0000", True, "mosaic=0 TL red")]),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("MOSAIC", 10)],
                [
                    (-8, -8, [("#00ff00", True, "mosaic=10 (-8,-8)->green")]),
                    (
                        -24,
                        -24,
                        [("#0000ff", True, "mosaic=10 (-24,-24)->blue")],
                    ),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("MOSAIC", 30)],
                [(-12, 4, [("#0000ff", True, "mosaic=30 (-12,+4)->blue")])],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [],
                [(-8, -8, [("#0000ff", True, "mosaic reset")])],
            )
        ),
        "B-AUTO-7": (
            _fx_stamp_step(
                "PNG_FxSplitBand",
                [],
                [(2, 0, [("#00ff00", True, "pixelate=0 green band")])],
            )
            + _fx_stamp_step(
                "PNG_FxSplitBand",
                [("PIXELATE", 80)],
                [(2, 0, [("#0000ff", True, "pixelate=80 (+2,0)->blue")])],
            )
            + _fx_stamp_step(
                "PNG_FxSplitBand",
                [("PIXELATE", 160)],
                [
                    (2, 0, [("#0000ff", True, "pixelate=160 (+2,0)->blue")]),
                    (-2, 0, [("#ff0000", True, "pixelate=160 (-2,0)->red")]),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxSplitBand",
                [],
                [(2, 0, [("#00ff00", True, "pixelate reset")])],
            )
        ),
        "B-AUTO-8": (
            _fx_stamp_step(
                "PNG_FxQuad",
                [],
                [
                    (8, 2, [("#00ff00", True, "whirl=0 TR green")]),
                    (8, -2, [("#ffff00", True, "whirl=0 BR yellow")]),
                    (30, 0, [("#ffffff", True, "whirl=0 transparent rim")]),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("WHIRL", 90)],
                [
                    (8, 2, [("#ffff00", True, "whirl=+90 (+8,+2)->yellow")]),
                    (
                        26,
                        26,
                        [("#00ff00", True, "whirl=+90 corner untouched")],
                    ),
                    (30, 0, [("#ffffff", True, "whirl=+90 transparent rim")]),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("WHIRL", -90)],
                [
                    (8, -2, [("#00ff00", True, "whirl=-90 (+8,-2)->green")]),
                    (
                        26,
                        26,
                        [("#00ff00", True, "whirl=-90 corner untouched")],
                    ),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("WHIRL", 180)],
                [
                    (8, -2, [("#0000ff", True, "whirl=+180 (+8,-2)->blue")]),
                    (-8, 2, [("#00ff00", True, "whirl=+180 (-8,+2)->green")]),
                    (
                        26,
                        26,
                        [("#00ff00", True, "whirl=+180 corner untouched")],
                    ),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("WHIRL", -180)],
                [
                    (8, 2, [("#ff0000", True, "whirl=-180 (+8,+2)->red")]),
                    (-2, 6, [("#0000ff", True, "whirl=-180 (-2,+6)->blue")]),
                    (
                        26,
                        26,
                        [("#00ff00", True, "whirl=-180 corner untouched")],
                    ),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [("WHIRL", 90)],
                [
                    (
                        2,
                        -8,
                        [("#ffff00", True, "dir180+whirl90 (+2,-8)->yellow")],
                    ),
                    (
                        30,
                        0,
                        [("#ffffff", True, "dir180+whirl90 transparent rim")],
                    ),
                ],
                direction=180,
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [],
                [
                    (8, 2, [("#00ff00", True, "whirl reset TR green")]),
                    (8, -2, [("#ffff00", True, "whirl reset BR yellow")]),
                ],
            )
        ),
        "B-AUTO-9": (
            _fx_stamp_step(
                "PNG_FxRadial",
                [],
                [
                    (16, 0, [("#ff0000", True, "fisheye=0 outer red")]),
                    (6, 0, [("#0000ff", True, "fisheye=0 inner blue")]),
                    (30, 0, [("#ffffff", True, "fisheye=0 transparent rim")]),
                ],
            )
            + _fx_stamp_step(
                "PNG_FxRadial",
                [("FISHEYE", 100)],
                [(16, 0, [("#0000ff", True, "fisheye=+100 bulge->blue")])],
            )
            + _fx_stamp_step(
                "PNG_FxRadial",
                [("FISHEYE", 200)],
                [(16, 0, [("#0000ff", True, "fisheye=+200 bulge->blue")])],
            )
            + _fx_stamp_step(
                "PNG_FxRadial",
                [("FISHEYE", -50)],
                [(6, 0, [("#ff0000", True, "fisheye=-50 pinch->red")])],
            )
            + _fx_stamp_step(
                "PNG_FxRadial",
                [("FISHEYE", -100)],
                [(6, 0, [("#ffffff", True, "fisheye=-100 pinch->transp")])],
            )
            + _fx_stamp_step(
                "PNG_FxRadial",
                [],
                [
                    (16, 0, [("#ff0000", True, "fisheye reset outer red")]),
                    (6, 0, [("#0000ff", True, "fisheye reset inner blue")]),
                ],
            )
        ),
        "B-AUTO-10": (
            _fx_stamp_step(
                "PNG_FxQuad",
                [
                    ("MOSAIC", 10),
                    ("PIXELATE", 40),
                    ("WHIRL", 90),
                    ("FISHEYE", 50),
                    ("COLOR", 100),
                ],
                [
                    (
                        10,
                        4,
                        [
                            (
                                "#ffff00",
                                True,
                                "combo rot135+120% blue->yellow",
                            ),
                            ("#0000ff", False, "combo color shifted"),
                            ("#ffffff", False, "combo visible"),
                        ],
                    ),
                    (0, 56, [("#ffffff", True, "combo outer transp rim")]),
                ],
                size=120,
                direction=135,
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [
                    ("MOSAIC", 10),
                    ("PIXELATE", 40),
                    ("WHIRL", 90),
                    ("FISHEYE", 50),
                    ("COLOR", 100),
                    ("BRIGHTNESS", -40),
                    ("GHOST", 70),
                ],
                [
                    (
                        10,
                        4,
                        [
                            ("#ffff00", False, "combo7 bright+ghost altered"),
                            ("#ffffff", False, "combo7 visible"),
                            ("#0000ff", False, "combo7 not base blue"),
                        ],
                    )
                ],
                size=120,
                direction=135,
            )
            + _fx_stamp_step(
                "PNG_SolidRed",
                [("WHIRL", 90), ("FISHEYE", 50), ("COLOR", 100)],
                [(0, 0, [("#00ffff", True, "combo costume switch->cyan")])],
            )
            + _fx_stamp_step(
                "PNG_FxQuad",
                [],
                [
                    (8, 2, [("#00ff00", True, "combo reset green")]),
                    (8, -2, [("#ffff00", True, "combo reset yellow")]),
                ],
            )
        ),
    }

    for idx_fx, (fx_tid, fx_body) in enumerate(fx_auto_cases.items()):
        spr_fx.add_hat(
            "event_whenbroadcastreceived",
            fields={
                "BROADCAST_OPTION": [fx_bcs[fx_tid].name, fx_bcs[fx_tid].id]
            },
            body=fx_body
            + [
                p_clear(),
                l_clear_effects(),
                l_set_size(num(100)),
                m_point_dir(angle(90)),
                l_hide(),
                set_var(v_actor_done, num(1)),
            ],
            x=320,
            y=20 + idx_fx * 320,
        )

    spr_fx.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_B_man2.name, bc_run_B_man2.id]},
        body=[
            l_backdrop("BG_CatB_Fx"),
            l_clear_effects(),
            l_costume("SVG_FxRefGrid"),
            m_rot_style("all around"),
            m_gotoxy(num(0), num(18)),
            l_set_size(num(135)),
            m_point_dir(angle(90)),
            l_show(),
            c_if(
                op_eq(v_fx_mode, num(1)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.whirl")),
                        [l_set_effect("WHIRL", num(150))],
                    )
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(2)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.whirl")),
                        [l_set_effect("WHIRL", num(-150))],
                    )
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(3)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.fisheye")),
                        [l_set_effect("FISHEYE", num(150))],
                    )
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(4)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.fisheye")),
                        [l_set_effect("FISHEYE", num(-60))],
                    )
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(5)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.color")),
                        [l_set_effect("COLOR", num(75))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.brightness")),
                        [l_set_effect("BRIGHTNESS", num(25))],
                    ),
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(6)),
                [
                    c_if(
                        se_has_cap(text("gfx.effect.mosaic")),
                        [l_set_effect("MOSAIC", num(15))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.pixelate")),
                        [l_set_effect("PIXELATE", num(24))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.ghost")),
                        [l_set_effect("GHOST", num(35))],
                    ),
                ],
            ),
            c_if(
                op_eq(v_fx_mode, num(7)),
                [
                    l_set_size(num(120)),
                    m_point_dir(angle(125)),
                    c_if(
                        se_has_cap(text("gfx.effect.mosaic")),
                        [l_set_effect("MOSAIC", num(10))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.pixelate")),
                        [l_set_effect("PIXELATE", num(20))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.whirl")),
                        [l_set_effect("WHIRL", num(110))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.fisheye")),
                        [l_set_effect("FISHEYE", num(75))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.color")),
                        [l_set_effect("COLOR", num(90))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.brightness")),
                        [l_set_effect("BRIGHTNESS", num(15))],
                    ),
                    c_if(
                        se_has_cap(text("gfx.effect.ghost")),
                        [l_set_effect("GHOST", num(20))],
                    ),
                ],
            ),
        ],
        x=640,
        y=20,
    )

    # --- C actor scripts (split Pen Draw vs Color Sensing inside 480x360) ---
    bc_run_C1 = pb.add_broadcast("exec_C1")
    bc_run_C2 = pb.add_broadcast("exec_C2")
    bc_run_C_man = pb.add_broadcast("exec_C_man")

    spr_pen.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_C1.name, bc_run_C1.id]},
        body=[
            l_show(),
            l_costume("PNG_GreenPatch"),
            p_clear(),
            p_up(),
            p_color("#ff0000"),
            p_set_size(num(14)),
            m_gotoxy(num(-80), num(0)),
            p_down(),
            m_gotoxy(num(80), num(0)),
            p_up(),
            p_stamp(),
            set_var(v_actor_val1, r_x()),
            set_var(v_actor_val2, r_y()),
            p_clear(),
            l_hide(),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=20,
    )

    spr_pen.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_C2.name, bc_run_C2.id]},
        body=[
            l_show(),
            l_costume("PNG_GreenPatch"),
            p_clear(),
            p_up(),
            p_color("#ff0000"),
            p_set_size(num(20)),
            m_gotoxy(num(0), num(-50)),
            p_down(),
            m_gotoxy(num(0), num(50)),
            p_up(),
            # Boundary pixel near stage edge (-232, 0) within 480x360
            m_gotoxy(num(-232), num(0)),
            p_down(),
            p_up(),
            m_gotoxy(num(232), num(0)),
            p_down(),
            p_up(),
            m_gotoxy(num(0), num(0)),
            set_var(
                v_actor_val1,
                op_and(
                    s_touching_color("#ff0000"),
                    s_color_touch_color("#00ff00", "#ff0000"),
                ),
            ),
            m_gotoxy(num(140), num(80)),
            set_var(v_actor_val2, op_not(s_touching_color("#ff0000"))),
            m_gotoxy(num(-232), num(0)),
            set_var(v_actor_val3, s_touching_color("#ff0000")),
            p_clear(),
            m_gotoxy(num(0), num(0)),
            set_var(v_actor_str1, op_not(s_touching_color("#ff0000"))),
            l_hide(),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=280,
    )

    spr_pen.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_C_man.name, bc_run_C_man.id]},
        body=[
            p_clear(),
            p_up(),
            l_show(),
            l_costume("PNG_AlphaCal"),
            p_set_hue(num(0)),
            p_set_param("saturation", num(100)),
            p_set_param("brightness", num(100)),
            p_set_param("transparency", num(0)),
            p_set_size(num(3)),
            m_gotoxy(num(-200), num(85)),
            p_down(),
            m_gotoxy(num(-90), num(85)),
            p_up(),
            p_chg_size(num(8)),
            p_chg_hue(num(25)),
            m_gotoxy(num(-200), num(30)),
            p_down(),
            m_gotoxy(num(-90), num(5)),
            p_up(),
            p_set_param("transparency", num(50)),
            p_set_size(num(14)),
            p_set_param("color", num(65)),
            m_gotoxy(num(-200), num(-25)),
            p_down(),
            m_gotoxy(num(-90), num(-25)),
            p_up(),
            p_set_param("transparency", num(0)),
            p_set_size(num(3)),
            p_set_shade(num(50)),
            p_chg_shade(num(10)),
            m_gotoxy(num(0), num(10)),
            m_point_dir(angle(0)),
            p_down(),
            set_var(v_tmp_i, num(1)),
            c_repeat(
                num(36),
                [
                    p_chg_param("color", num(3)),
                    m_move(op_mul(v_tmp_i, num(0.45))),
                    m_turn_right(num(28)),
                    chg_var(v_tmp_i, num(1)),
                ],
            ),
            p_up(),
            m_gotoxy(num(150), num(50)),
            l_costume("PNG_AlphaCal"),
            p_stamp(),
            m_gotoxy(num(150), num(-35)),
            c_if(
                op_and(
                    op_eq(v_abort, num(0)),
                    op_and(
                        op_eq(v_mode, text("CATEGORY")),
                        op_eq(v_man_overlay, text("NONE")),
                    ),
                ),
                [
                    set_var(v_top_state, text("TS_DONE")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
        ],
        x=640,
        y=20,
    )

    # --- D actor scripts ---
    bc_run_D1 = pb.add_broadcast("exec_D1")
    bc_run_D2 = pb.add_broadcast("exec_D2")
    bc_run_D_man1 = pb.add_broadcast("exec_D_man1")
    bc_run_D_man2 = pb.add_broadcast("exec_D_man2")

    spr_sound.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_D1.name, bc_run_D1.id]},
        body=[
            s_stop_all(),
            s_clear_fx(),
            s_set_vol(num(65)),
            s_chg_vol(num(-15)),
            set_var(v_actor_val1, r_vol()),
            s_set_vol(num(200)),
            set_var(v_actor_val2, r_vol()),
            s_set_fx("PITCH", num(50)),
            s_chg_fx("PITCH", num(-20)),
            s_set_fx("PAN", num(-50)),
            s_clear_fx(),
            s_reset_timer(),
            s_set_vol(num(30)),
            s_play_done("snd_wav_mono"),
            set_var(v_actor_val3, s_timer()),
            s_set_vol(num(100)),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=20,
    )

    spr_sound.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_D2.name, bc_run_D2.id]},
        body=[
            mu_inst(1),
            mu_set_tempo(num(180)),
            mu_chg_tempo(num(60)),
            set_var(v_actor_val1, r_tempo()),
            s_reset_timer(),
            mu_note(60, num(0.5)),
            mu_drum(1, num(0.5)),
            mu_rest(num(0.5)),
            set_var(v_actor_val2, s_timer()),
            mu_set_tempo(num(60)),
            set_var(v_actor_done, num(1)),
        ],
        x=320,
        y=280,
    )

    spr_sound.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_D_man1.name, bc_run_D_man1.id]},
        body=[
            s_stop_all(),
            s_clear_fx(),
            s_set_vol(num(85)),
            se_log(
                text(
                    "[AUDIO] D-MAN-1 playing WAV mono/stereo, MP3, OGG, mix &"
                    " stop"
                )
            ),
            s_play_done("snd_wav_mono"),
            c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
            s_play_done("snd_wav_stereo"),
            c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
            s_play_done("snd_mp3"),
            c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
            s_play_done("snd_ogg"),
            c_if(op_eq(v_abort, num(1)), [c_stop("this script")]),
            s_set_fx("PITCH", num(40)),
            s_play("snd_wav_stereo"),
            s_play("snd_mp3"),
            s_play("snd_ogg"),
            s_set_fx("PAN", num(-100)),
            c_wait(num(0.25)),
            s_set_fx("PAN", num(100)),
            c_wait(num(0.25)),
            s_clear_fx(),
            c_repeat(num(4), [s_play("snd_wav_mono"), c_wait(num(0.06))]),
            s_stop_all(),
            c_if(
                op_and(
                    op_eq(v_abort, num(0)),
                    op_and(
                        op_eq(v_mode, text("CATEGORY")),
                        op_eq(v_man_overlay, text("NONE")),
                    ),
                ),
                [
                    set_var(v_top_state, text("TS_DONE")),
                    set_var(v_man_overlay, text("OV_DONE_AUDIO")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
        ],
        x=640,
        y=20,
    )

    spr_sound.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_D_man2.name, bc_run_D_man2.id]},
        body=[
            s_stop_all(),
            tts_voice("TENOR"),
            tts_lang("English"),
            se_log(
                join_many(
                    text("[AUDIO] D-MAN-2 local adapter="),
                    se_metadata(text("audio.local_tts_backend")),
                    text("; audible_result=MANUAL; local speech + chime"),
                )
            ),
            s_play("snd_ogg"),
            c_if(
                se_has_cap(text("audio.dectalk")),
                [
                    se_log(
                        text(
                            "[SPEECH_PROBE]"
                            " phase=local_start|audible_result=MANUAL"
                        )
                    ),
                    dt_speak(
                        text("The quick brown fox jumps over the lazy dog.")
                    ),
                    dt_speak(
                        text(
                            "One, two, three. Testing punctuation, numbers"
                            " 123, and repeated speech."
                        )
                    ),
                    dt_speak(
                        text(
                            "Local speech has completed. Listen for clear"
                            " words and the background chime."
                        )
                    ),
                    dt_stop(),
                    se_log(
                        text(
                            "[SPEECH_PROBE]"
                            " phase=local_returned|audible_result=MANUAL|"
                            "not_an_audible_PASS"
                        )
                    ),
                ],
            ),
            c_if(
                op_or(
                    se_has_cap(text("audio.tts_online")),
                    se_has_cap(text("audio.dectalk")),
                ),
                [tts_speak(text("Text to speech block active."))],
            ),
            s_stop_all(),
            c_if(
                op_and(
                    op_eq(v_abort, num(0)),
                    op_and(
                        op_eq(v_mode, text("CATEGORY")),
                        op_eq(v_man_overlay, text("NONE")),
                    ),
                ),
                [
                    set_var(v_top_state, text("TS_DONE")),
                    set_var(v_man_overlay, text("OV_DONE_SPEECH")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
        ],
        x=640,
        y=380,
    )

    # --- G Drag/Click & Sensing ---
    spr_target.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_prep_G1.name, bc_prep_G1.id]},
        body=[
            l_show(),
            m_gotoxy(num(30), num(40)),
            set_var(v_target_loop, num(42)),
        ],
        x=320,
        y=420,
    )
    spr_hero.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_G1.name, bc_run_G1.id]},
        body=[
            l_show(),
            m_gotoxy(num(0), num(0)),
            set_var(v_actor_val1, s_dist("MotionTarget")),
            m_gotoxy(num(30), num(40)),
            set_var(v_actor_val2, s_touching("MotionTarget")),
            m_gotoxy(op_div(se_metadata(text("stage.width")), num(2)), num(0)),
            set_var(v_actor_val3, s_touching("_edge_")),
        ],
        x=960,
        y=20,
    )

    spr_click.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [
                bc_open_cat_G_live.name,
                bc_open_cat_G_live.id,
            ]
        },
        body=[
            l_show(),
            m_gotoxy(num(100), num(-45)),
            s_drag("draggable"),
            c_wait_until(op_eq(v_abort, num(1))),
            s_drag("not draggable"),
        ],
        x=320,
        y=200,
    )

    # --- I-MAN-1 Capability-Adaptive Stress ---
    spr_svg.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_stress_step.name, bc_stress_step.id]},
        body=[
            l_show(),
            m_gotoxy(num(0), num(20)),
            l_set_size(num(120)),
            set_var(v_tmp_i, num(0)),
            set_var(v_abort, num(0)),
            c_if(
                op_eq(v_stress_tier, text("LIGHT")),
                [set_var(v_actor_val1, num(5))],
            ),
            c_if(
                op_eq(v_stress_tier, text("MEDIUM")),
                [set_var(v_actor_val1, num(15))],
            ),
            c_if(
                op_eq(v_stress_tier, text("HEAVY")),
                [set_var(v_actor_val1, num(35))],
            ),
            se_log(
                op_join(text("[STRESS] Starting I-MAN-1 tier="), v_stress_tier)
            ),
            c_repeat(v_actor_val1, [c_clone("CloneWorker")]),
            s_reset_timer(),
            c_if(
                se_has_cap(text("pen.draw")),
                [p_clear(), p_set_size(num(3)), p_down()],
            ),
            c_if(se_has_cap(text("audio.output")), [s_play("snd_mp3")]),
            c_repeat_until(
                op_or(op_eq(v_abort, num(1)), op_gt(s_timer(), num(5))),
                [
                    c_repeat(
                        num(150),
                        [
                            chg_var(v_tmp_i, num(1)),
                            set_var(
                                v_tmp_acc,
                                op_add(v_tmp_acc, op_math("sin", v_tmp_i)),
                            ),
                        ],
                    ),
                    m_turn_right(num(15)),
                    m_move(num(8)),
                    m_bounce(),
                    c_if(
                        se_has_cap(text("gfx.effect.color")),
                        [l_chg_effect("COLOR", num(12))],
                    ),
                    c_if(se_has_cap(text("pen.draw")), [p_chg_hue(num(5))]),
                    c_wait(num(0.01)),
                ],
            ),
            c_if(se_has_cap(text("pen.draw")), [p_up()]),
            s_stop_all(),
            l_clear_effects(),
            se_log(
                join_many(
                    text("[STRESS] Ended I-MAN-1 tier="),
                    v_stress_tier,
                    text(" iters="),
                    v_tmp_i,
                    text(" abort="),
                    v_abort,
                )
            ),
            c_if(
                op_and(
                    op_eq(v_abort, num(0)),
                    op_and(
                        op_eq(v_mode, text("CATEGORY")),
                        op_eq(v_man_overlay, text("NONE")),
                    ),
                ),
                [
                    set_var(v_top_state, text("TS_DONE")),
                    set_var(v_man_overlay, text("OV_DONE_STRESS")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
            set_var(v_abort, num(1)),
        ],
        x=960,
        y=20,
    )

    # ------------------------------------------------------------------
    # All 29 Automated Tests (Capability-Aware!)
    # ------------------------------------------------------------------
    ctrl.define_proc(
        "Run_Cat_A_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
            chk_reset("pos(75,-85) clamp within stage bounds"),
            set_var(v_actor_done, num(0)),
            e_broadcast(bc_run_A1),
            c_wait_until(op_eq(v_actor_done, num(1))),
            chk_near(v_actor_val1, num(75), 0.01, "gotoxy x"),
            chk_near(v_actor_val2, num(-85), 0.01, "gotoxy y"),
            chk_true(op_eq(v_actor_val3, text("-75,70")), "set+change xy"),
            chk_true(
                op_eq(v_actor_str1, num(1)),
                "fencing clamp within stage bounds",
            ),
            finalize_auto(SLOT_BY_ID["A-AUTO-1"], "A-AUTO-1"),
            chk_reset("move+turns+rotStyle"),
            set_var(v_actor_done, num(0)),
            e_broadcast(bc_run_A2),
            c_wait_until(op_eq(v_actor_done, num(1))),
            chk_near(v_actor_val1, num(50), 0.1, "move(50) dir=0"),
            chk_near(v_actor_val2, num(35), 0.1, "turn_right(90)+move(35)"),
            chk_near(v_actor_val3, num(-90), 0.1, "turn_left(180)"),
            finalize_auto(SLOT_BY_ID["A-AUTO-2"], "A-AUTO-2"),
            chk_reset("glide(110,75)+glideto(90,90)+bounce"),
            e_broadcast_wait(bc_prep_A3),
            set_var(v_actor_done, num(0)),
            e_broadcast(bc_run_A3),
            c_wait_until(op_eq(v_actor_done, num(1))),
            chk_near(v_actor_val1, num(110), 1.0, "glide x"),
            chk_near(v_actor_val2, num(75), 1.0, "glide y"),
            chk_near(v_actor_val3, num(45), 1.5, "point towards 45"),
            chk_true(op_eq(v_actor_str1, num(1)), "glide to target"),
            chk_true(
                op_eq(v_actor_str2, num(1)), "ifonedgebounce flipped dir"
            ),
            finalize_auto(SLOT_BY_ID["A-AUTO-3"], "A-AUTO-3"),
        ],
        x=1040,
        y=20,
    )

    all7_fx_caps = [
        "gfx.effect.color",
        "gfx.effect.fisheye",
        "gfx.effect.whirl",
        "gfx.effect.pixelate",
        "gfx.effect.mosaic",
        "gfx.effect.brightness",
        "gfx.effect.ghost",
    ]

    ctrl.define_proc(
        "Run_Cat_B_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
            chk_reset("costume2+size100+BG_CatB"),
            set_var(v_actor_done, num(0)),
            e_broadcast(bc_run_B1),
            c_wait_until(op_eq(v_actor_done, num(1))),
            chk_near(v_actor_val1, num(2), 0.01, "PNG_SolidRed index=2"),
            chk_true(
                op_eq(v_actor_str1, text("PNG_SolidRed")), "costume name"
            ),
            chk_near(v_actor_val2, num(2), 0.01, "next_costume"),
            chk_near(v_actor_val3, num(100), 0.01, "size arithmetic"),
            chk_true(op_eq(v_actor_str2, num(1)), "backdrop switch hat fired"),
            finalize_auto(SLOT_BY_ID["B-AUTO-1"], "B-AUTO-1"),
        ]
        + gated_auto(
            "gfx.speech_bubbles",
            SLOT_BY_ID["B-AUTO-2"],
            "B-AUTO-2",
            "timed say_for_secs>=0.10s + clear fx",
            [
                chk_reset("timed say_for_secs>=0.10s"),
                set_var(v_actor_done, num(0)),
                e_broadcast(bc_run_B2),
                c_wait_until(op_eq(v_actor_done, num(1))),
                chk_true(
                    op_gt(v_actor_val1, num(0.08)),
                    "say_for_secs timer >= 0.08s",
                ),
                finalize_auto(SLOT_BY_ID["B-AUTO-2"], "B-AUTO-2"),
            ],
        )
        + [
            e_broadcast_wait(bc_reset_all),
            l_backdrop_wait("BG_BlankWhite"),
        ]
        + _gated_stamped_fx(
            ["gfx.effect.ghost"],
            "B-AUTO-3",
            "ghost 0/70/100, overlap & reset",
            fx_bcs["B-AUTO-3"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.brightness"],
            "B-AUTO-4",
            "brightness 0/+100/-40 & reset",
            fx_bcs["B-AUTO-4"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.color"],
            "B-AUTO-5",
            "color 0/100/66.7, scale & reset",
            fx_bcs["B-AUTO-5"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.mosaic"],
            "B-AUTO-6",
            "mosaic 0/10/30 tile wrap & reset",
            fx_bcs["B-AUTO-6"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.pixelate"],
            "B-AUTO-7",
            "pixelate 0/80/160 & reset",
            fx_bcs["B-AUTO-7"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.whirl"],
            "B-AUTO-8",
            "whirl 0/+/-90/+/-180, rot & rim",
            fx_bcs["B-AUTO-8"],
        )
        + _gated_stamped_fx(
            ["gfx.effect.fisheye"],
            "B-AUTO-9",
            "fisheye 0/+100/+200/-50/-100 & rim",
            fx_bcs["B-AUTO-9"],
        )
        + _gated_stamped_fx(
            all7_fx_caps,
            "B-AUTO-10",
            "all 7 effects combo, rot, scale & reset",
            fx_bcs["B-AUTO-10"],
        )
        + [
            c_ifelse(
                op_eq(v_mode, text("AUTO_RUN")),
                [l_backdrop_wait("BG_Auto")],
                [l_backdrop_wait("BG_CatB")],
            ),
        ],
        x=1040,
        y=340,
    )

    ctrl.define_proc(
        "Run_Cat_C_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
        ]
        + gated_auto(
            "pen.draw",
            SLOT_BY_ID["C-AUTO-1"],
            "C-AUTO-1",
            "pen draw+stamp+clear completed",
            [
                chk_reset("pen draw+stamp+clear completed"),
                set_var(v_actor_done, num(0)),
                e_broadcast(bc_run_C1),
                c_wait_until(op_eq(v_actor_done, num(1))),
                chk_near(v_actor_val1, num(80), 0.01, "pen moved x"),
                chk_near(v_actor_val2, num(0), 0.01, "pen moved y"),
                finalize_auto(SLOT_BY_ID["C-AUTO-1"], "C-AUTO-1"),
            ],
        )
        + gated_auto(
            "pen.color_sensing",
            SLOT_BY_ID["C-AUTO-2"],
            "C-AUTO-2",
            "touching red & green-on-red & clear",
            [
                chk_reset("touching red & green-on-red & clear"),
                set_var(v_actor_done, num(0)),
                e_broadcast(bc_run_C2),
                c_wait_until(op_eq(v_actor_done, num(1))),
                chk_true(
                    op_eq(v_actor_val1, num(1)), "touching red & green-on-red"
                ),
                chk_true(op_eq(v_actor_val2, num(1)), "empty bg not red"),
                chk_true(op_eq(v_actor_val3, num(1)), "edge pixel sensing"),
                chk_true(
                    op_eq(v_actor_str1, num(1)), "penClear cleared pixels"
                ),
                finalize_auto(SLOT_BY_ID["C-AUTO-2"], "C-AUTO-2"),
            ],
        ),
        x=1040,
        y=680,
    )

    ctrl.define_proc(
        "Run_Cat_D_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
        ]
        + gated_auto(
            "audio.output",
            SLOT_BY_ID["D-AUTO-1"],
            "D-AUTO-1",
            "vol=50, clamp=100, play_done>0.15s",
            [
                chk_reset("vol=50 clamp=100 play_done>0.15s"),
                set_var(v_actor_done, num(0)),
                e_broadcast(bc_run_D1),
                c_wait_until(op_eq(v_actor_done, num(1))),
                chk_near(v_actor_val1, num(50), 0.01, "volume=50"),
                chk_near(v_actor_val2, num(100), 0.01, "volume clamped=100"),
                chk_true(
                    op_gt(v_actor_val3, num(0.15)),
                    "play_until_done blocking duration",
                ),
                finalize_auto(SLOT_BY_ID["D-AUTO-1"], "D-AUTO-1"),
            ],
        )
        + gated_auto(
            "audio.music",
            SLOT_BY_ID["D-AUTO-2"],
            "D-AUTO-2",
            "tempo=240, note+drum+rest>0.20s",
            [
                chk_reset("tempo=240 note+drum+rest>0.20s"),
                set_var(v_actor_done, num(0)),
                e_broadcast(bc_run_D2),
                c_wait_until(op_eq(v_actor_done, num(1))),
                chk_near(v_actor_val1, num(240), 0.01, "tempo=240"),
                chk_true(
                    op_gt(v_actor_val2, num(0.20)), "note+drum+rest timing"
                ),
                finalize_auto(SLOT_BY_ID["D-AUTO-2"], "D-AUTO-2"),
            ],
        ),
        x=1040,
        y=1020,
    )

    ctrl.define_proc(
        "Run_Cat_E_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
            chk_reset("sync=(1,1) for_each=15"),
            set_var(v_sync_a, num(0)),
            set_var(v_sync_b, num(0)),
            e_broadcast_wait(bc_sync_wait),
            chk_true(
                op_and(op_eq(v_sync_a, num(1)), op_eq(v_sync_b, num(1))),
                "broadcast_and_wait concurrency",
            ),
            set_var(v_tmp_acc, num(0)),
            c_foreach(v_tmp_i, num(5), [chg_var(v_tmp_acc, v_tmp_i)]),
            chk_near(v_tmp_acc, num(15), 0.01, "for_each(5)=15"),
            set_var(v_tmp_i, num(0)),
            c_repeat_until(op_eq(v_tmp_i, num(4)), [chg_var(v_tmp_i, num(1))]),
            chk_near(v_tmp_i, num(4), 0.01, "repeat_until"),
            set_var(v_tmp_i, num(3)),
            c_while(op_gt(v_tmp_i, num(0)), [chg_var(v_tmp_i, num(-1))]),
            chk_near(v_tmp_i, num(0), 0.01, "while loop"),
            finalize_auto(SLOT_BY_ID["E-AUTO-1"], "E-AUTO-1"),
            chk_reset("counter=7 & stop_other"),
            c_clear_counter(),
            c_repeat(num(7), [c_incr_counter()]),
            chk_near(c_get_counter(), num(7), 0.01, "counter=7"),
            e_broadcast(bc_stop_other_test),
            c_wait(num(0.08)),
            e_broadcast_wait(bc_reset_all),
            set_var(v_tmp_acc, s_of("MotionTarget", "t_loop_ticks")),
            c_wait(num(0.06)),
            chk_near(
                s_of("MotionTarget", "t_loop_ticks"),
                v_tmp_acc,
                0.01,
                "stop other scripts halted ticks",
            ),
            finalize_auto(SLOT_BY_ID["E-AUTO-2"], "E-AUTO-2"),
            chk_reset("5 clones sum=65, 5!=120"),
            e_broadcast(bc_clone_spawn),
            c_wait_until(op_eq(v_clone_done, num(5))),
            chk_near(v_clone_sum, num(65), 0.01, "5 clone local sum=65"),
            chk_near(list_len(l_clones), num(5), 0.01, "5 clones logged"),
            ctrl.call_proc("CalcFactorial", [num(5)]),
            chk_near(v_fact_res, num(120), 0.01, "CalcFactorial(5)=120"),
            finalize_auto(SLOT_BY_ID["E-AUTO-3"], "E-AUTO-3"),
        ],
        x=1380,
        y=20,
    )

    spr_sync.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_sync_wait.name, bc_sync_wait.id]},
        body=[
            c_wait(num(0.05)),
            set_var(v_sync_a, num(1)),
        ],
        x=320,
        y=20,
    )

    ctrl.define_proc(
        "Run_Cat_F_Auto",
        [],
        [],
        warp=False,
        body=[
            chk_reset("list ops len=3, contents='abc'"),
            set_var(v_tmp_acc, num(10)),
            chg_var(v_tmp_acc, num(-3.5)),
            chk_near(v_tmp_acc, num(6.5), 0.001, "var set/change"),
            list_clear(l_work),
            list_add(l_work, text("a")),
            list_add(l_work, text("b")),
            list_add(l_work, text("c")),
            chk_true(
                op_eq(list_contents(l_work), text("abc")),
                "list_contents single-char no spaces",
            ),
            list_clear(l_work),
            list_add(l_work, text("alpha")),
            list_add(l_work, text("word")),
            list_insert(l_work, num(2), text("b")),
            list_replace(l_work, text("last"), text("z")),
            list_delete(l_work, num(1)),
            chk_near(list_len(l_work), num(2), 0.01, "list len=2"),
            chk_near(
                list_itemnum(l_work, text("z")),
                num(2),
                0.01,
                "item# of replaced last",
            ),
            chk_true(list_contains(l_work, text("z")), "list contains z"),
            chk_true(
                op_eq(list_item(l_work, num(99)), text("")), "oob item empty"
            ),
            finalize_auto(SLOT_BY_ID["F-AUTO-1"], "F-AUTO-1"),
            chk_reset("arithmetic + 14 mathop precision"),
            chk_near(op_add(num(12), num(8)), num(20), 1e-6, "add"),
            chk_near(op_sub(num(12), num(8)), num(4), 1e-6, "sub"),
            chk_near(op_mul(num(6), num(7)), num(42), 1e-6, "mul"),
            chk_near(op_div(num(21), num(4)), num(5.25), 1e-6, "div"),
            chk_near(op_mod(num(-7), num(3)), num(2), 1e-6, "-7 mod 3 = 2"),
            chk_near(op_round(num(3.6)), num(4), 1e-6, "round(3.6)=4"),
            c_repeat(
                num(25),
                [
                    set_var(v_tmp_acc, op_rand(num(10), num(20))),
                    chk_true(
                        op_and(
                            op_not(op_lt(v_tmp_acc, num(10))),
                            op_not(op_gt(v_tmp_acc, num(20))),
                        ),
                        "random in [10,20]",
                    ),
                ],
            ),
            chk_near(op_math("abs", num(-42.5)), num(42.5), 1e-6, "abs"),
            chk_near(op_math("floor", num(3.9)), num(3), 1e-6, "floor"),
            chk_near(op_math("ceiling", num(3.1)), num(4), 1e-6, "ceiling"),
            chk_near(op_math("sqrt", num(81)), num(9), 1e-6, "sqrt"),
            chk_near(op_math("sin", num(30)), num(0.5), 1e-4, "sin(30)"),
            chk_near(op_math("cos", num(60)), num(0.5), 1e-4, "cos(60)"),
            chk_near(op_math("tan", num(45)), num(1.0), 1e-4, "tan(45)"),
            chk_near(op_math("asin", num(0.5)), num(30), 1e-2, "asin(0.5)"),
            chk_near(op_math("acos", num(0.5)), num(60), 1e-2, "acos(0.5)"),
            chk_near(op_math("atan", num(1)), num(45), 1e-2, "atan(1)"),
            chk_near(
                op_math("ln", op_math("e ^", num(2))), num(2), 1e-4, "ln(e^2)"
            ),
            chk_near(op_math("log", num(1000)), num(3), 1e-4, "log(1000)"),
            chk_near(op_math("10 ^", num(3)), num(1000), 1e-4, "10^3"),
            finalize_auto(SLOT_BY_ID["F-AUTO-2"], "F-AUTO-2"),
            chk_reset("case-insensitive eq, UTF-8 len=6 letter 4='é'"),
            chk_true(
                op_eq(text("Scratch"), text("SCRATCH")), "case-insensitive eq"
            ),
            chk_true(op_eq(text("007"), num(7)), "007 == 7"),
            chk_true(op_gt(text("10"), num(2)), "numeric 10 > 2"),
            chk_true(op_lt(text("10"), text("a")), "lex 10 < a"),
            chk_true(
                op_eq(op_join(text(""), num(5)), num(5)), "empty + 5 = 5"
            ),
            chk_near(
                op_len(text("caf\u00e9 \u2605")), num(6), 0.01, "UTF-8 length"
            ),
            chk_true(
                op_eq(
                    op_letter(num(4), text("caf\u00e9 \u2605")), text("\u00e9")
                ),
                "UTF-8 letter 4 == é",
            ),
            chk_true(
                op_contains(text("Hello World"), text("WORLD")),
                "contains ignore case",
            ),
            finalize_auto(SLOT_BY_ID["F-AUTO-3"], "F-AUTO-3"),
        ],
        x=1380,
        y=420,
    )

    ctrl.define_proc(
        "Run_Cat_G_Auto",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
            e_broadcast_wait(bc_prep_G1),
            chk_reset("timer>=0.06, year>=2024, dist=50, collision, of=42"),
            s_reset_timer(),
            c_wait(num(0.08)),
            chk_true(op_gt(s_timer(), num(0.06)), "timer >= 0.06s"),
            chk_true(
                op_not(op_lt(s_current("YEAR"), num(2024))), "year >= 2024"
            ),
            chk_true(
                op_and(
                    op_gt(s_current("MONTH"), num(0)),
                    op_lt(s_current("MONTH"), num(13)),
                ),
                "month 1..12",
            ),
            chk_true(op_gt(s_days2000(), num(8000)), "dayssince2000 > 8000"),
            e_broadcast_wait(bc_run_G1),
            chk_near(v_actor_val1, num(50), 0.2, "3-4-5 dist=50"),
            c_if(
                se_has_cap(text("gfx.svg")),
                [
                    chk_true(
                        op_eq(v_actor_val2, num(1)), "touching MotionTarget"
                    ),
                    chk_true(op_eq(v_actor_val3, num(1)), "touching _edge_"),
                ],
            ),
            chk_near(
                s_of("MotionTarget", "x position"),
                num(30),
                0.1,
                "sensing_of x",
            ),
            chk_near(
                s_of("MotionTarget", "t_local_const"),
                num(42),
                0.01,
                "sensing_of sprite var=42",
            ),
            set_var(
                v_chk_act,
                join_many(
                    text("user="),
                    s_username(),
                    text(" loud="),
                    s_loudness(),
                    text(" id="),
                    s_userid(),
                ),
            ),
            finalize_auto(SLOT_BY_ID["G-AUTO-1"], "G-AUTO-1"),
        ],
        x=1380,
        y=720,
    )

    ctrl.define_proc(
        "Run_Cat_H_Auto",
        [],
        [],
        warp=False,
        body=gated_auto(
            "net.translate",
            SLOT_BY_ID["H-AUTO-1"],
            "H-AUTO-1",
            "translate(hello->es) non-empty",
            [
                chk_reset("translate(hello->es) non-empty"),
                set_var(v_actor_str1, tr_get(text("hello"), "es")),
                chk_true(
                    op_gt(op_len(v_actor_str1), num(0)),
                    "translate hello->es non-empty",
                ),
                set_var(
                    v_chk_act,
                    join_many(
                        text("lang="),
                        tr_viewer_lang(),
                        text(" es="),
                        v_actor_str1,
                    ),
                ),
                finalize_auto(SLOT_BY_ID["H-AUTO-1"], "H-AUTO-1"),
            ],
        ),
        x=1380,
        y=1020,
    )

    # I-AUTO-1 is NEVER gated on JIT (tests core VM arithmetic regardless of
    # interpreter/bytecode/JIT!)
    expected_vm_sum = sum(((k * 3) + 7) % 97 for k in range(2000))
    expected_jit_sum = sum(((k * 5) + 11) % 89 for k in range(1500))

    ctrl.define_proc(
        "Run_Cat_I_Auto",
        [],
        [],
        warp=False,
        body=[
            chk_reset(f"VM 2000-iter checksum={expected_vm_sum}"),
            s_reset_timer(),
            set_var(v_tmp_i, num(0)),
            set_var(v_tmp_acc, num(0)),
            c_repeat(
                num(2000),
                [
                    chg_var(
                        v_tmp_acc,
                        op_mod(
                            op_add(op_mul(v_tmp_i, num(3)), num(7)), num(97)
                        ),
                    ),
                    chg_var(v_tmp_i, num(1)),
                ],
            ),
            chk_near(
                v_tmp_acc, num(expected_vm_sum), 0.01, "vm 2000-iter sum"
            ),
            set_var(
                v_chk_act,
                join_many(
                    text("exec="),
                    se_metadata(text("execution.mode")),
                    text(" sum="),
                    v_tmp_acc,
                    text(" t="),
                    s_timer(),
                ),
            ),
            finalize_auto(SLOT_BY_ID["I-AUTO-1"], "I-AUTO-1"),
        ]
        + gated_auto(
            "runtime.jit",
            SLOT_BY_ID["I-AUTO-2"],
            "I-AUTO-2",
            f"JIT compiled=true checksum={expected_jit_sum}",
            [
                chk_reset(f"JIT compiled=true checksum={expected_jit_sum}"),
                chk_true(
                    se_is_compiled(),
                    "is compiled? == true when runtime.jit available",
                ),
                s_reset_timer(),
                set_var(v_tmp_i, num(0)),
                set_var(v_tmp_acc, num(0)),
                c_repeat(
                    num(1500),
                    [
                        chg_var(
                            v_tmp_acc,
                            op_mod(
                                op_add(op_mul(v_tmp_i, num(5)), num(11)),
                                num(89),
                            ),
                        ),
                        chg_var(v_tmp_i, num(1)),
                    ],
                ),
                chk_near(
                    v_tmp_acc, num(expected_jit_sum), 0.01, "jit 1500-iter sum"
                ),
                set_var(
                    v_chk_act,
                    join_many(
                        text("jit="),
                        se_metadata(text("jit.backend")),
                        text(" sum="),
                        v_tmp_acc,
                    ),
                ),
                finalize_auto(SLOT_BY_ID["I-AUTO-2"], "I-AUTO-2"),
            ],
        ),
        x=1040,
        y=1320,
    )

    def _cap_invariant_check(cap_key: str) -> Stmt:
        # If SE_hasCapability(k) is true -> SE_capabilityCompiled(k) must be
        # true & state == "available"
        return chk_true(
            op_or(
                op_not(se_has_cap(text(cap_key))),
                op_and(
                    se_cap_compiled(text(cap_key)),
                    op_eq(se_cap_state(text(cap_key)), text("available")),
                ),
            ),
            f"invariant {cap_key}",
        )

    ctrl.define_proc(
        "Run_Cat_J_Auto",
        [],
        [],
        warp=False,
        body=[
            chk_reset("SE extension + platform/stage metadata non-empty"),
            chk_true(se_is_se(), "is Scratch Everywhere!?"),
            chk_true(
                op_gt(op_len(se_platform()), num(0)), "SE platform non-empty"
            ),
            chk_true(
                op_gt(op_len(se_metadata(text("renderer.name"))), num(0)),
                "renderer.name non-empty",
            ),
            chk_true(
                op_gt(
                    op_len(se_metadata(text("platform.build_config"))), num(0)
                ),
                "build_config non-empty",
            ),
            chk_true(
                op_and(
                    op_gt(se_metadata(text("stage.width")), num(0)),
                    op_gt(se_metadata(text("stage.height")), num(0)),
                ),
                "stage dims > 0",
            ),
            set_var(
                v_chk_act,
                join_many(
                    text("plat="),
                    se_platform(),
                    text(" rend="),
                    se_metadata(text("renderer.name")),
                    text(" stage="),
                    se_metadata(text("stage.width")),
                    text("x"),
                    se_metadata(text("stage.height")),
                ),
            ),
            finalize_auto(SLOT_BY_ID["J-AUTO-1"], "J-AUTO-1"),
            chk_reset("unknown keys=unsupported + registry invariant"),
            chk_true(
                op_not(se_has_cap(text("unknown.nonexistent_capability"))),
                "unknown hasCap=false",
            ),
            chk_true(
                op_not(
                    se_cap_compiled(text("unknown.nonexistent_capability"))
                ),
                "unknown compiled=false",
            ),
            chk_true(
                op_eq(
                    se_cap_state(text("unknown.nonexistent_capability")),
                    text("unsupported"),
                ),
                "unknown state=unsupported",
            ),
            chk_true(
                op_eq(
                    se_metadata(text("unknown.nonexistent_metadata")), text("")
                ),
                "unknown metadata empty",
            ),
            chk_true(
                se_cap_compiled(text("runtime.bytecode")),
                "runtime.bytecode compiled=true",
            ),
            _cap_invariant_check("runtime.jit"),
            _cap_invariant_check("pen.draw"),
            _cap_invariant_check("pen.stamp"),
            _cap_invariant_check("pen.color_sensing"),
            _cap_invariant_check("audio.music"),
            _cap_invariant_check("gfx.effect.whirl"),
            _cap_invariant_check("gfx.effect.fisheye"),
            _cap_invariant_check("net.download"),
            _cap_invariant_check("input.software_keyboard"),
            set_var(v_chk_act, text("unknown=unsupported,invariants=ok")),
            finalize_auto(SLOT_BY_ID["J-AUTO-2"], "J-AUTO-2"),
        ],
        x=1040,
        y=1620,
    )

    # ------------------------------------------------------------------
    # Manual Startup & Capability-Aware Marking
    # ------------------------------------------------------------------
    def _gate_manual_cap(
        cap_key: str, slot: int, tid: str, desc: str, start_body: list[Stmt]
    ):
        v_cs = se_cap_state(text(cap_key))
        return [
            set_var(v_man_active_slot, num(slot)),
            c_ifelse(
                op_eq(v_cs, text("available")),
                start_body,
                [
                    c_ifelse(
                        op_eq(v_cs, text("unsupported")),
                        [
                            ctrl.call_proc(
                                "RecordResult",
                                [
                                    num(slot),
                                    text(tid),
                                    text("NA"),
                                    text(desc),
                                    text("unsupported"),
                                    text(
                                        f"{cap_key} unsupported by"
                                        " build/backend"
                                    ),
                                ],
                            ),
                            set_var(v_banner_id, text("BAN_MAN_NA")),
                            set_var(v_top_state, text("TS_NA")),
                            set_var(v_man_overlay, text("OV_RES_NA")),
                        ],
                        [
                            c_ifelse(
                                op_eq(v_cs, text("compiled_unavailable")),
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("SKIP"),
                                            text(desc),
                                            text("compiled_unavailable"),
                                            text(
                                                f"{cap_key} unavailable at"
                                                " runtime"
                                            ),
                                        ],
                                    ),
                                    set_var(v_top_state, text("TS_SKIP")),
                                    set_var(
                                        v_man_overlay, text("OV_RES_SKIP")
                                    ),
                                ],
                                [
                                    ctrl.call_proc(
                                        "RecordResult",
                                        [
                                            num(slot),
                                            text(tid),
                                            text("FAIL"),
                                            text(desc),
                                            v_cs,
                                            text(
                                                "invalid or missing"
                                                " capability state for"
                                                f" {cap_key}"
                                            ),
                                        ],
                                    ),
                                    set_var(v_banner_id, text("BAN_REC_FAIL")),
                                    set_var(v_top_state, text("TS_FAIL")),
                                    set_var(
                                        v_man_overlay, text("OV_RES_FAIL")
                                    ),
                                ],
                            ),
                        ],
                    ),
                ],
            ),
        ]

    ctrl.define_proc(
        "Start_Cat_Manual",
        [],
        [],
        warp=False,
        body=[
            e_broadcast_wait(bc_reset_all),
            set_var(v_abort, num(0)),
            set_var(v_man_overlay, text("NONE")),
            c_if(
                op_eq(v_cur_cat, text("A")),
                _gate_manual_cap(
                    "display.window_framebuffer",
                    SLOT_BY_ID["A-MAN-1"],
                    "A-MAN-1",
                    DESC_BY_ID["A-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_A_MAN")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_run_A_man),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("B")),
                _gate_manual_cap(
                    "display.window_framebuffer",
                    SLOT_BY_ID["B-MAN-1"],
                    "B-MAN-1",
                    DESC_BY_ID["B-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_B_MAN")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_run_B_man),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("C")),
                _gate_manual_cap(
                    "pen.stamp",
                    SLOT_BY_ID["C-MAN-1"],
                    "C-MAN-1",
                    DESC_BY_ID["C-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_C_MAN")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_run_C_man),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("D")),
                _gate_manual_cap(
                    "audio.output",
                    SLOT_BY_ID["D-MAN-1"],
                    "D-MAN-1",
                    DESC_BY_ID["D-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_D_MAN1")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_run_D_man1),
                    ],
                ),
            ),
            c_if(
                op_or(
                    op_eq(v_cur_cat, text("E")), op_eq(v_cur_cat, text("F"))
                ),
                [set_var(v_banner_id, text("BAN_EF_READY"))],
            ),
            c_if(
                op_eq(v_cur_cat, text("G")),
                _gate_manual_cap(
                    "display.window_framebuffer",
                    SLOT_BY_ID["G-MAN-1"],
                    "G-MAN-1",
                    DESC_BY_ID["G-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_G_MAN1")),
                        set_var(v_top_state, text("TS_READY")),
                        e_broadcast(bc_open_cat_G_live),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("H")),
                _gate_manual_cap(
                    "net.cloud",
                    SLOT_BY_ID["H-MAN-1"],
                    "H-MAN-1",
                    DESC_BY_ID["H-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_H_ONLINE")),
                        set_var(v_top_state, text("TS_READY")),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("I")),
                [
                    set_var(v_man_active_slot, num(SLOT_BY_ID["I-MAN-1"])),
                    set_var(v_banner_id, text("BAN_I_LIGHT")),
                    set_var(v_top_state, text("TS_READY")),
                ],
            ),
            c_if(
                op_eq(v_cur_cat, text("J")),
                _gate_manual_cap(
                    "ui.pause_menu",
                    SLOT_BY_ID["J-MAN-1"],
                    "J-MAN-1",
                    DESC_BY_ID["J-MAN-1"],
                    [
                        set_var(v_banner_id, text("BAN_J_MAN1")),
                        set_var(v_top_state, text("TS_READY")),
                    ],
                ),
            ),
            e_broadcast(bc_refresh_ui),
        ],
        x=1380,
        y=20,
    )

    # Mark inapplicable manual slots N/A before reporting Summary on
    # headless/restricted builds
    auto_eval_man_na: list[Stmt] = []
    man_gates = [
        (
            SLOT_BY_ID["A-MAN-1"],
            "A-MAN-1",
            DESC_BY_ID["A-MAN-1"],
            "display.window_framebuffer",
        ),
        (
            SLOT_BY_ID["B-MAN-1"],
            "B-MAN-1",
            DESC_BY_ID["B-MAN-1"],
            "display.window_framebuffer",
        ),
        (
            SLOT_BY_ID["B-MAN-2"],
            "B-MAN-2",
            DESC_BY_ID["B-MAN-2"],
            "display.window_framebuffer",
        ),
        (SLOT_BY_ID["C-MAN-1"], "C-MAN-1", DESC_BY_ID["C-MAN-1"], "pen.stamp"),
        (
            SLOT_BY_ID["D-MAN-1"],
            "D-MAN-1",
            DESC_BY_ID["D-MAN-1"],
            "audio.output",
        ),
        (
            SLOT_BY_ID["G-MAN-1"],
            "G-MAN-1",
            DESC_BY_ID["G-MAN-1"],
            "display.window_framebuffer",
        ),
        (
            SLOT_BY_ID["G-MAN-2"],
            "G-MAN-2",
            DESC_BY_ID["G-MAN-2"],
            "input.software_keyboard",
        ),
        (SLOT_BY_ID["H-MAN-1"], "H-MAN-1", DESC_BY_ID["H-MAN-1"], "net.cloud"),
        (
            SLOT_BY_ID["J-MAN-1"],
            "J-MAN-1",
            DESC_BY_ID["J-MAN-1"],
            "ui.pause_menu",
        ),
    ]
    for mslot, mtid, mdesc, mcap in man_gates:
        auto_eval_man_na.append(
            c_if(
                op_and(
                    op_eq(list_item(l_status_codes, num(mslot)), text("NONE")),
                    op_eq(se_cap_state(text(mcap)), text("unsupported")),
                ),
                [
                    ctrl.call_proc(
                        "RecordResult",
                        [
                            num(mslot),
                            text(mtid),
                            text("NA"),
                            text(mdesc),
                            text("unsupported"),
                            text(f"{mcap} unsupported by build/backend"),
                        ],
                    )
                ],
            )
        )
    # D-MAN-2 is N/A if BOTH audio.dectalk and audio.tts_online are unsupported
    d2_slot = SLOT_BY_ID["D-MAN-2"]
    auto_eval_man_na.append(
        c_if(
            op_and(
                op_eq(list_item(l_status_codes, num(d2_slot)), text("NONE")),
                op_and(
                    op_eq(
                        se_cap_state(text("audio.dectalk")),
                        text("unsupported"),
                    ),
                    op_eq(
                        se_cap_state(text("audio.tts_online")),
                        text("unsupported"),
                    ),
                ),
            ),
            [
                ctrl.call_proc(
                    "RecordResult",
                    [
                        num(d2_slot),
                        text("D-MAN-2"),
                        text("NA"),
                        text(DESC_BY_ID["D-MAN-2"]),
                        text("unsupported"),
                        text("no speech synth backend"),
                    ],
                )
            ],
        )
    )
    ctrl.define_proc(
        "EvaluateManualApplicability",
        [],
        [],
        warp=True,
        body=auto_eval_man_na,
        x=1380,
        y=1320,
    )

    mark_cases: list[Stmt] = []
    for slot, tid, kind, cat, desc in TEST_ROSTER:
        if kind == "MANUAL":
            mark_cases.append(
                c_if(
                    op_eq(v_man_active_slot, num(slot)),
                    [
                        ctrl.call_proc(
                            "RecordResult",
                            [
                                num(slot),
                                text(tid),
                                ctrl.arg("st"),
                                text(desc),
                                ctrl.arg("st"),
                                text(f"manual {desc}"),
                            ],
                        )
                    ],
                )
            )
    ctrl.define_proc(
        "MarkActiveManual",
        ["st"],
        ["PASS"],
        warp=True,
        body=mark_cases
        + [
            c_if(
                op_eq(ctrl.arg("st"), text("PASS")),
                [
                    set_var(v_banner_id, text("BAN_REC_PASS")),
                    set_var(v_top_state, text("TS_PASS")),
                    set_var(v_man_overlay, text("OV_RES_PASS")),
                ],
            ),
            c_if(
                op_eq(ctrl.arg("st"), text("FAIL")),
                [
                    set_var(v_banner_id, text("BAN_REC_FAIL")),
                    set_var(v_top_state, text("TS_FAIL")),
                    set_var(v_man_overlay, text("OV_RES_FAIL")),
                ],
            ),
            c_if(
                op_eq(ctrl.arg("st"), text("SKIP")),
                [
                    set_var(v_banner_id, text("BAN_REC_SKIP")),
                    set_var(v_top_state, text("TS_SKIP")),
                    set_var(v_man_overlay, text("OV_RES_SKIP")),
                ],
            ),
            e_broadcast(bc_refresh_ui),
        ],
        x=1380,
        y=420,
    )

    cat_auto_state_checks: list[Stmt] = [set_var(v_tmp_flag, num(0))]
    for slot, _, kind, cat, _ in TEST_ROSTER:
        if kind == "AUTO":
            cat_auto_state_checks.append(
                c_if(
                    op_and(
                        op_eq(v_cur_cat, text(cat)),
                        op_eq(
                            list_item(l_status_codes, num(slot)), text("FAIL")
                        ),
                    ),
                    [set_var(v_tmp_flag, num(1))],
                )
            )
    cat_auto_state_checks.append(
        c_ifelse(
            op_eq(v_tmp_flag, num(1)),
            [set_var(v_top_state, text("TS_FAIL"))],
            [set_var(v_top_state, text("TS_PASS"))],
        )
    )

    ctrl.define_proc(
        "RunCurrentCatAuto",
        [],
        [],
        warp=False,
        body=[
            set_var(v_abort, num(1)),
            c_wait(num(0.05)),
            e_broadcast_wait(bc_reset_all),
            set_var(v_abort, num(0)),
            set_var(v_busy, num(1)),
            set_var(v_man_overlay, text("NONE")),
            set_var(v_top_state, text("TS_RUNNING")),
            e_broadcast(bc_refresh_ui),
            c_wait(num(0.02)),
            se_log(
                op_join(
                    text("[CATEGORY] Running automated checks for Cat "),
                    v_cur_cat,
                )
            ),
            c_if(
                op_eq(v_cur_cat, text("A")),
                [ctrl.call_proc("Run_Cat_A_Auto", []), l_backdrop("BG_CatA")],
            ),
            c_if(
                op_eq(v_cur_cat, text("B")),
                [ctrl.call_proc("Run_Cat_B_Auto", []), l_backdrop("BG_CatB")],
            ),
            c_if(
                op_eq(v_cur_cat, text("C")),
                [ctrl.call_proc("Run_Cat_C_Auto", []), l_backdrop("BG_CatC")],
            ),
            c_if(
                op_eq(v_cur_cat, text("D")),
                [ctrl.call_proc("Run_Cat_D_Auto", []), l_backdrop("BG_CatD")],
            ),
            c_if(
                op_eq(v_cur_cat, text("E")),
                [ctrl.call_proc("Run_Cat_E_Auto", []), l_backdrop("BG_CatE")],
            ),
            c_if(
                op_eq(v_cur_cat, text("F")),
                [ctrl.call_proc("Run_Cat_F_Auto", []), l_backdrop("BG_CatF")],
            ),
            c_if(
                op_eq(v_cur_cat, text("G")),
                [ctrl.call_proc("Run_Cat_G_Auto", []), l_backdrop("BG_CatG")],
            ),
            c_if(
                op_eq(v_cur_cat, text("H")),
                [ctrl.call_proc("Run_Cat_H_Auto", []), l_backdrop("BG_CatH")],
            ),
            c_if(
                op_eq(v_cur_cat, text("I")),
                [ctrl.call_proc("Run_Cat_I_Auto", []), l_backdrop("BG_CatI")],
            ),
            c_if(
                op_eq(v_cur_cat, text("J")),
                [ctrl.call_proc("Run_Cat_J_Auto", []), l_backdrop("BG_CatJ")],
            ),
        ]
        + cat_auto_state_checks
        + [
            e_broadcast(bc_refresh_ui),
            set_var(v_busy, num(0)),
        ],
        x=1380,
        y=720,
    )

    # Versioned structured logging emitter (se-compat-v1)
    dump_rows_stmts: list[Stmt] = []
    for slot, tid, kind, cat, _ in TEST_ROSTER:
        st_expr = list_item(l_status_codes, num(slot))
        log_status = op_join(text(""), st_expr)  # Wait: replace "NA" -> "N/A"
        row_payload = join_many(
            text("[COMPAT_RESULT] run_id="),
            v_run_id,
            text(f"|id={tid}|cat={cat}|kind={kind}|status="),
        )
        tail_payload = join_many(
            text("|expected="),
            list_item(l_expected, num(slot)),
            text("|actual="),
            list_item(l_actual, num(slot)),
            text("|detail="),
            list_item(l_detail, num(slot)),
        )
        dump_rows_stmts.append(
            c_ifelse(
                op_eq(st_expr, text("PASS")),
                [se_log(join_many(row_payload, text("PASS"), tail_payload))],
                [
                    c_ifelse(
                        op_eq(st_expr, text("FAIL")),
                        [
                            se_error(
                                join_many(
                                    row_payload, text("FAIL"), tail_payload
                                )
                            )
                        ],
                        [
                            c_ifelse(
                                op_eq(st_expr, text("SKIP")),
                                [
                                    se_warn(
                                        join_many(
                                            row_payload,
                                            text("SKIP"),
                                            tail_payload,
                                        )
                                    )
                                ],
                                [
                                    c_ifelse(
                                        op_eq(st_expr, text("NA")),
                                        [
                                            se_warn(
                                                join_many(
                                                    row_payload,
                                                    text("N/A"),
                                                    tail_payload,
                                                )
                                            )
                                        ],
                                        [
                                            se_warn(
                                                join_many(
                                                    text(
                                                        "[COMPAT_PENDING]"
                                                        " run_id="
                                                    ),
                                                    v_run_id,
                                                    text(
                                                        f"|id={tid}|cat={cat}"
                                                        f"|kind={kind}"
                                                    ),
                                                )
                                            )
                                        ],
                                    )
                                ],
                            )
                        ],
                    )
                ],
            )
        )

    total_resolved_expr = op_add(
        op_add(op_add(v_ap, v_af), op_add(v_as, v_ana)),
        op_add(op_add(v_mp, v_mf), op_add(v_ms, v_mna)),
    )
    capability_keys = sorted(CAPABILITY_KEYS)
    capability_parts = [
        capability_keys[index:index + CAPABILITY_CHUNK_SIZE]
        for index in range(0, len(capability_keys), CAPABILITY_CHUNK_SIZE)
    ]
    capability_records = []
    for part_index, keys in enumerate(capability_parts, start=1):
        values = []
        for index, key in enumerate(keys):
            values.extend(
                [
                    text((";" if index else "") + key + "="),
                    se_cap_state(text(key)),
                ]
            )
        capability_records.append(
            se_log(
                join_many(
                    text("[COMPAT_CAPS] run_id="),
                    v_run_id,
                    text(
                        f"|part={part_index}"
                        f"|parts={len(capability_parts)}|snapshot="
                    ),
                    *values,
                )
            )
        )

    ctrl.define_proc(
        "DumpSummaryToLog",
        [],
        [],
        warp=True,
        body=[
            chg_var(v_run_seq, num(1)),
            set_var(v_run_id, op_join(text("compat-"), v_run_seq)),
            ctrl.call_proc("EvaluateManualApplicability", []),
            ctrl.call_proc("RecomputeCounts", []),
            se_log(
                join_many(
                    text(f"[COMPAT_START] schema={SCHEMA_VERSION}|run_id="),
                    v_run_id,
                    text("|platform="),
                    se_metadata(text("platform.name")),
                    text("|build="),
                    se_metadata(text("platform.build_config")),
                    text("|renderer="),
                    se_metadata(text("renderer.name")),
                    text("|audio="),
                    se_metadata(text("audio.backend")),
                    text("|jit="),
                    se_metadata(text("jit.backend")),
                    text("|exec="),
                    se_metadata(text("execution.mode")),
                    text("|res="),
                    se_metadata(text("stage.width")),
                    text("x"),
                    se_metadata(text("stage.height")),
                    text("|fb="),
                    se_metadata(text("display.width")),
                    text("x"),
                    se_metadata(text("display.height")),
                )
            ),
        ]
        + capability_records
        + dump_rows_stmts
        + [
            se_log(
                join_many(
                    text("[COMPAT_SUMMARY] run_id="),
                    v_run_id,
                    text("|auto_pass="),
                    v_ap,
                    text("|auto_fail="),
                    v_af,
                    text("|auto_skip="),
                    v_as,
                    text("|auto_na="),
                    v_ana,
                    text("|man_pass="),
                    v_mp,
                    text("|man_fail="),
                    v_mf,
                    text("|man_skip="),
                    v_ms,
                    text("|man_na="),
                    v_mna,
                    text("|total="),
                    total_resolved_expr,
                )
            ),
        ],
        x=1380,
        y=1040,
    )

    ctrl.define_proc(
        "UpdateSummaryTopState",
        [],
        [],
        warp=True,
        body=[
            c_ifelse(
                op_gt(op_add(v_af, v_mf), num(0)),
                [set_var(v_top_state, text("TS_FAIL"))],
                [
                    c_ifelse(
                        op_and(
                            op_eq(
                                op_add(v_ap, op_add(v_as, v_ana)),
                                num(AUTO_COUNT),
                            ),
                            op_and(op_eq(v_as, num(0)), op_eq(v_ms, num(0))),
                        ),
                        [set_var(v_top_state, text("TS_ALL_PASS"))],
                        [
                            c_ifelse(
                                op_gt(
                                    op_add(
                                        op_add(v_ap, v_mp),
                                        op_add(
                                            op_add(v_as, v_ms),
                                            op_add(v_ana, v_mna),
                                        ),
                                    ),
                                    num(0),
                                ),
                                [set_var(v_top_state, text("TS_PARTIAL"))],
                                [set_var(v_top_state, text("TS_READY"))],
                            )
                        ],
                    )
                ],
            ),
        ],
        x=1380,
        y=1480,
    )

    ctrl.define_proc(
        "RunAllAutomated",
        [],
        [],
        warp=False,
        body=[
            set_var(v_abort, num(1)),
            c_wait(num(0.05)),
            set_var(v_busy, num(1)),
            set_var(v_mode, text("AUTO_RUN")),
            set_var(v_man_overlay, text("NONE")),
            set_var(v_top_state, text("TS_RUNNING")),
            l_backdrop("BG_Auto"),
            set_var(v_banner_id, text("BAN_AUTO_RUN")),
            e_broadcast(bc_refresh_ui),
            c_wait(num(0.02)),
            ctrl.call_proc("Run_Cat_A_Auto", []),
            ctrl.call_proc("Run_Cat_B_Auto", []),
            ctrl.call_proc("Run_Cat_C_Auto", []),
            ctrl.call_proc("Run_Cat_D_Auto", []),
            ctrl.call_proc("Run_Cat_E_Auto", []),
            ctrl.call_proc("Run_Cat_F_Auto", []),
            ctrl.call_proc("Run_Cat_G_Auto", []),
            ctrl.call_proc("Run_Cat_H_Auto", []),
            ctrl.call_proc("Run_Cat_I_Auto", []),
            ctrl.call_proc("Run_Cat_J_Auto", []),
            e_broadcast_wait(bc_reset_all),
            ctrl.call_proc("DumpSummaryToLog", []),
            set_var(v_mode, text("SUMMARY")),
            set_var(v_sum_page, num(1)),
            set_var(v_sum_row, num(1)),
            l_backdrop("BG_Summary"),
            set_var(v_banner_id, text("BAN_SUMMARY")),
            ctrl.call_proc("UpdateSummaryTopState", []),
            e_broadcast(bc_refresh_ui),
            set_var(v_busy, num(0)),
        ],
        x=1720,
        y=20,
    )

    open_cat_bds: list[Stmt] = []
    for cid, _, bg_name, _, _ in CATEGORIES:
        open_cat_bds.append(
            c_if(op_eq(v_cur_cat, text(cid)), [l_backdrop(bg_name)])
        )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_open_cat.name, bc_open_cat.id]},
        body=[
            set_var(v_abort, num(1)),
            c_wait(num(0.05)),
            set_var(v_mode, text("CATEGORY")),
        ]
        + open_cat_bds
        + [
            e_broadcast(bc_refresh_ui),
            ctrl.call_proc("RunCurrentCatAuto", []),
            ctrl.call_proc("Start_Cat_Manual", []),
        ],
        x=1720,
        y=540,
    )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [bc_run_all_auto.name, bc_run_all_auto.id]
        },
        body=[
            c_if(
                op_eq(v_busy, num(0)), [ctrl.call_proc("RunAllAutomated", [])]
            ),
        ],
        x=1720,
        y=820,
    )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [
                bc_dump_summary_log.name,
                bc_dump_summary_log.id,
            ]
        },
        body=[
            ctrl.call_proc("DumpSummaryToLog", []),
        ],
        x=1720,
        y=940,
    )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_skip_man.name, bc_skip_man.id]},
        body=[
            c_if(
                op_eq(v_busy, num(0)),
                [ctrl.call_proc("MarkActiveManual", [text("SKIP")])],
            ),
        ],
        x=1720,
        y=1000,
    )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={
            "BROADCAST_OPTION": [bc_run_cat_auto.name, bc_run_cat_auto.id]
        },
        body=[
            c_if(
                op_eq(v_busy, num(0)),
                [
                    c_ifelse(
                        op_or(
                            op_eq(v_cur_cat, text("E")),
                            op_eq(v_cur_cat, text("F")),
                        ),
                        [ctrl.call_proc("RunCurrentCatAuto", [])],
                        [ctrl.call_proc("MarkActiveManual", [text("PASS")])],
                    ),
                ],
            ),
        ],
        x=1720,
        y=1060,
    )

    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_run_cat_man.name, bc_run_cat_man.id]},
        body=[
            c_if(
                op_eq(v_busy, num(0)),
                [
                    c_ifelse(
                        op_or(
                            op_eq(v_cur_cat, text("E")),
                            op_eq(v_cur_cat, text("F")),
                        ),
                        [ctrl.call_proc("RunCurrentCatAuto", [])],
                        [ctrl.call_proc("MarkActiveManual", [text("FAIL")])],
                    ),
                ],
            ),
        ],
        x=1720,
        y=1200,
    )

    # RT / Space / Action secondary subtest handler
    b_lab_banner_updates = [
        c_if(
            op_eq(v_fx_mode, num(m)),
            [set_var(v_banner_id, text(f"BAN_B_MAN2_{m}"))],
        )
        for m in range(8)
    ]
    ctrl.add_hat(
        "event_whenbroadcastreceived",
        fields={"BROADCAST_OPTION": [bc_man_next.name, bc_man_next.id]},
        body=[
            c_if(
                op_eq(v_cur_cat, text("B")),
                _gate_manual_cap(
                    "display.window_framebuffer",
                    SLOT_BY_ID["B-MAN-2"],
                    "B-MAN-2",
                    DESC_BY_ID["B-MAN-2"],
                    [
                        e_broadcast(bc_stop_B1_man),
                        c_ifelse(
                            op_eq(
                                v_man_active_slot, num(SLOT_BY_ID["B-MAN-1"])
                            ),
                            [set_var(v_fx_mode, num(0))],
                            [
                                set_var(
                                    v_fx_mode,
                                    op_mod(op_add(v_fx_mode, num(1)), num(8)),
                                )
                            ],
                        ),
                        set_var(v_man_active_slot, num(SLOT_BY_ID["B-MAN-2"])),
                        set_var(v_man_overlay, text("NONE")),
                        set_var(v_top_state, text("TS_DONE")),
                    ]
                    + b_lab_banner_updates
                    + [
                        e_broadcast(bc_refresh_ui),
                        e_broadcast(bc_run_B_man2),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("D")),
                _gate_manual_cap(
                    "audio.output",
                    SLOT_BY_ID["D-MAN-2"],
                    "D-MAN-2",
                    DESC_BY_ID["D-MAN-2"],
                    [
                        c_ifelse(
                            op_or(
                                op_eq(
                                    se_cap_state(text("audio.dectalk")),
                                    text("available"),
                                ),
                                op_eq(
                                    se_cap_state(text("audio.tts_online")),
                                    text("available"),
                                ),
                            ),
                            [
                                set_var(v_banner_id, text("BAN_D_MAN2")),
                                set_var(v_man_overlay, text("NONE")),
                                set_var(v_top_state, text("TS_RUNNING")),
                                e_broadcast(bc_refresh_ui),
                                e_broadcast(bc_run_D_man2),
                            ],
                            [
                                c_ifelse(
                                    _any_cap_invalid(
                                        ["audio.dectalk", "audio.tts_online"]
                                    ),
                                    [
                                        ctrl.call_proc(
                                            "RecordResult",
                                            [
                                                num(SLOT_BY_ID["D-MAN-2"]),
                                                text("D-MAN-2"),
                                                text("FAIL"),
                                                text(DESC_BY_ID["D-MAN-2"]),
                                                text(
                                                    "invalid_capability_state"
                                                ),
                                                text(
                                                    "invalid or missing speech"
                                                    " capability state"
                                                ),
                                            ],
                                        ),
                                        set_var(
                                            v_banner_id, text("BAN_REC_FAIL")
                                        ),
                                        set_var(v_top_state, text("TS_FAIL")),
                                        set_var(
                                            v_man_overlay, text("OV_RES_FAIL")
                                        ),
                                        e_broadcast(bc_refresh_ui),
                                    ],
                                    [
                                        c_ifelse(
                                            op_and(
                                                op_eq(
                                                    se_cap_state(
                                                        text("audio.dectalk")
                                                    ),
                                                    text("unsupported"),
                                                ),
                                                op_eq(
                                                    se_cap_state(
                                                        text(
                                                            "audio.tts_online"
                                                        )
                                                    ),
                                                    text("unsupported"),
                                                ),
                                            ),
                                            [
                                                ctrl.call_proc(
                                                    "RecordResult",
                                                    [
                                                        num(
                                                            SLOT_BY_ID[
                                                                "D-MAN-2"
                                                            ]
                                                        ),
                                                        text("D-MAN-2"),
                                                        text("NA"),
                                                        text(
                                                            DESC_BY_ID[
                                                                "D-MAN-2"
                                                            ]
                                                        ),
                                                        text("unsupported"),
                                                        text(
                                                            "no speech synth"
                                                            " backend"
                                                        ),
                                                    ],
                                                ),
                                                set_var(
                                                    v_top_state, text("TS_NA")
                                                ),
                                                set_var(
                                                    v_man_overlay,
                                                    text("OV_RES_NA"),
                                                ),
                                                e_broadcast(bc_refresh_ui),
                                            ],
                                            [
                                                ctrl.call_proc(
                                                    "RecordResult",
                                                    [
                                                        num(
                                                            SLOT_BY_ID[
                                                                "D-MAN-2"
                                                            ]
                                                        ),
                                                        text("D-MAN-2"),
                                                        text("SKIP"),
                                                        text(
                                                            DESC_BY_ID[
                                                                "D-MAN-2"
                                                            ]
                                                        ),
                                                        text(
                                                            "compiled_"
                                                            "unavailable"
                                                        ),
                                                        text(
                                                            "speech synth"
                                                            " unavailable at"
                                                            " runtime"
                                                        ),
                                                    ],
                                                ),
                                                set_var(
                                                    v_top_state,
                                                    text("TS_SKIP"),
                                                ),
                                                set_var(
                                                    v_man_overlay,
                                                    text("OV_RES_SKIP"),
                                                ),
                                                e_broadcast(bc_refresh_ui),
                                            ],
                                        )
                                    ],
                                )
                            ],
                        ),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("G")),
                _gate_manual_cap(
                    "input.software_keyboard",
                    SLOT_BY_ID["G-MAN-2"],
                    "G-MAN-2",
                    DESC_BY_ID["G-MAN-2"],
                    [
                        set_var(v_banner_id, text("BAN_G_MAN2")),
                        set_var(v_man_overlay, text("NONE")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_refresh_ui),
                        chg_var(v_kb_step, num(1)),
                        c_if(
                            op_gt(v_kb_step, num(5)),
                            [set_var(v_kb_step, num(1))],
                        ),
                        c_if(
                            op_eq(v_kb_step, num(1)),
                            [
                                s_ask(
                                    text("G-MAN-2 (1/5): Type ASCII: Hello SE")
                                )
                            ],
                        ),
                        c_if(
                            op_eq(v_kb_step, num(2)),
                            [
                                s_ask(
                                    text(
                                        "G-MAN-2 (2/5): Type Num+Space: 360"
                                        " 480 0"
                                    )
                                )
                            ],
                        ),
                        c_if(
                            op_eq(v_kb_step, num(3)),
                            [
                                s_ask(
                                    text(
                                        "G-MAN-2 (3/5): Type Punct: A+B=C!"
                                        " @#$_?"
                                    )
                                )
                            ],
                        ),
                        c_if(
                            op_eq(v_kb_step, num(4)),
                            [
                                s_ask(
                                    text("G-MAN-2 (4/5): Type Unicode: café ★")
                                )
                            ],
                        ),
                        c_if(
                            op_eq(v_kb_step, num(5)),
                            [
                                s_ask(
                                    text(
                                        "G-MAN-2 (5/5): Cancel to test safe"
                                        " return"
                                    )
                                )
                            ],
                        ),
                        se_log(
                            join_many(
                                text("[KEYBOARD] G-MAN-2 step="),
                                v_kb_step,
                                text(" answer="),
                                s_answer(),
                            )
                        ),
                        set_var(v_top_state, text("TS_DONE")),
                        c_if(
                            op_eq(v_kb_step, num(5)),
                            [set_var(v_man_overlay, text("OV_DONE_ASK"))],
                        ),
                        e_broadcast(bc_refresh_ui),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("H")),
                _gate_manual_cap(
                    "net.cloud",
                    SLOT_BY_ID["H-MAN-1"],
                    "H-MAN-1",
                    DESC_BY_ID["H-MAN-1"],
                    [
                        set_var(v_man_overlay, text("NONE")),
                        set_var(v_top_state, text("TS_RUNNING")),
                        e_broadcast(bc_refresh_ui),
                        set_var(
                            v_cloud_ping, op_add(op_round(s_timer()), num(100))
                        ),
                        c_wait(num(0.4)),
                        set_var(
                            v_actor_str1,
                            tr_get(text("Compatibility test ready"), "fr"),
                        ),
                        se_log(
                            join_many(
                                text("[NET] H-MAN-1 fr="),
                                v_actor_str1,
                                text(" cloud="),
                                v_cloud_ping,
                            )
                        ),
                        c_if(
                            op_eq(v_mode, text("CATEGORY")),
                            [
                                set_var(v_top_state, text("TS_DONE")),
                                set_var(v_man_overlay, text("OV_DONE_CLOUD")),
                                e_broadcast(bc_refresh_ui),
                            ],
                        ),
                    ],
                ),
            ),
            c_if(
                op_eq(v_cur_cat, text("I")),
                [
                    set_var(v_man_active_slot, num(SLOT_BY_ID["I-MAN-1"])),
                    set_var(v_man_overlay, text("NONE")),
                    set_var(v_top_state, text("TS_RUNNING")),
                    c_ifelse(
                        op_eq(v_stress_tier, text("LIGHT")),
                        [
                            set_var(v_stress_tier, text("MEDIUM")),
                            set_var(v_banner_id, text("BAN_I_MEDIUM")),
                        ],
                        [
                            c_ifelse(
                                op_eq(v_stress_tier, text("MEDIUM")),
                                [
                                    set_var(v_stress_tier, text("HEAVY")),
                                    set_var(v_banner_id, text("BAN_I_HEAVY")),
                                ],
                                [
                                    set_var(v_stress_tier, text("LIGHT")),
                                    set_var(v_banner_id, text("BAN_I_LIGHT")),
                                ],
                            )
                        ],
                    ),
                    e_broadcast(bc_refresh_ui),
                    e_broadcast(bc_stress_step),
                ],
            ),
            c_if(
                op_eq(v_cur_cat, text("J")),
                [
                    c_ifelse(
                        op_eq(v_man_active_slot, num(SLOT_BY_ID["J-MAN-1"])),
                        [
                            set_var(
                                v_man_active_slot, num(SLOT_BY_ID["J-MAN-2"])
                            ),
                            set_var(v_banner_id, text("BAN_J_MAN2")),
                            set_var(v_top_state, text("TS_READY")),
                        ],
                        _gate_manual_cap(
                            "ui.pause_menu",
                            SLOT_BY_ID["J-MAN-1"],
                            "J-MAN-1",
                            DESC_BY_ID["J-MAN-1"],
                            [
                                set_var(v_banner_id, text("BAN_J_MAN1")),
                                set_var(v_top_state, text("TS_READY")),
                            ],
                        ),
                    ),
                    set_var(v_man_overlay, text("NONE")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
        ],
        x=2040,
        y=20,
    )

    ctrl.add_hat(
        "makeymakey_whenMakeyKeyPressed",
        fields={"KEY": ["SPACE", None]},
        body=[
            chg_var(v_global_x, num(0)),
        ],
        x=2040,
        y=540,
    )

    jump_cases: list[Stmt] = []
    for slot, tid, kind, cat, desc in TEST_ROSTER:
        cat_idx_for_cat = next(
            i
            for i, (cid, _, _, _, _) in enumerate(CATEGORIES, start=1)
            if cid == cat
        )
        jump_cases.append(
            c_if(
                op_eq(v_sum_slot, num(slot)),
                [
                    set_var(v_cat_idx, num(cat_idx_for_cat)),
                    set_var(v_cur_cat, text(cat)),
                ],
            )
        )

    sync_cat_from_idx: list[Stmt] = []
    for idx, (cid, _, _, _, _) in enumerate(CATEGORIES, start=1):
        sync_cat_from_idx.append(
            c_if(op_eq(v_cat_idx, num(idx)), [set_var(v_cur_cat, text(cid))])
        )

    # Multi-input navigation loop (Controller OR Keyboard OR Click/Touch
    # buttons)
    ctrl.add_hat(
        "event_whenflagclicked",
        body=[
            e_broadcast_wait(bc_reset_all),
            set_var(v_abort, num(0)),
            set_var(v_busy, num(0)),
            set_var(v_cat_idx, num(1)),
            set_var(v_cur_cat, text("A")),
            set_var(v_sum_page, num(1)),
            set_var(v_sum_row, num(1)),
            set_var(v_stress_tier, text("LIGHT")),
            set_var(v_kb_step, num(0)),
            c_ifelse(
                op_eq(v_auto_autorun_flag, num(1)),
                [ctrl.call_proc("RunAllAutomated", [])],
                [
                    set_var(v_mode, text("TITLE")),
                    l_backdrop("BG_Title"),
                    set_var(v_banner_id, text("BAN_TITLE")),
                    set_var(v_top_state, text("TS_READY")),
                    set_var(v_man_overlay, text("NONE")),
                    e_broadcast(bc_refresh_ui),
                ],
            ),
            c_forever(
                [
                    c_if(
                        op_and(op_eq(v_busy, num(0)), op_not(k_pressed("l"))),
                        [
                            c_if(
                                op_eq(v_mode, text("TITLE")),
                                [
                                    c_if(
                                        nav_any_key("a", "enter", "1"),
                                        [
                                            set_var(v_mode, text("MENU")),
                                            l_backdrop("BG_Menu"),
                                            set_var(
                                                v_banner_id, text("BAN_MENU")
                                            ),
                                            set_var(
                                                v_top_state, text("TS_READY")
                                            ),
                                            set_var(
                                                v_man_overlay, text("NONE")
                                            ),
                                            e_broadcast(bc_refresh_ui),
                                            c_wait_until(
                                                op_not(
                                                    nav_any_key(
                                                        "a", "enter", "1"
                                                    )
                                                )
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("x", "2"),
                                        [
                                            e_broadcast(bc_run_all_auto),
                                            c_wait_until(
                                                op_not(nav_any_key("x", "2"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("y", "3"),
                                        [
                                            set_var(v_mode, text("SUMMARY")),
                                            l_backdrop("BG_Summary"),
                                            set_var(
                                                v_banner_id,
                                                text("BAN_SUMMARY"),
                                            ),
                                            ctrl.call_proc(
                                                "EvaluateManualApplicability",
                                                [],
                                            ),
                                            ctrl.call_proc(
                                                "UpdateSummaryTopState", []
                                            ),
                                            e_broadcast(bc_refresh_ui),
                                            c_wait_until(
                                                op_not(nav_any_key("y", "3"))
                                            ),
                                        ],
                                    ),
                                ],
                            ),
                            c_if(
                                op_eq(v_mode, text("MENU")),
                                [
                                    c_if(
                                        nav_any_key("up arrow", "u", "w"),
                                        [
                                            c_if(
                                                op_gt(v_cat_idx, num(2)),
                                                [chg_var(v_cat_idx, num(-2))],
                                            ),
                                        ]
                                        + sync_cat_from_idx
                                        + [
                                            e_broadcast(bc_refresh_ui),
                                            c_wait(num(0.16)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("down arrow", "h", "s"),
                                        [
                                            c_if(
                                                op_lt(v_cat_idx, num(9)),
                                                [chg_var(v_cat_idx, num(2))],
                                            ),
                                        ]
                                        + sync_cat_from_idx
                                        + [
                                            e_broadcast(bc_refresh_ui),
                                            c_wait(num(0.16)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("left arrow", "g"),
                                        [
                                            c_if(
                                                op_eq(
                                                    op_mod(v_cat_idx, num(2)),
                                                    num(0),
                                                ),
                                                [chg_var(v_cat_idx, num(-1))],
                                            ),
                                        ]
                                        + sync_cat_from_idx
                                        + [
                                            e_broadcast(bc_refresh_ui),
                                            c_wait(num(0.16)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("right arrow", "j", "d"),
                                        [
                                            c_if(
                                                op_eq(
                                                    op_mod(v_cat_idx, num(2)),
                                                    num(1),
                                                ),
                                                [chg_var(v_cat_idx, num(1))],
                                            ),
                                        ]
                                        + sync_cat_from_idx
                                        + [
                                            e_broadcast(bc_refresh_ui),
                                            c_wait(num(0.16)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("a", "enter", "1"),
                                        [
                                            e_broadcast(bc_open_cat),
                                            c_wait_until(
                                                op_not(
                                                    nav_any_key(
                                                        "a", "enter", "1"
                                                    )
                                                )
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("x", "2"),
                                        [
                                            e_broadcast(bc_run_all_auto),
                                            c_wait_until(
                                                op_not(nav_any_key("x", "2"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("y", "3"),
                                        [
                                            set_var(v_mode, text("SUMMARY")),
                                            l_backdrop("BG_Summary"),
                                            set_var(
                                                v_banner_id,
                                                text("BAN_SUMMARY"),
                                            ),
                                            ctrl.call_proc(
                                                "EvaluateManualApplicability",
                                                [],
                                            ),
                                            ctrl.call_proc(
                                                "UpdateSummaryTopState", []
                                            ),
                                            e_broadcast(bc_refresh_ui),
                                            c_wait_until(
                                                op_not(nav_any_key("y", "3"))
                                            ),
                                        ],
                                    ),
                                ],
                            ),
                            c_if(
                                op_eq(v_mode, text("CATEGORY")),
                                [
                                    c_if(
                                        nav_any_key("a", "1"),
                                        [
                                            e_broadcast(bc_run_cat_auto),
                                            c_wait_until(
                                                op_not(nav_any_key("a", "1"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("x", "2"),
                                        [
                                            e_broadcast(bc_run_cat_man),
                                            c_wait_until(
                                                op_not(nav_any_key("x", "2"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("y", "3"),
                                        [
                                            c_ifelse(
                                                op_or(
                                                    op_eq(
                                                        v_cur_cat, text("E")
                                                    ),
                                                    op_eq(
                                                        v_cur_cat, text("F")
                                                    ),
                                                ),
                                                [
                                                    set_var(
                                                        v_mode, text("SUMMARY")
                                                    ),
                                                    l_backdrop("BG_Summary"),
                                                    set_var(
                                                        v_banner_id,
                                                        text("BAN_SUMMARY"),
                                                    ),
                                                    e_broadcast_wait(
                                                        bc_reset_all
                                                    ),
                                                    ctrl.call_proc(
                                                        "EvaluateManual"
                                                        "Applicability",
                                                        [],
                                                    ),
                                                    ctrl.call_proc(
                                                        "UpdateSummary"
                                                        "TopState",
                                                        [],
                                                    ),
                                                    e_broadcast(bc_refresh_ui),
                                                ],
                                                [
                                                    ctrl.call_proc(
                                                        "MarkActiveManual",
                                                        [text("SKIP")],
                                                    )
                                                ],
                                            ),
                                            c_wait_until(
                                                op_not(nav_any_key("y", "3"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("f", "space"),
                                        [
                                            e_broadcast(bc_man_next),
                                            c_wait_until(
                                                op_not(
                                                    nav_any_key("f", "space")
                                                )
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("0", "b"),
                                        [
                                            set_var(v_abort, num(1)),
                                            set_var(v_mode, text("MENU")),
                                            l_backdrop("BG_Menu"),
                                            set_var(
                                                v_banner_id, text("BAN_MENU")
                                            ),
                                            set_var(
                                                v_top_state, text("TS_READY")
                                            ),
                                            set_var(
                                                v_man_overlay, text("NONE")
                                            ),
                                            e_broadcast_wait(bc_reset_all),
                                            e_broadcast(bc_refresh_ui),
                                            c_wait_until(
                                                op_not(nav_any_key("0", "b"))
                                            ),
                                        ],
                                    ),
                                ],
                            ),
                            c_if(
                                op_eq(v_mode, text("SUMMARY")),
                                [
                                    c_if(
                                        nav_any_key("up arrow", "u", "w"),
                                        [
                                            c_ifelse(
                                                op_gt(v_sum_row, num(1)),
                                                [chg_var(v_sum_row, num(-1))],
                                                [
                                                    c_if(
                                                        op_gt(
                                                            v_sum_page, num(1)
                                                        ),
                                                        [
                                                            chg_var(
                                                                v_sum_page,
                                                                num(-1),
                                                            ),
                                                            set_var(
                                                                v_sum_row,
                                                                num(8),
                                                            ),
                                                        ],
                                                    )
                                                ],
                                            ),
                                            e_broadcast(bc_refresh_summary),
                                            c_wait(num(0.14)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("down arrow", "h", "s"),
                                        [
                                            c_ifelse(
                                                op_lt(
                                                    v_sum_row, max_row_on_page
                                                ),
                                                [chg_var(v_sum_row, num(1))],
                                                [
                                                    c_if(
                                                        op_lt(
                                                            v_sum_page,
                                                            num(N_PAGES),
                                                        ),
                                                        [
                                                            chg_var(
                                                                v_sum_page,
                                                                num(1),
                                                            ),
                                                            set_var(
                                                                v_sum_row,
                                                                num(1),
                                                            ),
                                                        ],
                                                    )
                                                ],
                                            ),
                                            e_broadcast(bc_refresh_summary),
                                            c_wait(num(0.14)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("left arrow", "g"),
                                        [
                                            c_ifelse(
                                                op_gt(v_sum_page, num(1)),
                                                [chg_var(v_sum_page, num(-1))],
                                                [
                                                    set_var(
                                                        v_sum_page,
                                                        num(N_PAGES),
                                                    )
                                                ],
                                            ),
                                            clamp_sum_row,
                                            e_broadcast(bc_refresh_summary),
                                            c_wait(num(0.18)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key(
                                            "right arrow", "j", "d", "f"
                                        ),
                                        [
                                            set_var(
                                                v_sum_page,
                                                op_add(
                                                    op_mod(
                                                        v_sum_page,
                                                        num(N_PAGES),
                                                    ),
                                                    num(1),
                                                ),
                                            ),
                                            clamp_sum_row,
                                            e_broadcast(bc_refresh_summary),
                                            c_wait(num(0.18)),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("a", "enter", "1"),
                                        [
                                            set_var(
                                                v_sum_slot,
                                                op_add(
                                                    op_mul(
                                                        op_sub(
                                                            v_sum_page, num(1)
                                                        ),
                                                        num(8),
                                                    ),
                                                    v_sum_row,
                                                ),
                                            ),
                                        ]
                                        + jump_cases
                                        + [
                                            e_broadcast(bc_open_cat),
                                            c_wait_until(
                                                op_not(
                                                    nav_any_key(
                                                        "a", "enter", "1"
                                                    )
                                                )
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("x", "2"),
                                        [
                                            e_broadcast(bc_run_all_auto),
                                            c_wait_until(
                                                op_not(nav_any_key("x", "2"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("y", "3"),
                                        [
                                            ctrl.call_proc(
                                                "DumpSummaryToLog", []
                                            ),
                                            c_wait_until(
                                                op_not(nav_any_key("y", "3"))
                                            ),
                                        ],
                                    ),
                                    c_if(
                                        nav_any_key("0", "b"),
                                        [
                                            set_var(v_mode, text("MENU")),
                                            l_backdrop("BG_Menu"),
                                            set_var(
                                                v_banner_id, text("BAN_MENU")
                                            ),
                                            set_var(
                                                v_top_state, text("TS_READY")
                                            ),
                                            set_var(
                                                v_man_overlay, text("NONE")
                                            ),
                                            e_broadcast(bc_refresh_ui),
                                            c_wait_until(
                                                op_not(nav_any_key("0", "b"))
                                            ),
                                        ],
                                    ),
                                ],
                            ),
                        ],
                    ),
                    c_if(
                        op_and(op_eq(v_busy, num(1)), nav_any_key("0", "b")),
                        [
                            set_var(v_abort, num(1)),
                            se_warn(text("[STRESS] Abort requested")),
                        ],
                    ),
                    c_wait(num(0.02)),
                ]
            ),
        ],
        x=2040,
        y=720,
    )

    return pb, pb.assets


def write_deliverables(out_dir: Path, emit_smoke: bool = False):
    """Generate the packed suite, its unpacked form, and toolchain metadata."""
    out_dir.mkdir(parents=True, exist_ok=True)
    pb, assets = build_suite(autorun_on_start=False)
    project = pb.build_project_json()
    errors = validate_project(project, assets)
    if errors:
        raise ValueError("Project validation failed: " + "; ".join(errors))
    if project.get("monitors"):
        raise ValueError("The compatibility suite must not contain monitors")
    files = {
        "project.json": json.dumps(
            project, indent=2, ensure_ascii=False
        ).encode("utf-8"),
        **assets,
    }
    packed = out_dir / "ScratchEverywhereCompatSuite.sb3"
    write_project_archive(packed, files)
    write_unpacked_project(out_dir / packed.stem, files)
    if emit_smoke:
        smoke, smoke_assets = build_suite(autorun_on_start=True)
        smoke_project = smoke.build_project_json()
        errors = validate_project(smoke_project, smoke_assets)
        if errors:
            raise ValueError("Smoke project validation failed: " + str(errors))
        write_project_archive(
            out_dir / "ScratchEverywhereCompatSuite_smoke_autorun.sb3",
            {
                "project.json": json.dumps(
                    smoke_project, ensure_ascii=False
                ).encode("utf-8"),
                **smoke_assets,
            },
        )
    metadata = {
        "sha256": hashlib.sha256(packed.read_bytes()).hexdigest(),
        "tests": TOTAL_TESTS,
        "automated": AUTO_COUNT,
        "manual": MAN_COUNT,
        "python": platform.python_version(),
        "pillow": PIL.__version__,
        "zlib": zlib.ZLIB_RUNTIME_VERSION,
        "fonts": {
            key: hashlib.sha256(Path(value).read_bytes()).hexdigest()
            for key, value in {
                "regular": assets_gen.FONT_REG_PATH,
                "bold": assets_gen.FONT_BOLD_PATH,
            }.items()
        },
    }
    (out_dir / "GENERATION.json").write_text(
        json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
    )
    print(f"Generated {packed} (SHA-256={metadata['sha256']})")
    return metadata


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=OUT_DIR)
    parser.add_argument("--emit-smoke", action="store_true")
    parser.add_argument("--font-regular", type=Path)
    parser.add_argument("--font-bold", type=Path)
    args = parser.parse_args()
    if args.font_regular:
        assets_gen.FONT_REG_PATH = str(args.font_regular)
    if args.font_bold:
        assets_gen.FONT_BOLD_PATH = str(args.font_bold)
    try:
        write_deliverables(args.out, args.emit_smoke)
    except (OSError, ValueError, RuntimeError) as error:
        parser.error(str(error))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
