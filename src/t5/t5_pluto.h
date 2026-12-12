#pragma once
// T5Jool: Plutonium T5 script compatibility (src/t5/t5_pluto.cpp).
//
// Loose .gsc files under scripts/ (in the game folder or in storage/t5/, the Plutonium layout) are loaded
// with every level: main() before the gametype and level scripts, init() after the level's main.
// Plutonium's own functions are provided: getFunction, replaceFunc, disableDetourOnce, isDedicated.

// GScr_LoadScripts, before Scr_PostCompileScripts: compiles the loose scripts of this level.
void T5_Pluto_LoadScripts(int inst);
// GScr_LoadScripts, while script positions still exist: resolves getFunction("file", "name") targets.
void T5_Pluto_ScriptsLoaded(int inst);
// G_InitGame: every main() before the gametype, every init() after the level's main.
void T5_Pluto_RunMain();
void T5_Pluto_RunInit();

// Scr_ReadFile: the disk path of a loose script ("scripts/zm/x.gsc"), or 0 when it is not one.
const char *T5_Pluto_ScriptPath(const char *extFilename);
// Scr_GetFunction: Plutonium's builtins, or 0.
void (*T5_Pluto_GetFunction(const char *name))();

// The VM, on every script call: the function replaceFunc put in place of pos, or pos itself.
extern int g_t5PlutoDetours;
const char *T5_Pluto_Detour(const char *pos);
