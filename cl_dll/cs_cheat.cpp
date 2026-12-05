// cs_cheat.cpp - client-side esp + aimbot for xash3d-fwgs cs16 cl_dll
// projection is local (no pfnWorldToScreen in this sdk).
// aim samples a grid of points on every enemy hitbox and picks the one
// closest to the crosshair, then moves toward it with a per-frame speed cap.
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

#define CS_PI        3.14159265f
#define CS_DEG2RAD(x) ((x) * CS_PI / 180.0f)
#define CS_RAD2DEG(x) ((x) * 180.0f / CS_PI)
#define CS_EYE_OFS   17.0f
#define CS_HALF_W    16.0f
#define CS_MIN_Z    -36.0f
#define CS_MAX_Z     36.0f

static cvar_t* cs_esp        = NULL;   // 1 = esp on
static cvar_t* cs_team_check = NULL;   // 1 = skip own team
static cvar_t* cs_aim       = NULL;   // 1 = aimbot on
static cvar_t* cs_aim_auto   = NULL;   // 1 = aim without holding the key
static cvar_t* cs_aim_fov    = NULL;   // degrees: max distance from crosshair to pick a target
static cvar_t* cs_aim_hit    = NULL;   // degrees: fire when crosshair is this close to a hitbox point
static cvar_t* cs_aim_smooth = NULL;   // divisor: higher = slower turn
static cvar_t* cs_aim_speed  = NULL;   // max degrees per frame
static cvar_t* cs_aim_shoot  = NULL;   // 1 = auto fire
static cvar_t* cs_debug      = NULL;   // 1 = print esp/player info to console
static bool    g_aimHeld     = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp(void)   { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1",  FCVAR_CLIENTDLL);
    cs_team_check = gEngfuncs.pfnRegisterVariable("cs_team_check", "1",  FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1",  FCVAR_CLIENTDLL);
    cs_aim_auto   = gEngfuncs.pfnRegisterVariable("cs_aim_auto",   "0",  FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "30", FCVAR_CLIENTDLL);
    cs_aim_hit    = gEngfuncs.pfnRegisterVariable("cs_aim_hit",    "2.5", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "2",  FCVAR_CLIENTDLL);
    cs_aim_speed  = gEngfuncs.pfnRegisterVariable("cs_aim_speed",  "15", FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1",  FCVAR_CLIENTDLL);
    cs_debug      = gEngfuncs.pfnRegisterVariable("cs_debug",      "0",  FCVAR_CLIENTDLL);
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

struct CSView
{
    float eye[3];
    float fwd[3];
    float right[3];
    float up[3];
    float va[3];
    float W, H, focal;
};

static float CS_Wrap(float a)
{
    while (a >  180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

static float CS_Clamp(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void CS_BuildView(CSView* v, cl_entity_t* lp)
{
    gEngfuncs.GetViewAngles(v->va);

    float p  = CS_DEG2RAD(v->va[0]);
    float y  = CS_DEG2RAD(v->va[1]);
    float sp = sinf(p), cp = cosf(p);
    float sn = sinf(y), cs = cosf(y);

    v->fwd[0] = cp * cs;  v->fwd[1] = cp * sn;  v->fwd[2] = -sp;
    v->right[0] = sn;     v->right[1] = -cs;    v->right[2] = 0.0f;
    v->up[0] = sp * cs;   v->up[1] = sp * sn;   v->up[2] = cp;

    v->eye[0] = lp->origin[0];
    v->eye[1] = lp->origin[1];
    v->eye[2] = lp->origin[2] + CS_EYE_OFS;

    v->W = (float)gHUD.m_scrinfo.iWidth;
    v->H = (float)gHUD.m_scrinfo.iHeight;
    float fov = (float)gHUD.m_iFOV;
    if (fov <= 0.0f) fov = 90.0f;
    v->focal = (v->W * 0.5f) / tanf(CS_DEG2RAD(fov * 0.5f));
}

static bool CS_Project(const CSView* v, const float* pt, float* sx, float* sy)
{
    float d[3] = { pt[0] - v->eye[0], pt[1] - v->eye[1], pt[2] - v->eye[2] };
    float depth = d[0] * v->fwd[0] + d[1] * v->fwd[1] + d[2] * v->fwd[2];
    if (depth < 1.0f) return false;

    float x = d[0] * v->right[0] + d[1] * v->right[1] + d[2] * v->right[2];
    float y = d[0] * v->up[0]    + d[1] * v->up[1]    + d[2] * v->up[2];

    *sx = v->W * 0.5f + x / depth * v->focal;
    *sy = v->H * 0.5f - y / depth * v->focal;
    return true;
}

// angles (quake convention, pitch up = negative) from eye to point
static bool CS_AnglesTo(const float* eye, const float* pt, float* yaw, float* pitch)
{
    float dx = pt[0] - eye[0];
    float dy = pt[1] - eye[1];
    float dz = pt[2] - eye[2];
    float dist2d = sqrtf(dx * dx + dy * dy);
    if (dist2d < 0.5f) return false;

    *yaw   = CS_RAD2DEG(atan2f(dy, dx));
    *pitch = -CS_RAD2DEG(atan2f(dz, dist2d));
    return true;
}

static bool CS_IsEnemy(int i, int me)
{
    if (i == me) return false;
    if (!cs_team_check || !cs_team_check->value) return true;

    int myTeam = g_PlayerExtraInfo[me].teamnumber;
    int theirTeam = g_PlayerExtraInfo[i].teamnumber;

    // team unknown (not yet received from ScoreInfo): treat as enemy
    if (myTeam <= 0 || theirTeam <= 0) return true;
    return myTeam != theirTeam;
}

static bool CS_IsPlayerLive(cl_entity_t* e)
{
    if (!e || !e->player) return false;
    if (e->curstate.solid == SOLID_NOT) return false;
    if (fabsf(e->origin[0]) + fabsf(e->origin[1]) + fabsf(e->origin[2]) < 1.0f) return false;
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
    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    CSView v;
    CS_BuildView(&v, lp);

    int maxc = gEngfuncs.GetMaxClients();
    int seen = 0, enemies = 0, drawn = 0;

    for (int i = 1; i <= maxc; i++)
    {
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
        if (!CS_IsPlayerLive(e) || i == lp->index) continue;
        seen++;
        if (!CS_IsEnemy(i, lp->index)) continue;
        enemies++;

        if (!cs_esp || !cs_esp->value) continue;

        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
        bool ok = true;
        for (int c = 0; c < 8 && ok; c++)
        {
            float pt[3] = {
                e->origin[0] + ((c & 1) ? CS_HALF_W : -CS_HALF_W),
                e->origin[1] + ((c & 2) ? CS_HALF_W : -CS_HALF_W),
                e->origin[2] + ((c & 4) ? CS_MAX_Z : CS_MIN_Z)
            };
            float sx, sy;
            if (!CS_Project(&v, pt, &sx, &sy)) { ok = false; break; }
            if (sx < minx) minx = sx;
            if (sx > maxx) maxx = sx;
            if (sy < miny) miny = sy;
            if (sy > maxy) maxy = sy;
        }
        if (!ok) continue;

        int x0 = (int)minx, x1 = (int)maxx, y0 = (int)miny, y1 = (int)maxy;
        FillRect(x0, y0, x1, y0, 255, 40, 40);
        FillRect(x0, y1, x1, y1, 255, 40, 40);
        FillRect(x0, y0, x0, y1, 255, 40, 40);
        FillRect(x1, y0, x1, y1, 255, 40, 40);
        drawn++;
    }

    if (cs_debug && cs_debug->value)
    {
        static int tick = 0;
        if (++tick % 120 == 0)
        {
            gEngfuncs.Con_Printf("cs_dbg: players=%d enemies=%d drawn=%d myteam=%d maxc=%d\n",
                seen, enemies, drawn, g_PlayerExtraInfo[lp->index].teamnumber, maxc);
        }
    }
}

// ---------- aimbot: called from CL_CreateMove (input.cpp) ----------
void CS_Aim_Move(float frametime, usercmd_t* cmd)
{
    (void)frametime;
    if (!cs_aim || !cs_aim->value) return;
    if (!g_aimHeld && !(cs_aim_auto && cs_aim_auto->value)) return;

    cl_entity_t* lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    CSView v;
    CS_BuildView(&v, lp);

    // hitbox sample grid: 3 across x 3 across y x 4 heights = 36 points per enemy
    static const float offXY[3] = { -12.0f, 0.0f, 12.0f };
    static const float offZ[4]  = { -30.0f, -10.0f, 10.0f, 24.0f };

    float bestErr = 1e9f;
    float bestYaw = v.va[1], bestPitch = v.va[0];
    bool  found   = false;
    int   maxc    = gEngfuncs.GetMaxClients();

    for (int i = 1; i <= maxc; i++)
    {
        cl_entity_t* e = gEngfuncs.GetEntityByIndex(i);
        if (!CS_IsPlayerLive(e) || i == lp->index) continue;
        if (!CS_IsEnemy(i, lp->index)) continue;

        for (int ix = 0; ix < 3; ix++)
        for (int iy = 0; iy < 3; iy++)
        for (int iz = 0; iz < 4; iz++)
        {
            float pt[3] = {
                e->origin[0] + offXY[ix],
                e->origin[1] + offXY[iy],
                e->origin[2] + offZ[iz]
            };

            float yaw, pitch;
            if (!CS_AnglesTo(v.eye, pt, &yaw, &pitch)) continue;

            float dyaw   = CS_Wrap(yaw - v.va[1]);
            float dpitch = pitch - v.va[0];
            float err    = sqrtf(dyaw * dyaw + dpitch * dpitch);

            if (err < bestErr)
            {
                bestErr = err;
                bestYaw = yaw;
                bestPitch = pitch;
                found = true;
            }
        }
    }

    if (!found || bestErr > cs_aim_fov->value) return;

    float smooth = cs_aim_smooth->value < 1.0f ? 1.0f : cs_aim_smooth->value;
    float speed  = cs_aim_speed->value < 0.1f ? 0.1f : cs_aim_speed->value;

    float stepY = CS_Clamp(CS_Wrap(bestYaw - v.va[1]) / smooth, -speed, speed);
    float stepP = CS_Clamp((bestPitch - v.va[0]) / smooth,      -speed, speed);

    float newYaw   = CS_Wrap(v.va[1] + stepY);
    float newPitch = CS_Clamp(v.va[0] + stepP, -89.0f, 89.0f);

    float na[3] = { newPitch, newYaw, 0.0f };
    cmd->viewangles[0] = na[0];
    cmd->viewangles[1] = na[1];
    cmd->viewangles[2] = 0.0f;
    gEngfuncs.SetViewAngles(na);

    if (cs_aim_shoot && cs_aim_shoot->value && bestErr <= cs_aim_hit->value)
        cmd->buttons |= IN_ATTACK;
}
