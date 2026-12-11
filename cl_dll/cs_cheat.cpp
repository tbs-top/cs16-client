// cs_cheat.cpp - V24: True PVS + Team Gate + Stale Box Fix
#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "const.h"
#include "usercmd.h"
#include "cl_entity.h"
#include <math.h>
#include <stdlib.h>

extern vec3_t              v_origin;
extern cl_enginefunc_t     gEngfuncs;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];

#define CS_PI      3.14159265f
#define DEG2RAD(x) ((x) * CS_PI / 180.0f)
#define RAD2DEG(x) ((x) * 180.0f / CS_PI)

static cvar_t *cs_esp        = NULL;
static cvar_t *cs_aim        = NULL;
static cvar_t *cs_aim_fov    = NULL;
static cvar_t *cs_aim_smooth = NULL;
static cvar_t *cs_aim_shoot  = NULL;
static cvar_t *cs_aim_bone   = NULL;

static bool g_aimHeld = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp  (void) { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1",  FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1",  FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "15", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "1",  FCVAR_CLIENTDLL); // 1 = instant snap
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1",  FCVAR_CLIENTDLL);
    cs_aim_bone   = gEngfuncs.pfnRegisterVariable("cs_aim_bone",   "0",  FCVAR_CLIENTDLL);
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

static bool IsAliveEnemy(int i, int me)
{
    if (i == me || i < 1) return false;
    cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player || !e->model) return false;

    // 1. Server Health / Dead Check
    if (g_PlayerExtraInfo[i].health <= 0 || g_PlayerExtraInfo[i].dead) return false;

    // 2. PVS Stale Check (messagenum freshness)
    cl_entity_t *lp = gEngfuncs.GetLocalPlayer();
    if (lp && e->curstate.messagenum < lp->curstate.messagenum - 2) return false;

    // 3. Zero Origin Check
    if (e->origin[0] == 0.0f && e->origin[1] == 0.0f && e->origin[2] == 0.0f) return false;

    // 4. Strict Team Gate (1 = T, 2 = CT, 0 = Spectator)
    int myTeam = g_PlayerExtraInfo[me].teamnumber;
    int hisTeam = g_PlayerExtraInfo[i].teamnumber;
    
    // If we are spectating (not T and not CT), show everyone.
    if (myTeam != 1 && myTeam != 2) return true;
    
    // If alive, strictly check team difference.
    return myTeam != hisTeam;
}

static bool CS_WorldToScreen(const float *pt, float *sx, float *sy)
{
    float va[3];
    gEngfuncs.GetViewAngles(va);

    float pitch = DEG2RAD(va[0]);
    float yaw   = DEG2RAD(va[1]);
    float sp = sinf(pitch), cp = cosf(pitch);
    float sy_ = sinf(yaw),  cy = cosf(yaw);

    float fwd[3]   = { cp*cy,  cp*sy_, -sp   };
    float right[3] = { sy_,   -cy,      0.0f  };
    float up[3]    = { sp*cy,  sp*sy_,  cp    };

    float d[3] = { pt[0]-v_origin[0], pt[1]-v_origin[1], pt[2]-v_origin[2] };
    float depth = d[0]*fwd[0] + d[1]*fwd[1] + d[2]*fwd[2];
    
    // Clamp depth to prevent divide-by-zero or insane stretching
    if (depth < 8.0f) return false;

    float rx = d[0]*right[0] + d[1]*right[1] + d[2]*right[2];
    float ry = d[0]*up[0]   + d[1]*up[1]   + d[2]*up[2];

    int   W   = gHUD.m_scrinfo.iWidth;
    int   H   = gHUD.m_scrinfo.iHeight;
    float fov = (float)gHUD.m_iFOV;
    if (fov <= 0.0f) fov = 90.0f;

    float focal = ((float)W * 0.5f) / tanf(DEG2RAD(fov * 0.5f));
    *sx = (float)W * 0.5f + rx / depth * focal;
    *sy = (float)H * 0.5f - ry / depth * focal;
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
    if (!cs_esp || cs_esp->value < 1.0f) return;
    int maxc = gEngfuncs.GetMaxClients();
    cl_entity_t *lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsAliveEnemy(i, lp->index)) continue;
        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        bool duck = (e->curstate.usehull == 1);
        float topZ = (e->curstate.maxs[2] > 1.0f) ? e->curstate.maxs[2] : (duck ? 18.0f : 36.0f);
        float botZ = (e->curstate.mins[2] < -1.0f) ? e->curstate.mins[2] : (duck ? -18.0f : -36.0f);

        float top3[3] = { e->origin[0], e->origin[1], e->origin[2] + topZ };
        float bot3[3] = { e->origin[0], e->origin[1], e->origin[2] + botZ };

        float xt, yt, xb, yb;
        if (!CS_WorldToScreen(top3, &xt, &yt)) continue;
        if (!CS_WorldToScreen(bot3, &xb, &yb)) continue;

        int scrTop = (int)(yt < yb ? yt : yb);
        int scrBot = (int)(yt < yb ? yb : yt);
        int boxH   = scrBot - scrTop;
        
        // Box size clamp to kill lag
        if (boxH < 4 || boxH > 280) continue;

        int boxW = boxH / 2;
        int cx   = (int)((xt + xb) * 0.5f);
        int scrL = cx - boxW / 2;
        int scrR = cx + boxW / 2;

        FillRect(scrL, scrTop, scrR, scrTop + 1, 255, 0, 0);
        FillRect(scrL, scrBot, scrR, scrBot + 1, 255, 0, 0);
        FillRect(scrL, scrTop, scrL + 1, scrBot, 255, 0, 0);
        FillRect(scrR, scrTop, scrR + 1, scrBot, 255, 0, 0);
    }
}

void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || cs_aim->value < 1.0f || !g_aimHeld || !cmd) return;
    
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;
    if (g_PlayerExtraInfo[lp->index].dead || g_PlayerExtraInfo[lp->index].health <= 0) return;

    float eyeZ = lp->origin[2] + ((lp->curstate.usehull == 1) ? 12.0f : 17.0f);
    float eye[3] = { lp->origin[0], lp->origin[1], eyeZ };

    float va[3] = { cmd->viewangles[0], cmd->viewangles[1], cmd->viewangles[2] };

    float maxFov = cs_aim_fov ? cs_aim_fov->value : 15.0f;
    float bestFov = maxFov;
    float bestYaw = 0, bestPitch = 0;
    bool found = false;
    int maxc = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsAliveEnemy(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        // Do not aim through walls.
        if (e->curstate.solid == SOLID_NOT) continue;

        bool duck = (e->curstate.usehull == 1);
        float aimZ = 0.0f;
        
        if (cs_aim_bone && cs_aim_bone->value >= 1.0f)
            aimZ = duck ? 16.0f : 25.0f; // Head
        else
            aimZ = duck ? 8.0f : 16.0f;  // Torso

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + aimZ };
        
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

        if (fov < bestFov) { 
            bestFov = fov; 
            bestYaw = yaw; 
            bestPitch = pitch; 
            found = true; 
        }
    }
    if (!found) return;

    float smooth = cs_aim_smooth ? cs_aim_smooth->value : 1.0f;
    if (smooth < 1.0f) smooth = 1.0f;

    float dYaw   = bestYaw - va[1];
    while (dYaw >  180.0f) dYaw -= 360.0f;
    while (dYaw < -180.0f) dYaw += 360.0f;
    
    float dPitch = bestPitch - va[0];

    float newYaw   = va[1] + dYaw / smooth;
    float newPitch = va[0] + dPitch / smooth;

    if (newPitch > 89.0f) newPitch = 89.0f;
    if (newPitch < -89.0f) newPitch = -89.0f;
    while (newYaw >  180.0f) newYaw -= 360.0f;
    while (newYaw < -180.0f) newYaw += 360.0f;

    cmd->viewangles[0] = newPitch;
    cmd->viewangles[1] = newYaw;
    cmd->viewangles[2] = 0.0f;

    // Fire when perfectly locked
    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < 2.0f)
        cmd->buttons |= IN_ATTACK;
}
