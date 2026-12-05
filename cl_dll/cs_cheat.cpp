// cs_cheat.cpp - Public Multiplayer ESP + Silent Aim
#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "const.h"
#include "usercmd.h"
#include "cl_entity.h"
#include <math.h>
#include <stdlib.h>

extern cl_enginefunc_t gEngfuncs;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];

#define CS_PI 3.14159265f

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
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "30", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "1", FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1", FCVAR_CLIENTDLL);
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

static bool IsEnemy(int i, int me)
{
    if (i == me) return false;
    cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player) return false;
    
    // BYPASS PVS: Removed the SOLID_NOT check so enemies stay visible through boxes
    return g_PlayerExtraInfo[i].teamnumber != g_PlayerExtraInfo[me].teamnumber;
}

static bool CS_WorldToScreen(const float *pt, float *sx, float *sy)
{
    float vieworg[3], va[3];
    gEngfuncs.GetViewOrigin(vieworg); // FIXED: GetViewOrigin instead of GetViewOrg
    gEngfuncs.GetViewAngles(va);

    float pitch = va[0] * CS_PI / 180.0f;
    float yaw   = va[1] * CS_PI / 180.0f;
    float sp = sinf(pitch), cp = cosf(pitch);
    float sy_ = sinf(yaw),  cy = cosf(yaw);

    float fwd[3]   = { cp * cy, cp * sy_, -sp };
    float right[3] = { sy_, -cy, 0.0f };
    float up[3]    = { sp * cy, sp * sy_, cp };

    float d[3] = { pt[0] - vieworg[0], pt[1] - vieworg[1], pt[2] - vieworg[2] };
    float depth = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
    
    if (depth < 1.0f) return false;

    float x = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
    float y = d[0] * up[0]    + d[1] * up[1]    + d[2] * up[2];

    int W = gHUD.m_scrinfo.iWidth;
    int H = gHUD.m_scrinfo.iHeight;
    float fov = (float)gHUD.m_iFOV;
    if (fov <= 0.0f) fov = 90.0f;

    float focal = ((float)W * 0.5f) / tanf(fov * 0.5f * CS_PI / 180.0f);
    *sx = (float)W * 0.5f + x / depth * focal;
    *sy = (float)H * 0.5f - y / depth * focal;
    return true;
}

static void FillRect(int x0, int y0, int x1, int y1, int r, int g, int b)
{
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1;
    int w = abs(x1 - x0) + 1,  h = abs(y1 - y0) + 1;
    gEngfuncs.pfnFillRGBA(x, y, w, h, r, g, b, 255);
}

void CS_Esp_Draw(void)
{
    if (!cs_esp || !cs_esp->value) return;
    int maxc = gEngfuncs.GetMaxClients();
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemy(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        // FIXED: Use usehull instead of curstate.maxs
        float maxZ = 36.0f;
        float minZ = -36.0f;
        if (e->curstate.usehull == 1) { // 1 means crouching
            maxZ = 18.0f;
            minZ = -18.0f;
        }

        float top[3] = { e->origin[0], e->origin[1], e->origin[2] + maxZ };
        float bot[3] = { e->origin[0], e->origin[1], e->origin[2] + minZ };
        
        float xt, yt, xb, yb;
        if (!CS_WorldToScreen(top, &xt, &yt)) continue;
        if (!CS_WorldToScreen(bot, &xb, &yb)) continue;

        int ty = (int)(yt < yb ? yt : yb);
        int by = (int)(yt < yb ? yb : yt);
        int h  = by - ty;
        if (h <= 0) continue;
        int w  = h / 2;
        int cx = (int)((xt + xb) * 0.5f);
        int x0 = cx - w / 2, x1 = cx + w / 2;

        FillRect(x0, ty, x1, ty, 255, 40, 40);
        FillRect(x0, by, x1, by, 255, 40, 40);
        FillRect(x0, ty, x0, by, 255, 40, 40);
        FillRect(x1, ty, x1, by, 255, 40, 40);
    }
}

void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || !cs_aim->value || !g_aimHeld) return;
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    float vieworg[3], va[3];
    gEngfuncs.GetViewOrigin(vieworg); // FIXED: GetViewOrigin instead of GetViewOrg
    gEngfuncs.GetViewAngles(va);

    float bestFov = cs_aim_fov->value;
    float bestYaw = 0, bestPitch = 0;
    bool  found   = false;
    int   maxc    = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemy(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + 18.0f };
        float dx = tgt[0] - vieworg[0], dy = tgt[1] - vieworg[1], dz = tgt[2] - vieworg[2];
        float dist2d = sqrtf(dx * dx + dy * dy);
        if (dist2d < 1.0f) continue;

        float yaw   = atan2f(dy, dx) * 180.0f / CS_PI;
        float pitch = -atan2f(dz, dist2d) * 180.0f / CS_PI;

        float dyaw = yaw - va[1];
        while (dyaw >  180.0f) dyaw -= 360.0f;
        while (dyaw < -180.0f) dyaw += 360.0f;
        float dpitch = pitch - va[0];
        float fov = sqrtf(dyaw * dyaw + dpitch * dpitch);

        if (fov < bestFov) { bestFov = fov; bestYaw = yaw; bestPitch = pitch; found = true; }
    }
    if (!found) return;

    float smooth = cs_aim_smooth->value < 1.0f ? 1.0f : cs_aim_smooth->value;
    float newYaw   = va[1] + (bestYaw - va[1]) / smooth;
    float newPitch = va[0] + (bestPitch - va[0]) / smooth;

    // SILENT AIM
    cmd->viewangles[0] = newPitch;
    cmd->viewangles[1] = newYaw;
    cmd->viewangles[2] = 0.0f;

    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < 5.0f)
        cmd->buttons |= IN_ATTACK;
}
