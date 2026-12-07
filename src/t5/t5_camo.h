#pragma once
// T5Jool weapon camos (src/t5/t5_camo.cpp): 0 = off, then the built-in ones, then <fs_homepath>/camos/*.png|jpg.
#include <string>

struct GfxImage;

int T5_CamoCount();
std::string T5_CamoName(int index);
// Render thread: the image for bo1_camo, made on first use; nullptr when off or unreadable.
// slot 1 = colour map, 2 = specular colour, 3 = gloss (only the metal camos replace those).
GfxImage *T5_CamoImage(int slot = 1);
