// T5Jool: Plutonium T5 script compatibility. See t5_pluto.h.
#include "t5_pluto.h"
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_vm.h>
#include <game_mp/g_scr_main_mp.h>
#include <qcommon/common.h>
#include <universal/dvar.h>

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <dirent.h>
#include <map>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

void __cdecl IncInParam(scriptInstance_t inst);

int g_t5PlutoDetours;

namespace {
const scriptInstance_t kInst = SCRIPTINSTANCE_SERVER;

struct Script { std::string name, path; int main = 0, init = 0; };
std::vector<Script> s_scripts;
std::map<std::string, std::string> s_paths;          // "scripts/zm/x.gsc" -> file on disk
std::set<std::string> s_wanted;                      // "maps/_utility::name" named by getFunction in the scripts
std::unordered_map<std::string, int> s_handles;      // the same keys, resolved
std::unordered_map<const char *, const char *> s_detours;
std::unordered_set<const char *> s_skipOnce;

std::string Lower(std::string s)
{
    for (char &c : s)
        c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    return s;
}

std::string Key(const std::string &file, const std::string &name)
{
    std::string f = Lower(file);
    if (f.size() > 4 && f.compare(f.size() - 4, 4, ".gsc") == 0)
        f.resize(f.size() - 4);
    return f + "::" + Lower(name);
}

bool IsDir(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string ReadText(const std::string &path)
{
    std::string out;
    if (FILE *f = fopen(path.c_str(), "rb")) {
        char buf[16384];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            out.append(buf, n);
        fclose(f);
    }
    return out;
}

// getFunction( "maps/_utility", "is_coop" ): the literal pairs, so they can be resolved while the
// script positions are still known (they are freed once the level's scripts are loaded).
void ScanGetFunction(const std::string &text)
{
    const std::string low = Lower(text);
    for (size_t at = low.find("getfunction"); at != std::string::npos; at = low.find("getfunction", at + 11)) {
        size_t p = low.find_first_not_of(" \t\r\n", at + 11);
        if (p == std::string::npos || low[p] != '(')
            continue;
        std::string parts[2];
        bool ok = true;
        for (int i = 0; i < 2 && ok; ++i) {
            p = low.find_first_not_of(" \t\r\n", p + 1);
            if (p == std::string::npos || low[p] != '"') {
                ok = false;
                break;
            }
            const size_t e = low.find('"', p + 1);
            if (e == std::string::npos) {
                ok = false;
                break;
            }
            parts[i] = text.substr(p + 1, e - p - 1);
            p = low.find_first_not_of(" \t\r\n", e + 1);
            if (p == std::string::npos || low[p] != (i == 0 ? ',' : ')'))
                ok = false;
        }
        if (ok)
            s_wanted.insert(Key(parts[0], parts[1]));
    }
}

// The script folders of this level, in the order Plutonium loads them: all modes, then the mode,
// then the map.
std::vector<std::string> Folders()
{
    const std::string map = Lower(Dvar_GetString("mapname"));
    std::vector<std::string> out;
#ifdef KISAK_SP
    const bool zombies = Dvar_GetInt("zombiemode") != 0;
    out = { "scripts/sp" };
    if (zombies)
        out.insert(out.end(), { "scripts/sp/zom", "scripts/zm" });
    const size_t modes = out.size();
    for (size_t i = 0; i < modes; ++i)
        out.push_back(out[i] + "/" + map);
#else
    out = { "scripts/mp", "scripts/mp/" + map };
#endif
    return out;
}

std::vector<std::string> Roots()
{
    std::vector<std::string> roots;
    for (const char *dvar : { "fs_basepath", "fs_homepath" }) {
        const char *base = Dvar_GetString(dvar);
        if (!base || !*base)
            continue;
        for (const std::string &r : { std::string(base), std::string(base) + "/storage/t5" })
            if (std::find(roots.begin(), roots.end(), r) == roots.end())
                roots.push_back(r);
    }
    return roots;
}

const char *FuncPos(unsigned index)
{
    if (Scr_GetType(index, kInst) != VAR_FUNCTION) {
        Scr_ParamError(index, "not a function pointer", kInst);
        return 0;
    }
    return gScrVmPub[kInst].top[-(int)index].u.codePosValue;
}

void AddFunc(const char *pos)
{
    IncInParam(kInst);
    gScrVmPub[kInst].top->type = VAR_FUNCTION;
    gScrVmPub[kInst].top->u.codePosValue = pos;
}

// getFunction( file, name ): the function, or undefined when that level does not have it.
void GScr_GetFunction()
{
    const std::string file = Scr_GetString(0, kInst), name = Scr_GetString(1, kInst);
    const auto it = s_handles.find(Key(file, name));
    if (it == s_handles.end() || !it->second) {
        if (s_wanted.count(Key(file, name)) == 0)
            Com_PrintWarning(23, "getFunction: %s::%s is only found when both names are written as text\n",
                file.c_str(), name.c_str());
        Scr_AddUndefined(kInst);
        return;
    }
    AddFunc(gScrVarPub[kInst].programBuffer + it->second);
}

// replaceFunc( old, new [, priority] ): every later call of old runs new instead.
void GScr_ReplaceFunc()
{
    const char *from = FuncPos(0), *to = FuncPos(1);
    if (!from || !to)
        return;
    if (from == to)
        s_detours.erase(from);
    else
        s_detours[from] = to;
    g_t5PlutoDetours = (int)s_detours.size();
}

// disableDetourOnce( func ): the next call of func runs the original, from inside its replacement.
void GScr_DisableDetourOnce()
{
    if (const char *pos = FuncPos(0))
        s_skipOnce.insert(pos);
}

void GScr_IsDedicated()
{
    Scr_AddBool(Dvar_GetInt("dedicated") != 0, kInst);
}

void RunAll(bool init)
{
    for (const Script &s : s_scripts) {
        const int handle = init ? s.init : s.main;
        if (!handle)
            continue;
        const unsigned short t = Scr_ExecThread(kInst, handle, 0);
        Scr_FreeThread(t, kInst);
    }
}
} // namespace

const char *T5_Pluto_Detour(const char *pos)
{
    const auto it = s_detours.find(pos);
    if (it == s_detours.end())
        return pos;
    if (s_skipOnce.erase(pos))
        return pos;
    return it->second;
}

const char *T5_Pluto_ScriptPath(const char *extFilename)
{
    if (s_paths.empty() || !extFilename)
        return 0;
    const auto it = s_paths.find(Lower(extFilename));
    return it == s_paths.end() ? 0 : it->second.c_str();
}

void (*T5_Pluto_GetFunction(const char *name))()
{
    if (!strcmp(name, "getfunction"))
        return GScr_GetFunction;
    if (!strcmp(name, "replacefunc"))
        return GScr_ReplaceFunc;
    if (!strcmp(name, "disabledetouronce"))
        return GScr_DisableDetourOnce;
    if (!strcmp(name, "isdedicated"))
        return GScr_IsDedicated;
    return 0;
}

void T5_Pluto_LoadScripts(int inst)
{
    if (inst != kInst)
        return;
    s_scripts.clear();
    s_paths.clear();
    s_wanted.clear();
    s_handles.clear();
    s_detours.clear();
    s_skipOnce.clear();
    g_t5PlutoDetours = 0;
    if (getenv("T5_NO_SCRIPTS"))
        return;

    const std::vector<std::string> roots = Roots();
    for (const std::string &folder : Folders()) {
        std::vector<std::string> names;
        for (const std::string &root : roots) {
            const std::string dir = root + "/" + folder;
            if (!IsDir(dir))
                continue;
            if (DIR *d = opendir(dir.c_str())) {
                while (dirent *e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n.size() > 4 && Lower(n.substr(n.size() - 4)) == ".gsc" && !IsDir(dir + "/" + n)) {
                        const std::string virt = folder + "/" + Lower(n);
                        if (!s_paths.count(virt)) {
                            s_paths[virt] = dir + "/" + n;
                            names.push_back(virt.substr(0, virt.size() - 4));
                        }
                    }
                }
                closedir(d);
            }
        }
        std::sort(names.begin(), names.end());
        for (const std::string &name : names)
            s_scripts.push_back({ name, s_paths[name + ".gsc"] });
    }

    for (Script &s : s_scripts) {
        ScanGetFunction(ReadText(s.path));
        s.main = GScr_LoadScriptAndLabel(kInst, s.name.c_str(), "main", 0);
        s.init = GScr_LoadScriptAndLabel(kInst, s.name.c_str(), "init", 0);
        Com_Printf(23, "[t5] script %s (%s%s)\n", s.path.c_str(), s.main ? "main" : "", s.init ? (s.main ? ", init" : "init") : "");
    }
}

void T5_Pluto_ScriptsLoaded(int inst)
{
    if (inst != kInst || s_wanted.empty())
        return;
    int found = 0;
    for (const std::string &key : s_wanted) {
        const size_t sep = key.find("::");
        const int handle = Scr_GetFunctionHandle(kInst, key.substr(0, sep).c_str(), key.substr(sep + 2).c_str());
        s_handles[key] = handle;
        found += handle != 0;
    }
    Com_Printf(23, "[t5] getFunction: %d of %d functions found in this level\n", found, (int)s_wanted.size());
}

void T5_Pluto_RunMain()
{
    RunAll(false);
}

void T5_Pluto_RunInit()
{
    RunAll(true);
}
