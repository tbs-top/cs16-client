// cs_cheat.cpp - Final Build: Dynamic view_ofs + maxs hitbox + Ghost-Free ESP
// Hooks: CS_Cheat_Init() -> hud.cpp CHud::Init()
//        CS_Esp_Draw()   -> hud_redraw.cpp CHud::Redraw()
//        CS_Aim_Move()   -> input.cpp CL_CreateMove()
//
// Eye height: lp->curstate.view_ofs[2] -- live from entity state, handles stand/duck/water/ladder
// Hitbox:     e->curstate.maxs[2] - 4   -- exact head, adapts to crouch automatically
// Velocity prediction: REMOVED (sv_unlag rewinds hitboxes; prediction causes misses)
// Ghost boxes: 4-layer check (model + curstate.health + dead flag + dormant)

#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "const.h"
#include "usercmd.h"
#include "cl_entity.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern vec3_t            v_origin;
extern cl_enginefunc_t   gEngfuncs;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];

#define CS_PI      3.14159265f
#define DEG2RAD(x) ((x) * CS_PI / 180.0f)
#define RAD2DEG(x) ((x) * 180.0f / CS_PI)

// ESP box heights: use curstate.maxs/mins directly when available,
// fallback constants match pm_shared hull values
#define ESP_TOP_STAND   36.0f
#define ESP_BOT_STAND  -36.0f
#define ESP_TOP_DUCK    18.0f
#define ESP_BOT_DUCK   -18.0f

// ---------------------------------------------------------------------------
// CVars
// ---------------------------------------------------------------------------
static cvar_t *cs_esp        = NULL;
static cvar_t *cs_aim        = NULL;
static cvar_t *cs_aim_fov    = NULL;
static cvar_t *cs_aim_smooth = NULL;
static cvar_t *cs_aim_shoot  = NULL;
static cvar_t *cs_aim_bone   = NULL;   // 0=torso (bigger hitbox), 1=head (more damage)

static bool g_aimHeld = false;

static void CmdAimDown(void) { g_aimHeld = true;  }
static void CmdAimUp  (void) { g_aimHeld = false; }

void CS_Cheat_Init(void)
{
    cs_esp        = gEngfuncs.pfnRegisterVariable("cs_esp",        "1",  FCVAR_CLIENTDLL);
    cs_aim        = gEngfuncs.pfnRegisterVariable("cs_aim",        "1",  FCVAR_CLIENTDLL);
    cs_aim_fov    = gEngfuncs.pfnRegisterVariable("cs_aim_fov",    "20", FCVAR_CLIENTDLL);
    cs_aim_smooth = gEngfuncs.pfnRegisterVariable("cs_aim_smooth", "3",  FCVAR_CLIENTDLL);
    cs_aim_shoot  = gEngfuncs.pfnRegisterVariable("cs_aim_shoot",  "1",  FCVAR_CLIENTDLL);
    cs_aim_bone   = gEngfuncs.pfnRegisterVariable("cs_aim_bone",   "0",  FCVAR_CLIENTDLL); // 0=torso 1=head
    gEngfuncs.pfnAddCommand("+cs_aim", CmdAimDown);
    gEngfuncs.pfnAddCommand("-cs_aim", CmdAimUp);
}

// ---------------------------------------------------------------------------
// IsEnemy - multi-layer dead check to prevent ghost boxes between rounds
// ---------------------------------------------------------------------------
static bool IsEnemy(int i, int me)
{
    if (i == me || i < 1 || i > gEngfuncs.GetMaxClients()) return false;

    cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
    if (!e || !e->player) return false;

    // Layer 1: entity serial - when entity slot is reused, model ptr changes
    // A disconnected/spectating player has no model
    if (!e->model) return false;

    // Layer 2: curstate health (updated per-frame, fastest signal)
    if (e->curstate.health <= 0) return false;

    // Layer 3: extra info dead flag (server-confirmed dead state)
    if (g_PlayerExtraInfo[i].dead) return false;

    // Layer 4: entity is "invisible" (dormant between rounds in some configs)
    // solid == SOLID_NOT means server removed them from world
    if (e->curstate.solid == 0 && e->curstate.movetype == 0) return false;

    // Team check
    int myTeam  = g_PlayerExtraInfo[me].teamnumber;
    int hisTeam = g_PlayerExtraInfo[i].teamnumber;

    // Both 0 = no team data yet (round start, deathmatch) -- show all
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

// ---------------------------------------------------------------------------
// WorldToScreen
// ---------------------------------------------------------------------------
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

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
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

static void DrawBracketBox(int x0, int y0, int x1, int y1,
                            int r, int g, int b, int a)
{
    int W = gHUD.m_scrinfo.iWidth;
    int H = gHUD.m_scrinfo.iHeight;
    x0=IClamp(x0,0,W-1); x1=IClamp(x1,0,W-1);
    y0=IClamp(y0,0,H-1); y1=IClamp(y1,0,H-1);
    if (x1<=x0 || y1<=y0) return;

    int bw=(x1-x0)/4; if(bw<2)bw=2;
    int bh=(y1-y0)/4; if(bh<2)bh=2;

    // 8 L-corners
    DrawHLine(x0,    x0+bw, y0, r,g,b,a); DrawVLine(x0, y0,    y0+bh, r,g,b,a);
    DrawHLine(x1-bw, x1,    y0, r,g,b,a); DrawVLine(x1, y0,    y0+bh, r,g,b,a);
    DrawHLine(x0,    x0+bw, y1, r,g,b,a); DrawVLine(x0, y1-bh, y1,    r,g,b,a);
    DrawHLine(x1-bw, x1,    y1, r,g,b,a); DrawVLine(x1, y1-bh, y1,    r,g,b,a);
}

// ---------------------------------------------------------------------------
// CS_Esp_Draw
// ---------------------------------------------------------------------------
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
        if (!IsEnemy(i, lp->index)) continue;

        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        // Use server bbox directly -- adapts to crouch, water, ladder automatically
        // maxs[2] = exact top of entity, mins[2] = exact bottom
        float topZ = (e->curstate.maxs[2] != 0.0f) ? e->curstate.maxs[2] : (e->curstate.usehull==1 ? ESP_TOP_DUCK : ESP_TOP_STAND);
        float botZ = (e->curstate.mins[2] != 0.0f) ? e->curstate.mins[2] : (e->curstate.usehull==1 ? ESP_BOT_DUCK : ESP_BOT_STAND);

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

        // Distance color: close=red, far=orange
        float dx=e->origin[0]-v_origin[0], dy=e->origin[1]-v_origin[1],
              dz=e->origin[2]-v_origin[2];
        float dist = sqrtf(dx*dx+dy*dy+dz*dz);
        int   eg   = (dist > 600.0f) ? 110 : 40;

        DrawBracketBox(scrL, scrTop, scrR, scrBot, 255, eg, 40, 220);

        // Health bar: left of box, green->red
        int hp = g_PlayerExtraInfo[i].health;
        if (hp<0) hp=0; if (hp>100) hp=100;

        int barX = IClamp(scrL-5, 0, W-1);
        if (barX > 0)
        {
            int barH   = IClamp(boxH, 0, H);
            int filled = barH * hp / 100;
            int topF   = IClamp(scrTop+(barH-filled), 0, H-1);
            int hr=(int)((100-hp)*2.55f), hg=(int)(hp*2.55f);
            gEngfuncs.pfnFillRGBA(barX,  IClamp(scrTop,0,H-1), 3, barH,  0,  0,  0,  160);
            gEngfuncs.pfnFillRGBA(barX+1, topF,                 1, filled, hr, hg, 0, 230);
        }
    }
}

// ---------------------------------------------------------------------------
// CS_Aim_Move
// ---------------------------------------------------------------------------
void CS_Aim_Move(float frametime, usercmd_t *cmd)
{
    (void)frametime;
    if (!cs_aim || cs_aim->value < 1.0f || !g_aimHeld) return;

    cl_entity_t *lp = gEngfuncs.GetLocalPlayer();
    if (!lp) return;

    // Live eye origin from entity state -- handles stand/duck/water/ladder transitions
    // This is exactly where the server traces bullets from
    float eye[3];
    eye[0] = lp->origin[0];
    eye[1] = lp->origin[1];
    eye[2] = lp->origin[2] + lp->curstate.view_ofs[2];

    // Current view angles (what the server thinks we're looking at right now)
    float va[3];
    gEngfuncs.GetViewAngles(va);

    float maxFov    = cs_aim_fov ? cs_aim_fov->value : 20.0f;
    if (maxFov <= 0.0f) maxFov = 20.0f;

    int   maxc      = gEngfuncs.GetMaxClients();
    float bestFov   = maxFov;
    float bestYaw   = va[1];
    float bestPitch = va[0];
    float bestDist  = 999999.0f;
    bool  found     = false;

    for (int i = 1; i <= maxc; i++)
    {
        if (!IsEnemy(i, lp->index)) continue;

        cl_entity_t *e = gEngfuncs.GetEntityByIndex(i);
        if (!e) continue;

        // cs_aim_bone 0 = torso (larger hitbox, more forgiving on mobile)
        // cs_aim_bone 1 = head  (headshot damage, e->curstate.maxs[2]-4 = exact head center)
        float aimZ;
        if (cs_aim_bone && cs_aim_bone->value >= 1.0f)
            aimZ = e->curstate.maxs[2] - 4.0f;   // head center: top of bbox minus 4
        else
            aimZ = e->curstate.maxs[2] * 0.5f;   // torso: center mass, adapts to crouch

        float tgt[3] = { e->origin[0], e->origin[1], e->origin[2] + aimZ };

        // No velocity prediction -- sv_unlag rewinds hitboxes to where they were when you fired
        // Predicting ahead causes the rewound hitbox to miss
        float dx = tgt[0]-eye[0], dy = tgt[1]-eye[1], dz = tgt[2]-eye[2];
        float dist3d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (dist3d < 1.0f) continue;

        float dist2d = sqrtf(dx*dx + dy*dy);
        if (dist2d < 1.0f) continue;

        float yaw   = RAD2DEG(atan2f(dy, dx));
        float pitch = -RAD2DEG(atan2f(dz, dist2d));

        // Angular distance from current view
        float dyaw   = NormAngle(yaw   - va[1]);
        float dpitch = NormAngle(pitch - va[0]);
        float fov    = sqrtf(dyaw*dyaw + dpitch*dpitch);

        // Priority: closest angle within FOV cone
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

    // Smooth tracking toward best target
    float smooth = cs_aim_smooth ? cs_aim_smooth->value : 3.0f;
    if (smooth < 1.0f) smooth = 1.0f;

    float dYaw   = NormAngle(bestYaw   - va[1]);
    float dPitch = NormAngle(bestPitch - va[0]);

    float newYaw   = va[1] + dYaw   / smooth;
    float newPitch = va[0] + dPitch / smooth;

    if (newPitch >  89.0f) newPitch =  89.0f;
    if (newPitch < -89.0f) newPitch = -89.0f;

    // Silent: only the server packet gets corrected angles, screen stays put
    cmd->viewangles[0] = newPitch;
    cmd->viewangles[1] = newYaw;
    cmd->viewangles[2] = 0.0f;

    // Auto-fire threshold -- fixed degrees, NOT bestFov/N (that was broken)
    // Distance scale: wider at close range, tighter at long range
    float fireThresh = 3.5f;
    if (bestDist < 200.0f) fireThresh = 6.0f;
    if (bestDist > 800.0f) fireThresh = 2.0f;

    if (cs_aim_shoot && cs_aim_shoot->value && bestFov < fireThresh)
        cmd->buttons |= IN_ATTACK;
}
