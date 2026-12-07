#include <math.h>
#include "SoundCurve.h"
#include "FloatToInt.h"
#include <windows.h>
#include <string.h>
#include "NetPlayers.h"
#include "Car.h"
#include "Sprite.h"
#include "Graphics.h"
#include "GameInfo.h"
#include "RallyData.h"
#include "FixedPoint.h"
#include "main.h"
extern const float g_netOne;
extern const float g_netZero;
extern const float g_netFontOffset;
extern const float g_netFontInverseScale;
extern const float g_netFontMaximumScale;

// Network messages sent during a race (0x427620-0x428760)

char Network_SendPlayerMessage(int to, int guaranteed, void *data, int size);
int NetPlayers_GetAccumulatedTotal(void);
void NetPlayers_BlockStatisticsReception(void);


// Index of the last stage time and split time sent to the other players
// (-1 when none since the reset).
// GLOBAL: CMR2 0x00539dcc
int g_netLastSentStageIndex;
// GLOBAL: CMR2 0x00539ed0
int g_netLastSentSplit;
// GLOBAL: CMR2 0x00539ed8
BYTE g_netRaceSoundMode;
// Per player (8): state of the screen flash/fade overlay driven by
// NetRace_StartPlayerFade and advanced by NetRace_UpdatePlayerFlashTimer.
// Colour of the overlay (0x00RRGGBB, read as three bytes).
// GLOBAL: CMR2 0x0053a00c
int g_playerFlashColour[8];
// Flash timer of the previous frame, used to interpolate the intensity.
// GLOBAL: CMR2 0x0053a02c
int g_playerFlashTimePrev[8];
// Current flash timer, advanced by g_physicsTimeStep per frame; the fade ends
// (or restarts, mode 3) when it passes g_playerFlashDuration.
// GLOBAL: CMR2 0x0053a04c
int g_playerFlashTime[8];
// Flash intensity (0..0x10000) used as the overlay alpha (>>16 then * 0xff).
// GLOBAL: CMR2 0x0053a06c
int g_playerFlashIntensity[8];
// Per-player fade: the callback runs when the fade (mode) completes.
typedef void (*FadeCallback)(BYTE index);
// GLOBAL: CMR2 0x0053a08c
FadeCallback g_fadeCallbacks[8];
// Fade mode per player (0 = off); 3 = fade out, 4 = finished.
// GLOBAL: CMR2 0x0053a0ac
int g_netPlayerFadeActive[8];
// Fade "check" argument per player: when non-zero the flash update only runs with
// check == 0. NetRace.cpp's own fades pass 0; Car_ResetToStage's reset fade
// passes 1, so the overlay of a resetting car is only updated from the
// unconditional paths.
// GLOBAL: CMR2 0x0053a0cc
int g_playerFlashCheck[8];
// Duration (speed) of the fade in timer units; also the magnitude the mode 3
// restart counts back from.
// GLOBAL: CMR2 0x0053a0ec
int g_playerFlashDuration[8];
// Sprite layer the overlay rectangle is drawn on (Sprite_FillRect).
// GLOBAL: CMR2 0x0053a20c
int g_playerFlashLayer[8];
extern CarNetRecord g_carNetRecords[8];

// Font picked for the screen size (0x28 normal, 0x29 small).
// GLOBAL: CMR2 0x005393d4
int g_netRaceFont;

// Chooses the HUD font from the screen size and the number of players shown.
// FUNCTION: CMR2 0x00427580
void NetRace_SelectHUDFont(int width, int height, int players)
{
    float rowWidth = (float)(players * 0xc0 + 0x230);
    float scaleX = X87S_DIV(X87S_FILD(float, width), rowWidth);
    float scaleY = X87S_DIV(X87S_FILD(float, height), (X87S_MUL(X87S_FILD(float, players), rowWidth)));
    float scale;

    if (scaleY < scaleX)
        scale = scaleY;
    else
        scale = scaleX;
    if (scale > g_netFontMaximumScale)
        scale = g_netFontMaximumScale;
    g_netRaceFont = 0x28;
    if ((g_netOne / scale) * g_netFontInverseScale - g_netFontOffset > g_netZero)
        g_netRaceFont = 0x29;
}

// FUNCTION: CMR2 0x00427620
int NetRace_GetPlayerStatisticsValue(int index)
{
    return g_carNetRecords[index].menuOpen;
}

// FUNCTION: CMR2 0x00427640
void NetRace_SetRaceControlFlag(BYTE param1)
{
    g_netTriangleState.enabled = param1;
}

// FUNCTION: CMR2 0x00427650
void NetRace_ResetLastSentTimeIndices(void)
{
    g_netLastSentSplit = -1;
    g_netLastSentStageIndex = -1;
}

// FUNCTION: CMR2 0x00427660
int NetRace_GetLastSentSplit(void)
{
    return g_netLastSentSplit;
}

// FUNCTION: CMR2 0x00427670
int NetRace_GetLastSentStageIndex(void)
{
    return g_netLastSentStageIndex;
}

// Colour of the fade that closes the stage on packet 14 when the session is not
// a mode-8 network race; the other paths pass g_networkFadeColour (0xacb49c).
// Zero in the original data, so that close fades to black.
// GLOBAL: CMR2 0x00539ed4
int g_netCloseFadeColour;

void NetPlayers_SetRemoteCarClass(DWORD *pId, unsigned int carClass);
void NetPlayers_MarkPlayerReadyByID(DWORD *pId);
void NetPlayers_RecordRemoteSplitTime(DWORD *pId, int split, unsigned int time);
void NetPlayers_RecordRemoteStageTime(DWORD *pId, int stage, unsigned int time);
void NetPlayers_MarkPlayerFinishedByID(DWORD *pId);
void NetPlayers_RecordPlayerFinishTime(DWORD *pId, unsigned int time, int value);
void NetPlayers_ReceiveStatistics(DWORD *pId, NetStats *pStats);
void NetPlayers_ReceivePublishedLeaderboard(char valid, BYTE *p);
void NetPlayers_BuildFinalClassification(void);
void NetworkChat_AppendLine(DWORD *pFrom, char *text, char local);
void Race_SetFlag3810C(void);
void Race_SetFlag37FFA(void);
void GameMenu_FinishContinueFade(BYTE index);
void GameMenu_FinishNetworkCloseFade(BYTE index);
void GameMenu_FinishNetworkRestartFade(BYTE index);
void GameMenu_FinishNetworkResultsQuitFade(BYTE index);
void NetRace_FadeOutPlayerScreen(BYTE index, FadeCallback pfnDone, int param3, int param4, int param5, char force);
extern int g_playerEventTime[2];
extern int g_networkFadeColour;

// Split (type 8) or stage (type 9) time of a player in the in-race stream.
struct NetTimeMessage {
    BYTE type;
    BYTE index;         // 0x1 split or stage index
    int time;           // 0x4
};

// Finish message (type 10): the stage time and the accumulated total.
struct NetFinishMessage {
    BYTE type;
    int time;           // 0x4
    int total;          // 0x8
};

// Dispatches a message of the in-race network stream to its handler.
// FUNCTION: CMR2 0x004276c0
void NetRace_DispatchRacePacket(DWORD *pId, BYTE *pPacket)
{
    switch (pPacket[0]) {
    case 0xb:
        if (g_netTriangleState.enabled != 0) {
            NetPlayers_ReceiveStatistics(pId, (NetStats *)(pPacket + 2));
            return;
        }
        break;
    case 7:
        NetPlayers_MarkPlayerReadyByID(pId);
        return;
    case 8:
        NetPlayers_RecordRemoteSplitTime(pId, ((NetTimeMessage *)pPacket)->index, ((NetTimeMessage *)pPacket)->time);
        return;
    case 9:
        NetPlayers_RecordRemoteStageTime(pId, ((NetTimeMessage *)pPacket)->index, ((NetTimeMessage *)pPacket)->time);
        return;
    case 10:
        NetPlayers_MarkPlayerFinishedByID(pId);
        NetPlayers_RecordPlayerFinishTime(pId, ((NetFinishMessage *)pPacket)->time, ((NetFinishMessage *)pPacket)->total);
        return;
    case 12:
        NetRace_FadeOutPlayerScreen(0, GameMenu_FinishNetworkResultsQuitFade, 1, 0, g_networkFadeColour, 1);
        return;
    case 13:
        NetRace_FadeOutPlayerScreen(0, GameMenu_FinishContinueFade, 1, 0, g_networkFadeColour, 1);
        return;
    case 14:
        Race_SetFlag3810C();
        if (CGameInfo::GetConfiguredGameMode() == 8) {
            Race_SetFlag37FFA();
            NetRace_FadeOutPlayerScreen(0, GameMenu_FinishNetworkCloseFade, 1, 0, g_networkFadeColour, 1);
        } else {
            NetRace_FadeOutPlayerScreen(0, GameMenu_FinishNetworkCloseFade, 1, 0, g_netCloseFadeColour, 1);
        }
        NetPlayers_ClearReadyFlags();
        return;
    case 15:
        Race_SetFlag3810C();
        Race_SetFlag37FFA();
        NetRace_FadeOutPlayerScreen(0, GameMenu_FinishNetworkRestartFade, 1, 0, g_networkFadeColour, 1);
        return;
    case 0:
        NetworkChat_AppendLine((DWORD *)pId, (char *)(pPacket + 1), 0);
        return;
    case 6:
        NetPlayers_SetRemoteCarClass(pId, pPacket[1]);
        return;
    case 0x10:
        g_playerEventTime[0] = CMain::GetFrameDelta();
        NetRace_FadeOutPlayerScreen(0, GameMenu_FinishNetworkResultsQuitFade, 1, 0, g_networkFadeColour, 1);
        return;
    case 0x11:
        NetPlayers_ReceivePublishedLeaderboard(pPacket[1], pPacket + 4);
        NetPlayers_BuildFinalClassification();
        return;
    }
}

int Network_PollReceivedMessageBuffer(DWORD *param1, void **param2);
void NetRace_HandleDeviceNotification(DWORD *pFrom, int *pMessage);
void NetRace_DispatchRacePacket(DWORD *pId, BYTE *pPacket);

// Drains the pending network messages of a race: system messages (from id 0)
// and player packets.
// FUNCTION: CMR2 0x00427890
void NetRace_DrainPendingMessages(void)
{
    DWORD from;
    void *pData;

    while (Network_PollReceivedMessageBuffer(&from, &pData)) {
        if (from == 0)
            NetRace_HandleDeviceNotification(&from, (int *)pData);
        else
            NetRace_DispatchRacePacket(&from, (BYTE *)pData);
    }
}

// Sends the local car state.
// FUNCTION: CMR2 0x004278f0
void NetRace_SendLocalCarState(NetStats *pStats)
{
    struct {
        BYTE type;
        BYTE pad;
        NetStats stats;
    } msg;

    msg.type = 0xb;
    msg.stats = *pStats;
    Network_SendPlayerMessage(0, 0, &msg, sizeof(msg));
}

// FUNCTION: CMR2 0x00427930
void NetRace_SendReady(void)
{
    BYTE msg;

    msg = 7;
    Network_SendPlayerMessage(0, 1, &msg, 1);
}

// Sends the stage time and the accumulated total.
// FUNCTION: CMR2 0x00427950
void NetRace_SendStageAndOverallTimes(int time)
{
    NetFinishMessage msg;

    msg.type = 0xa;
    msg.time = time;
    msg.total = NetPlayers_GetAccumulatedTotal() + time;
    Network_SendPlayerMessage(0, 1, &msg, sizeof(msg));
}

// FUNCTION: CMR2 0x00427990
void NetRace_SendSplitTime(int index, int value)
{
    NetTimeMessage msg;

    g_netLastSentSplit = index;
    msg.type = 8;
    msg.time = value;
    msg.index = index;
    Network_SendPlayerMessage(0, 0, &msg, sizeof(msg));
}

// FUNCTION: CMR2 0x004279d0
void NetRace_SendStageTime(int index, int value)
{
    NetTimeMessage msg;

    g_netLastSentStageIndex = index;
    msg.type = 9;
    msg.time = value;
    msg.index = index;
    Network_SendPlayerMessage(0, 1, &msg, sizeof(msg));
}

// FUNCTION: CMR2 0x00427a10
void NetRace_SendResultsQuit(void)
{
    BYTE msg;

    msg = 0xc;
    Network_SendPlayerMessage(0, 1, &msg, 1);
}

// FUNCTION: CMR2 0x00427a30
void NetRace_SendContinue(void)
{
    BYTE msg;

    msg = 0xd;
    Network_SendPlayerMessage(0, 1, &msg, 1);
    NetPlayers_BlockStatisticsReception();
}

// FUNCTION: CMR2 0x00427a50
void NetRace_SendClose(void)
{
    BYTE msg;

    msg = 0xe;
    Network_SendPlayerMessage(0, 1, &msg, 1);
    NetRace_SetRaceControlFlag(0);
    NetPlayers_BlockStatisticsReception();
}

// FUNCTION: CMR2 0x00427a80
void NetRace_SendRestart(void)
{
    BYTE msg;

    msg = 0xf;
    Network_SendPlayerMessage(0, 1, &msg, 1);
    NetPlayers_BlockStatisticsReception();
}

// FUNCTION: CMR2 0x00427aa0
BYTE NetRace_GetRaceSoundMode(void)
{
    return g_netRaceSoundMode;
}

// FUNCTION: CMR2 0x00427ab0
bool NetRace_IsValueWithinCurveRange(int value, SoundCurve *pRange)
{
    if (value < pRange->min)
        return false;
    if (value > pRange->max)
        return false;
    return true;
}

// Scratch vectors of NetRace_GetListenerDistanceAttenuation: the view's camera
// position, the listener's view position and the vector between them (its length
// is the attenuation distance).
// GLOBAL: CMR2 0x00539ee0
FixVector g_listenerViewPosition;
// GLOBAL: CMR2 0x00539ef0
FixVector g_listenerViewDelta;
// GLOBAL: CMR2 0x00539f00
FixVector g_listenerCameraPosition;

FixMatrix *Car_GetCameraReferenceMatrix(BYTE index);
int Race_IsMultiplayerRecordMode10(void);
unsigned int FixVec_Length(FixVector *pV);
extern CameraRecord g_viewStates[2];

// Loudness of a view's sounds by distance to the listener: 1 up to 2 units,
// fading to 0 at 100.
// match 87%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x00427d50
int NetRace_GetListenerDistanceAttenuation(unsigned int view, int listener)
{
    int index;
    int distance;

    if (Race_IsMultiplayerRecordMode10() != 0)
        index = 1;
    else
        index = listener;
    FixMatrix_GetPosition(&g_listenerCameraPosition, Car_GetCameraReferenceMatrix(view));
    FixMatrix_GetPosition(&g_listenerViewPosition, &g_viewStates[index].matrix);
    g_listenerViewDelta.x = g_listenerCameraPosition.x - g_listenerViewPosition.x;
    g_listenerViewDelta.y = g_listenerCameraPosition.y - g_listenerViewPosition.y;
    g_listenerViewDelta.z = g_listenerCameraPosition.z - g_listenerViewPosition.z;
    distance = FixVec_Length(&g_listenerViewDelta);
    if (distance < 0x20000)
        return 0x10000;
    if (distance > 0x640000)
        return 0;
    view = distance - 0x20000;
    listener = 0x620000;
    return 0x10000 - FixDiv(view, listener);
}

// FUNCTION: CMR2 0x004283b0
void NetRace_ResetPlayerFadeStates(void)
{
    memset(g_playerFlashCheck, 0, sizeof(g_playerFlashCheck));
    memset(g_playerFlashIntensity, 0, sizeof(g_playerFlashIntensity));
    memset(g_netPlayerFadeActive, 0, sizeof(g_netPlayerFadeActive));
}

int Race_IsMultiplayerRecordMode10(void);
BYTE View_GetActiveCameraFlags(BYTE index);

int NetRace_IsPlayerFadeActive(BYTE index);

extern int g_physicsTimeStep;

// Advances a player's flash timer; at the end it restarts (mode 3) or stops,
// and runs the player's fade callback.
// FUNCTION: CMR2 0x004284d0
void NetRace_UpdatePlayerFlashTimer(unsigned int player, int check)
{
    int state;
    int value;

    if (NetRace_IsPlayerFadeActive((BYTE)player) != 0) {
        if (g_playerFlashCheck[player & 0xff] == 0 || check == 0) {
            state = g_netPlayerFadeActive[player & 0xff];
            if (state == 4) {
                g_netPlayerFadeActive[player & 0xff] = 0;
                return;
            }
            g_playerFlashTimePrev[player & 0xff] = g_playerFlashTime[player & 0xff];
            value = g_playerFlashTime[player & 0xff] + g_physicsTimeStep;
            g_playerFlashTime[player & 0xff] = value;
            if (g_playerFlashTimePrev[player & 0xff] < 0 && value >= 0) {
                g_netPlayerFadeActive[player & 0xff] = 4;
                g_playerFlashIntensity[player & 0xff] = 0;
                return;
            }
            if (value >= g_playerFlashDuration[player & 0xff]) {
                if (state == 3) {
                    g_playerFlashTime[player & 0xff] = -g_playerFlashDuration[player & 0xff];
                    g_playerFlashTimePrev[player & 0xff] = -g_playerFlashDuration[player & 0xff];
                } else {
                    g_netPlayerFadeActive[player & 0xff] = 0;
                    g_playerFlashIntensity[player & 0xff] = 0x10000;
                }
                if (g_fadeCallbacks[player & 0xff] != NULL)
                    g_fadeCallbacks[player & 0xff]((BYTE)player);
            }
        }
    }
}

// Sets a player's flash intensity: the value blended between its two ends
// by t, divided by its duration (magnitude only).
// match 69%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x004285b0
void NetRace_SetPlayerFlashIntensity(unsigned int player, int t, int check)
{
    int value;

    if (NetRace_IsPlayerFadeActive((BYTE)player) != 0) {
        if (g_playerFlashCheck[player & 0xff] == 0 || check == 0) {
            value = FixMul(t, g_playerFlashTime[player & 0xff]) + FixMul(0x10000 - t, g_playerFlashTimePrev[player & 0xff]);
            if (value < 0) {
                g_playerFlashIntensity[player & 0xff] = FixDiv(-value, g_playerFlashDuration[player & 0xff]);
                return;
            }
            g_playerFlashIntensity[player & 0xff] = FixDiv(value, g_playerFlashDuration[player & 0xff]);
        }
    }
}

// Draws a player's flash overlay (fading with g_playerFlashIntensity) over pRect.
// match 48%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x00428680
void NetRace_DrawPlayerFlashOverlay(unsigned int player, short *pRect, int check)
{
    unsigned int alpha;
    unsigned int view;

    if ((Race_IsMultiplayerRecordMode10() == 0 || (BYTE)player != 0) && (g_playerFlashCheck[player & 0xff] == 0 || check == 0)) {
        view = View_GetActiveCameraFlags(player) & 0xff;
        if ((BYTE)player < (BYTE)RallyDataState() && g_playerFlashIntensity[view] > 0) {
            BYTE colour[4];
            alpha = g_playerFlashIntensity[view] * 0xff >> 16;
            if (alpha > 0xff)
                alpha |= 0xff;
            colour[0] = ((BYTE *)&g_playerFlashColour[player & 0xff])[0];
            colour[1] = ((BYTE *)&g_playerFlashColour[player & 0xff])[1];
            colour[2] = ((BYTE *)&g_playerFlashColour[player & 0xff])[2];
            colour[3] = (BYTE)alpha;
            Sprite_FillRect(&g_pGraphics->field309_0x150, pRect, colour, g_playerFlashLayer[view]);
        }
    }
}

// FUNCTION: CMR2 0x00428740
int NetRace_IsPlayerFadeActive(BYTE index)
{
    return g_netPlayerFadeActive[index] != 0;
}

// Starts a fade of the player's screen; an active fade is only replaced
// (running its callback first) when force is set.
// FUNCTION: CMR2 0x00428410
void NetRace_StartPlayerFade(BYTE index, int speed, FadeCallback pfnDone, int mode, int param5, int param6, int param7,
                  char force)
{
    if (NetRace_IsPlayerFadeActive((BYTE)index)) {
        if (!force)
            return;
        if (g_fadeCallbacks[index & 0xff] != NULL)
            g_fadeCallbacks[index & 0xff](index);
    }
    g_playerFlashDuration[index & 0xff] = speed;
    g_playerFlashColour[index & 0xff] = param7;
    g_playerFlashTime[index & 0xff] = mode == 2 ? -speed : 0;
    g_fadeCallbacks[index & 0xff] = pfnDone;
    g_netPlayerFadeActive[index & 0xff] = mode;
    if ((mode == 0 || mode == 2) && pfnDone != NULL)
        pfnDone(index);
    if (mode == 0 || mode == 4)
        g_playerFlashIntensity[index & 0xff] = 0;
    g_playerFlashLayer[index & 0xff] = param5;
    g_playerFlashCheck[index & 0xff] = param6;
}

// Fades the player's screen out (mode 3) and runs pfnDone when it is done.
// FUNCTION: CMR2 0x004283e0
void NetRace_FadeOutPlayerScreen(BYTE index, FadeCallback pfnDone, int param3, int param4, int param5, char force)
{
    NetRace_StartPlayerFade(index, 0xc8000, pfnDone, 3, param3, param4, param5, force);
}

// FUNCTION: CMR2 0x00428760
int NetRace_IsPlayerFadeTimed(BYTE index)
{
    if (NetRace_IsPlayerFadeActive(index) && g_playerFlashTime[index] > 0)
        return 1;
    return 0;
}

void StageObject_SetSoundStateValue(int value);
void Race_SetSurfaceSoundScale(int value);
void Race_SetCoDriverCallState(int value);
void Race_SetCarSoundSelectionState(int value);

// Linearly interpolated lookup in a byte curve {count, min, max, -, bytes}.
// match 79%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x00427ad0
unsigned int NetRace_InterpolateByteCurve(int value, SoundCurve *pCurve)
{
    int range = pCurve->max - pCurve->min;
    int i = value - pCurve->min;
    int index = (pCurve->count * i) / range;
    int step = range / pCurve->count;
    int frac;

    if (step > 0) {
        frac = ((i % step) * 100) / step;
        return (int)((100 - frac) * pCurve->pBytes[index]) / 100 +
               (int)(pCurve->pBytes[index + 1] * frac) / 100;
    }
    return pCurve->pBytes[index];
}

// Linearly interpolated lookup in a 16-bit curve {count, min, max, words}.
// match 80%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x00427b70
unsigned int NetRace_InterpolateWordCurve(int value, SoundCurve *pCurve)
{
    int range = pCurve->max - pCurve->min;
    int i = value - pCurve->min;
    int index = (pCurve->count * i) / range;
    int step = range / pCurve->count;
    int frac;

    if (step > 0) {
        frac = ((i % step) * 100) / step;
        return (int)(pCurve->pSamples[index + 1] * frac) / 100 +
               (int)(pCurve->pSamples[index] * (100 - frac)) / 100;
    }
    return pCurve->pSamples[index];
}

// Race start: decides g_netRaceSoundMode from the game mode and applies the
// volume settings (percentages scaled to 16.16).
// FUNCTION: CMR2 0x00427c10
void NetRace_InitializeRaceSoundVolumes(void)
{
    if (CGameInfo::GetConfiguredGameMode() != 4 && CGameInfo::GetConfiguredGameMode() != 5 && CGameInfo::GetConfiguredGameMode() != 6 &&
        (CGameInfo::GetConfiguredPlayerCount() != 2 || CGameInfo::IsConfiguredMultiplayer()) &&
        ((BYTE)RallyDataState() != 1 || !(BYTE)RallyData_GetFlag25() || CGameInfo::GetGameModeOptionBit19() ||
         CGameInfo::GetConfiguredGameMode() == 3))
        g_netRaceSoundMode = 0;
    else
        g_netRaceSoundMode = 1;
    StageObject_SetSoundStateValue(FixMul((int)(CGameInfo::GetEffectsSoundVolume() << 16) / 100, 0x5555));
    Race_SetSurfaceSoundScale(FixMul((int)(CGameInfo::GetEffectsSoundVolume() << 16) / 100, 0x5555));
    Race_SetCoDriverCallState(FixMul((int)(CGameInfo::GetCoDriverSoundVolume() << 16) / 100, 0x10000));
    Race_SetCarSoundSelectionState(FixMul((int)(CGameInfo::GetEffectsSoundVolume() << 16) / 100, 0xaaaa));
}

// GLOBAL: CMR2 0x005393a8
int g_unk0x005393a8;
// Per player (7): sequence number of the last car state packet applied to its
// record. NetRace_PollPlayerStatisticsPackets validates, stores and averages it
// (a jump over 0x32 forces a resync) and it is the integration tick passed to
// NetRace_IntegrateRemoteCarBody.
// GLOBAL: CMR2 0x005393ac
unsigned int g_netLastPacketSeq[7];
// GLOBAL: CMR2 0x005393cc
int g_unk0x005393cc;
// GLOBAL: CMR2 0x005393d0
int g_unk0x005393d0;
// Triangular numbers 0, 1, 3, 6, ... (100 entries).
// GLOBAL: CMR2 0x00539b38
NetTriangleState g_netTriangleState;

// Resets the network race state and builds the triangle number table.
// FUNCTION: CMR2 0x00424ed0
void NetRace_ResetStateAndTriangleTable(void)
{
    int sum = 0;
    int n;

    memset(g_netLastPacketSeq, 0, sizeof(g_netLastPacketSeq));
    for (n = 0; n < 100; n++) {
        sum += n;
        g_triangleNumbers[n] = sum;
    }
    NetRace_SelectHUDFont(20000, 1000000, 2);
    g_unk0x005393a8 = -1;
    g_unk0x005393cc = -1;
    g_unk0x005393d0 = -1;
}

#include "Car.h"
#include "Sector.h"

extern int Race_ReadState37F24(void);
extern int StageTiming_GetCheckpointField2(int);
extern int StageTiming_GetCheckpointField0(int);
extern int RallyData_GetCarRaceRecordField10(Car *);

// GLOBAL: CMR2 0x00539388
NetStats g_localCarStats;

// Quantization scales used by the network packet format.
// GLOBAL: CMR2 0x00511318
extern const float g_netHeightScale = 0.1f;
// GLOBAL: CMR2 0x0051131c
extern const float g_netZero = 0.0f;
// GLOBAL: CMR2 0x00511320
extern const float g_netElevationScale = 1.0f / 180.0f;
// GLOBAL: CMR2 0x00511324
extern const float g_netByteScale = 255.0f;
// GLOBAL: CMR2 0x00511328
extern const float g_netHeadingScale = 1.0f / 360.0f;
// GLOBAL: CMR2 0x00511330
extern const double g_netAcosScale = -4095.0;
// GLOBAL: CMR2 0x0051133c
extern const float g_netSignedByteScale = 127.0f;
// GLOBAL: CMR2 0x00511340
extern const float g_netAngularScale = 5.0f;
// GLOBAL: CMR2 0x00511344
extern const float g_netUnsignedShortScale = 65530.0f;
// GLOBAL: CMR2 0x00511348
extern const float g_netSignedShortScale = 32765.0f;
// GLOBAL: CMR2 0x0051134c
extern const float g_netMinusOne = -1.0f;
// GLOBAL: CMR2 0x00511350
extern const float g_netOne = 1.0f;
// GLOBAL: CMR2 0x00511354
extern const float g_netDeltaScale = 0.2f;

// HUD font size thresholds used by the network view layout.
// GLOBAL: CMR2 0x00511388
extern const float g_netFontOffset = 40.0f;
// GLOBAL: CMR2 0x0051138c
extern const float g_netFontInverseScale = 1000.0f;
// GLOBAL: CMR2 0x00511390
extern const float g_netFontMaximumScale = 30.0f;

// The car state packet (g_localCarStats, 0x1e bytes) as the original's
// bitfields: every flag and byte value is stored into its 16-bit word.
struct NetCarPacket {
    unsigned short seq;            // 0x00 packet sequence
    unsigned short dispX;          // 0x02 movement of the last step
    unsigned short dispZ;          // 0x04
    unsigned short engineSpeed;    // 0x06 NetCarRecord::engineSpeed of the receiver: product
                                   //      of the two averaged wheel surface/corner grip sums
    unsigned short posX;           // 0x08 position in its sector
    unsigned short posZ;           // 0x0a
    short sector;                  // 0x0c
    unsigned short height : 8;     // 0x0e suspension height
    unsigned short heightDelta : 8;
    unsigned short axes[2];        // 0x10 right and forward axes: heading | elevation << 8
    unsigned short angVelX : 8;    // 0x14 angular velocity, signed bytes
    unsigned short angVelY : 8;
    unsigned short angVelZ : 8;    // 0x16
    unsigned short flagB35 : 1;
    unsigned short flagB54 : 1;
    unsigned short progress : 6;
    unsigned short node : 10;      // 0x18 route node
    unsigned short pad18 : 6;
    unsigned short steer : 7;      // 0x1a
    unsigned short steerFollow : 1;
    unsigned short flagC00 : 1;
    unsigned short shaking : 1;
    unsigned short menuOpen : 1;
    unsigned short stage : 4;
    unsigned short stageBehind : 1;
    unsigned short field_0x1c;     // 0x1c
};
#define g_localCarPacket (*(NetCarPacket *)&g_localCarStats)

// Packs the local car into the network state, preserving unrelated flag bits.
// FUNCTION: CMR2 0x00424f20
void NetRace_PackCarState(Car *car)
{
    BYTE *raw = (BYTE *)car;
    FixVector average, displacement, relative, axes[2];
    float value, z;
    int i;
    g_localCarPacket.seq = (unsigned short)Race_ReadState37F24();
    displacement.x = ((Car *)raw)->stepEndPosition.x - ((Car *)raw)->positionPrev.x;
    displacement.z = ((Car *)raw)->stepEndPosition.z - ((Car *)raw)->positionPrev.z;
    average.x = average.y = average.z = 0;
    for (i = 0; i < 4; i++) {
        average.x += ((Car *)raw)->wheelSurfaceFx[i].drag + ((Car *)raw)->cornerGrip[i].grip2A;
        average.z += ((Car *)raw)->wheelSurfaceFx[i].extraGrip + ((Car *)raw)->cornerGrip[i].grip2B;
    }
    FixVecScaleRecip(&average, &average, 0x40000);
    value = (float)(X87S_MUL(displacement.x, CGraphics::m_oneOver65536)) * g_netDeltaScale;
    if (value >= g_netOne) g_localCarPacket.dispX = 0x7ffd;
    else if (value <= g_netMinusOne) g_localCarPacket.dispX = 0x8003;
    else g_localCarPacket.dispX = (short)(int)FTOI(__int64, value * 32765.0f);
    value = (float)(X87S_MUL(displacement.z, CGraphics::m_oneOver65536)) * g_netDeltaScale;
    if (value >= g_netOne) g_localCarPacket.dispZ = 0x7ffd;
    else if (value <= g_netMinusOne) g_localCarPacket.dispZ = 0x8003;
    else g_localCarPacket.dispZ = (short)(int)FTOI(__int64, value * 32765.0f);
    value = (float)(X87S_MUL((double)FixMul(average.z, average.x), CGraphics::m_oneOver65536));
    if (value >= g_netOne) g_localCarPacket.engineSpeed = 0xfffa;
    else g_localCarPacket.engineSpeed = (unsigned short)(int)FTOI(__int64, value * 65530.0f);
    value = (float)(X87S_MUL(car->angularVelocity.x, CGraphics::m_oneOver65536)) * g_netAngularScale;
    if (value >= g_netOne) g_localCarPacket.angVelX = 0x7f;
    else if (value <= g_netMinusOne) g_localCarPacket.angVelX = 0x81;
    else g_localCarPacket.angVelX = (int)FTOI(__int64, value * 127.0f);
    value = (float)(X87S_MUL(car->angularVelocity.y, CGraphics::m_oneOver65536)) * g_netAngularScale;
    if (value >= g_netOne) g_localCarPacket.angVelY = 0x7f;
    else if (value <= g_netMinusOne) g_localCarPacket.angVelY = 0x81;
    else g_localCarPacket.angVelY = (int)FTOI(__int64, value * 127.0f);
    value = (float)(X87S_MUL(car->angularVelocity.z, CGraphics::m_oneOver65536)) * g_netAngularScale;
    if (value >= g_netOne) g_localCarPacket.angVelZ = 0x7f;
    else if (value <= g_netMinusOne) g_localCarPacket.angVelZ = 0x81;
    else g_localCarPacket.angVelZ = (int)FTOI(__int64, value * 127.0f);
    g_localCarPacket.flagB35 = ((Car *)raw)->field_0xb35[0];
    g_localCarPacket.flagC00 = (BYTE)((Car *)raw)->useUpperCollisionCorners;
    g_localCarPacket.sector = ((Car *)raw)->sector;
    FixMatrix_GetPosition(&relative, car->pWorld);
    Sector *sector = g_sectors[((Car *)raw)->sector];
    relative.x -= sector->x;
    relative.z -= sector->z;
    relative.y -= sector->y;
    value = (float)(X87S_MUL(X87S_MUL((double)relative.x, CGraphics::m_oneOver65536), CGraphics::m_oneOver128));
    z = (float)(X87S_MUL(X87S_MUL((double)relative.z, CGraphics::m_oneOver65536), CGraphics::m_oneOver128));
    if (value >= g_netOne) g_localCarPacket.posX = 0x7ffd;
    else if (value <= g_netMinusOne) g_localCarPacket.posX = 0x8003;
    else g_localCarPacket.posX = (short)(int)FTOI(__int64, value * 32765.0f);
    if (z >= g_netOne) g_localCarPacket.posZ = 0x7ffd;
    else if (z <= g_netMinusOne) g_localCarPacket.posZ = 0x8003;
    else g_localCarPacket.posZ = (short)(int)FTOI(__int64, z * 32765.0f);
    FixMatrix_GetRight(&axes[0], car->pWorld);
    FixMatrix_GetForward(&axes[1], car->pWorld);
    for (i = 0; i < 2; i++) {
        FixVector *axis = &axes[i];
        int x = FIX_ABS(axis->x);
        int y = FIX_ABS(axis->y);
        int az = FIX_ABS(axis->z);
        int heading = x == 0 ? 0 : (int)FixAtan2(az, x) * 0x1680;
        // FixAcos uses /QIfist in the physics TUs; use FISTP explicitly here.
        int negative = y < 0;
        if (negative) y = -y;
        short acos;
        if (y <= 0x10000) {
            int index = (int)FTOI(__int64, X87S_MUL(X87S_MUL((double)y, CGraphics::m_oneOver65536), g_netAcosScale));
            acos = negative ? -g_acosTable[-index] : g_acosTable[-index];
        } else {
            acos = g_acosTable[4095];
        }
        int elevation = (0x400 - acos) * 0x1680;
        if (axis->x >= 0 && axis->z <= 0) heading = 0x1680000 - heading;
        else if (axis->x <= 0) {
            if (axis->z >= 0) heading = 0xb40000 - heading;
            else heading += 0xb40000;
        }
        if (axis->y < 1) elevation = 0xb40000 - elevation;
        value = (float)(X87S_MUL(X87S_MUL(X87S_MUL((double)heading, CGraphics::m_oneOver65536), g_netHeadingScale), g_netByteScale));
        float vertical = X87S_MUL(X87S_MUL(X87S_MUL((float)(double)elevation, CGraphics::m_oneOver65536), g_netElevationScale), g_netByteScale);
        if (value < g_netZero) value = 0.0f;
        else if (value > g_netByteScale) value = 255.0f;
        if (vertical < g_netZero) vertical = g_netZero;
        else if (vertical > g_netByteScale) vertical = g_netByteScale;
        BYTE high = (BYTE)(int)FTOI(__int64, vertical);
        BYTE low = (BYTE)(int)FTOI(__int64, value);
        if (i == 0)
            g_localCarPacket.axes[0] = (high << 8) | low;
        else
            g_localCarPacket.axes[1] = (high << 8) | low;
    }
    int steer = FixMul(FixDiv((int)*(short *)&((Car *)raw)->wheelSteeringAngle * 0x1680,
                             (int)((Car *)raw)->maxSteeringAngleDegrees * 0x1680) + 0x10000, 0x3f0000) + 0x1999;
    if (steer > 0x7e8000) steer = 0x7e8000;
    g_localCarPacket.steer = steer >> 16;
    if (car->throttleTorque) g_localCarPacket.steerFollow = 1;
    else g_localCarPacket.steerFollow = 0;
    g_localCarPacket.flagB54 = (BYTE)((Car *)raw)->braking;
    value = (float)(X87S_MUL(X87S_MUL((double)((Car *)raw)->field_0x960, CGraphics::m_oneOver65536), g_netHeightScale));
    if (value >= g_netOne) g_localCarPacket.height = 255;
    else if (value <= g_netZero) g_localCarPacket.height = 0;
    else g_localCarPacket.height = (int)FTOI(__int64, value * 255.0f);
    value = (float)(X87S_MUL(X87S_MUL((double)(((Car *)raw)->field_0x960 - ((Car *)raw)->heightPrev), CGraphics::m_oneOver65536), g_netDeltaScale));
    if (value >= g_netOne) g_localCarPacket.heightDelta = 0x7f;
    else if (value <= g_netMinusOne) g_localCarPacket.heightDelta = 0x81;
    else g_localCarPacket.heightDelta = (int)FTOI(__int64, value * 127.0f);
    if (((Car *)raw)->shakeTimer) {
        g_localCarPacket.shaking = 1;
        --((Car *)raw)->shakeTimer;
    } else g_localCarPacket.shaking = 0;
    if (CGameInfo::IsInRaceMenuOpen()) g_localCarPacket.menuOpen = 1;
    else g_localCarPacket.menuOpen = 0;
    int node = StageTiming_GetCheckpointField0(car->index);
    if (node < 0) node = 0;
    else if (node > 0x400) node = 0x400;
    g_localCarPacket.node = node;
    int stage = StageTiming_GetCheckpointField2(car->index);
    if (stage < 0) {
        stage = -stage;
        g_localCarPacket.stageBehind = 1;
    } else g_localCarPacket.stageBehind = 0;
    if (stage > 15) stage = 15;
    g_localCarPacket.stage = stage;
    int progress = FixMulShift32(RallyData_GetCarRaceRecordField10((Car *)raw), 0x400000);
    if (progress < 0) progress = 0;
    else if (progress > 63) progress = 63;
    g_localCarPacket.progress = progress;
}

// Packs the state of every car listed in pIndices, from the highest index down.
// FUNCTION: CMR2 0x004258e0
void NetRace_PackListedCars(Car *base, short *pIndices, short count)
{
    int i;

    if (g_netTriangleState.enabled != 0) {
        for (i = (int)count - 1; i >= 0; i--) {
            Car *pCar = base + pIndices[i];

            if (pCar->networkControlled == 0 &&
                (NetRace_PackCarState(pCar), g_netTriangleState.enabled != 0))
                NetRace_SendLocalCarState(&g_localCarStats);
        }
    }
}

// Clamps the object's displacement so that it does not overshoot the target
// along the (negated) direction vector.
// match 89%: identical logic; MSVC6 only differs in which stack slot holds the
// first dot product ([ebp-4] vs [ebp+8]).
// FUNCTION: CMR2 0x00426b90
void NetRace_ClampRemoteCarDisplacement(CarNetRecord *p, int delta)
{
    int dot;
    int scale;
    FixVector v;
    FixVector d;

    if (p->moving == 0 || delta == 0)
        return;
    FixVecScale(&v, &p->moveDir, -0x10000);
    dot = FixVecDot(&p->velocity, &v);
    if (dot > 0) {
        d.x = p->contactPoint.x - p->position.x;
        d.y = p->contactPoint.y - p->position.y;
        d.z = p->contactPoint.z - p->position.z;
        scale = FixVecDot(&d, &v) + 0x10000;
        scale = FixDiv(scale, delta);
        if (scale > 0) {
            if (scale > dot)
                scale = dot;
            FixVecScale(&d, &v, dot);
            p->velocity.x -= d.x;
            p->velocity.y -= d.y;
            p->velocity.z -= d.z;
            FixVecScale(&d, &v, scale);
            p->velocity.x += d.x;
            p->velocity.y += d.y;
            p->velocity.z += d.z;
        }
    }
}

extern const double g_fixedRadiansToAngle12;

// Integrates the remote car's body for one frame: turns the tick delta into a
// fixed-point step, advances the two position bases (0x64 and 0x70), rotates
// the reference basis by the resulting velocity angle, then either writes the
// basis straight into the car or blends it with a copy of the current one.
// FUNCTION: CMR2 0x00426810
void NetRace_IntegrateRemoteCarBody(CarNetRecord *p, int frameSeq)
{
    FixVector v;
    short angles[3];
    BYTE basis[0x40];
    BYTE blended[0x40];
    int delta;
    int magnitude;
    int scale;

    if (p->holdTicks > 0)
        p->holdTicks -= 1;
    if (p->resync != 0) {
        delta = 0;
        p->resync = 0;
    } else {
        delta = (frameSeq - (unsigned int)p->seq) * 0x10000;
    }
    if (p->updated != 0)
        NetRace_ClampRemoteCarDisplacement(p, delta);

    FixVecScale(&v, &p->velocity, delta);
    p->position.x += v.x;
    p->position.y += v.y;
    p->position.z += v.z;

    magnitude = FIX_ABS(delta);
    scale = g_triangleNumbers[magnitude >> 16] * 0x10000;
    if (delta < 0)
        scale = -scale;

    FixVecScale(&v, &p->accel, scale);
    p->position.x += v.x;
    p->position.y += v.y;
    p->position.z += v.z;

    FixVecScale(&v, &p->accel, delta);
    p->velocity.x += v.x;
    p->velocity.y += v.y;
    p->velocity.z += v.z;

    FixVecScale(&v, &p->angularVelocity, delta);
    angles[0] = (short)FTOI(__int64, X87S_MUL((double)v.x, g_fixedRadiansToAngle12));
    angles[1] = (short)FTOI(__int64, X87S_MUL((double)v.y, g_fixedRadiansToAngle12));
    angles[2] = (short)FTOI(__int64, X87S_MUL((double)v.z, g_fixedRadiansToAngle12));
    FixBasis_Rotate((FixBasis *)&p->right, (unsigned short *)angles);

    p->height += FixMul(p->heightDelta, delta) -
                                FixMul(0xc49, FixMul(delta, delta));
    p->heightDelta -= FixMul(FixMul(0x20000, delta), 0xc49);
    p->seq = (unsigned short)frameSeq;

    if (p->resetPose != 0) {
        FixMatrix_SetPosition(&p->position, &p->matrix);
        FixMatrix_SetRight(&p->right, &p->matrix);
        FixMatrix_SetUp(&p->up, &p->matrix);
        FixMatrix_SetForward(&p->forward, &p->matrix);
        p->updated = 0;
        p->heightSmoothed = p->height;
        return;
    }
    FixMatrix_SetPosition(&p->position, (FixMatrix *)basis);
    FixMatrix_SetRight(&p->right, (FixMatrix *)basis);
    FixMatrix_SetUp(&p->up, (FixMatrix *)basis);
    FixMatrix_SetForward(&p->forward, (FixMatrix *)basis);
    FixMatrix_Interpolate((FixMatrix *)blended, &p->matrix, (FixMatrix *)basis, 0x8000, 0x8000, 0x8000, 0);
    FixMatrix_CopyRotation((FixMatrix *)blended, &p->matrix);
    p->heightSmoothed +=
        FixMul(p->height - p->heightSmoothed, 0x8000);
    p->updated = 0;
}

// Advances the accumulator (0x88) of a remotely controlled car by one step:
// normalises the horizontal part of its direction (the movement base at 0x70,
// or the forward row 0x58 once the car is above the slow threshold) and adds
// the speed-derived step along it.
// FUNCTION: CMR2 0x004263d0
void NetRace_AdvanceRemoteCarAccumulator(CarNetRecord *p)
{
    FixVector v;
    FixVector step;
    int t;

    p->accel.x = 0;
    p->accel.y = 0;
    p->accel.z = 0;
    if (p->up.y < 0x1999) {
        v = p->velocity;
        v.y = 0;
        if (FixVecLength(&v) > 0) {
            FIX_NORMALIZE_INTO(v, v)
        } else {
            v.x = 0;
            v.y = 0;
            v.z = 0;
        }
    } else {
        v = p->forward;
        v.y = 0;
        FIX_NORMALIZE_INTO(v, v)
    }
    t = FixVecDot(&p->velocity, &v);
    t = FixMul(t, p->engineSpeedInv);
    if (t < 0)
        t = -FixMul(t, t);
    else
        t = FixMul(t, t);
    if (FIX_ABS(t) > 0x10000)
        t = (t > 0) ? 0x10000 : -0x10000;
    FixVecScale(&step, &v, (-FixMul(FixMul(t, p->engineSpeed), 0x11eb)));
    p->accel.x += step.x;
    p->accel.y += step.y;
    p->accel.z += step.z;
}

void Network_SetSessionStateFlag(BOOL param1);
void InRaceMenu_RebuildMainPage(int param);
void GameMenu_SetupStageResults(int param);
void Network_RemoveSessionPlayerByID(DWORD *pId);
void NetPlayers_RemovePlayerByID(int *pId);

// Network-device notification: id 5 refreshes the player list of the entry,
// id 0x101 re-initialises the in-race menu and the HUD. pMessage points at the
// notification buffer: a dword id followed by the player id it refers to.
// FUNCTION: CMR2 0x00427680
void NetRace_HandleDeviceNotification(DWORD *pFrom, int *pMessage)
{
    if (*pMessage != NET_SYS_DESTROYPLAYER) {
        if (*pMessage == NET_SYS_HOST) {
            Network_SetSessionStateFlag(1);
            InRaceMenu_RebuildMainPage(1);
            GameMenu_SetupStageResults(1);
        }
        return;
    }
    NetMsgDestroyPlayer *message = (NetMsgDestroyPlayer *)pMessage;
    Network_RemoveSessionPlayerByID(&message->dpId);
    NetPlayers_RemovePlayerByID((int *)&message->dpId);
}

void Car_GetViewPositionDelta(FixVector *pOut, unsigned int view);

// Returns the 12-bit view angle scaled down by how far the player's view
// node (matrix at 0x538d30) is from the car's 0x2d0 / 0x408 positions, capped
// by the angle between the direction to the car and the view delta. The angle
// is returned unchanged when the view node is 100.0 units away or more, and
// when those two directions are exactly perpendicular.
// match 79.96% (auditado W165): el tipo de retorno es unsigned short (el original devuelve el valor
// en AX en 'return angle' y sus llamadores lo enmascaran con 0xffff); el resto de los diffs es
// reparto de registros y slots, sin cambio de comportamiento.
// FUNCTION: CMR2 0x00427e20
unsigned short NetRace_ScaleViewAngleByDistance(int view, int car, unsigned short angle)
{
    FixVector carPos;
    FixVector camView;
    FixVector delta;
    FixVector dir;
    FixVector other;
    int index;
    int dist;
    int len;
    int dot;
    int t;
    int value;

    index = view;
    if (Race_IsMultiplayerRecordMode10() != 0)
        index = 1;
    FixMatrix_GetPosition(&carPos, &g_viewStates[index].matrix);
    delta.x = carPos.x - Car_Get(car)->position.x;
    delta.y = carPos.y - Car_Get(car)->position.y;
    delta.z = carPos.z - Car_Get(car)->position.z;
    dist = FixVec_Length(&delta);
    if (dist < 0x640000) {
        Car_GetViewPositionDelta(&camView, view);
        dir.x = camView.x - Car_Get(car)->velocity.x;
        dir.y = camView.y - Car_Get(car)->velocity.y;
        dir.z = camView.z - Car_Get(car)->velocity.z;
        dist = FixVec_Length(&dir);
        if (dist > 0x320000) {
            len = FixVecLength(&dir);
            if (len == 0) {
                dir.x = 0;
                dir.y = 0;
                dir.z = 0;
            } else {
                FixVecScaleRecip(&dir, &dir, len);
            }
            FixVecScale(&dir, &dir, 0x320000);
        }
        other = dir;
        len = FixVecLength(&delta);
        if (len == 0) {
            delta.x = 0;
            delta.y = 0;
            delta.z = 0;
        } else {
            FixVecScaleRecip(&delta, &delta, len);
        }
        len = FixVecLength(&dir);
        if (len == 0) {
            other.x = 0;
            other.y = 0;
            other.z = 0;
        } else {
            FixVecScaleRecip(&other, &dir, len);
        }
        dot = FixVecDot(&other, &delta);
        FixVecScale(&dir, &dir, dot);
        if (dot > 0) {
            t = FixDiv(FixVec_Length(&dir), 0xd3d70);
            t += 0x10000;
            value = (int)FTOI(__int64, X87S_MUL((double)(angle >> 1), CGraphics::m_65536));
            if (t > 0x8000)
                return (FixDiv(value, t) >> 16) * 2;
            return (value >> 16) * 2;
        }
        if (dot < 0) {
            t = FixDiv(FixVec_Length(&dir), 0xd3d70);
            t = 0x10000 - t;
            value = (int)FTOI(__int64, X87S_MUL((double)(angle >> 1), CGraphics::m_65536));
            if (t > 0x8000)
                value = FixDiv(value, t);
            return (value >> 16) * 2;
        }
    }
    return angle;
}

// --- 0x00425c40 (layer 0) ----------------------------------------------------
// Inverses of the network quantization scales (0x0051137c = 1/32765,
// 0x00511374 = 1/65530, 0x00511370 = 1/127, 0x00511368 = 128,
// 0x0051135c = 24/17, 0x00511358 = 12/17, 0x00511360 = 10).
// GLOBAL: CMR2 0x00511358
extern const float g_float12Over17 = 12.0f / 17.0f;
// GLOBAL: CMR2 0x0051135c
extern const float g_float24Over17 = 24.0f / 17.0f;
// GLOBAL: CMR2 0x00511360
extern const float g_float10 = 10.0f;
// GLOBAL: CMR2 0x00511368
extern const float g_float128 = 128.0f;
// GLOBAL: CMR2 0x00511370
extern const float g_floatOneOver127 = 1.0f / 127.0f;
// GLOBAL: CMR2 0x00511374
extern const float g_floatOneOver65530 = 1.0f / 65530.0f;
// GLOBAL: CMR2 0x0051137c
extern const float g_floatOneOver32765 = 1.0f / 32765.0f;

// Sector index of the last packet applied to each player record.
// GLOBAL: CMR2 0x00539394
int g_unk0x00539394;

extern const float g_floatOneOver255;
extern const float g_float0_2;
extern const float g_float5;
extern float g_65536f;

inline int NetRace_FloatToFix(float f)
{
    // PORT: fld/fmul/fistp: the product is exact, fistp rounds to nearest.
    return (int)lrintf(f * g_65536f);
}

inline void NetRace_NormalizeInto(FixVector *out, FixVector *v)
{
    int len = FixVecLength(v);

    if (len == 0) {
        out->x = 0;
        out->y = 0;
        out->z = 0;
    } else {
        FixVecScaleRecip(out, v, len);
    }
}

extern double g_fixedDegreesToAngle12;

// Applies the car state received from a player (g_localCarStats) to that
// player's record: drops stale and out-of-range packets, converts the quantised
// position, heading, speed and flags back to 16.16, builds the two body axes
// from the packed pair of angles plus the third one (cross product) and leaves
// the steering angle in *pOut. The packed axis angles are 16.16 degrees and go
// through g_fixedDegreesToAngle12 (4096/360/65536) to sine-table units.
// FUNCTION: CMR2 0x00425c40
int NetRace_DecodeReceivedCarState(CarNetRecord *pRec, int *pOut)
{
    float offX;
    float offZ;
    float axisA[2];
    float axisB[2];
    FixVector *pRow;
    short ang1[2];
    short ang2[2];
    Sector *pSector;
    BYTE steer;
    int engine;
    int diff;
    int i;

    diff = (int)(unsigned short)g_localCarStats.seq - (int)pRec->lastSeq;
    if (diff > 0 && g_netTriangleState.enabled != 0 && diff < 100 &&
        (unsigned short)g_localCarPacket.sector < (unsigned int)g_sectorCount) {
        pRec->updated = 1;
        pRec->seq = g_localCarStats.seq;
        pRec->lastSeq = g_localCarStats.seq;

        pRec->velocity.x = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(short)g_localCarPacket.dispX, g_float5), g_floatOneOver32765));
        pRec->velocity.y = 0;
        pRec->velocity.z = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(short)g_localCarPacket.dispZ, g_float5), g_floatOneOver32765));
        engine = NetRace_FloatToFix(X87S_MUL((float)g_localCarPacket.engineSpeed, g_floatOneOver65530));
        pRec->engineSpeed = engine;
        if (engine != 0)
            pRec->engineSpeedInv = FixDiv(0x10000, engine);
        else
            pRec->engineSpeedInv = 0;
        pRec->angularVelocity.x = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(signed char)g_localCarPacket.angVelX, g_float0_2), g_floatOneOver127));
        pRec->angularVelocity.y = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(signed char)g_localCarPacket.angVelY, g_float0_2), g_floatOneOver127));
        pRec->angularVelocity.z = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(signed char)g_localCarPacket.angVelZ, g_float0_2), g_floatOneOver127));
        pRec->flag_0xcc = g_localCarPacket.flagB35;
        pRec->useUpperCollisionCorners = g_localCarPacket.flagC00;
        offX = X87S_MUL(X87S_MUL((float)(short)g_localCarPacket.posX, g_float128), g_floatOneOver32765);
        offZ = X87S_MUL(X87S_MUL((float)(short)g_localCarPacket.posZ, g_float128), g_floatOneOver32765);
        pRec->position.x = NetRace_FloatToFix(offX);
        pRec->position.y = 0;
        pRec->position.z = NetRace_FloatToFix(offZ);
        pSector = g_sectors[g_localCarPacket.sector];
        pRec->position.x += pSector->x;
        pRec->position.y += pSector->y;
        pRec->position.z += pSector->z;
        pRec->height = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)g_localCarPacket.height, g_float10), g_floatOneOver255));
        pRec->heightDelta = NetRace_FloatToFix(X87S_MUL(X87S_MUL((float)(signed char)g_localCarPacket.heightDelta, g_float5), g_floatOneOver127));

        // Two body axes: each packed pair of bytes is an angle in 1/17th of a unit.
        axisA[0] = (float)(g_localCarPacket.axes[0] & 0xff);
        axisB[0] = (float)(g_localCarPacket.axes[0] >> 8);
        axisA[1] = (float)(g_localCarPacket.axes[1] & 0xff);
        axisB[1] = (float)(g_localCarPacket.axes[1] >> 8);
        pRow = &pRec->right;
        for (i = 0; i < 2; i++, pRow += 2) {
            float valueA = (axisA[i] *= g_float24Over17);
            float valueB = (axisB[i] *= g_float12Over17);
            ang1[i] = (short)FTOI(__int64, X87S_MUL((double)NetRace_FloatToFix(valueA), g_fixedDegreesToAngle12));
            ang2[i] = (short)FTOI(__int64, X87S_MUL((double)NetRace_FloatToFix(valueB), g_fixedDegreesToAngle12));
            pRow->x = FixMul(g_sinTable[ang2[i] & 0xfff], g_sinTable[(ang1[i] + 0x400) & 0xfff]);
            pRow->y = g_sinTable[(ang2[i] + 0x400) & 0xfff];
            pRow->z = FixMul(g_sinTable[ang2[i] & 0xfff], g_sinTable[ang1[i] & 0xfff]);
            NetRace_NormalizeInto(pRow, pRow);
        }
        {
            FixVector *pThird = &pRec->up;
            int len;

            FixVecCross(pThird, &pRec->forward,
                        &pRec->right);
            len = FixVecLength(pThird);
            if (len == 0) {
                pThird->x = 0;
                pThird->y = 0;
                pThird->z = 0;
            } else {
                FixVecScaleRecip(pThird, pThird, len);
            }
        }

        steer = g_localCarPacket.steer;
        if (steer == 0)
            *pOut = -0x10000;
        else if (steer == 0x7f)
            *pOut = 0x10000;
        else
            *pOut = FixMul(steer << 16, 0x418) - 0x10000;
        pRec->throttleTorque = 0;
        if (g_localCarPacket.steerFollow)
            pRec->throttleTorque = 0x10000;
        pRec->braking = g_localCarPacket.flagB54;
        if (g_localCarPacket.shaking &&
            pRec->holdTicks == 0) {
            pRec->resetPose = 1;
            pRec->holdTicks = 100;
        }
        pRec->menuOpen = g_localCarPacket.menuOpen;
        NetRace_AdvanceRemoteCarAccumulator(pRec);
        return 1;
    }
    return 0;
}

#include <stdlib.h>
#include "Input.h"

// Helpers implemented in NetPlayers.cpp / RallyData.cpp.
extern int NetPlayers_GetPlayerField8(int index);
extern int NetPlayers_FindPlayerByField8(int value);
extern BYTE NetPlayers_HasNewStatistics(int index);
extern void NetPlayers_ClearNewStatisticsFlag(int index);
extern NetStats *NetPlayers_GetStatisticsRecord(int index);
extern double g_fixedDegreesToAngle12;
extern void NetPlayers_RebuildStageResults(int param1, int param2, int param3);
extern void NetRace_PollPlayerStatisticsPackets(Car *pCars);
extern void Car_RestorePhysicsFromRecord(Car *pDst, CarNetRecord *pSrc);


// Text of the network frame statistics trace.
// GLOBAL: CMR2 0x00519988
char g_str0x00519988[38] = "Received %d, gnNetworkFrame[%d] = %d\n";
// GLOBAL: CMR2 0x0051995c
char g_str0x0051995c[42] = "Not received any gnNetworkFrame[%d] = %d\n";

// Receives the race state from the network: unpacks every listed car from its
// packet, refreshes the stage progress readout, integrates the body pose of the
// cars still in play from their network records and copies those records back
// into the cars. With networking off it only refreshes the readout.
// FUNCTION: CMR2 0x00425950
void NetRace_ReceiveAndIntegrateListedCars(Car *pCars, short *pIndices, short count)
{
    int progress;
    int i;

    if (g_netTriangleState.enabled == 0) {
        progress = (RallyData_GetCarRaceRecordField10(Car_Get(0)) * 100) >> 16;
        NetPlayers_RebuildStageResults(StageTiming_GetCheckpointField0(0), progress, StageTiming_GetCheckpointField2(0));
        return;
    }
    NetRace_PollPlayerStatisticsPackets(pCars);
    progress = (RallyData_GetCarRaceRecordField10(Car_Get(0)) * 100) >> 16;
    NetPlayers_RebuildStageResults(StageTiming_GetCheckpointField0(0), progress, StageTiming_GetCheckpointField2(0));

    for (i = (int)count - 1; i >= 0; i--) {
        int idx = pIndices[i];

        if (pCars[idx].networkControlled != 0)
            NetRace_IntegrateRemoteCarBody(&g_carNetRecords[idx], g_netLastPacketSeq[NetPlayers_FindPlayerByField8(idx)]);
    }
    for (i = (int)count - 1; i >= 0; i--) {
        int idx = pIndices[i];

        if (pCars[idx].networkControlled != 0)
            Car_RestorePhysicsFromRecord(pCars + idx, &g_carNetRecords[idx]);
    }
}

// Polls the seven network players: for every one with a pending packet copies
// the 30-byte statistics block into the local frame, unpacks it into the
// player's body record (height word, speed, stale counter) and averages the
// frame counter; players without a packet bump theirs. Slot 0 traces the
// result.
// match 89%: logica, constantes y orden exactos; solo difieren el ensanchado del
// contador (el original carga CX y luego copia/enmascara a EDX) y los
// desplazamientos de los saltos encadenados.
// FUNCTION: CMR2 0x00425a90
void NetRace_PollPlayerStatisticsPackets(Car *pCars)
{
    NetStats *pStats;
    CarNetRecord *pEntry;
    Car *pCar;
    int local;
    int value;
    int i;

    i = 0;
    do {
        if ((BYTE)NetPlayers_IsPlayerPresent(i) != 0 && NetPlayers_HasNewStatistics(i) != 0) {
            NetPlayers_ClearNewStatisticsFlag(i);
            pStats = NetPlayers_GetStatisticsRecord(i);
            g_localCarStats = *pStats;
            pEntry = &g_carNetRecords[NetPlayers_GetPlayerField8(i)];
            pCar = pCars + NetPlayers_GetPlayerField8(i);
            if (NetRace_DecodeReceivedCarState(pEntry, &local) != 0) {
                value = FixMul(local, pCar->maxSteeringAngleDegrees * 0x1680);
                pEntry->wheelSteeringAngle =
                    (unsigned short)FTOI(__int64, X87S_MUL((double)value, g_fixedDegreesToAngle12));
                pEntry->throttleTorque =
                    FixMul(pCar->maxThrottleTorque, pEntry->throttleTorque);
            }
            if (abs((int)(g_netLastPacketSeq[i] - pStats->seq)) > 0x32) {
                g_netLastPacketSeq[i] = pStats->seq;
                pEntry->resync = 1;
            } else {
                pEntry->resync = 0;
            }
            g_netLastPacketSeq[i] = ((unsigned)pStats->seq + (unsigned)g_netLastPacketSeq[i]) >> 1;
            if (i == 0)
                RallyData_ValidateIndex((INT_PTR)CInput::FormatString(g_str0x00519988, pStats->seq,
                                                                 0, g_netLastPacketSeq[i]));
        } else {
            if (g_netLastPacketSeq[i] != 0)
                g_netLastPacketSeq[i]++;
            if (i == 0)
                RallyData_ValidateIndex((INT_PTR)CInput::FormatString(g_str0x0051995c, 0,
                                                                 g_netLastPacketSeq[0]));
        }
        i++;
    } while (i < 7);
}
