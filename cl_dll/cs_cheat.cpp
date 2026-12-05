// cs_cheat.cpp - client-side esp + aimbot for xash3d-fwgs cs16 cl_dll
// projection is done locally (no pfnWorldToScreen in this sdk).
// aim checks several heights per enemy and picks the closest to the crosshair,
// so the effective hit area is much bigger than one point.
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

#define CS_PI       3.14159265f
#define CS_VIEW_OFS 17.0f
#define CS_TOP_OFS  36.0f
#define CS_BOT_OFS -36.0f

static cvar_t* cs_esp        = NULL;
static cvar_t* cs_aim        = NULL;
static cvar_t* cs_aim_fov    = NULL;   // degrees of allowed angle from crosshair
static cvar_t* cs_aim_smooth = NULL;   // 1 = snap, higher = slower
static cvar_t* cs_aim_shoot  = NULL;   // 1 = auto fire when on target
static cvar_t* cs_aim_hit    = NULL;   // degrees: fire when closer than this
static cvar_t* cs_aim_height = NULL;   // aim height above origin (chest ~10, head ~26)
static bool    g_aimHeld     = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp(void)   { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1",  FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1",  FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "25", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "1",  FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1",  FCVAR_CLIENTDLL);
    cs_aim_hit    = gEngfuncs.pfnRegisterVariable("cs_aim_hit",    "4",  FCVAR_CLIENTDLL);
    cs_aim_height = gEngfuncs.pfnRegisterVariable("cs_aim_height", "18", FCVAR_CLIENTDLL);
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

// world point -> screen pixels. returns false when the point is behind the camera.
static bool CS_WorldToScreen(const float *pt, const float *eye, float *sx, float *sy)
{
    float va[3];
    gEngfuncs.GetViewAngles(va);

    float pitch = va[0] * CS_PI / 180.0f;
    float yaw   = va[1] * CS_PI / 180.0f;
    float sp = sinf(pitch), cp = cosf(pitch);
    float sn = sinf(yaw),   cs = cosf(yaw);

    float fwd[3]   = { cp * cs, cp * sn, -sp };
    float right[3] = { sn, -cs, 0.0f };
    float up[3]    = { sp * cs, sp * sn, cp };

    float d[3] = { pt[0] - eye[0], pt[1] - eye[1], pt[2] - eye[2] };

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

// ---------- ESP: called from HUD_Redraw ----------
void CS_Esp_Draw(void)
{
    if (!cs_esp || !cs_esp->value) return;
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    float eye[3] = { lp->origin[0], lp->origin[1], lp->origin[2] + CS_VIEW_OFS };
    int maxc = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemyAlive(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        float top[3] = { e->origin[0], e->origin[1], e->origin[2] + CS_TOP_OFS };
        float bot[3] = { e->origin[0], e->origin[1], e->origin[2] + CS_BOT_OFS };
        float xt, yt, xb, yb;
        if (!CS_WorldToScreen(top, eye, &xt, &yt)) continue;
        if (!CS_WorldToScreen(bot, eye, &xb, &yb)) continue;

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

// ---------- aimbot: called from CL_CreateMove (input.cpp) ----------
void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || !cs_aim->value || !g_aimHeld) return;
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    float eye[3] = { lp->origin[0], lp->origin[1], lp->origin[2] + CS_VIEW_OFS };
    float va[3];
    gEngfuncs.GetViewAngles(va);

    // several heights per enemy: feet-ish, chest, head. the best one wins.
    static const float heights[3] = { -8.0f, 0.0f, 0.0f };
    float baseH = cs_aim_height->value;
    float hset[3] = { baseH - 14.0f, baseH, baseH + 10.0f };
    (void)heights;

    float bestFov   = cs_aim_fov->value;
    float bestYaw   = 0, bestPitch = 0;
    bool  found     = false;
    int   maxc      = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemyAlive(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);

        for (int k = 0; k < 3; k++)
        {
            float tz = e->origin[2] + hset[k];
            float dx = e->origin[0] - eye[0];
            float dy = e->origin[1] - eye[1];
            float dz = tz - eye[2];
            float dist2d = sqrtf(dx * dx + dy * dy);
            if (dist2d < 1.0f) continue;

            float yaw   = atan2f(dy, dx) * 180.0f / CS_PI;
            float pitch = -atan2f(dz, dist2d) * 180.0f / CS_PI;

            float dyaw = yaw - va[1];
            while (dyaw >  180.0f) dyaw -= 360.0f;
            while (dyaw < -180.0f) dyaw += 360.0f;
            float dpitch = pitch - va[0];
            float fov = sqrtf(dyaw * dyaw + dpitch * dpitch);

            if (fov < bestFov)
            {
                bestFov = fov;
                bestYaw = yaw;
                bestPitch = pitch;
                found = true;
            }
        }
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

    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < cs_aim_hit->value)
        cmd->buttons |= IN_ATTACK;
}
