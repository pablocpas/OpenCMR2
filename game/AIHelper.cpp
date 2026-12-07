#include "AIHelper.h"
#include "GameInfo.h"
#include "RallyData.h"

// GLOBAL: CMR2 0x005166b4
char g_aiNames[15][20] = {
    "mcrae",
    "erikson",
    "dugas",
    "baca",
    "tizot",
    "aikita",
    "huber",
    "ingauld",
    "jonsson",
    "truman",
    "jones",
    "kastis",
    "candido",
    "cooper",
    "utzman"};

// FUNCTION: CMR2 0x00407f80
int CAIHelper::ResolveNameIndex(int id)
{
    unsigned char difficulty;

    if ((id < 0) || (5 < id))
        id = 0;

    difficulty = CGameInfo::GetConfiguredDifficulty();
    if (difficulty == 2)
        return id;

    difficulty = CGameInfo::GetConfiguredDifficulty();
    if (difficulty == 1)
        return id + 5;

    return id + 10;
}

// FUNCTION: CMR2 0x00407ec0
char *CAIHelper::GetNameForID(int id)
{
    if (CGameInfo::GetConfiguredGameMode() != 5)
    {
        if (CGameInfo::GetConfiguredGameMode() != 6)
        {
            if (CGameInfo::GetConfiguredGameMode() != 7)
            {
                if (id < 0 || id > 15)
                    id = 0;

                return g_aiNames[id];
            }
        }
    }

    // The subtraction is kept as its own local: MSVC then holds the state byte
    // in cl and the difference in eax, matching the original.
    int offset = id - RallyDataState();

    return g_aiNames[CAIHelper::ResolveNameIndex(offset)];
}
