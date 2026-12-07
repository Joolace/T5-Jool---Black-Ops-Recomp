// T5Jool weapon camos (Jool Menu > Weapons > Camo, dvar bo1_camo): the colour map of the weapon in
// first person is swapped for a camo texture (r_shade.cpp). Built-in camos are generated here; any
// PNG or JPG in <fs_homepath>/camos/ is a custom one, loaded when first used. Nothing is shipped
// but the generators below.
#include "t5_camo.h"

#include <gfx_d3d/r_image.h>
#include <gfx_d3d/r_image_load_obj.h>
#include <qcommon/common.h>
#include <universal/dvar.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO_WRITE
#include <tracy/profiler/src/stb_image.h>

extern const dvar_t *fs_homepath;

namespace
{
const char *const kBuiltin[] = { "Gold", "Diamond", "Dark Matter", "Carbon", "Red Tiger" };
constexpr int kBuiltinCount = 5;
constexpr int kSize = 256;

std::vector<std::string> s_files;   // custom camo files, listed once
std::vector<char> s_metal;          // per file: "metal" after the tint, built like Gold (dark base, whole weapon)
std::vector<int> s_shine;           // per file: shine tint 0xRRGGBB from <name>.shine (Camo editor), -1 = none
bool s_listed;
GfxImage s_images[64];
bool s_made[64], s_failed[64];

std::string CamoDir()
{
    // The launcher's T5Jool folder (T5JOOL_HOME, set on Android): its home/camos is where the Camo
    // editor saves. fs_h (fs_homepath) is registered latched, so in game it still reads the game
    // folder, not the launcher's home: the first build looked in <game folder>/camos and found none.
    if (const char *t5 = getenv("T5JOOL_HOME"))
        if (*t5)
            return std::string(t5) + "/home/camos";
    const char *home = fs_homepath && fs_homepath->current.string ? fs_homepath->current.string : ".";
    return std::string(home) + "/camos";
}

void List()
{
    if (s_listed)
        return;
    s_listed = true;
    if (DIR *d = opendir(CamoDir().c_str()))
    {
        while (dirent *e = readdir(d))
        {
            std::string n = e->d_name;
            std::string l = n;
            std::transform(l.begin(), l.end(), l.begin(), ::tolower);
            if (l.size() > 4 && (l.rfind(".png") == l.size() - 4 || l.rfind(".jpg") == l.size() - 4 ||
                                 (l.size() > 5 && l.rfind(".jpeg") == l.size() - 5)))
                s_files.push_back(n);
        }
        closedir(d);
    }
    std::sort(s_files.begin(), s_files.end());
    if (s_files.size() > 64 - kBuiltinCount - 1)
        s_files.resize(64 - kBuiltinCount - 1);
    // a camo saved with Shine on has <name>.shine next to it, holding the reflection tint (RRGGBB)
    for (const auto &f : s_files)
    {
        int tint = -1;
        bool metal = false;
        const std::string base = f.substr(0, f.rfind('.'));
        if (FILE *sf = fopen((CamoDir() + "/" + base + ".shine").c_str(), "r"))
        {
            unsigned v = 0;
            char word[16] = {};
            tint = fscanf(sf, "%6x", &v) == 1 ? int(v & 0xFFFFFF) : 0xFFFFFF;
            metal = fscanf(sf, "%15s", word) == 1 && !strcmp(word, "metal");
            fclose(sf);
        }
        s_shine.push_back(tint);
        s_metal.push_back(metal);
    }
    Com_Printf(14, "T5Jool camos: %d custom in %s\n", int(s_files.size()), CamoDir().c_str());
}

unsigned s_seed;
float Rand()
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return float(s_seed >> 8) / 16777216.0f;
}
float Clamp(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Built-in camos, all drawn by code into BGRA (the A8R8G8B8 byte order).
void Generate(int which, unsigned char *px)
{
    s_seed = 0x9E3779B9u + unsigned(which) * 7919u;
    float rowNoise[kSize];
    for (float &r : rowNoise) r = Rand();
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
        {
            float r = 0, g = 0, b = 0;
            const float fx = float(x) / kSize, fy = float(y) / kSize;
            switch (which)
            {
            case 0: // Gold: brushed, with polished bands so it reads as metal even where the weapon's
            {       // shader adds little shine of its own
                const float band = powf(0.5f + 0.5f * sinf(fy * 6.2832f * 2.0f + fx * 1.3f), 6.0f);
                // darker base colour: on metal the brightness should come from the reflection, which
                // the specular and env maps set (bright flat colour read as yellow paint)
                // The game's own Multiplayer gold camo has an almost black colour map: all of its gold
                // comes from the specular colour and the reflection. A bright base read as yellow paint.
                const float v = 0.75f + 0.12f * rowNoise[y] + 0.06f * Rand() + 0.35f * band;
                r = 0.085f * v; g = 0.072f * v; b = 0.030f * v;
                break;
            }
            case 1: // Diamond: pale blue facets
            {
                const float a = fabsf(sinf((fx + fy) * 18.0f)), c = fabsf(sinf((fx - fy) * 18.0f));
                const float glint = powf(fmaxf(a, c), 12.0f);   // bright facet edges
                // dark base like Gold, so the pale blue comes from the reflection; the facet edges stay
                const float f = 0.06f + 0.05f * fmaxf(a, c) + 0.02f * Rand() + 0.30f * glint;
                r = 0.75f * f; g = 0.88f * f; b = 1.0f * f;
                break;
            }
            case 2: // Dark Matter: deep purple with specks
            {
                const float w = 0.5f + 0.5f * sinf(fx * 9.0f + sinf(fy * 7.0f) * 2.0f);
                r = 0.18f + 0.22f * w; g = 0.04f + 0.05f * w; b = 0.30f + 0.30f * w;
                if (Rand() > 0.992f) r = g = b = 0.95f;
                break;
            }
            case 3: // Carbon: woven 2x2 twill
            {
                const int cx = x / 8, cy = y / 8;
                const bool along = ((cx + cy) & 1) != 0;
                const float t = along ? float(x % 8) / 8.0f : float(y % 8) / 8.0f;
                const float v = 0.10f + 0.14f * sinf(t * 3.14159f) + 0.03f * Rand();
                r = g = b = v;
                break;
            }
            default: // Red Tiger: red with black stripes
            {
                const float s = sinf(fx * 22.0f + sinf(fy * 6.0f) * 1.8f + rowNoise[y] * 0.6f);
                const bool stripe = s > 0.55f;
                r = stripe ? 0.05f : 0.75f + 0.1f * Rand(); g = stripe ? 0.03f : 0.08f; b = stripe ? 0.03f : 0.06f;
                break;
            }
            }
            unsigned char *p = &px[(y * kSize + x) * 4];
            p[0] = (unsigned char)(Clamp(b) * 255); p[1] = (unsigned char)(Clamp(g) * 255);
            p[2] = (unsigned char)(Clamp(r) * 255); p[3] = 255;
        }
}

// A custom image, scaled to 256x256 (power of two for every GPU).
bool LoadFile(const std::string &file, unsigned char *px)
{
    int w = 0, h = 0, n = 0;
    unsigned char *src = stbi_load((CamoDir() + "/" + file).c_str(), &w, &h, &n, 4);
    if (!src || w <= 0 || h <= 0)
    {
        Com_Printf(14, "T5Jool camos: can't read %s\n", file.c_str());
        if (src) stbi_image_free(src);
        return false;
    }
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
        {
            const unsigned char *s = &src[((y * h / kSize) * w + (x * w / kSize)) * 4];
            unsigned char *p = &px[(y * kSize + x) * 4];
            p[0] = s[2]; p[1] = s[1]; p[2] = s[0]; p[3] = 255;
        }
    stbi_image_free(src);
    return true;
}
} // namespace

int T5_CamoCount()
{
    List();
    return 1 + kBuiltinCount + int(s_files.size());
}

std::string T5_CamoName(int index)
{
    List();
    if (index <= 0) return "Off";
    if (index <= kBuiltinCount) return kBuiltin[index - 1];
    const int f = index - kBuiltinCount - 1;
    if (f < int(s_files.size()))
    {
        std::string n = s_files[f];
        const size_t dot = n.rfind('.');
        return dot == std::string::npos ? n : n.substr(0, dot);
    }
    return "Off";
}

namespace
{
// Shine for the metal camos: a bright specular colour and a high gloss, so Gold, Diamond and Dark
// Matter reflect light like the game's own gold camo instead of keeping the weapon's dull paint.
GfxImage s_spec[64], s_gloss;
bool s_specMade[64], s_glossMade;
GfxImage *Solid(GfxImage &image, bool &made, const char *name, unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    if (!made)
    {
        made = true;
        static char stored[72][24];
        static int used;
        image.name = stored[used++ % 72];
        char copy[24];
        snprintf(copy, sizeof(copy), "%s", name);
        Image_Construct(copy, int(strlen(copy) + 1), 3, 2, 0, &image);
        unsigned char px[16 * 16 * 4];
        for (int i = 0; i < 16 * 16; ++i)
        {
            px[i * 4 + 0] = b; px[i * 4 + 1] = g; px[i * 4 + 2] = r; px[i * 4 + 3] = a;
        }
        Image_Generate2D(&image, px, 16, 16, D3DFMT_A8R8G8B8);
    }
    return &image;
}
} // namespace

GfxImage *T5_CamoImage(int slot)
{
    if (slot == 2 || slot == 3 || slot == 4)
    {
        static const dvar_t *camoDvar;
        if (!camoDvar)
            camoDvar = Dvar_FindVar("bo1_camo");
        const int index = camoDvar && camoDvar->type == DVAR_TYPE_INT ? camoDvar->current.integer : 0;
        // specular colours: Gold as the game's own gold camo (255,186,82), the others to match
        static const unsigned char tint[4][3] = { { 0, 0, 0 }, { 255, 186, 82 }, { 200, 228, 255 }, { 200, 145, 250 } };
        unsigned char r, g, b;
        if (index >= 1 && index <= 3)
        {
            r = tint[index][0]; g = tint[index][1]; b = tint[index][2];
        }
        else
        {
            // a custom camo saved with Shine
            List();
            const int f = index - kBuiltinCount - 1;
            if (index >= 64 || f < 0 || f >= int(s_shine.size()) || s_shine[f] < 0)
                return nullptr;   // other camos keep the weapon's own shine
            r = (unsigned char)(s_shine[f] >> 16); g = (unsigned char)(s_shine[f] >> 8); b = (unsigned char)s_shine[f];
        }
        // reflection strength and gloss as the game's gold camo: env map about 200 grey, specular alpha 48
        // (a high alpha gave a small hard highlight instead of a polished sheen)
        if (slot == 3 || slot == 4)
            return Solid(s_gloss, s_glossMade, "$t5jool_camo_env", 201, 201, 201, 255);
        char name[24];
        snprintf(name, sizeof(name), "$t5jool_camo_spec%d", index);
        return Solid(s_spec[index], s_specMade[index], name, r, g, b, 48);
    }
    if (slot != 1 && slot != 5)
        return nullptr;
    static const dvar_t *camo;
    if (!camo)
        camo = Dvar_FindVar("bo1_camo");
    // set from the launcher's command line before the Jool Menu code registers it, the dvar is a string
    // until then: read it only once it is an int
    const int index = camo && camo->type == DVAR_TYPE_INT ? camo->current.integer : 0;
    if (index <= 0 || index >= 64 || s_failed[index])
        return nullptr;
    // slot 5, the colour map of a weapon that has a camo slot: only Gold and Diamond cover the whole
    // weapon (as the gold camo does); the pattern camos stay where the weapon's own camo mask allows
    if (slot == 5 && index != 1 && index != 2)
    {
        const int f = index - kBuiltinCount - 1;   // a custom camo saved as Metal covers it all too
        if (f < 0 || f >= int(s_metal.size()) || !s_metal[f])
            return nullptr;
    }
    if (!s_made[index])
    {
        List();
        static unsigned char px[kSize * kSize * 4];
        bool ok;
        if (index <= kBuiltinCount)
        {
            Generate(index - 1, px);
            ok = true;
        }
        else
        {
            const int f = index - kBuiltinCount - 1;
            ok = f < int(s_files.size()) && LoadFile(s_files[f], px);
            // Metal (Camo editor): darkened like the Gold base, so the colour comes from the reflection;
            // the pattern stays visible as darker and lighter metal
            if (ok && f < int(s_metal.size()) && s_metal[f])
                for (int i = 0; i < kSize * kSize * 4; i += 4)
                    for (int c = 0; c < 3; ++c)
                        px[i + c] = (unsigned char)(px[i + c] * 0.28f);
        }
        if (!ok)
        {
            s_failed[index] = true;
            return nullptr;
        }
        // Image_Construct copies the name into image->name, which must already point at storage
        // (Image_Alloc puts it right after the struct). A static image had none: it crashed in memcpy.
        static char names[64][24], stored[64][24];
        snprintf(names[index], sizeof(names[index]), "$t5jool_camo%d", index);
        s_images[index].name = stored[index];
        Image_Construct(names[index], int(strlen(names[index]) + 1), 3, 2, 0, &s_images[index]);
        Image_Generate2D(&s_images[index], px, kSize, kSize, D3DFMT_A8R8G8B8);
        s_made[index] = true;
    }
    return &s_images[index];
}
