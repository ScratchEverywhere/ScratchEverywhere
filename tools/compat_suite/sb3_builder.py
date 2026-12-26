#!/usr/bin/env python3
"""Type-safe Scratch 3 (.sb3) project AST & project.json builder with
strict validation."""

import json
import hashlib
import base64
import re
import zipfile
from pathlib import Path
from typing import Any

SUPPORTED_EXTENSIONS = {
    "pen",
    "music",
    "text2speech",
    "nishiowoDectalk",
    "translate",
    "makeymakey",
}


class VarRef:
    def __init__(self, vid: str, name: str):
        self.id = vid
        self.name = name


class ListRef:
    def __init__(self, lid: str, name: str):
        self.id = lid
        self.name = name


class BroadcastRef:
    def __init__(self, bid: str, name: str):
        self.id = bid
        self.name = name


class BlockExpr:
    def __init__(
        self,
        opcode: str,
        inputs: dict[str, Any] | None = None,
        fields: dict[str, list] | None = None,
        mutation: dict | None = None,
    ):
        self.opcode = opcode
        self.inputs = inputs or {}
        self.fields = fields or {}
        self.mutation = mutation


class Stmt:
    def __init__(
        self,
        opcode: str,
        inputs: dict[str, Any] | None = None,
        fields: dict[str, list] | None = None,
        substack: list | None = None,
        substack2: list | None = None,
        mutation: dict | None = None,
    ):
        self.opcode = opcode
        self.inputs = inputs or {}
        self.fields = fields or {}
        self.substack = substack
        self.substack2 = substack2
        self.mutation = mutation


# Convenient expression & primitive helpers
def num(v: int | float) -> list:
    return [4, str(v)]


def whole_num(v: int) -> list:
    return [6, str(v)]


def angle(v: int | float) -> list:
    return [8, str(v)]


def color_lit(hex_str: str) -> list:
    return [9, hex_str]


def text(v: str) -> list:
    return [10, str(v)]


def menu(opcode: str, field_name: str, val: str) -> BlockExpr:
    return BlockExpr(opcode, {}, {field_name: [str(val), None]})


def expr(
    opcode: str,
    inputs: dict[str, Any] | None = None,
    fields: dict[str, list] | None = None,
) -> BlockExpr:
    return BlockExpr(opcode, inputs, fields)


def stmt(
    opcode: str,
    inputs: dict[str, Any] | None = None,
    fields: dict[str, list] | None = None,
    substack: list | None = None,
    substack2: list | None = None,
    mutation: dict | None = None,
) -> Stmt:
    return Stmt(opcode, inputs, fields, substack, substack2, mutation)


# Operator shortcuts
def op_add(a, b):
    return expr("operator_add", {"NUM1": a, "NUM2": b})


def op_sub(a, b):
    return expr("operator_subtract", {"NUM1": a, "NUM2": b})


def op_mul(a, b):
    return expr("operator_multiply", {"NUM1": a, "NUM2": b})


def op_div(a, b):
    return expr("operator_divide", {"NUM1": a, "NUM2": b})


def op_mod(a, b):
    return expr("operator_mod", {"NUM1": a, "NUM2": b})


def op_round(a):
    return expr("operator_round", {"NUM": a})


def op_rand(a, b):
    return expr("operator_random", {"FROM": a, "TO": b})


def op_math(fn, a):
    return expr("operator_mathop", {"NUM": a}, {"OPERATOR": [str(fn), None]})


def op_join(a, b):
    return expr("operator_join", {"STRING1": a, "STRING2": b})


def op_letter(i, s):
    return expr("operator_letter_of", {"LETTER": i, "STRING": s})


def op_len(s):
    return expr("operator_length", {"STRING": s})


def op_contains(s1, s2):
    return expr("operator_contains", {"STRING1": s1, "STRING2": s2})


def op_eq(a, b):
    return expr("operator_equals", {"OPERAND1": a, "OPERAND2": b})


def op_gt(a, b):
    return expr("operator_gt", {"OPERAND1": a, "OPERAND2": b})


def op_lt(a, b):
    return expr("operator_lt", {"OPERAND1": a, "OPERAND2": b})


def op_and(a, b):
    return expr("operator_and", {"OPERAND1": a, "OPERAND2": b})


def op_or(a, b):
    return expr("operator_or", {"OPERAND1": a, "OPERAND2": b})


def op_not(a):
    return expr("operator_not", {"OPERAND": a})


def join_many(*parts):
    assert len(parts) >= 1
    acc = parts[0]
    for p in parts[1:]:
        acc = op_join(acc, p)
    return acc


# Control / Events shortcuts
def c_if(cond, body):
    return stmt("control_if", {"CONDITION": cond}, substack=body)


def c_ifelse(cond, b1, b2):
    return stmt(
        "control_if_else", {"CONDITION": cond}, substack=b1, substack2=b2
    )


def c_repeat(times, body):
    return stmt("control_repeat", {"TIMES": times}, substack=body)


def c_forever(body):
    return stmt("control_forever", {}, substack=body)


def c_wait(secs):
    return stmt("control_wait", {"DURATION": secs})


def c_wait_until(cond):
    return stmt("control_wait_until", {"CONDITION": cond})


def c_repeat_until(cond, body):
    return stmt("control_repeat_until", {"CONDITION": cond}, substack=body)


def c_while(cond, body):
    return stmt("control_while", {"CONDITION": cond}, substack=body)


def c_foreach(var_ref: VarRef, upper, body):
    return stmt(
        "control_for_each",
        {"VALUE": upper},
        {"VARIABLE": [var_ref.name, var_ref.id]},
        substack=body,
    )


def c_stop(opt: str):
    return stmt("control_stop", {}, {"STOP_OPTION": [opt, None]})


def c_clone(target="_myself_"):
    return stmt(
        "control_create_clone_of",
        {
            "CLONE_OPTION": menu(
                "control_create_clone_of_menu", "CLONE_OPTION", target
            )
        },
    )


def c_delete_clone():
    return stmt("control_delete_this_clone")


def c_incr_counter():
    return stmt("control_incr_counter")


def c_clear_counter():
    return stmt("control_clear_counter")


def c_get_counter():
    return expr("control_get_counter")


def e_broadcast(b: BroadcastRef):
    return stmt("event_broadcast", {"BROADCAST_INPUT": b})


def e_broadcast_wait(b: BroadcastRef):
    return stmt("event_broadcastandwait", {"BROADCAST_INPUT": b})


# Data shortcuts
def set_var(v: VarRef, val):
    return stmt(
        "data_setvariableto", {"VALUE": val}, {"VARIABLE": [v.name, v.id]}
    )


def chg_var(v: VarRef, val):
    return stmt(
        "data_changevariableby", {"VALUE": val}, {"VARIABLE": [v.name, v.id]}
    )


def show_var(v: VarRef):
    return stmt("data_showvariable", {}, {"VARIABLE": [v.name, v.id]})


def hide_var(v: VarRef):
    return stmt("data_hidevariable", {}, {"VARIABLE": [v.name, v.id]})


def show_list(list_ref: ListRef):
    return stmt("data_showlist", {}, {"LIST": [list_ref.name, list_ref.id]})


def hide_list(list_ref: ListRef):
    return stmt("data_hidelist", {}, {"LIST": [list_ref.name, list_ref.id]})


def list_clear(list_ref: ListRef):
    return stmt(
        "data_deletealloflist", {}, {"LIST": [list_ref.name, list_ref.id]}
    )


def list_add(list_ref: ListRef, item):
    return stmt(
        "data_addtolist",
        {"ITEM": item},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_insert(list_ref: ListRef, idx, item):
    return stmt(
        "data_insertatlist",
        {"INDEX": idx, "ITEM": item},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_replace(list_ref: ListRef, idx, item):
    return stmt(
        "data_replaceitemoflist",
        {"INDEX": idx, "ITEM": item},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_delete(list_ref: ListRef, idx):
    return stmt(
        "data_deleteoflist",
        {"INDEX": idx},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_item(list_ref: ListRef, idx):
    return expr(
        "data_itemoflist",
        {"INDEX": idx},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_itemnum(list_ref: ListRef, item):
    return expr(
        "data_itemnumoflist",
        {"ITEM": item},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_len(list_ref: ListRef):
    return expr(
        "data_lengthoflist", {}, {"LIST": [list_ref.name, list_ref.id]}
    )


def list_contains(list_ref: ListRef, item):
    return expr(
        "data_listcontainsitem",
        {"ITEM": item},
        {"LIST": [list_ref.name, list_ref.id]},
    )


def list_contents(list_ref: ListRef):
    return expr(
        "data_listcontents", {}, {"LIST": [list_ref.name, list_ref.id]}
    )


# Motion shortcuts
def m_gotoxy(x, y):
    return stmt("motion_gotoxy", {"X": x, "Y": y})


def m_setx(x):
    return stmt("motion_setx", {"X": x})


def m_sety(y):
    return stmt("motion_sety", {"Y": y})


def m_changex(dx):
    return stmt("motion_changexby", {"DX": dx})


def m_changey(dy):
    return stmt("motion_changeyby", {"DY": dy})


def m_move(steps):
    return stmt("motion_movesteps", {"STEPS": steps})


def m_turn_right(deg):
    return stmt("motion_turnright", {"DEGREES": deg})


def m_turn_left(deg):
    return stmt("motion_turnleft", {"DEGREES": deg})


def m_point_dir(deg):
    return stmt("motion_pointindirection", {"DIRECTION": deg})


def m_point_towards(target):
    return stmt(
        "motion_pointtowards",
        {"TOWARDS": menu("motion_pointtowards_menu", "TOWARDS", target)},
    )


def m_goto(target):
    return stmt("motion_goto", {"TO": menu("motion_goto_menu", "TO", target)})


def m_glide_xy(secs, x, y):
    return stmt("motion_glidesecstoxy", {"SECS": secs, "X": x, "Y": y})


def m_glideto(secs, target):
    return stmt(
        "motion_glideto",
        {"SECS": secs, "TO": menu("motion_glideto_menu", "TO", target)},
    )


def m_rot_style(style):
    return stmt("motion_setrotationstyle", {}, {"STYLE": [style, None]})


def m_bounce():
    return stmt("motion_ifonedgebounce")


def r_x():
    return expr("motion_xposition")


def r_y():
    return expr("motion_yposition")


def r_dir():
    return expr("motion_direction")


# Looks shortcuts
def l_show():
    return stmt("looks_show")


def l_hide():
    return stmt("looks_hide")


def l_costume(c):
    return stmt(
        "looks_switchcostumeto",
        {
            "COSTUME": (
                menu("looks_costume", "COSTUME", c)
                if isinstance(c, str)
                else c
            )
        },
    )


def l_next_costume():
    return stmt("looks_nextcostume")


def l_backdrop(b):
    return stmt(
        "looks_switchbackdropto",
        {
            "BACKDROP": (
                menu("looks_backdrops", "BACKDROP", b)
                if isinstance(b, str)
                else b
            )
        },
    )


def l_backdrop_wait(b):
    return stmt(
        "looks_switchbackdroptoandwait",
        {
            "BACKDROP": (
                menu("looks_backdrops", "BACKDROP", b)
                if isinstance(b, str)
                else b
            )
        },
    )


def l_next_backdrop():
    return stmt("looks_nextbackdrop")


def l_set_size(s):
    return stmt("looks_setsizeto", {"SIZE": s})


def l_chg_size(s):
    return stmt("looks_changesizeby", {"CHANGE": s})


def l_say(msg):
    return stmt("looks_say", {"MESSAGE": msg})


def l_say_secs(msg, secs):
    return stmt("looks_sayforsecs", {"MESSAGE": msg, "SECS": secs})


def l_think(msg):
    return stmt("looks_think", {"MESSAGE": msg})


def l_think_secs(msg, secs):
    return stmt("looks_thinkforsecs", {"MESSAGE": msg, "SECS": secs})


def l_set_effect(eff, val):
    return stmt("looks_seteffectto", {"VALUE": val}, {"EFFECT": [eff, None]})


def l_chg_effect(eff, val):
    return stmt(
        "looks_changeeffectby", {"CHANGE": val}, {"EFFECT": [eff, None]}
    )


def l_clear_effects():
    return stmt("looks_cleargraphiceffects")


def l_front_back(opt):
    return stmt("looks_gotofrontback", {}, {"FRONT_BACK": [opt, None]})


def l_layers(dir_opt, n):
    return stmt(
        "looks_goforwardbackwardlayers",
        {"NUM": n},
        {"FORWARD_BACKWARD": [dir_opt, None]},
    )


def r_size():
    return expr("looks_size")


def r_costume(kind="number"):
    return expr("looks_costumenumbername", {}, {"NUMBER_NAME": [kind, None]})


def r_backdrop(kind="number"):
    return expr("looks_backdropnumbername", {}, {"NUMBER_NAME": [kind, None]})


# Sound & Music & Speech shortcuts
def s_play(snd):
    return stmt(
        "sound_play",
        {
            "SOUND_MENU": (
                menu("sound_sounds_menu", "SOUND_MENU", snd)
                if isinstance(snd, str)
                else snd
            )
        },
    )


def s_play_done(snd):
    return stmt(
        "sound_playuntildone",
        {
            "SOUND_MENU": (
                menu("sound_sounds_menu", "SOUND_MENU", snd)
                if isinstance(snd, str)
                else snd
            )
        },
    )


def s_stop_all():
    return stmt("sound_stopallsounds")


def s_set_vol(v):
    return stmt("sound_setvolumeto", {"VOLUME": v})


def s_chg_vol(v):
    return stmt("sound_changevolumeby", {"VOLUME": v})


def s_set_fx(fx, v):
    return stmt("sound_seteffectto", {"VALUE": v}, {"EFFECT": [fx, None]})


def s_chg_fx(fx, v):
    return stmt("sound_changeeffectby", {"VALUE": v}, {"EFFECT": [fx, None]})


def s_clear_fx():
    return stmt("sound_cleareffects")


def r_vol():
    return expr("sound_volume")


def mu_inst(inst):
    return stmt(
        "music_setInstrument",
        {
            "INSTRUMENT": (
                menu("music_menu_INSTRUMENT", "INSTRUMENT", str(inst))
                if isinstance(inst, (int, str))
                else inst
            )
        },
    )


def mu_note(note, beats):
    return stmt(
        "music_playNoteForBeats",
        {
            "NOTE": (
                menu("note", "NOTE", str(note))
                if isinstance(note, (int, str))
                else note
            ),
            "BEATS": beats,
        },
    )


def mu_drum(drum, beats):
    return stmt(
        "music_playDrumForBeats",
        {
            "DRUM": (
                menu("music_menu_DRUM", "DRUM", str(drum))
                if isinstance(drum, (int, str))
                else drum
            ),
            "BEATS": beats,
        },
    )


def mu_set_tempo(t):
    return stmt("music_setTempo", {"TEMPO": t})


def mu_chg_tempo(t):
    return stmt("music_changeTempo", {"TEMPO": t})


def mu_rest(b):
    return stmt("music_restForBeats", {"BEATS": b})


def r_tempo():
    return expr("music_getTempo")


def dt_speak(w):
    return stmt("nishiowoDectalk_speakAndWait", {"WORDS": w})


def dt_stop():
    return stmt("nishiowoDectalk_stopAll")


def tts_voice(v):
    return stmt(
        "text2speech_setVoice",
        {"VOICE": menu("text2speech_menu_voices", "VOICE", v)},
    )


def tts_lang(list_ref):
    return stmt(
        "text2speech_setLanguage",
        {"LANGUAGE": menu("text2speech_menu_languages", "LANGUAGE", list_ref)},
    )


def tts_speak(w):
    return stmt("text2speech_speakAndWait", {"WORDS": w})


def tr_get(w, lang):
    return expr(
        "translate_getTranslate",
        {
            "WORDS": w,
            "LANGUAGE": (
                menu("translate_menu_languages", "LANGUAGE", lang)
                if isinstance(lang, str)
                else lang
            ),
        },
    )


def tr_viewer_lang():
    return expr("translate_getViewerLanguage")


# Pen shortcuts
def p_clear():
    return stmt("pen_clear")


def p_down():
    return stmt("pen_penDown")


def p_up():
    return stmt("pen_penUp")


def p_stamp():
    return stmt("pen_stamp")


def p_color(hex_c):
    return stmt("pen_setPenColorToColor", {"COLOR": color_lit(hex_c)})


def p_set_param(p, v):
    return stmt(
        "pen_setPenColorParamTo",
        {
            "COLOR_PARAM": menu("pen_menu_colorParam", "COLOR_PARAM", p),
            "VALUE": v,
        },
    )


def p_chg_param(p, v):
    return stmt(
        "pen_changePenColorParamBy",
        {
            "COLOR_PARAM": menu("pen_menu_colorParam", "COLOR_PARAM", p),
            "VALUE": v,
        },
    )


def p_set_size(s):
    return stmt("pen_setPenSizeTo", {"SIZE": s})


def p_chg_size(s):
    return stmt("pen_changePenSizeBy", {"SIZE": s})


def p_set_hue(h):
    return stmt("pen_setPenHueToNumber", {"HUE": h})


def p_chg_hue(h):
    return stmt("pen_changePenHueBy", {"HUE": h})


def p_set_shade(s):
    return stmt("pen_setPenShadeToNumber", {"SHADE": s})


def p_chg_shade(s):
    return stmt("pen_changePenShadeBy", {"SHADE": s})


# Sensing shortcuts
def k_pressed(k):
    return expr(
        "sensing_keypressed",
        {
            "KEY_OPTION": (
                menu("sensing_keyoptions", "KEY_OPTION", k)
                if isinstance(k, str)
                else k
            )
        },
    )


def s_touching(t):
    return expr(
        "sensing_touchingobject",
        {
            "TOUCHINGOBJECTMENU": (
                menu("sensing_touchingobjectmenu", "TOUCHINGOBJECTMENU", t)
                if isinstance(t, str)
                else t
            )
        },
    )


def s_touching_color(c):
    return expr(
        "sensing_touchingcolor",
        {"COLOR": color_lit(c) if isinstance(c, str) else c},
    )


def s_color_touch_color(c1, c2):
    return expr(
        "sensing_coloristouchingcolor",
        {"COLOR": color_lit(c1), "COLOR2": color_lit(c2)},
    )


def s_dist(t):
    return expr(
        "sensing_distanceto",
        {
            "DISTANCETOMENU": menu(
                "sensing_distancetomenu", "DISTANCETOMENU", t
            )
        },
    )


def s_of(obj, prop):
    return expr(
        "sensing_of",
        {"OBJECT": menu("sensing_of_object_menu", "OBJECT", obj)},
        {"PROPERTY": [str(prop), None]},
    )


def s_timer():
    return expr("sensing_timer")


def s_reset_timer():
    return stmt("sensing_resettimer")


def s_ask(q):
    return stmt("sensing_askandwait", {"QUESTION": q})


def s_answer():
    return expr("sensing_answer")


def s_drag(mode):
    return stmt("sensing_setdragmode", {}, {"DRAG_MODE": [mode, None]})


def s_mousex():
    return expr("sensing_mousex")


def s_mousey():
    return expr("sensing_mousey")


def s_mousedown():
    return expr("sensing_mousedown")


def s_username():
    return expr("sensing_username")


def s_online():
    return expr("sensing_online")


def s_days2000():
    return expr("sensing_dayssince2000")


def s_current(m):
    return expr("sensing_current", {}, {"CURRENTMENU": [m, None]})


def s_loudness():
    return expr("sensing_loudness")


def s_loud():
    return expr("sensing_loud")


def s_userid():
    return expr("sensing_userid")


# ScratchEverywhere custom reporter/proc shortcuts (exact sb3.cpp strings!)
def se_log(msg_expr):
    return stmt(
        "procedures_call",
        {"arg0": msg_expr},
        mutation={
            "tagName": "mutation",
            "children": [],
            "proccode": "\u200b\u200blog\u200b\u200b %s",
            "argumentids": '["arg0"]',
            "warp": "true",
        },
    )


def se_warn(msg_expr):
    return stmt(
        "procedures_call",
        {"arg0": msg_expr},
        mutation={
            "tagName": "mutation",
            "children": [],
            "proccode": "\u200b\u200bwarn\u200b\u200b %s",
            "argumentids": '["arg0"]',
            "warp": "true",
        },
    )


def se_error(msg_expr):
    return stmt(
        "procedures_call",
        {"arg0": msg_expr},
        mutation={
            "tagName": "mutation",
            "children": [],
            "proccode": "\u200b\u200berror\u200b\u200b %s",
            "argumentids": '["arg0"]',
            "warp": "true",
        },
    )


def se_is_se():
    return expr(
        "argument_reporter_boolean",
        {},
        {"VALUE": ["is Scratch Everywhere!?", None]},
    )


def se_is_compiled():
    return expr(
        "argument_reporter_boolean", {}, {"VALUE": ["is compiled?", None]}
    )


def se_platform():
    return expr(
        "argument_reporter_string_number",
        {},
        {"VALUE": ["Scratch Everywhere! platform", None]},
    )


def se_controller():
    return expr(
        "argument_reporter_string_number",
        {},
        {"VALUE": ["Scratch Everywhere! controller", None]},
    )


# Parameterized capability registry extension reporters
# (source/runtime/blocks/ScratchEverywhere.cpp)
def se_has_cap(cap_expr):
    return expr("SE_hasCapability", {"CAPABILITY": cap_expr})


def se_cap_compiled(cap_expr):
    return expr("SE_capabilityCompiled", {"CAPABILITY": cap_expr})


def se_cap_state(cap_expr):
    return expr("SE_capabilityState", {"CAPABILITY": cap_expr})


def se_metadata(key_expr):
    return expr("SE_metadata", {"KEY": key_expr})


def se_cap_snapshot():
    return expr("SE_capabilitySnapshot")


class TargetBuilder:
    def __init__(
        self, project: "ProjectBuilder", name: str, is_stage: bool = False
    ):
        self.project = project
        self.name = name
        self.is_stage = is_stage
        self.variables: dict[str, list] = {}
        self.lists: dict[str, list] = {}
        self.broadcasts: dict[str, str] = {}
        self.blocks: dict[str, dict] = {}
        self.costumes: list[dict] = []
        self.sounds: list[dict] = []
        self.comments: dict[str, dict] = {}
        self.x = 0
        self.y = 0
        self.size = 100
        self.direction = 90
        self.visible = True
        self.draggable = False
        self.rotation_style = "all around"
        self.layer_order = 0 if is_stage else 1
        self.volume = 100
        self.current_costume = 0
        self._proc_defs: dict[str, tuple[str, list[str], list[str]]] = {}

    def _new_id(self) -> str:
        return self.project._next_block_id()

    def add_var(
        self, name: str, initial: Any = 0, cloud: bool = False
    ) -> VarRef:
        safe_name = re.sub(r"[^A-Za-z0-9_]", "", name)[:12]
        vid = f"v_{self.name}_{len(self.variables)}_{safe_name}"
        entry = [name, initial, True] if cloud else [name, initial]
        self.variables[vid] = entry
        return VarRef(vid, name)

    def add_list(self, name: str, initial: list | None = None) -> ListRef:
        safe_name = re.sub(r"[^A-Za-z0-9_]", "", name)[:12]
        lid = f"l_{self.name}_{len(self.lists)}_{safe_name}"
        self.lists[lid] = [name, initial if initial is not None else []]
        return ListRef(lid, name)

    def add_costume(self, meta: dict, data: bytes):
        self.project.register_asset(meta["md5ext"], data)
        self.costumes.append(meta)

    def add_sound(self, meta: dict, data: bytes):
        self.project.register_asset(meta["md5ext"], data)
        self.sounds.append(meta)

    def _compile_input(self, val: Any, parent_id: str) -> Any:
        if isinstance(val, VarRef):
            return [3, [12, val.name, val.id], [10, ""]]
        if isinstance(val, ListRef):
            return [3, [13, val.name, val.id], [10, ""]]
        if isinstance(val, BroadcastRef):
            return [1, [11, val.name, val.id]]
        if isinstance(val, BlockExpr):
            bid = self._new_id()
            is_shadow = val.opcode.endswith("_menu") or val.opcode in (
                "looks_costume",
                "looks_backdrops",
                "sound_sounds_menu",
                "sensing_touchingobjectmenu",
                "sensing_distancetomenu",
                "sensing_keyoptions",
                "sensing_of_object_menu",
                "control_create_clone_of_menu",
                "motion_goto_menu",
                "motion_glideto_menu",
                "motion_pointtowards_menu",
                "note",
                "event_touchingobjectmenu",
                "pen_menu_colorParam",
                "music_menu_INSTRUMENT",
                "music_menu_DRUM",
                "text2speech_menu_voices",
                "text2speech_menu_languages",
                "translate_menu_languages",
                "makeymakey_menu_KEY",
                "makeymakey_menu_SEQUENCE",
            )
            c_inputs = {
                k: self._compile_input(v, bid) for k, v in val.inputs.items()
            }
            c_fields = {
                k: [str(f[0]), f[1] if len(f) > 1 else None]
                for k, f in val.fields.items()
            }
            blk = {
                "opcode": val.opcode,
                "next": None,
                "parent": parent_id,
                "inputs": c_inputs,
                "fields": c_fields,
                "shadow": is_shadow,
                "topLevel": False,
            }
            if val.mutation:
                blk["mutation"] = val.mutation
            self.blocks[bid] = blk
            if is_shadow:
                return [1, bid]
            # Wrap expression reporter cleanly in type 2 (obscured) + primitive
            # fallback
            return [3, bid, [10, ""]]
        if isinstance(val, list):
            return [1, val]
        if isinstance(val, (int, float)) and not isinstance(val, bool):
            return [1, [4, str(val)]]
        if isinstance(val, bool):
            # Boolean expression fallback using equals
            return self._compile_input(
                op_eq(text("1" if val else "0"), text("1")), parent_id
            )
        if isinstance(val, str):
            return [1, [10, val]]
        raise TypeError(f"Unsupported input value type: {type(val)}: {val!r}")

    def _compile_chain(self, stmts: list[Any], parent_id: str) -> str | None:
        flat: list[Stmt] = []
        for item in stmts:
            if isinstance(item, (list, tuple)):
                flat.extend(item)
            elif item is not None:
                flat.append(item)
        if not flat:
            return None
        stmts = flat
        first_id = None
        prev_id = None
        for idx, s in enumerate(stmts):
            bid = self._new_id()
            if idx == 0:
                first_id = bid
            c_inputs = {}
            for k, v in s.inputs.items():
                c_inputs[k] = self._compile_input(v, bid)
            if s.substack is not None:
                sub1 = self._compile_chain(s.substack, bid)
                if sub1 is not None:
                    c_inputs["SUBSTACK"] = [2, sub1]
            if s.substack2 is not None:
                sub2 = self._compile_chain(s.substack2, bid)
                if sub2 is not None:
                    c_inputs["SUBSTACK2"] = [2, sub2]
            c_fields = {
                k: [str(f[0]), f[1] if len(f) > 1 else None]
                for k, f in s.fields.items()
            }
            blk = {
                "opcode": s.opcode,
                "next": None,
                "parent": prev_id if prev_id is not None else parent_id,
                "inputs": c_inputs,
                "fields": c_fields,
                "shadow": False,
                "topLevel": False,
            }
            if s.mutation:
                blk["mutation"] = s.mutation
            self.blocks[bid] = blk
            if prev_id is not None:
                self.blocks[prev_id]["next"] = bid
            prev_id = bid
        return first_id

    def add_hat(
        self,
        opcode: str,
        fields: dict[str, list] | None = None,
        inputs: dict[str, Any] | None = None,
        body: list[Stmt] | None = None,
        x: int = 0,
        y: int = 0,
    ) -> str:
        hat_id = self._new_id()
        c_inputs = {
            k: self._compile_input(v, hat_id)
            for k, v in (inputs or {}).items()
        }
        c_fields = {
            k: [str(f[0]), f[1] if len(f) > 1 else None]
            for k, f in (fields or {}).items()
        }
        blk = {
            "opcode": opcode,
            "next": None,
            "parent": None,
            "inputs": c_inputs,
            "fields": c_fields,
            "shadow": False,
            "topLevel": True,
            "x": x,
            "y": y,
        }
        self.blocks[hat_id] = blk
        if body:
            first_id = self._compile_chain(body, hat_id)
            blk["next"] = first_id
        return hat_id

    def declare_proc(
        self,
        name: str,
        arg_names: list[str],
        arg_defaults: list[str] | None = None,
        warp: bool = False,
    ):
        arg_ids = [f"arg_{i}" for i in range(len(arg_names))]
        defaults = (
            arg_defaults
            if arg_defaults is not None
            else ["" for _ in arg_names]
        )
        proccode = name + (
            " " + " ".join(["%s"] * len(arg_names)) if arg_names else ""
        )
        self._proc_defs[name] = (
            proccode,
            arg_ids,
            defaults,
            "true" if warp else "false",
        )

    def define_proc(
        self,
        name: str,
        arg_names: list[str],
        arg_defaults: list[str] | None = None,
        warp: bool = False,
        body: list[Stmt] | None = None,
        x: int = 0,
        y: int = 0,
    ):
        self.declare_proc(name, arg_names, arg_defaults, warp)
        proccode, arg_ids, defaults, _ = self._proc_defs[name]
        def_id = self._new_id()
        proto_id = self._new_id()

        proto_inputs = {}
        for aid, aname in zip(arg_ids, arg_names):
            rep_id = self._new_id()
            self.blocks[rep_id] = {
                "opcode": "argument_reporter_string_number",
                "next": None,
                "parent": proto_id,
                "inputs": {},
                "fields": {"VALUE": [str(aname), None]},
                "shadow": True,
                "topLevel": False,
            }
            proto_inputs[aid] = [1, rep_id]

        self.blocks[proto_id] = {
            "opcode": "procedures_prototype",
            "next": None,
            "parent": def_id,
            "inputs": proto_inputs,
            "fields": {},
            "shadow": True,
            "topLevel": False,
            "mutation": {
                "tagName": "mutation",
                "children": [],
                "proccode": proccode,
                "argumentids": json.dumps(arg_ids),
                "argumentnames": json.dumps(arg_names),
                "argumentdefaults": json.dumps(defaults),
                "warp": "true" if warp else "false",
            },
        }
        self.blocks[def_id] = {
            "opcode": "procedures_definition",
            "next": None,
            "parent": None,
            "inputs": {"custom_block": [1, proto_id]},
            "fields": {},
            "shadow": False,
            "topLevel": True,
            "x": x,
            "y": y,
        }
        if body:
            self.blocks[def_id]["next"] = self._compile_chain(body, def_id)

    def call_proc(self, name: str, args: list[Any] | None = None) -> Stmt:
        proccode, arg_ids, _, warp = self._proc_defs[name]
        args = args or []
        inputs = {aid: val for aid, val in zip(arg_ids, args)}
        return Stmt(
            "procedures_call",
            inputs=inputs,
            mutation={
                "tagName": "mutation",
                "children": [],
                "proccode": proccode,
                "argumentids": json.dumps(arg_ids),
                "warp": warp,
            },
        )

    @staticmethod
    def arg(name: str) -> BlockExpr:
        return expr(
            "argument_reporter_string_number", {}, {"VALUE": [str(name), None]}
        )

    def to_json(self) -> dict:
        out = {
            "isStage": self.is_stage,
            "name": self.name,
            "variables": self.variables,
            "lists": self.lists,
            "broadcasts": self.broadcasts,
            "blocks": self.blocks,
            "comments": self.comments,
            "currentCostume": self.current_costume,
            "costumes": self.costumes,
            "sounds": self.sounds,
            "volume": self.volume,
            "layerOrder": self.layer_order,
        }
        if self.is_stage:
            out.update(
                {
                    "tempo": 60,
                    "videoTransparency": 50,
                    "videoState": "on",
                    "textToSpeechLanguage": None,
                }
            )
        else:
            out.update(
                {
                    "visible": self.visible,
                    "x": self.x,
                    "y": self.y,
                    "size": self.size,
                    "direction": self.direction,
                    "draggable": self.draggable,
                    "rotationStyle": self.rotation_style,
                }
            )
        return out


class ProjectBuilder:
    def __init__(self):
        self.targets: list[TargetBuilder] = []
        self.assets: dict[str, bytes] = {}
        self.monitors: list[dict] = []
        self.extensions: list[str] = []
        self.extension_urls: dict[str, str] = {}
        self._block_seq = 0
        self.stage = TargetBuilder(self, "Stage", is_stage=True)
        self.targets.append(self.stage)

    def _next_block_id(self) -> str:
        self._block_seq += 1
        return f"b_{self._block_seq:05d}"

    def add_sprite(
        self, name: str, layer_order: int | None = None
    ) -> TargetBuilder:
        t = TargetBuilder(self, name, is_stage=False)
        t.layer_order = (
            layer_order if layer_order is not None else len(self.targets)
        )
        self.targets.append(t)
        return t

    def add_broadcast(self, name: str) -> BroadcastRef:
        safe_name = re.sub(r"[^A-Za-z0-9_]", "", name)[:16]
        bid = f"bc_{len(self.stage.broadcasts)}_{safe_name}"
        self.stage.broadcasts[bid] = name
        return BroadcastRef(bid, name)

    def add_monitor(
        self,
        var_or_list: VarRef | ListRef,
        visible: bool = True,
        x: int = 5,
        y: int = 5,
        mode: str = "default",
        width: int = 0,
        height: int = 0,
        sprite_name: str | None = None,
    ):
        if isinstance(var_or_list, ListRef):
            self.monitors.append(
                {
                    "id": var_or_list.id,
                    "mode": "list",
                    "opcode": "data_listcontents",
                    "params": {"LIST": var_or_list.name},
                    "spriteName": sprite_name,
                    "value": [],
                    "width": width or 220,
                    "height": height or 170,
                    "x": x,
                    "y": y,
                    "visible": visible,
                }
            )
        else:
            self.monitors.append(
                {
                    "id": var_or_list.id,
                    "mode": mode,
                    "opcode": "data_variable",
                    "params": {"VARIABLE": var_or_list.name},
                    "spriteName": sprite_name,
                    "value": 0,
                    "width": width,
                    "height": height,
                    "x": x,
                    "y": y,
                    "visible": visible,
                    "sliderMin": 0,
                    "sliderMax": 100,
                    "isDiscrete": True,
                }
            )

    def add_js_extension(self, extension_id: str, source: str):
        if (
            not re.fullmatch(r"[a-z][a-z0-9]*", extension_id)
            or not source.strip()
        ):
            raise ValueError(
                "Expected a Scratch extension ID and nonempty JavaScript"
                " source"
            )
        if extension_id not in self.extensions:
            self.extensions.append(extension_id)
        self.extension_urls[extension_id] = (
            "data:application/javascript;base64,"
            + base64.b64encode(source.encode("utf-8")).decode("ascii")
        )

    def register_asset(self, md5ext: str, data: bytes):
        self.assets[md5ext] = data

    def build_project_json(self) -> dict:
        return {
            "targets": [t.to_json() for t in self.targets],
            "monitors": self.monitors,
            "extensions": self.extensions,
            **(
                {"extensionURLs": self.extension_urls}
                if self.extension_urls
                else {}
            ),
            "meta": {
                "semver": "3.0.0",
                "vm": "1.0.0",
                "agent": "ScratchEverywhereCompatSuite-Generator",
            },
        }


def validate_project(
    project_json: dict, assets: dict[str, bytes]
) -> list[str]:
    """Strict host validation matching ScratchEverywhere parser
    constraints."""
    errors = []
    if "targets" not in project_json or not project_json["targets"]:
        errors.append("Missing targets array")
        return errors

    for ext in project_json.get("extensions", []):
        if ext not in SUPPORTED_EXTENSIONS:
            url = project_json.get("extensionURLs", {}).get(ext, "")
            prefix = "data:application/javascript;base64,"
            try:
                if not re.fullmatch(
                    r"[a-z][a-z0-9]*", ext
                ) or not url.startswith(prefix):
                    raise ValueError("custom extensions must embed JavaScript")
                source = base64.b64decode(
                    url[len(prefix):], validate=True
                ).decode("utf-8")
                if not source.strip():
                    raise ValueError("empty extension")
            except (ValueError, UnicodeError):
                errors.append(
                    f"Unsupported or invalid embedded extension ID: {ext}"
                )

    for name, data in assets.items():
        if not re.fullmatch(r"[0-9a-f]{32}\.[a-zA-Z0-9]+", name):
            errors.append(f"Invalid content-addressed asset filename: {name}")
        elif name.split(".", 1)[0] != hashlib.md5(data).hexdigest():
            errors.append(f"Asset digest mismatch: {name}")

    seen_global_ids = set()
    stage_count = 0
    for idx, t in enumerate(project_json["targets"]):
        tname = t.get("name", f"target#{idx}")
        if t.get("isStage"):
            stage_count += 1
        blocks = t.get("blocks", {})
        if not t.get("costumes"):
            errors.append(f"{tname}: has no costumes")
        for c in t.get("costumes", []):
            if c.get("md5ext") not in assets:
                errors.append(
                    f"{tname}: missing costume asset {c.get('md5ext')}"
                )
        for s in t.get("sounds", []):
            if s.get("md5ext") not in assets:
                errors.append(
                    f"{tname}: missing sound asset {s.get('md5ext')}"
                )
        for bid, blk in blocks.items():
            if bid in seen_global_ids:
                errors.append(f"Duplicate block ID across targets: {bid}")
            seen_global_ids.add(bid)
            if blk.get("next") is not None and blk["next"] not in blocks:
                errors.append(
                    f"{tname}.{bid}: next={blk['next']} does not exist"
                )
            if blk.get("parent") is not None and blk["parent"] not in blocks:
                errors.append(
                    f"{tname}.{bid}: parent={blk['parent']} does not exist"
                )
            for fname, fval in blk.get("fields", {}).items():
                if (
                    not isinstance(fval, list)
                    or not fval
                    or not isinstance(fval[0], str)
                ):
                    errors.append(
                        f"{tname}.{bid}.fields[{fname}]: first element MUST be"
                        f" str (sb3.cpp loadFieldsSb3), got {fval!r}"
                    )
            for iname, ival in blk.get("inputs", {}).items():
                if not isinstance(ival, list) or len(ival) < 2:
                    errors.append(
                        f"{tname}.{bid}.inputs[{iname}]: malformed input"
                        f" {ival!r}"
                    )
                    continue
                for slot in ival[1:]:
                    if isinstance(slot, str) and slot not in blocks:
                        errors.append(
                            f"{tname}.{bid}.inputs[{iname}]: missing block ref"
                            f" {slot}"
                        )
    if stage_count != 1:
        errors.append(f"Expected exactly 1 Stage target, got {stage_count}")
    return errors


def write_project_archive(path: Path, files: dict[str, bytes]) -> None:
    """Write deterministic SB3 members for the selected toolchain."""
    with zipfile.ZipFile(path, "w") as archive:
        for name, data in sorted(files.items()):
            if Path(name).name != name or "/" in name or "\\" in name:
                raise ValueError(
                    f"Expected a flat project asset name: {name!r}"
                )
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data, compresslevel=9)


def write_unpacked_project(path: Path, files: dict[str, bytes]) -> None:
    """Write generated members without deleting unrelated files."""
    path.mkdir(parents=True, exist_ok=True)
    for name, data in sorted(files.items()):
        if Path(name).name != name or "/" in name or "\\" in name:
            raise ValueError(f"Expected a flat project asset name: {name!r}")
        (path / name).write_bytes(data)
