// cs_cheat.cpp - Stone-Read Build V23: curstate.health removed, ExtraInfo only, silent aim packet-only
// Verified against FWGS/cs16-client common/entity_state.h + cl_dll/hud.h:
//   entity_state_s HAS: mins, maxs, health, solid, movetype, usehull, velocity, team
//   entity_state_s.health is ALWAYS 0 for remote players on this client stack — NEVER use it
//   cl_entity_s   HAS: index, player, baseline, prevstate, curstate, origin, angles, model
//   cl_entity_s   LACKS: mins, maxs, view_ofs
//   g_PlayerExtraInfo[i].health / .dead / .teamnumber is the authoritative live state
// Eye origin: usehull-keyed PM_VEC_VIEW (17 stand / 12 duck)
// Hitbox:     verified offsets for aimbot; dynamic bbox fallback for ESP
// Velocity prediction: REMOVED (sv_unlag rewinds hitboxes)
// Ghost boxes: model + ExtraInfo health + ExtraInfo dead + solid/movetype
// Hooks: CS_Cheat_Init() -> hud.cpp CHud::Init()
//        CS_Esp_Draw()   -> hud_redraw.cpp CHud::Redraw()
//        CS_Aim_Move()   -> input.cpp CL_CreateMove()  (must be called AFTER native cmd fill)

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

// PM_VEC_VIEW for this repo: server traces bullets from origin + 17 stand / 12 duck
#define EYE_STAND   17.0f
#define EYE_DUCK    12.0f
// Verified hitbox centers relative to entity origin (usehull-keyed)
#define HEAD_STAND  25.0f
#define HEAD_DUCK   16.0f
#define TORSO_STAND 16.0f
#define TORSO_DUCK   8.0f
// Hull bounds fallback if the server bbox arrives unfilled
#define ESP_TOP_STAND   36.0f
#define ESP_BOT_STAND  -36.0f
#define ESP_TOP_DUCK    18.0f
#define ESP_BOT_DUCK   -18.0f

static cvar_t *cs_esp        = NULL;
static cvar_t *cs_aim        = NULL;
static cvar_t *cs_aim_fov    = NULL;
static cvar_t *cs_aim_smooth = NULL;
static cvar_t *cs_aim_shoot  = NULL;
static cvar_t *cs_aim_bone   = NULL;   // 0 = torso, 1 = head

static bool g_aimHeld = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp  (void) { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1",  FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1",  FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "15", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "2",  FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1",  FCVAR_CLIENTDLL);
    cs_aim_bone   = gEngfuncs.pfnRegisterVariable("cs_aim_bone",   "0",  FCVAR_CLIENTDLL);
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

// Alive check uses ONLY g_PlayerExtraInfo. curstate.health is zero for remotes.
static bool IsAliveEnemy(int i, int me)
{
    if (i == me || i < 1 || i > gEngfuncs.GetMaxClients()) return false;

    cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player) return false;

    // Layer 1: no model = disconnected / spectator slot / not spawned
    if (!e->model) return false;

    // Layer 2: authoritative health from ScoreInfo / Health messages
    if (g_PlayerExtraInfo[i].health <= 0) return false;

    // Layer 3: server-confirmed dead flag
    if (g_PlayerExtraInfo[i].dead) return false;

    // Layer 4: fully removed from world
    if (e->curstate.solid == 0 && e->curstate.movetype == 0) return false;

    int myTeam  = g_PlayerExtraInfo[me].teamnumber;
    int hisTeam = g_PlayerExtraInfo[i].teamnumber;

    // team 0 = unassigned / free-for-all style
    if (myTeam == 0 || hisTeam == 0) return true;
    return hisTeam != myTeam;
}

static inline float NormAngle(float a)
{
    while (a >  180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

static inline int IClamp(int v, int lo, int hi)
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

    float fwd[3]   = { cp*cy,  cp*sy_, -sp   };
    float right[3] = { sy_,   -cy,      0.0f  };
    float up[3]    = { sp*cy,  sp*sy_,  cp    };

    float d[3] = { pt[0]-v_origin[0], pt[1]-v_origin[1], pt[2]-v_origin[2] };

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
    if (x0 > x1) { int t=x0; x0=x1; x1=t; }
    gEngfuncs.pfnFillRGBA(x0, y, x1-x0+1, 1, r, g, b, a);
}

static void DrawVLine(int x, int y0, int y1, int r, int g, int b, int a)
{
    if (y0 > y1) { int t=y0; y0=y1; y1=t; }
    gEngfuncs.pfnFillRGBA(x, y0, 1, y1-y0+1, r, g, b, a);
}

static void DrawBracketBox(int x0, int y0, int x1, int y1, int r, int g, int b, int a)
{
    int W = gHUD.m_scrinfo.iWidth;
    int H = gHUD.m_scrinfo.iHeight;
    x0=IClamp(x0,0,W-1); x1=IClamp(x1,0,W-1);
    y0=IClamp(y0,0,H-1); y1=IClamp(y1,0,H-1);
    if (x1<=x0 || y1<=y0) return;

    int bw=(x1-x0)/4; if(bw<2)bw=2;
    int bh=(y1-y0)/4; if(bh<2)bh=2;

    DrawHLine(x0,    x0+bw, y0, r,g,b,a); DrawVLine(x0, y0,    y0+bh, r,g,b,a);
    DrawHLine(x1-bw, x1,    y0, r,g,b,a); DrawVLine(x1, y0,    y0+bh, r,g,b,a);
    DrawHLine(x0,    x0+bw, y1, r,g,b,a); DrawVLine(x0, y1-bh, y1,    r,g,b,a);
    DrawHLine(x1-bw, x1,    y1, r,g,b,a); DrawVLine(x1, y1-bh, y1,    r,g,b,a);
}

void CS_Esp_Draw(void)
{
    if (!cs_esp || cs_esp->value < 1.0f) return;

    int W    = gHUD.m_scrinfo.iWidth;
    int H    = gHUD.m_scrinfo.iHeight;
    int maxc = gEngfuncs.GetMaxClients();

    cl_entity_t *lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsAliveEnemy(i, lp->index)) continue;

        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        // Dynamic server bbox when present; otherwise verified hull constants.
        bool duck  = (e->curstate.usehull == 1);
        float topZ = (e->curstate.maxs[2] >  1.0f) ? e->curstate.maxs[2] : (duck ? ESP_TOP_DUCK  : ESP_TOP_STAND);
        float botZ = (e->curstate.mins[2] < -1.0f) ? e->curstate.mins[2] : (duck ? ESP_BOT_DUCK  : ESP_BOT_STAND);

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
        int scrL = cx - boxW/2;
        int scrR = cx + boxW/2;

        float dx=e->origin[0]-v_origin[0], dy=e->origin[1]-v_origin[1],
              dz=e->origin[2]-v_origin[2];
        float dist = sqrtf(dx*dx+dy*dy+dz*dz);
        int   eg   = (dist > 600.0f) ? 110 : 40;

        DrawBracketBox(scrL, scrTop, scrR, scrBot, 255, eg, 40, 220);

        int hp = g_PlayerExtraInfo[i].health;
        if (hp < 0) hp = 0;
        if (hp > 100) hp = 100;

        int barX = IClamp(scrL-5, 0, W-1);
        if (barX > 0)
        {
            int barH   = IClamp(boxH, 0, H);
            int filled = barH * hp / 100;
            int topF   = IClamp(scrTop+(barH-filled), 0, H-1);
            int hr=(int)((100-hp)*2.55f), hg=(int)(hp*2.55f);
            gEngfuncs.pfnFillRGBA(barX,  IClamp(scrTop,0,H-1), 3, barH,  0,  0,  0, 160);
            gEngfuncs.pfnFillRGBA(barX+1, topF,                 1, filled, hr, hg, 0, 230);
        }
    }
}

void CS_Aim_Move(float frametime, usercmd_t *cmd)
{
    (void)frametime;
    if (!cs_aim || cs_aim->value < 1.0f || !g_aimHeld || !cmd) return;

    cl_entity_t *lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;
    if (g_PlayerExtraInfo[lp->index].dead || g_PlayerExtraInfo[lp->index].health <= 0) return;

    // Eye origin matches server bullet trace start (PM_VEC_VIEW)
    bool lduck = (lp->curstate.usehull == 1);
    float eye[3];
    eye[0] = lp->origin[0];
    eye[1] = lp->origin[1];
    eye[2] = lp->origin[2] + (lduck ? EYE_DUCK : EYE_STAND);

    // Use the angles that are already about to be sent (cmd), not GetViewAngles,
    // so we stay consistent with whatever CL_CreateMove already wrote.
    float va[3];
    va[0] = cmd->viewangles[0];
    va[1] = cmd->viewangles[1];
    va[2] = cmd->viewangles[2];

    float maxFov = cs_aim_fov ? cs_aim_fov->value : 15.0f;
    if (maxFov <= 0.0f) maxFov = 15.0f;

    int   maxc      = gEngfuncs.GetMaxClients();
    float bestFov   = maxFov;
    float bestYaw   = va[1];
    float bestPitch = va[0];
    float bestDist  = 999999.0f;
    bool  found     = false;

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsAliveEnemy(i, lp->index)) continue;

        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        bool duck = (e->curstate.usehull == 1);
        float aimZ;
        if (cs_aim_bone && cs_aim_bone->value >= 1.0f)
            aimZ = duck ? HEAD_DUCK : HEAD_STAND;
        else
            aimZ = duck ? TORSO_DUCK : TORSO_STAND;

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + aimZ };

        float dx = tgt[0]-eye[0], dy = tgt[1]-eye[1], dz = tgt[2]-eye[2];
        float dist3d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (dist3d < 1.0f) continue;

        float dist2d = sqrtf(dx*dx + dy*dy);
        if (dist2d < 1.0f) continue;

        float yaw   = RAD2DEG(atan2f(dy, dx));
        float pitch = -RAD2DEG(atan2f(dz, dist2d));

        float dyaw   = NormAngle(yaw   - va[1]);
        float dpitch = NormAngle(pitch - va[0]);
        float fov    = sqrtf(dyaw*dyaw + dpitch*dpitch);

        if (fov < bestFov)
        {
            bestFov   = fov;
            bestYaw   = yaw;
            bestPitch = pitch;
            bestDist  = dist3d;
            found     = true;
        }
    }

    if (!found) return;

    float smooth = cs_aim_smooth ? cs_aim_smooth->value : 2.0f;
    if (smooth < 1.0f) smooth = 1.0f;

    float dYaw   = NormAngle(bestYaw   - va[1]);
    float dPitch = NormAngle(bestPitch - va[0]);

    float newYaw   = va[1] + dYaw   / smooth;
    float newPitch = va[0] + dPitch / smooth;

    if (newPitch >  89.0f) newPitch =  89.0f;
    if (newPitch < -89.0f) newPitch = -89.0f;
    newYaw = NormAngle(newYaw);

    // Silent aim: write packet angles only. Never call SetViewAngles.
    // Screen stays on original view; server receives aimed angles.
    cmd->viewangles[0] = newPitch;
    cmd->viewangles[1] = newYaw;
    cmd->viewangles[2] = 0.0f;

    // Fire when already close enough to the bone
    float fireThresh = 3.5f;
    if (bestDist < 200.0f) fireThresh = 6.0f;
    if (bestDist > 800.0f) fireThresh = 2.0f;

    if (cs_aim_shoot && cs_aim_shoot->value >= 1.0f && bestFov < fireThresh)
        cmd->buttons |= IN_ATTACK;
}
