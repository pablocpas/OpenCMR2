#include "NetworkLeaderboards.h"
#include "RegKey.h"
#include "InstallInfo.h"
#include "FileBuffer.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "main.h"

int CNetworkLeaderboards::m_leaderboardId = -1;
int CNetworkLeaderboards::m_totalLeaderboards;
NetworkLeaderboard CNetworkLeaderboards::m_leaderboards[32];
char CNetworkLeaderboards::m_strNetworkLeaderboardsDir[40] = "%s\\NetworkLeaderboards\\leaderboards.nlb";

// FUNCTION: CMR2 0x0040e3c0
void CNetworkLeaderboards::Reset() {
    m_leaderboardId = -1;
    m_totalLeaderboards = 0;

    // The original compares the cursor signed (jl), so it is an integer
    // address, not a NetworkLeaderboard pointer.
    INT_PTR addr = (INT_PTR)m_leaderboards;
    INT_PTR endAddr = addr + sizeof(m_leaderboards);

    while (addr < endAddr) {
        ((NetworkLeaderboard *)addr)->isLoaded = 0;
        addr += sizeof(NetworkLeaderboard);
    }
}

// FUNCTION: CMR2 0x0040e3f0
bool CNetworkLeaderboards::LoadLeaderboards(void) {
    char fileLocation[MAX_PATH];
    GenericFile * fileBuffer;
    bool hasLoaded = false;
    NetworkLeaderboardsFile* leaderboards;

    sprintf(fileLocation, m_strNetworkLeaderboardsDir, CRegKey::GetValueFromKey(CRegKey::m_rkv_gameHDPath));
    leaderboards = (NetworkLeaderboardsFile*)CFileBuffer::GetGenericFileBuffer(fileLocation, TRUE);
    if (leaderboards != NULL) {
        if (CGenericFileLoader::GetGenericFileSize() == 0x2088) {
            m_leaderboardId = leaderboards->leaderboardID;
            m_totalLeaderboards = leaderboards->totalLeaderboards;
            
            memcpy(&m_leaderboards, leaderboards->leaderboards, sizeof(leaderboards->leaderboards));
            hasLoaded = TRUE;
            
        }

        CFileBuffer::FreeGenericFileBuffer(leaderboards);
    }

    return hasLoaded;
}

// Writes the leaderboards back to NetworkLeaderboards\leaderboards.nlb.
// FUNCTION: CMR2 0x0040e470
void CNetworkLeaderboards::SaveLeaderboards(void)
{
    NetworkLeaderboardsFile *pFile;
    char fileLocation[MAX_PATH];

    pFile = (NetworkLeaderboardsFile *)CFileBuffer::AllocateLockedBuffer(0x2088);
    if (pFile != NULL) {
        pFile->leaderboardID = m_leaderboardId;
        pFile->totalLeaderboards = m_totalLeaderboards;
        memcpy(pFile->leaderboards, m_leaderboards, sizeof(pFile->leaderboards));
        sprintf(fileLocation, m_strNetworkLeaderboardsDir, CRegKey::GetValueFromKey(CRegKey::m_rkv_gameHDPath));
        CInstallInfo::WriteFileToDisk(fileLocation, 0, pFile, 0x2088);
        CFileBuffer::FreeGenericFileBuffer(pFile);
    }
}

// FUNCTION: CMR2 0x0040e4f0
int CNetworkLeaderboards::GetLeaderboardId(void)
{
    return m_leaderboardId;
}

// FUNCTION: CMR2 0x0040e500
void CNetworkLeaderboards::SetLeaderboardId(int id)
{
    m_leaderboardId = id;
}

// FUNCTION: CMR2 0x0040e540
int CNetworkLeaderboards::GetTotalLeaderboards(void)
{
    return m_totalLeaderboards;
}

// FUNCTION: CMR2 0x0040e510
NetworkLeaderboard *CNetworkLeaderboards::GetLoadedLeaderboard(int index)
{
    NetworkLeaderboard *p = &m_leaderboards[index];
    return *(BYTE *)p ? p : NULL;
}

void NetworkLeaderboard_PublishBoard(BYTE *p);

// Leaderboard order: most wins first, then names in reverse order.
// FUNCTION: CMR2 0x0040e790
int __cdecl NetworkLeaderboard_CompareEntries(const void *a, const void *b)
{
    const NetworkLeaderboardEntry *e1 = (const NetworkLeaderboardEntry *)a;
    const NetworkLeaderboardEntry *e2 = (const NetworkLeaderboardEntry *)b;

    if (e1->wins > e2->wins)
        return -1;
    if (e1->wins < e2->wins)
        return 1;
    if (strcmp(e1->name, e2->name) > 0)
        return -1;
    return strcmp(e1->name, e2->name) < 0 ? 1 : -1;
}

// FUNCTION: CMR2 0x0040e850
void NetworkLeaderboard_SortAndPublish(int index)
{
    qsort(CNetworkLeaderboards::m_leaderboards[index].entries, 0x20, sizeof(NetworkLeaderboardEntry), NetworkLeaderboard_CompareEntries);
    NetworkLeaderboard_PublishBoard((BYTE *)&CNetworkLeaderboards::m_leaderboards[index]);
}

void *RallyData_GetRecord(BYTE index);

// Adds an empty leaderboard whose first entry is the local player.
// FUNCTION: CMR2 0x0040e550
void CNetworkLeaderboards::AddLeaderboard(void)
{
    int i;

    *(BYTE *)&m_leaderboards[m_totalLeaderboards].isLoaded = 1;
    for (i = 0; i < MAX_LEADERBOARD_PLAYERS; i++) {
        sprintf(m_leaderboards[m_totalLeaderboards].entries[i].name, CMain::m_logFileBlankLine);
        m_leaderboards[m_totalLeaderboards].entries[i].wins = 0;
    }
    sprintf(m_leaderboards[m_totalLeaderboards].entries[0].name, (char *)RallyData_GetRecord(0));
    m_totalLeaderboards++;
}

// Removes a leaderboard, moving the following ones down.
// FUNCTION: CMR2 0x0040e5e0
void CNetworkLeaderboards::RemoveLeaderboard(int index)
{
    int i;

    if (m_leaderboardId >= index)
        m_leaderboardId--;
    *(BYTE *)&m_leaderboards[m_totalLeaderboards].isLoaded = 1;
    if (index < MAX_LEADERBOARDS - 1) {
        for (i = index; i < MAX_LEADERBOARDS - 1; i++)
            m_leaderboards[i] = m_leaderboards[i + 1];
    }
    m_leaderboards[MAX_LEADERBOARDS - 1].isLoaded = 0;
    m_totalLeaderboards--;
}

// Adds wins to the entry with the given name, creating it in the first
// empty slot when it is not listed yet, and re-sorts the leaderboard.
// FUNCTION: CMR2 0x0040e660
void NetworkLeaderboard_AddWins(int index, char *name, int wins)
{
    int i;

    for (i = 0; i < 0x20; i++) {
        if (strcmp(CNetworkLeaderboards::m_leaderboards[index].entries[i].name, name) == 0) {
            CNetworkLeaderboards::m_leaderboards[index].entries[i].wins += wins;
            NetworkLeaderboard_SortAndPublish(index);
            return;
        }
    }
    for (i = 0; i < 0x20; i++) {
        if (strcmp(CNetworkLeaderboards::m_leaderboards[index].entries[i].name, CMain::m_logFileBlankLine) == 0) {
            strcpy(CNetworkLeaderboards::m_leaderboards[index].entries[i].name, name);
            CNetworkLeaderboards::m_leaderboards[index].entries[i].wins = wins;
            break;
        }
    }
    NetworkLeaderboard_SortAndPublish(index);
}

// Copy of the leaderboard last published to the race HUD (0x104 =
// sizeof(NetworkLeaderboard)); NetworkLeaderboard_PublishBoard fills it and
// NetworkLeaderboard_GetPublishedBoard hands it out while the valid flag is set.
// GLOBAL: CMR2 0x00533900
BYTE g_publishedLeaderboard[0x104];
// Non-zero while g_publishedLeaderboard holds a published board; cleared by
// NetworkLeaderboard_ClearPublishedBoard at the start of a race.
// GLOBAL: CMR2 0x00535b8c
BYTE g_publishedLeaderboardValid;

// FUNCTION: CMR2 0x0040e890
void NetworkLeaderboard_ClearPublishedBoard(void)
{
    g_publishedLeaderboardValid = 0;
}

// FUNCTION: CMR2 0x0040e8a0
void NetworkLeaderboard_PublishBoard(BYTE *p)
{
    memcpy(g_publishedLeaderboard, p, sizeof(g_publishedLeaderboard));
    g_publishedLeaderboardValid = 1;
}

// FUNCTION: CMR2 0x0040e8c0
BYTE *NetworkLeaderboard_GetPublishedBoard(void)
{
    return g_publishedLeaderboardValid ? g_publishedLeaderboard : NULL;
}
