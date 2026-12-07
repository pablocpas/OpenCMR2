#include "Stage.h"
#include "GameInfo.h"

// GLOBAL: CMR2 0x00542cac
char g_stageSplitCount = 0;
// GLOBAL: CMR2 0x00542cad
char g_loopedCheckpointMode;
// GLOBAL: CMR2 0x00542cae
char g_stageLooped;
// GLOBAL: CMR2 0x00542cb0
int g_primaryStartDriver;
// GLOBAL: CMR2 0x00542cb4
int g_playerStartLane[8];     // per player: start lane (0/1) of the super special
// GLOBAL: CMR2 0x00542c70
int g_stageCheckpointCount;
// GLOBAL: CMR2 0x00542c74
int g_splitPositionCount;
// GLOBAL: CMR2 0x00542c7c
int g_splitPositions[12];

// FUNCTION: CMR2 0x004583c0
int GetStageSplitCount(void)
{
	return g_stageSplitCount;
}

// FUNCTION: CMR2 0x00458390
int Stage_GetDriverCount(void)
{
    return g_stageArchiveTables.driverCount;
}

// FUNCTION: CMR2 0x004583a0
int Stage_GetSplitPositionCount(void)
{
    return g_splitPositionCount;
}

// FUNCTION: CMR2 0x004583b0
int Stage_GetSplitPositionFixed(int index)
{
    return g_splitPositions[index];
}

// GLOBAL: CMR2 0x00542d38
int g_gridStartRoutePositions[8];

#include "Car.h"
void RallyData_SetCarRaceRecordPosition(Car *pCar, int value);

// Start positions (x, -, z) of the cars when the rally modes use fixed grids.
// GLOBAL: CMR2 0x00542cd8
int g_fixedGridStartPositions[8][3];

unsigned char RallyData_GetSelectionFlag26(void);
unsigned int RallyData_GetFlag31(void);
unsigned int RallyData_GetSelectionFlag27(void);

// Start x/z of a car: from the grid table, or one of the stage's start
// points (pStarts, 3 ints each) depending on the mode.
// FUNCTION: CMR2 0x004583d0
void Stage_GetCarStartXZ(int car, int *pStarts, int *pOut)
{
    int i;

    if (!(BYTE)RallyData_GetSelectionFlag26() && !(BYTE)RallyData_GetFlag31()) {
        if ((BYTE)RallyData_GetSelectionFlag27()) {
            if (CGameInfo::GetGameModeOptionBit19()) {
                i = g_playerStartLane[car];
                pOut[0] = pStarts[i * 3];
                pOut[2] = pStarts[i * 3 + 2];
                return;
            }
            if (car != g_primaryStartDriver) {
                pOut[0] = pStarts[3];
                pOut[2] = pStarts[5];
                return;
            }
        }
        pOut[0] = pStarts[0];
        pOut[2] = pStarts[2];
        return;
    }
    pOut[0] = g_fixedGridStartPositions[car][0];
    pOut[2] = g_fixedGridStartPositions[car][2];
}

// Puts every car back on its stored route position.
// FUNCTION: CMR2 0x00458480
void Stage_RestoreCarsToRoutePositions(void)
{
    int i;

    for (i = 0; i < g_stageArchiveTables.driverCount; i++) {
        Car *pCar = Car_Get(i);
        RallyData_SetCarRaceRecordPosition(pCar, g_gridStartRoutePositions[i] >> 16);
    }
}

// FUNCTION: CMR2 0x004584c0
int Stage_GetPrimaryStartDriver(void)
{
    return g_primaryStartDriver;
}

// Previous checkpoint, wrapping round on looped stages.
// FUNCTION: CMR2 0x00459320
int Stage_GetPreviousCheckpoint(int index)
{
    int result = index - 1;
    if (result == -1) {
        if (g_stageLooped != 0) {
            index = g_stageCheckpointCount;
            result = index - 1;
        } else {
            result = 0;
        }
    }
    return result;
}

// Next checkpoint, wrapping round on looped stages.
// FUNCTION: CMR2 0x00459350
int Stage_GetNextCheckpoint(int index)
{
    index++;
    if (index == g_stageCheckpointCount && g_stageLooped != 0)
        index = 0;
    return index;
}


// Start-grid side flag used by the stage start layout (0/1).
// GLOBAL: CMR2 0x00542cd4
int g_startGridSide;
