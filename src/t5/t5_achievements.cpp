// t5_achievements.cpp -- T5Jool: Black Ops' own achievements, kept locally.
//
// The game scripts still unlock every retail achievement (Easter Eggs, campaign and Zombies challenges, Zork):
// giveachievement reaches Live_GiveAchievement, which only told Steam. Without Steam they were lost. Here each
// new one is written to <fs_homepath>/achievements.txt ("ID<tab>unix time" per line), announced in game with a
// bold message, and the launcher's Achievements page reads the same file.
#include "t5_achievements.h"

#include <cgame_mp/cg_main_mp.h>
#include <client/client.h>
#include <qcommon/common.h>
#include <universal/com_files.h>
#include <universal/dvar.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <set>
#include <string>

namespace
{
std::mutex g_lock;
std::set<std::string> g_unlocked;
bool g_loaded;

std::string FilePath()
{
    const char *home = fs_homepath && fs_homepath->current.string ? fs_homepath->current.string : ".";
    return std::string(home) + "/achievements.txt";
}

void Load()
{
    if (g_loaded)
        return;
    g_loaded = true;
    if (FILE *f = fopen(FilePath().c_str(), "r"))
    {
        char line[256];
        while (fgets(line, sizeof(line), f))
        {
            char *end = line + strcspn(line, "\t\r\n ");
            *end = 0;
            if (line[0])
                g_unlocked.insert(line);
        }
        fclose(f);
    }
}

// "SP_ZOM_SILVERBACK" -> "Zom Silverback": the IDs are all the game hands over (Steam had the titles).
std::string Pretty(const char *id)
{
    std::string out;
    const char *p = id;
    if (!strncmp(p, "SP_", 3) || !strncmp(p, "MP_", 3))
        p += 3;
    if (!strncmp(p, "LVL_", 4))
        p += 4;
    bool start = true;
    for (; *p; ++p)
    {
        if (*p == '_')
        {
            out += ' ';
            start = true;
            continue;
        }
        out += start ? (char)toupper((unsigned char)*p) : (char)tolower((unsigned char)*p);
        start = false;
    }
    return out;
}
} // namespace

void T5_AchievementUnlocked(const char *id)
{
    if (!id || !*id)
        return;
    {
        std::lock_guard<std::mutex> l(g_lock);
        Load();
        if (!g_unlocked.insert(id).second)
            return;   // had it already
        if (FILE *f = fopen(FilePath().c_str(), "a"))
        {
            fprintf(f, "%s\t%lld\n", id, (long long)time(nullptr));
            fclose(f);
        }
    }
    Com_Printf(0, "[t5-ach] achievement unlocked: %s\n", id);
    // In game, on screen; the front end (Zork on the terminal) has no game messages, the log and the file do.
    if (CL_GetLocalClientConnectionState(0) == CA_ACTIVE)
        CG_BoldGameMessage(0, va("Achievement unlocked: %s", Pretty(id).c_str()), 4000);
}
