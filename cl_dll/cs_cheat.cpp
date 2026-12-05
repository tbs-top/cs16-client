// cs_cheat.cpp - client-side esp + aimbot for xash3d-fwgs cs16 cl_dll
// WorldToScreen convention: pfnWorldToScreen returns nonzero when point is behind view,
// otherwise outputs normalized screen coords -1..1 with Y up (flipped below).
#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "const.h"
#include "usercmd.h"
#include "cl_entity.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern cl_enginefunc_t gEngfuncs;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];

#define VIEW_OFS   17.0f
#define HEAD_OFS   28.0f
#define TOP_OFS    36.0f
#define BOT_OFS   -36.0f
#define DEG2RAD(x) ((x) * 3.14159265f / 180.0f)
#define RAD2DEG(x) ((x) * 180.0f / 3.14159265f)

static cvar_t* cs_esp        = NULL;
static cvar_t* cs_aim        = NULL;
static cvar_t* cs_aim_fov    = NULL;
static cvar_t* cs_aim_smooth = NULL;
static cvar_t* cs_aim_shoot  = NULL;
static bool    g_aimHeld     = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp(void)   { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1", FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1", FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "6", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "3", FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "0", FCVAR_CLIENTDLL);
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

static bool IsEnemyAlive(int i, int me)
{
    if (i == me) return false;
    cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player || e->curstate.solid == SOLID_NOT) return false;
    return g_PlayerExtraInfo[i].teamnumber != g_PlayerExtraInfo[me].teamnumber;
}

static void FillRect(int x0, int y0, int x1, int y1, int r, int g, int b)
{
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1;
    int w = abs(x1 - x0) + 1,  h = abs(y1 - y0) + 1;
    gEngfuncs.pfnFillRGBA(x, y, w, h, r, g, b, 255);
}

// ---------- ESP: called from HUD_Redraw ----------
void CS_Esp_Draw(void)
{
    if (!cs_esp || !cs_esp->value) return;
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    int sw = gHUD.m_scrinfo.iWidth, sh = gHUD.m_scrinfo.iHeight;
    int maxc = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemyAlive(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        float top[3] = { e->origin[0], e->origin[1], e->origin[2] + TOP_OFS };
        float bot[3] = { e->origin[0], e->origin[1], e->origin[2] + BOT_OFS };
        float st[3], sb[3];
        if (gEngfuncs.pfnWorldToScreen(top, st)) continue;
        if (gEngfuncs.pfnWorldToScreen(bot, sb)) continue;

        int ty = (int)((1.0f - st[1]) * 0.5f * sh);
        int by = (int)((1.0f - sb[1]) * 0.5f * sh);
        int h  = by - ty;
        if (h <= 0) continue;
        int w  = h / 2;
        int cx = (int)((st[0] + 1.0f) * 0.5f * sw);
        int x0 = cx - w / 2, x1 = cx + w / 2;

        FillRect(x0, ty, x1, ty, 255, 40, 40);
        FillRect(x0, by, x1, by, 255, 40, 40);
        FillRect(x0, ty, x0, by, 255, 40, 40);
        FillRect(x1, ty, x1, by, 255, 40, 40);
    }
}

// ---------- aimbot: called from HUD_CreateMove ----------
void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || !cs_aim->value || !g_aimHeld) return;
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    float eye[3] = { lp->origin[0], lp->origin[1], lp->origin[2] + VIEW_OFS };
    float va[3];
    gEngfuncs.GetViewAngles(va);

    float bestFov = cs_aim_fov->value;
    float bestYaw = 0, bestPitch = 0;
    bool  found   = false;
    int   maxc    = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemyAlive(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + HEAD_OFS };
        float dx = tgt[0] - eye[0], dy = tgt[1] - eye[1], dz = tgt[2] - eye[2];
        float dist2d = sqrtf(dx * dx + dy * dy);
        if (dist2d < 1.0f) continue;

        float yaw   = RAD2DEG(atan2f(dy, dx));
        float pitch = -RAD2DEG(atan2f(dz, dist2d));

        float dyaw = yaw - va[1];
        while (dyaw >  180.0f) dyaw -= 360.0f;
        while (dyaw < -180.0f) dyaw += 360.0f;
        float dpitch = pitch - va[0];
        float fov = sqrtf(dyaw * dyaw + dpitch * dpitch);

        if (fov < bestFov) { bestFov = fov; bestYaw = yaw; bestPitch = pitch; found = true; }
    }
    if (!found) return;

    float smooth   = cs_aim_smooth->value < 1.0f ? 1.0f : cs_aim_smooth->value;
    float newYaw   = va[1] + (bestYaw - va[1]) / smooth;
    float newPitch = va[0] + (bestPitch - va[0]) / smooth;
    while (newYaw >  180.0f) newYaw -= 360.0f;
    while (newYaw < -180.0f) newYaw += 360.0f;

    float na[3] = { newPitch, newYaw, 0.0f };
    cmd->viewangles[0] = na[0];
    cmd->viewangles[1] = na[1];
    cmd->viewangles[2] = 0.0f;
    gEngfuncs.SetViewAngles(na);

    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < 2.0f)
        cmd->buttons |= IN_ATTACK;
}
