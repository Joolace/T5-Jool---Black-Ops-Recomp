#pragma once
// T5Jool mod menu (src/t5/t5_modmenu.cpp): only in the player's own game (solo or as host).
struct _XINPUT_GAMEPAD;

bool T5_ModMenu_Open();
void T5_ModMenu_Toggle();
// Pad 0 each poll: L3 + R3 opens/closes; while open the menu takes the buttons (sticks still move).
#ifdef KISAK_SP
void T5_ModMenu_ScriptsLoaded();   // GScr_LoadScripts, before the script positions are freed
void T5_ModMenu_ServerFrame();     // G_RunFrame
#endif
void T5_ModMenu_Pad(struct _XINPUT_GAMEPAD *pad, unsigned short touchButtons);
// Touch, screen pixels: true when the tap was the menu's (the MOD button or a row).
bool T5_ModMenu_Tap(float x, float y);
bool T5_ModMenu_Covers(float x, float y);
// Each frame over the game; touchButton draws the MOD button of the touch controls.
void T5_ModMenu_Draw(int localClientNum, float width, float height, bool touchButton);
