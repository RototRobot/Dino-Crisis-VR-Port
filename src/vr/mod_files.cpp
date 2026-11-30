#include "mod_files.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dcvr
{
    namespace
    {
        bool GameDir(char* out, size_t n)
        {
            char path[MAX_PATH];
            const DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
            char* slash = len && len < MAX_PATH ? strrchr(path, '\\') : nullptr;
            if (!slash)
                return false;
            *slash = 0;
            return snprintf(out, n, "%s", path) < (int)n;
        }

        bool IsDir(const char* path)
        {
            const DWORD a = GetFileAttributesA(path);
            return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
        }
    }

    bool ModFindIn(const char* group, const char* slot, const char* file, char* path, size_t pathSize, char* pack,
                   size_t packSize)
    {
        char game[MAX_PATH], slotDir[MAX_PATH], ini[MAX_PATH], want[MAX_PATH] = {};
        if (!GameDir(game, sizeof(game)) ||
            snprintf(slotDir, sizeof(slotDir), "%s\\mods\\%s\\%s", game, group, slot) >= (int)sizeof(slotDir))
            return false;
        snprintf(ini, sizeof(ini), "%s\\dcvr.ini", g_dllDir[0] ? g_dllDir : game);
        GetPrivateProfileStringA("models", slot, "", want, sizeof(want), ini);
        char found[MAX_PATH] = {};
        if (want[0] && !strchr(want, '\\') && !strchr(want, '/') && strcmp(want, ".") && strcmp(want, ".."))
        {
            char dir[MAX_PATH];
            if (snprintf(dir, sizeof(dir), "%s\\%s", slotDir, want) < (int)sizeof(dir) && IsDir(dir))
                snprintf(found, sizeof(found), "%s", want);
            else
                Log("models: %s pack '%s' named in dcvr.ini is not in mods\\%s\\%s", slot, want, group, slot);
        }
        if (!found[0])
        {
            char pattern[MAX_PATH];
            snprintf(pattern, sizeof(pattern), "%s\\*", slotDir);
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA(pattern, &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                do
                {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
                        continue;
                    if (!found[0] || _stricmp(fd.cFileName, found) < 0)
                        snprintf(found, sizeof(found), "%s", fd.cFileName);
                } while (FindNextFileA(h, &fd));
                FindClose(h);
            }
        }
        if (!found[0])
        {
            Log("models: no %s pack in mods\\%s\\%s, the game's model stays", slot, group, slot);
            return false;
        }
        if (snprintf(pack, packSize, "%s\\%s", slotDir, found) >= (int)packSize ||
            snprintf(path, pathSize, "%s\\%s", pack, file) >= (int)pathSize)
            return false;
        char ini2[MAX_PATH], author[128] = {}, licence[64] = {};
        snprintf(ini2, sizeof(ini2), "%s\\pack.ini", pack);
        GetPrivateProfileStringA("credits", "author", "", author, sizeof(author), ini2);
        GetPrivateProfileStringA("credits", "licence", "", licence, sizeof(licence), ini2);
        Log("models: %s pack '%s'%s%s%s%s", slot, found, author[0] ? ", by " : "", author, licence[0] ? ", " : "", licence);
        return true;
    }

    bool ModFind(const char* slot, const char* file, char* path, size_t pathSize, char* pack, size_t packSize)
    {
        return ModFindIn("player", slot, file, path, pathSize, pack, packSize);
    }

    float ModPackFloat(const char* pack, const char* key, float def)
    {
        char ini[MAX_PATH], buf[64] = {};
        if (snprintf(ini, sizeof(ini), "%s\\pack.ini", pack) >= (int)sizeof(ini))
            return def;
        GetPrivateProfileStringA("model", key, "", buf, sizeof(buf), ini);
        return buf[0] ? (float)atof(buf) : def;
    }

    bool ModPackIs(const char* pack, const char* key, const char* want)
    {
        char ini[MAX_PATH], buf[64] = {};
        if (snprintf(ini, sizeof(ini), "%s\\pack.ini", pack) >= (int)sizeof(ini))
            return false;
        GetPrivateProfileStringA("model", key, "", buf, sizeof(buf), ini);
        return _stricmp(buf, want) == 0;
    }
}
