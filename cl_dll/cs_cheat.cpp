// cs_cheat.cpp - Absolute Final: Cvar Resurrection + True Hitscan + 3D FOV + Toggle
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
static cvar_t* cs_aim_always = NULL; // 1 = Always active, 0 = Hold +cs_aim
static bool    g_aimHeld     = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp(void)   { g_aimHeld = false; }

// Fallback to pfnGetCvarPointer if autoexec.cfg already created the cvar
static cvar_t* safe_get_cvar(const char* name, const char* defVal) {
    cvar_t* cv = gEngfuncs.pfnRegisterVariable(name, defVal, FCVAR_CLIENTDLL);
    if (!cv) {
        cv = gEngfuncs.pfnGetCvarPointer(name);
    }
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
    if (!e || !e->player) return false;
    
    if (!e->model) return false; 
    
    // Use PlayerExtraInfo for health (curstate.health is unreliable for remote players)
    if (g_PlayerExtraInfo[i].health <= 0) return false; 
    if (g_PlayerExtraInfo[i].dead) return false; 
    
    if (e->curstate.solid == SOLID_NOT) return false;
    
    int myTeam = g_PlayerExtraInfo[me].teamnumber;
    int hisTeam = g_PlayerExtraInfo[i].teamnumber;
    
    // Allow public servers/deathmatch (if team is 0, treat as enemy)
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

static void DrawHLine(int x0, int x1, int y, int r, int g, int b, int a)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    gEngfuncs.pfnFillRGBA(x0, y, x1 - x0 + 1, 1, r, g, b, a);
}

static void DrawVLine(int x, int y0, int y1, int r, int g, int b, int a)
{
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    gEngfuncs.pfnFillRGBA(x, y0, 1, y1 - y0 + 1, r, g, b, a);
}

static void DrawBracketBox(int x0, int y0, int x1, int y1, int r, int g, int b, int a)
{
    int W = gHUD.m_scrinfo.iWidth;
    int H = gHUD.m_scrinfo.iHeight;

    x0 = IClamp(x0, 0, W-1);  x1 = IClamp(x1, 0, W-1);
    y0 = IClamp(y0, 0, H-1);  y1 = IClamp(y1, 0, H-1);
    if (x1 <= x0 || y1 <= y0) return;

    int bw = (x1 - x0) / 4;  if (bw < 2) bw = 2;
    int bh = (y1 - y0) / 4;  if (bh < 2) bh = 2;

    DrawHLine(x0, x0+bw, y0, r,g,b,a); DrawVLine(x0, y0, y0+bh, r,g,b,a);
    DrawHLine(x1-bw, x1, y0, r,g,b,a); DrawVLine(x1, y0, y0+bh, r,g,b,a);
    DrawHLine(x0, x0+bw, y1, r,g,b,a); DrawVLine(x0, y1-bh, y1, r,g,b,a);
    DrawHLine(x1-bw, x1, y1, r,g,b,a); DrawVLine(x1, y1-bh, y1, r,g,b,a);
}

void CS_Esp_Draw(void)
{
    if (!cs_esp || cs_esp->value < 1.0f) return;
    int W = gHUD.m_scrinfo.iWidth;
    int H = gHUD.m_scrinfo.iHeight;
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

        float dx = e->origin[0] - v_origin[0];
        float dy = e->origin[1] - v_origin[1];
        float dz = e->origin[2] - v_origin[2];
        float dist = sqrtf(dx*dx + dy*dy + dz*dz);
        int eg = (dist > 600.0f) ? 110 : 40; 

        DrawBracketBox(scrL, scrTop, scrR, scrBot, 255, eg, 40, 220);

        int hp = g_PlayerExtraInfo[i].health;
        if (hp < 0) hp = 0;
        if (hp > 100) hp = 100;

        int barX = IClamp(scrL - 5, 0, W-1);
        if (barX > 0)
        {
            int barH = IClamp(boxH, 0, H);
            int filled = barH * hp / 100;
            int topFill = IClamp(scrTop + (barH - filled), 0, H-1);
            int hr = (int)((100 - hp) * 2.55f);
            int hg = (int)(hp * 2.55f);
            gEngfuncs.pfnFillRGBA(barX, IClamp(scrTop,0,H-1), 3, barH, 0, 0, 0, 160);
            gEngfuncs.pfnFillRGBA(barX+1, topFill, 1, filled, hr, hg, 0, 230);
        }
    }
}

void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || cs_aim->value < 1.0f) return;
    
    bool aimActive = false;
    if (cs_aim_always && cs_aim_always->value >= 1.0f) {
        aimActive = true;
    } else if (g_aimHeld) {
        aimActive = true;
    }
    if (!aimActive) return;

    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    float eyeZ = lp->origin[2] + ((lp->curstate.usehull == 1) ? 12.0f : 17.0f);
    float eye[3] = { lp->origin[0], lp->origin[1], eyeZ };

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

    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < 3.5f)
        cmd->buttons |= IN_ATTACK;
}
