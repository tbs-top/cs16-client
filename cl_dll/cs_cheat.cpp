// cs_cheat.cpp - Absolute Final: Ghost Box Fix + Velocity Lock + True Hitscan
#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "const.h"
#include "usercmd.h"
#include "cl_entity.h"
#include <math.h>
#include <stdlib.h>

extern vec3_t v_origin; 
extern cl_enginefunc_t gEngfuncs;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];

#define CS_PI 3.14159265f
#define DEG2RAD(x) ((x) * CS_PI / 180.0f)
#define RAD2DEG(x) ((x) * 180.0f / CS_PI)

static cvar_t* cs_esp        = NULL;
static cvar_t* cs_aim        = NULL;
static cvar_t* cs_aim_fov    = NULL;
static cvar_t* cs_aim_smooth = NULL;
static cvar_t* cs_aim_shoot  = NULL;
static cvar_t* cs_aim_bone   = NULL; 
static cvar_t* cs_aim_always = NULL;
static bool    g_aimHeld     = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp(void)   { g_aimHeld = false; }

// Fallback to pfnGetCvarPointer if autoexec.cfg already created the cvar
static cvar_t* safe_get_cvar(const char* name, const char* defVal) {
    cvar_t* cv = gEngfuncs.pfnRegisterVariable(name, defVal, FCVAR_CLIENTDLL);
    if (!cv) cv = gEngfuncs.pfnGetCvarPointer(name);
    return cv;
}

void CS_Cheat_Init(void)
{
    cs_esp        = safe_get_cvar("cs_esp",        "1");
    cs_aim        = safe_get_cvar("cs_aim",        "1");
    cs_aim_fov    = safe_get_cvar("cs_aim_fov",    "20");
    cs_aim_smooth = safe_get_cvar("cs_aim_smooth", "2");
    cs_aim_shoot  = safe_get_cvar("cs_aim_shoot",  "1");
    cs_aim_bone   = safe_get_cvar("cs_aim_bone",   "0");
    cs_aim_always = safe_get_cvar("cs_aim_always", "0");
    
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

static bool IsEnemy(int i, int me)
{
    if (i == me || i < 1) return false;
    cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player || !e->model) return false;
    if (e->curstate.solid == SOLID_NOT) return false;
    
    // RESTORED: The server DOES send this. Removing it caused boxes on corpses.
    if (g_PlayerExtraInfo[i].dead) return false;
    if (g_PlayerExtraInfo[i].health <= 0) return false;

    int myTeam = g_PlayerExtraInfo[me].teamnumber;
    int hisTeam = g_PlayerExtraInfo[i].teamnumber;
    
    if (myTeam == 0 || hisTeam == 0) return true; 
    return hisTeam != myTeam;
}

static float NormAngle(float a)
{
    while (a >  180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

static int IClamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool CS_WorldToScreen(const float *pt, float *sx, float *sy)
{
    float va[3];
    gEngfuncs.GetViewAngles(va);

    float pitch = DEG2RAD(va[0]);
    float yaw   = DEG2RAD(va[1]);
    float sp = sinf(pitch), cp = cosf(pitch);
    float sy_ = sinf(yaw),  cy = cosf(yaw);

    float fwd[3]   = {  cp*cy,  cp*sy_, -sp  };
    float right[3] = {  sy_,   -cy,      0.0f };
    float up[3]    = {  sp*cy,  sp*sy_,  cp   };

    float d[3] = { pt[0] - v_origin[0], pt[1] - v_origin[1], pt[2] - v_origin[2] };
    float depth = d[0]*fwd[0] + d[1]*fwd[1] + d[2]*fwd[2];
    if (depth < 1.0f) return false;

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
        if (!IsEnemy(i, lp->index)) continue;
        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        bool crouched = (e->curstate.usehull == 1);
        float topZ = crouched ? 18.0f : 36.0f;
        float botZ = crouched ? -18.0f : -36.0f;

        float top3[3] = { e->origin[0], e->origin[1], e->origin[2] + topZ };
        float bot3[3] = { e->origin[0], e->origin[1], e->origin[2] + botZ };

        float xt, yt, xb, yb;
        if (!CS_WorldToScreen(top3, &xt, &yt)) continue;
        if (!CS_WorldToScreen(bot3, &xb, &yb)) continue;

        int scrTop = (int)(yt < yb ? yt : yb);
        int scrBot = (int)(yt < yb ? yb : yt);
        int boxH   = scrBot - scrTop;
        if (boxH < 3) continue;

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
    if (!cs_aim || cs_aim->value < 1.0f) return;
    
    bool aimActive = (cs_aim_always && cs_aim_always->value >= 1.0f) || g_aimHeld;
    if (!aimActive) return;

    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    // USE v_origin: This is the exact camera trace point the server uses.
    float eye[3] = { v_origin[0], v_origin[1], v_origin[2] };

    // Check velocity to prevent shooting while moving (CS 1.6 spread is massive)
    float velX = lp->curstate.velocity[0];
    float velY = lp->curstate.velocity[1];
    float speed = sqrtf(velX*velX + velY*velY);
    bool isMoving = (speed > 5.0f);

    float bestFov = cs_aim_fov ? cs_aim_fov->value : 20.0f;
    float bestYaw = 0, bestPitch = 0;
    bool  found = false;
    int   maxc = gEngfuncs.GetMaxClients();

    float va[3];
    gEngfuncs.GetViewAngles(va);
    float vPitch = DEG2RAD(va[0]);
    float vYaw   = DEG2RAD(va[1]);
    float vDir[3] = { cosf(vPitch)*cosf(vYaw), cosf(vPitch)*sinf(vYaw), -sinf(vPitch) };

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemy(i, lp->index)) continue;
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        float aimZ = 0.0f;
        if (cs_aim_bone && cs_aim_bone->value >= 1.0f) {
            aimZ = (e->curstate.usehull == 1) ? 16.0f : 25.0f; 
        } else {
            aimZ = (e->curstate.usehull == 1) ? 8.0f : 16.0f;  
        }

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + aimZ };
        
        float dx = tgt[0] - eye[0], dy = tgt[1] - eye[1], dz = tgt[2] - eye[2];
        float dist3d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (dist3d < 1.0f) continue;

        float tDir[3] = { dx/dist3d, dy/dist3d, dz/dist3d };
        float dot = vDir[0]*tDir[0] + vDir[1]*tDir[1] + vDir[2]*tDir[2];
        if (dot > 1.0f) dot = 1.0f;
        if (dot < -1.0f) dot = -1.0f;
        float fov = RAD2DEG(acosf(dot));

        if (fov < bestFov) { 
            bestFov = fov; 
            float dist2d = sqrtf(dx*dx + dy*dy);
            bestYaw   = RAD2DEG(atan2f(dy, dx));
            bestPitch = -RAD2DEG(atan2f(dz, dist2d));
            found = true; 
        }
    }
    if (!found) return;

    float smooth = cs_aim_smooth ? cs_aim_smooth->value : 2.0f;
    if (smooth < 1.0f) smooth = 1.0f;

    float dYaw   = NormAngle(bestYaw - cmd->viewangles[1]);
    float dPitch = NormAngle(bestPitch - cmd->viewangles[0]);

    float newYaw   = cmd->viewangles[1] + dYaw / smooth;
    float newPitch = cmd->viewangles[0] + dPitch / smooth;

    if (newPitch > 89.0f) newPitch = 89.0f;
    if (newPitch < -89.0f) newPitch = -89.0f;
    newYaw = NormAngle(newYaw);

    cmd->viewangles[0] = newPitch;
    cmd->viewangles[1] = newYaw;
    cmd->viewangles[2] = 0.0f;

    // FIRE LOCK: Only shoot if the smoothed angles have actually reached the target
    // AND the player is standing still to avoid CS 1.6 movement spread.
    float currentDelta = sqrtf(dYaw*dYaw + dPitch*dPitch);
    if (cs_aim_shoot && cs_aim_shoot->value && currentDelta < 1.0f && !isMoving) {
        cmd->buttons |= IN_ATTACK;
    }
}
