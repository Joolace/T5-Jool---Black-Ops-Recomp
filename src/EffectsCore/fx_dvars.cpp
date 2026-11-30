#include "fx_dvars.h"
#include <qcommon/cmd.h>

const dvar_t *fx_enable;
const dvar_t *fx_draw;
const dvar_t *fx_cull_elem_spawn;
const dvar_t *fx_cull_elem_draw;
const dvar_t *fx_cull_effect_spawn;
const dvar_t *fx_marks;
const dvar_t *fx_marks_smodels;
const dvar_t *fx_marks_ents;
const dvar_t *fx_freeze;
const dvar_t *fx_debugBolt;
const dvar_t *fx_count;
const dvar_t *fx_visMinTraceDist;
const dvar_t *fx_profile;
const dvar_t *fx_mark_profile;
const dvar_t *fx_drawClouds;
#ifdef T5_POSIX
const dvar_t *fx_density;
#endif
const dvar_t *fx_priority_debug;
const dvar_t *fx_seethru_parallax;
const dvar_t *fx_priority_enable;
const dvar_t *fx_draw_weapon_tags;
const dvar_t *fx_marks_draw_impact_axis;
const dvar_t *fx_marks_debug_text;
const dvar_t *fx_marks_range;

void __cdecl FX_RegisterDvars()
{
    fx_enable = _Dvar_RegisterBool("fx_enable", 1, 0x80u, "Toggles all effects processing");
    fx_draw = _Dvar_RegisterBool("fx_draw", 1, 0x80u, "Toggles drawing of effects after processing");
    fx_cull_elem_spawn = _Dvar_RegisterBool("fx_cull_elem_spawn", 1, 0, "Culls effect elems for spawning");
    fx_cull_elem_draw = _Dvar_RegisterBool("fx_cull_elem_draw", 1, 0, "Culls effect elems for drawing");
    fx_cull_effect_spawn = _Dvar_RegisterBool("fx_cull_effect_spawn", 0, 0, "Culls entire effects for spawning");
#if defined(KISAK_NX) && !defined(KISAK_NX2)
    // Switch 1 default: off (bullet impact marks; Com_SetRecommended's NX block too)
    fx_marks = _Dvar_RegisterBool("fx_marks", 0, 1u, "Toggles whether bullet hits leave marks");
#else
    fx_marks = _Dvar_RegisterBool("fx_marks", 1, 1u, "Toggles whether bullet hits leave marks");
#endif
    fx_marks_smodels = _Dvar_RegisterBool(
                                             "fx_marks_smodels",
                                             1,
                                             1u,
                                             "Toggles whether bullet hits leave marks on static models");
    fx_marks_ents = _Dvar_RegisterBool("fx_marks_ents", 1, 1u, "Toggles whether bullet hits leave marks on entities");
    fx_freeze = _Dvar_RegisterBool("fx_freeze", 0, 0x80u, "Freeze effects");
    fx_debugBolt = _Dvar_RegisterFloat("fx_debugBolt", 0.0, 0.0, 100.0, 0x80u, "Debug effects bolt");
    fx_count = _Dvar_RegisterBool("fx_count", 0, 0x80u, "Debug effects count");
    fx_visMinTraceDist = _Dvar_RegisterFloat(
                                                 "fx_visMinTraceDist",
                                                 80.0,
                                                 0.0,
                                                 1000.0,
                                                 0x80u,
                                                 "Minimum visibility trace size");
    fx_profile = _Dvar_RegisterInt(
                                 "fx_profile",
                                 0,
                                 0,
                                 1,
                                 0x80u,
                                 "Turn on FX profiling (specify which local client, with '1' being the first.)");
    fx_mark_profile = _Dvar_RegisterInt(
                                            "fx_mark_profile",
                                            0,
                                            0,
                                            1,
                                            0x80u,
                                            "Turn on FX profiling for marks (specify which local client, with '1' being the first.)");
    fx_drawClouds = _Dvar_RegisterBool("fx_drawClouds", 1, 0x80u, "Toggles the drawing of particle clouds");
#ifdef T5_POSIX
    // T5Jool 0.14: fewer particles on weak GPUs (launcher: Graphics > Effects). 1 = as designed; 0.5 spawns half
    // the elements of every effect, so a fire or a beam that fills the screen costs less to draw.
    fx_density = _Dvar_RegisterFloat("fx_density", 1.0f, 0.25f, 1.0f, 1u, "Share of effect particles spawned (T5Jool)");
#endif
    fx_priority_debug = _Dvar_RegisterInt(
                                                "fx_priority_debug",
                                                0,
                                                0,
                                                1,
                                                0x80u,
                                                "Turn on priority debug (specify which local client, with '1' being the first.)");
    fx_seethru_parallax = _Dvar_RegisterBool(
                                                    "fx_seethru_parallax",
                                                    1,
                                                    0x80u,
                                                    "Toggles the drawing of parallax see-through decals");
    fx_priority_enable = _Dvar_RegisterBool("fx_priority_enable", 0, 0x80u, "Turn on priority");
    fx_draw_weapon_tags = _Dvar_RegisterBool("fx_draw_weapon_tags", 0, 0x80u, "Render weapon tag axis");
    fx_marks_draw_impact_axis = _Dvar_RegisterBool(
                                                                "fx_marks_draw_impact_axis",
                                                                0,
                                                                0x80u,
                                                                "Render impact mark axis for debugging");
    fx_marks_debug_text = _Dvar_RegisterBool(
                                                    "fx_marks_debug_text",
                                                    0,
                                                    0x80u,
                                                    "Show addition marks related debugging text");
    fx_marks_range = _Dvar_RegisterFloat(
                                         "fx_marks_range",
                                         1500.0,
                                         0.0,
                                         100000.0,
                                         0x1000u,
                                         "marks will be made only within this range to camera");
}

bool fxDevGuiCreated = false;
void __cdecl FX_CreateDevGui()
{
    if ( !fxDevGuiCreated )
    {
        Cbuf_InsertText(0, "exec devgui_fx");
        fxDevGuiCreated = 1;
    }
}

