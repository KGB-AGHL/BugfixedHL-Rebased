// cl.input.c  -- builds an intended movement command to send to the server

#include <algorithm>

#include "hud.h"
#include "cl_util.h"
#include "camera.h"

#include "kbutton.h"
#include "pm_shared.h"
#include "cvardef.h"
#include "usercmd.h"
#include "const.h"
#include "in_defs.h"
#include "view.h"
#include <string.h>
#include <ctype.h>
#include "Exports.h"
#include "cl_voice_status.h"
#include "hud/health.h"
#include "hud/ammo.h"
#include "hud/menu.h"
#include "hud/spectator.h"

#include "cl_entity.h"
#include "pmtrace.h"
#include "pm_defs.h"
#include "event_api.h"
#include "net_api.h"

#include "vgui/client_viewport.h"

extern int g_iAlive;

extern int g_weaponselect;
extern cl_enginefunc_t gEngfuncs;

bool g_bDecentJumped = false;
bool g_bLongJumped = false;
bool g_bBunnyhopJumped = false;

void IN_Init(void);
void IN_Move(float frametime, usercmd_t *cmd);
void IN_Shutdown(void);
void V_Init(void);
void VectorAngles(const float *forward, float *angles);
int CL_ButtonBits(int);

extern cvar_t *in_joystick;

int in_impulse = 0;
int in_cancel = 0;

cvar_t *m_pitch;
cvar_t *m_yaw;
cvar_t *m_forward;
cvar_t *m_side;

cvar_t *lookstrafe;
cvar_t *lookspring;
cvar_t *cl_pitchup;
cvar_t *cl_pitchdown;
cvar_t *cl_upspeed;
cvar_t *cl_forwardspeed;
cvar_t *cl_backspeed;
cvar_t *cl_sidespeed;
cvar_t *cl_movespeedkey;
cvar_t *cl_yawspeed;
cvar_t *cl_pitchspeed;
cvar_t *cl_anglespeedkey;
cvar_t *cl_vsmoothing;
cvar_t *cl_jumptype;

ConVar cl_autojump("cl_autojump", "0", FCVAR_BHL_ARCHIVE, "Jump automatically when ground is hit");
ConVar cl_autojump_priority("cl_autojump_priority", "0", FCVAR_BHL_ARCHIVE, "Autojump takes priority over ducktap");
ConVar cl_norecoil("cl_norecoil", "1", FCVAR_BHL_ARCHIVE, "Silent no-recoil compensation");
ConVar cl_aim_mode("cl_aim_mode", "2", FCVAR_BHL_ARCHIVE, "0=Off, 1=Silent Magnet, 2=Smooth Practice Aim");
ConVar cl_magnet_radius("cl_magnet_radius", "45.0", FCVAR_BHL_ARCHIVE, "Radius in game units around enemy body");
ConVar cl_magnet_speed("cl_magnet_speed", "6.0", FCVAR_BHL_ARCHIVE, "Smooth aim speed (mode 2)");
ConVar cl_magnet_maxturn("cl_magnet_maxturn", "120.0", FCVAR_BHL_ARCHIVE, "Smooth aim max turn rate deg/sec (mode 2)");
ConVar cl_radius_gauss("cl_radius_gauss", "25.0", FCVAR_BHL_ARCHIVE, "Magnet radius for Gauss (attack2)");
ConVar cl_radius_shotgun("cl_radius_shotgun", "80.0", FCVAR_BHL_ARCHIVE, "Magnet radius for Shotgun");
ConVar cl_radius_egon("cl_radius_egon", "50.0", FCVAR_BHL_ARCHIVE, "Magnet radius for Egon");
ConVar cl_radius_crossbow("cl_radius_crossbow", "30.0", FCVAR_BHL_ARCHIVE, "Magnet radius for Crossbow (normal zoom)");
ConVar cl_radius_crossbow_quick("cl_radius_crossbow_quick", "75.0", FCVAR_BHL_ARCHIVE, "Magnet radius for Crossbow (quick zoom/shot)");

kbutton_t in_mlook;
kbutton_t in_klook;
kbutton_t in_jlook;
kbutton_t in_left;
kbutton_t in_right;
kbutton_t in_forward;
kbutton_t in_back;
kbutton_t in_lookup;
kbutton_t in_lookdown;
kbutton_t in_moveleft;
kbutton_t in_moveright;
kbutton_t in_strafe;
kbutton_t in_speed;
kbutton_t in_use;
kbutton_t in_jump;
kbutton_t in_longjump;
kbutton_t in_attack;
kbutton_t in_attack2;
kbutton_t in_up;
kbutton_t in_down;
kbutton_t in_duck;
kbutton_t in_reload;
kbutton_t in_alt1;
kbutton_t in_score;
kbutton_t in_break;
kbutton_t in_graph;
kbutton_t in_ducktap;

typedef struct kblist_s
{
	struct kblist_s *next;
	kbutton_t *pkey;
	char name[32];
} kblist_t;

kblist_t *g_kbkeys = NULL;

namespace autofuncs
{
static void HandleAutojump(usercmd_t *cmd)
{
	static bool s_bJumpWasDownLastFrame = false;

	bool inWater = PM_GetWaterLevel() > 1;
	bool isWalking = PM_GetMoveType() == MOVETYPE_WALK;

	if (cl_autojump.GetBool())
	{
		bool shouldReleaseJump = (!PM_GetOnGround() && !inWater && isWalking);

		if (s_bJumpWasDownLastFrame && PM_GetOnGround() && !inWater && isWalking)
			shouldReleaseJump = true;

		if (shouldReleaseJump)
			cmd->buttons &= ~IN_JUMP;
	}

	s_bJumpWasDownLastFrame = ((cmd->buttons & IN_JUMP) != 0);
}

static void HandleDucktap(usercmd_t *cmd)
{
	static bool s_bDuckWasDownLastFrame = false;

	bool inWater = PM_GetWaterLevel() > 1;
	bool isWalking = PM_GetMoveType() == MOVETYPE_WALK;
	bool duckIsPressed = in_duck.state & 1;

	bool shouldReleaseDuck = (!PM_GetOnGround() && !inWater && isWalking && !duckIsPressed);

	if (s_bDuckWasDownLastFrame && PM_GetOnGround() && !inWater && isWalking)
		shouldReleaseDuck = true;

	if (shouldReleaseDuck)
	{
		cmd->buttons &= ~IN_DUCK;
		in_duck.state &= 0;
	}

	s_bDuckWasDownLastFrame = ((cmd->buttons & IN_DUCK) != 0);
}
}

int KB_ConvertString(char *in, char **ppout)
{
	char sz[4096];
	char binding[64];
	char *p;
	char *pOut;
	char *pEnd;
	const char *pBinding;

	if (!ppout)
		return 0;

	*ppout = NULL;
	p = in;
	pOut = sz;
	while (*p)
	{
		if (*p == '+')
		{
			pEnd = binding;
			while (*p && (isalnum(*p) || (pEnd == binding)) && ((pEnd - binding) < 63))
			{
				*pEnd++ = *p++;
			}

			*pEnd = '\0';

			pBinding = NULL;
			if (strlen(binding + 1) > 0)
			{
				pBinding = gEngfuncs.Key_LookupBinding(binding + 1);
			}

			if (pBinding)
			{
				*pOut++ = '[';
				pEnd = (char *)pBinding;
			}
			else
			{
				pEnd = binding;
			}

			while (*pEnd)
			{
				*pOut++ = *pEnd++;
			}

			if (pBinding)
			{
				*pOut++ = ']';
			}
		}
		else
		{
			*pOut++ = *p++;
		}
	}

	*pOut = '\0';

	int len = strlen(sz);
	pOut = (char *)malloc(len + 1);
	memcpy(pOut, sz, len + 1);
	*ppout = pOut;

	return 1;
}

struct kbutton_s CL_DLLEXPORT *KB_Find(const char *name)
{
	kblist_t *p;
	p = g_kbkeys;
	while (p)
	{
		if (!_stricmp(name, p->name))
			return p->pkey;

		p = p->next;
	}
	return NULL;
}

void KB_Add(const char *name, kbutton_t *pkb)
{
	kblist_t *p;
	kbutton_t *kb;

	kb = KB_Find(name);

	if (kb)
		return;

	p = (kblist_t *)malloc(sizeof(kblist_t));
	memset(p, 0, sizeof(*p));

	V_strcpy_safe(p->name, name);
	p->pkey = pkb;

	p->next = g_kbkeys;
	g_kbkeys = p;
}

void KB_Init(void)
{
	g_kbkeys = NULL;

	KB_Add("in_graph", &in_graph);
	KB_Add("in_mlook", &in_mlook);
	KB_Add("in_jlook", &in_jlook);
}

void KB_Shutdown(void)
{
	kblist_t *p, *n;
	p = g_kbkeys;
	while (p)
	{
		n = p->next;
		free(p);
		p = n;
	}
	g_kbkeys = NULL;
}

void KeyDown(kbutton_t *b)
{
	int k;
	char *c;

	c = gEngfuncs.Cmd_Argv(1);
	if (c[0])
		k = atoi(c);
	else
		k = -1;

	if (k == b->down[0] || k == b->down[1])
		return;

	if (!b->down[0])
		b->down[0] = k;
	else if (!b->down[1])
		b->down[1] = k;
	else
	{
		gEngfuncs.Con_DPrintf("Three keys down for a button '%c' '%c' '%c'!\n", b->down[0], b->down[1], c);
		return;
	}

	if (b->state & 1)
		return;
	b->state |= 1 + 2;
}

void KeyUp(kbutton_t *b)
{
	int k;
	char *c;

	c = gEngfuncs.Cmd_Argv(1);
	if (c[0])
		k = atoi(c);
	else
	{
		b->down[0] = b->down[1] = 0;
		b->state = 4;
		return;
	}

	if (b->down[0] == k)
		b->down[0] = 0;
	else if (b->down[1] == k)
		b->down[1] = 0;
	else
		return;
	if (b->down[0] || b->down[1])
	{
		return;
	}

	if (!(b->state & 1))
		return;

	b->state &= ~1;
	b->state |= 4;
}

int CL_DLLEXPORT HUD_Key_Event(int down, int keynum, const char *pszCurrentBinding)
{
	if (g_pViewport && !g_pViewport->KeyInput(down, keynum, pszCurrentBinding))
		return 0;

	if (down && CHudMenu::Get()->OnKeyPressed(keynum))
		return 0;

	return 1;
}

void IN_BreakDown(void) { KeyDown(&in_break); };
void IN_BreakUp(void) { KeyUp(&in_break); };
void IN_KLookDown(void) { KeyDown(&in_klook); }
void IN_KLookUp(void) { KeyUp(&in_klook); }
void IN_JLookDown(void) { KeyDown(&in_jlook); }
void IN_JLookUp(void) { KeyUp(&in_jlook); }
void IN_MLookDown(void) { KeyDown(&in_mlook); }
void IN_UpDown(void) { KeyDown(&in_up); }
void IN_UpUp(void) { KeyUp(&in_up); }
void IN_DownDown(void) { KeyDown(&in_down); }
void IN_DownUp(void) { KeyUp(&in_down); }
void IN_LeftDown(void) { KeyDown(&in_left); }
void IN_LeftUp(void) { KeyUp(&in_left); }
void IN_RightDown(void) { KeyDown(&in_right); }
void IN_RightUp(void) { KeyUp(&in_right); }
void IN_DucktapUp(void) { KeyUp(&in_ducktap); }
void IN_DucktapDown(void) { KeyDown(&in_ducktap); }

void IN_ForwardDown(void)
{
	KeyDown(&in_forward);
	CHudSpectator::Get()->HandleButtonsDown(IN_FORWARD);
}

void IN_ForwardUp(void)
{
	KeyUp(&in_forward);
	CHudSpectator::Get()->HandleButtonsUp(IN_FORWARD);
}

void IN_BackDown(void)
{
	KeyDown(&in_back);
	CHudSpectator::Get()->HandleButtonsDown(IN_BACK);
}

void IN_BackUp(void)
{
	KeyUp(&in_back);
	CHudSpectator::Get()->HandleButtonsUp(IN_BACK);
}
void IN_LookupDown(void) { KeyDown(&in_lookup); }
void IN_LookupUp(void) { KeyUp(&in_lookup); }
void IN_LookdownDown(void) { KeyDown(&in_lookdown); }
void IN_LookdownUp(void) { KeyUp(&in_lookdown); }
void IN_MoveleftDown(void)
{
	KeyDown(&in_moveleft);
	CHudSpectator::Get()->HandleButtonsDown(IN_MOVELEFT);
}

void IN_MoveleftUp(void)
{
	KeyUp(&in_moveleft);
	CHudSpectator::Get()->HandleButtonsUp(IN_MOVELEFT);
}

void IN_MoverightDown(void)
{
	KeyDown(&in_moveright);
	CHudSpectator::Get()->HandleButtonsDown(IN_MOVERIGHT);
}

void IN_MoverightUp(void)
{
	KeyUp(&in_moveright);
	CHudSpectator::Get()->HandleButtonsUp(IN_MOVERIGHT);
}
void IN_SpeedDown(void) { KeyDown(&in_speed); }
void IN_SpeedUp(void) { KeyUp(&in_speed); }
void IN_StrafeDown(void) { KeyDown(&in_strafe); }
void IN_StrafeUp(void) { KeyUp(&in_strafe); }

extern void __CmdFunc_InputPlayerSpecial(void);

void IN_Attack2Down(void)
{
	KeyDown(&in_attack2);

#ifdef _TFC
	__CmdFunc_InputPlayerSpecial();
#endif

	CHudSpectator::Get()->HandleButtonsDown(IN_ATTACK2);
}

void IN_Attack2Up(void) { KeyUp(&in_attack2); }
void IN_UseDown(void)
{
	KeyDown(&in_use);
	CHudSpectator::Get()->HandleButtonsDown(IN_USE);
}
void IN_UseUp(void) { KeyUp(&in_use); }
void IN_JumpDown(void)
{
	KeyDown(&in_jump);
	CHudSpectator::Get()->HandleButtonsDown(IN_JUMP);
}
void IN_JumpUp(void) { KeyUp(&in_jump); }
void IN_LongJumpDown(void) { KeyDown(&in_longjump); }
void IN_LongJumpUp(void) { KeyUp(&in_longjump); }
void IN_DuckDown(void)
{
	KeyDown(&in_duck);
	CHudSpectator::Get()->HandleButtonsDown(IN_DUCK);
}
void IN_DuckUp(void) { KeyUp(&in_duck); }
void IN_ReloadDown(void) { KeyDown(&in_reload); }
void IN_ReloadUp(void) { KeyUp(&in_reload); }
void IN_Alt1Down(void) { KeyDown(&in_alt1); }
void IN_Alt1Up(void) { KeyUp(&in_alt1); }
void IN_GraphDown(void) { KeyDown(&in_graph); }
void IN_GraphUp(void) { KeyUp(&in_graph); }

void IN_AttackDown(void)
{
	KeyDown(&in_attack);
	CHudSpectator::Get()->HandleButtonsDown(IN_ATTACK);
}

void IN_AttackUp(void)
{
	KeyUp(&in_attack);
	in_cancel = 0;
}

void IN_Cancel(void)
{
	in_cancel = 1;
}

void IN_Impulse(void)
{
	in_impulse = atoi(gEngfuncs.Cmd_Argv(1));
}

void IN_ScoreDown(void)
{
	KeyDown(&in_score);
	if (g_pViewport)
	{
		g_pViewport->ShowScoreBoard();
	}
}

void IN_ScoreUp(void)
{
	KeyUp(&in_score);
	if (g_pViewport)
	{
		g_pViewport->HideScoreBoard();
	}
}

void IN_MLookUp(void)
{
	KeyUp(&in_mlook);
	if (!(in_mlook.state & 1) && lookspring->value)
	{
		V_StartPitchDrift();
	}
}

float CL_KeyState(kbutton_t *key)
{
	float val = 0.0;
	int impulsedown, impulseup, down;

	impulsedown = key->state & 2;
	impulseup = key->state & 4;
	down = key->state & 1;

	if (impulsedown && !impulseup)
	{
		val = down ? 0.5 : 0.0;
	}

	if (impulseup && !impulsedown)
	{
		val = down ? 0.0 : 0.0;
	}

	if (!impulsedown && !impulseup)
	{
		val = down ? 1.0 : 0.0;
	}

	if (impulsedown && impulseup)
	{
		if (down)
		{
			val = 0.75;
		}
		else
		{
			val = 0.25;
		}
	}

	key->state &= 1;
	return val;
}

void CL_AdjustAngles(float frametime, float *viewangles)
{
	float speed;
	float up, down;

	if (in_speed.state & 1)
	{
		speed = frametime * cl_anglespeedkey->value;
	}
	else
	{
		speed = frametime;
	}

	if (!(in_strafe.state & 1))
	{
		viewangles[YAW] -= speed * cl_yawspeed->value * CL_KeyState(&in_right);
		viewangles[YAW] += speed * cl_yawspeed->value * CL_KeyState(&in_left);
		viewangles[YAW] = anglemod(viewangles[YAW]);
	}
	if (in_klook.state & 1)
	{
		V_StopPitchDrift();
		viewangles[PITCH] -= speed * cl_pitchspeed->value * CL_KeyState(&in_forward);
		viewangles[PITCH] += speed * cl_pitchspeed->value * CL_KeyState(&in_back);
	}

	up = CL_KeyState(&in_lookup);
	down = CL_KeyState(&in_lookdown);

	viewangles[PITCH] -= speed * cl_pitchspeed->value * up;
	viewangles[PITCH] += speed * cl_pitchspeed->value * down;

	if (up || down)
		V_StopPitchDrift();

	if (viewangles[PITCH] > cl_pitchdown->value)
		viewangles[PITCH] = cl_pitchdown->value;
	if (viewangles[PITCH] < -cl_pitchup->value)
		viewangles[PITCH] = -cl_pitchup->value;

	if (viewangles[ROLL] > 50)
		viewangles[ROLL] = 50;
	if (viewangles[ROLL] < -50)
		viewangles[ROLL] = -50;
}

// أرقام أسلحة Half-Life القياسية
#define HLW_CROSSBOW 6
#define HLW_SHOTGUN  7
#define HLW_GAUSS    9
#define HLW_EGON     10


static int GetCurrentWeaponId()
{
	CHudAmmo *pAmmo = CHudAmmo::Get();
	if (!pAmmo || !pAmmo->GetWeapon())
		return 0;

	return pAmmo->GetWeapon()->iId;
}
static float GetWeaponRadius(int weaponId, bool isCrossbowQuick)
{
	switch (weaponId)
	{
	case HLW_GAUSS:
		return cl_radius_gauss.GetFloat();
	case HLW_SHOTGUN:
		return cl_radius_shotgun.GetFloat();
	case HLW_EGON:
		return cl_radius_egon.GetFloat();
	case HLW_CROSSBOW:
		return isCrossbowQuick ? cl_radius_crossbow_quick.GetFloat() : cl_radius_crossbow.GetFloat();
	default:
		return cl_magnet_radius.GetFloat();
	}
}
static bool IsAimAllowedForWeapon(int weaponId, bool isAttack1, bool isAttack2, bool releasedAttack2, bool crossbowGraceActive)
{
	if (crossbowGraceActive)
		return true;

	switch (weaponId)
	{
	case HLW_GAUSS:
		return isAttack2 || releasedAttack2;
	case HLW_CROSSBOW:
		return isAttack1;
	case HLW_SHOTGUN:
		return isAttack1 || isAttack2;
	case HLW_EGON:
		return isAttack1;
	default:
		return false;
	}
}

static bool IsExplosiveOrMeleeWeapon()
{
	return false;
}

bool IsBotPracticeServer()
{
	return true;
}

static float AngleDelta(float to, float from)
{
	float d = fmodf(to - from, 360.0f);
	if (d > 180.0f)
		d -= 360.0f;
	if (d < -180.0f)
		d += 360.0f;
	return d;
}

static void CalcTargetAngles(Vector src, Vector dst, Vector &angles)
{
	Vector delta = dst - src;
	float hyp = sqrtf(delta[0] * delta[0] + delta[1] * delta[1]);
	angles[0] = -atan2f(delta[2], hyp) * (180.0f / 3.14159265f);
	angles[1] = atan2f(delta[1], delta[0]) * (180.0f / 3.14159265f);
	angles[2] = 0.0f;
}

// الوضع 1 (والجزء الصامت من الوضع 3)
static bool GetMagnetTargetAngles(Vector inAngles, Vector &outAimAngles, float radius)
{
	if (radius <= 0.0f)
		return false;

	cl_entity_t *pLocal = gEngfuncs.GetLocalPlayer();
	if (!pLocal)
		return false;

	Vector eyePos = pLocal->origin;
	Vector viewOfs;
	gEngfuncs.pEventAPI->EV_LocalPlayerViewheight(viewOfs);
	eyePos = eyePos + viewOfs;

	Vector forward, right, up;
	gEngfuncs.pfnAngleVectors(inAngles, forward, right, up);

	float bestDist = radius;
	bool found = false;

	for (int i = 1; i <= gEngfuncs.GetMaxClients(); i++)
	{
		if (i == pLocal->index)
			continue;

		cl_entity_t *ent = gEngfuncs.GetEntityByIndex(i);
		if (!ent || !ent->player)
			continue;

		if (abs(pLocal->curstate.messagenum - ent->curstate.messagenum) > 30)
			continue;
		if (ent->curstate.movetype == MOVETYPE_NONE || ent->curstate.movetype == MOVETYPE_NOCLIP)
			continue;
		if (pLocal->curstate.team != 0 && ent->curstate.team == pLocal->curstate.team)
			continue;

		// استخدام curstate.origin أولاً لمطابقة موقع السيرفر وتقليل اختلاف مكان الدم
		Vector entOrigin = ent->curstate.origin;
		if (entOrigin.Length() < 1.0f)
			entOrigin = ent->origin;
		if (entOrigin.Length() < 1.0f)
			continue;

		// نقاط منتصف الجسم والصدر (أقرب لمركز Hitbox الحقيقي)
		Vector bodyPoints[2];
		bodyPoints[0] = entOrigin + Vector(0, 0, 12.0f);
		bodyPoints[1] = entOrigin + Vector(0, 0, 20.0f);

		for (int p = 0; p < 2; p++)
		{
			Vector toTarget = bodyPoints[p] - eyePos;
			float distAlongRay = DotProduct(toTarget, forward);

			if (distAlongRay <= 35.0f || distAlongRay > 4096.0f)
				continue;

			Vector closestPointOnRay = eyePos + forward * distAlongRay;
			float perpDistance = (bodyPoints[p] - closestPointOnRay).Length();

			if (perpDistance < bestDist)
			{
				pmtrace_t tr;
				gEngfuncs.pEventAPI->EV_SetTraceHull(2);
				gEngfuncs.pEventAPI->EV_PlayerTrace(eyePos, bodyPoints[p], PM_WORLD_ONLY | PM_GLASS_IGNORE, -1, &tr);
				if (tr.fraction < 0.95f)
					continue;

				bestDist = perpDistance;
				CalcTargetAngles(eyePos, bodyPoints[p], outAimAngles);
				found = true;
			}
		}
	}

	return found;
}

// الوضع 2 (والجزء الناعم من الوضع 3)
static void ApplyPracticeAim(float frametime, Vector &viewangles, float radius)
{
	static Vector lastAngles;
	const float mousePitch = AngleDelta(viewangles[PITCH], lastAngles[PITCH]);
	const float mouseYaw = AngleDelta(viewangles[YAW], lastAngles[YAW]);
	VectorCopy(viewangles, lastAngles);

	if (radius <= 0.0f || frametime <= 0.0f)
		return;

	cl_entity_t *pLocal = gEngfuncs.GetLocalPlayer();
	if (!pLocal)
		return;

	Vector viewOfs, forward, right, up;
	gEngfuncs.pEventAPI->EV_LocalPlayerViewheight(viewOfs);
	Vector eyePos = pLocal->origin + viewOfs;
	gEngfuncs.pfnAngleVectors(viewangles, forward, right, up);

	float bestDist = radius;
	float pitchDiff = 0.0f, yawDiff = 0.0f;
	bool found = false;

	for (int i = 1; i <= gEngfuncs.GetMaxClients(); i++)
	{
		cl_entity_t *ent = gEngfuncs.GetEntityByIndex(i);
		if (!ent || i == pLocal->index || !ent->player)
			continue;
		if (abs(pLocal->curstate.messagenum - ent->curstate.messagenum) > 30)
			continue;
		if (pLocal->curstate.team != 0 && ent->curstate.team == pLocal->curstate.team)
			continue;

		Vector entOrigin = ent->curstate.origin;
		if (entOrigin.Length() < 1.0f)
			entOrigin = ent->origin;
		if (entOrigin.Length() < 1.0f)
			continue;

		Vector target = entOrigin + Vector(0, 0, 14.0f);
		Vector toTarget = target - eyePos;
		const float along = DotProduct(toTarget, forward);
		if (along <= 35.0f || along > 4096.0f)
			continue;

		const float dist = (toTarget - forward * along).Length();
		if (dist >= bestDist)
			continue;

		Vector angles;
		CalcTargetAngles(eyePos, target, angles);
		const float dp = AngleDelta(angles[PITCH], viewangles[PITCH]);
		const float dy = AngleDelta(angles[YAW], viewangles[YAW]);
		if (sqrtf(dp * dp + dy * dy) > 25.0f)
			continue;

		pmtrace_t tr;
		gEngfuncs.pEventAPI->EV_SetTraceHull(2);
		gEngfuncs.pEventAPI->EV_PlayerTrace(eyePos, target, PM_WORLD_ONLY | PM_GLASS_IGNORE, -1, &tr);
		if (tr.fraction < 0.95f)
			continue;

		bestDist = dist;
		pitchDiff = dp;
		yawDiff = dy;
		found = true;
	}

	if (!found)
		return;

	float pull = 1.0f - bestDist / radius;
	if (mousePitch * pitchDiff + mouseYaw * yawDiff < 0.0f)
		pull *= 0.2f;

	const float blend = (1.0f - expf(-std::max(cl_magnet_speed.GetFloat(), 0.0f) * frametime)) * pull;
	float stepPitch = pitchDiff * blend;
	float stepYaw = yawDiff * blend;

	const float step = sqrtf(stepPitch * stepPitch + stepYaw * stepYaw);
	const float maxStep = std::max(cl_magnet_maxturn.GetFloat(), 0.0f) * frametime;
	if (step > maxStep)
	{
		stepPitch *= maxStep / step;
		stepYaw *= maxStep / step;
	}

	viewangles[PITCH] += stepPitch;
	viewangles[YAW] += stepYaw;
	gEngfuncs.SetViewAngles((float *)viewangles);
	VectorCopy(viewangles, lastAngles);
}

void CL_DLLEXPORT CL_CreateMove(float frametime, struct usercmd_s *cmd, int active)
{
	float spd;
	Vector viewangles;
	static Vector oldangles;

	if (active)
	{
		gEngfuncs.GetViewAngles((float *)viewangles);

		CL_AdjustAngles(frametime, viewangles);

		memset(cmd, 0, sizeof(*cmd));

		gEngfuncs.SetViewAngles((float *)viewangles);

		if (in_strafe.state & 1)
		{
			cmd->sidemove += cl_sidespeed->value * CL_KeyState(&in_right);
			cmd->sidemove -= cl_sidespeed->value * CL_KeyState(&in_left);
		}

		cmd->sidemove += cl_sidespeed->value * CL_KeyState(&in_moveright);
		cmd->sidemove -= cl_sidespeed->value * CL_KeyState(&in_moveleft);

		cmd->upmove += cl_upspeed->value * std::max(CL_KeyState(&in_up), PM_GetWaterLevel() >= 2 ? max(CL_KeyState(&in_jump), CL_KeyState(&in_longjump)) : 0);
		cmd->upmove -= cl_upspeed->value * CL_KeyState(&in_down);

		if (!(in_klook.state & 1))
		{
			cmd->forwardmove += cl_forwardspeed->value * CL_KeyState(&in_forward);
			cmd->forwardmove -= cl_backspeed->value * CL_KeyState(&in_back);
		}

		if (in_speed.state & 1)
		{
			cmd->forwardmove *= cl_movespeedkey->value;
			cmd->sidemove *= cl_movespeedkey->value;
			cmd->upmove *= cl_movespeedkey->value;
		}

		spd = gEngfuncs.GetClientMaxspeed();
		if (spd != 0.0)
		{
			float fmov = sqrt((cmd->forwardmove * cmd->forwardmove) + (cmd->sidemove * cmd->sidemove) + (cmd->upmove * cmd->upmove));

			if (fmov > spd)
			{
				float fratio = spd / fmov;
				cmd->forwardmove *= fratio;
				cmd->sidemove *= fratio;
				cmd->upmove *= fratio;
			}
		}

		IN_Move(frametime, cmd);
	}

	cmd->impulse = in_impulse;
	in_impulse = 0;

	cmd->weaponselect = g_weaponselect;
	g_weaponselect = 0;

	cmd->buttons = CL_ButtonBits(1);

	if (cl_autojump_priority.GetBool())
		autofuncs::HandleAutojump(cmd);

	if (in_ducktap.state & 1)
	{
		cmd->buttons |= IN_DUCK;
		autofuncs::HandleDucktap(cmd);
	}
	else if (!cl_autojump_priority.GetBool())
	{
		autofuncs::HandleAutojump(cmd);
	}

	if (in_joystick->value)
	{
		if (cmd->forwardmove > 0)
		{
			cmd->buttons |= IN_FORWARD;
		}
		else if (cmd->forwardmove < 0)
		{
			cmd->buttons |= IN_BACK;
		}
	}

	gEngfuncs.GetViewAngles((float *)viewangles);

	if (g_iAlive)
	{
		float curTime = gEngfuncs.GetClientTime();

		static bool wasAttack2Down = false;
		static float lastAttack2Time = -10.0f;
		static float crossbowGraceUntil = -10.0f;

		bool isAttack1 = (cmd->buttons & IN_ATTACK) != 0;
		bool isAttack2Down = (cmd->buttons & IN_ATTACK2) != 0;
		bool releasedAttack2 = (wasAttack2Down && !isAttack2Down);
		wasAttack2Down = isAttack2Down;

		int mode = cl_aim_mode.GetInt();
		int weaponId = GetCurrentWeaponId();

		// تسجيل لحظة الضغط على الزوم (attack2) للتمييز بين الضرب السريع والعادي للـ Crossbow
		if (weaponId == HLW_CROSSBOW && isAttack2Down)
			lastAttack2Time = curTime;

		bool isCrossbowQuick = (weaponId == HLW_CROSSBOW) && ((curTime - lastAttack2Time) <= 0.35f);

		// حفظ مهلة قصيرة (0.12 ثانية) بعد إطلاق الـ Crossbow لمزامنة التبديل السريع للسلاح
		if (weaponId == HLW_CROSSBOW && isAttack1)
			crossbowGraceUntil = curTime + 0.12f;

		bool crossbowGraceActive = (curTime <= crossbowGraceUntil);
		bool allowAim = IsAimAllowedForWeapon(weaponId, isAttack1, isAttack2Down, releasedAttack2, crossbowGraceActive);
		float activeRadius = GetWeaponRadius(weaponId, isCrossbowQuick);

		// تشغيل الجزء الناعم (الوضع 2 أو الوضع 3)
		if (active && (mode == 2 || mode == 3) && allowAim)
			ApplyPracticeAim(frametime, viewangles, activeRadius);

		VectorCopy(viewangles, cmd->viewangles);
		VectorCopy(viewangles, oldangles);

		if (allowAim)
		{
			// تشغيل الجزء الصامت (الوضع 1 أو الوضع 3)
			if (mode == 1 || mode == 3)
			{
				Vector targetAngles;
				if (GetMagnetTargetAngles(viewangles, targetAngles, activeRadius))
				{
					VectorCopy(targetAngles, cmd->viewangles);
				}
			}

			if (cl_norecoil.GetBool())
			{
				extern Vector g_vecSilentPunchAngle;
				cmd->viewangles[0] -= g_vecSilentPunchAngle[0] * 2.0f;
				cmd->viewangles[1] -= g_vecSilentPunchAngle[1] * 2.0f;
				cmd->viewangles[2] -= g_vecSilentPunchAngle[2] * 2.0f;
			}
		}
	}
	else
	{
		VectorCopy(oldangles, cmd->viewangles);
	}
}

int CL_IsDead(void)
{
	return (CHudHealth::Get()->m_iHealth <= 0) ? 1 : 0;
}

int CL_ButtonBits(int bResetState)
{
	int bits = 0;

	if (in_attack.state & 3)
	{
		bits |= IN_ATTACK;
	}

	if (in_duck.state & 3)
	{
		bits |= IN_DUCK;
	}

	if (in_jump.state & 3)
	{
		if (cl_jumptype->value == 0.0 || g_iUser1 || cl_autojump.GetBool())
		{
			bits |= IN_JUMP;
		}
		else
		{
			if (PM_GetOnGround())
			{
				if (!g_bDecentJumped)
				{
					bits |= IN_JUMP;
				}
				if (bResetState)
				{
					g_bDecentJumped = true;
				}
			}
			else
			{
				if (PM_GetWaterLevel() == 2)
				{
					bits |= IN_JUMP;
				}
			}
		}
	}
	else
	{
		g_bDecentJumped = false;
	}

	if (in_longjump.state & 3)
	{
		if (PM_GetOnGround() && !g_bLongJumped)
		{
			bits |= IN_DUCK | IN_JUMP;
			if (bResetState)
			{
				g_bLongJumped = true;
			}
		}
		else if (!PM_GetOnGround())
		{
			bits |= IN_DUCK;
			g_bLongJumped = true;
		}
		else
		{
			if (PM_GetWaterLevel() == 2)
			{
				bits |= IN_JUMP;
			}
			else if (PM_GetWaterLevel() < 2)
			{
				bits |= IN_DUCK;
			}
		}
	}
	else
	{
		if (bResetState)
		{
			g_bLongJumped = false;
		}
	}

	if (in_forward.state & 3)
	{
		bits |= IN_FORWARD;
	}

	if (in_back.state & 3)
	{
		bits |= IN_BACK;
	}

	if (in_use.state & 3)
	{
		bits |= IN_USE;
	}

	if (in_cancel)
	{
		bits |= IN_CANCEL;
	}

	if (in_left.state & 3)
	{
		bits |= IN_LEFT;
	}

	if (in_right.state & 3)
	{
		bits |= IN_RIGHT;
	}

	if (in_moveleft.state & 3)
	{
		bits |= IN_MOVELEFT;
	}

	if (in_moveright.state & 3)
	{
		bits |= IN_MOVERIGHT;
	}

	if (in_attack2.state & 3)
	{
		bits |= IN_ATTACK2;
	}

	if (in_reload.state & 3)
	{
		bits |= IN_RELOAD;
	}

	if (in_alt1.state & 3)
	{
		bits |= IN_ALT1;
	}

	if (in_score.state & 3)
	{
		bits |= IN_SCORE;
	}

	if (CL_IsDead() || gHUD.m_iIntermission)
	{
		bits |= IN_SCORE;
	}

	if (bResetState)
	{
		in_attack.state &= ~2;
		in_duck.state &= ~2;
		in_jump.state &= ~2;
		in_longjump.state &= ~2;
		in_forward.state &= ~2;
		in_back.state &= ~2;
		in_use.state &= ~2;
		in_left.state &= ~2;
		in_right.state &= ~2;
		in_moveleft.state &= ~2;
		in_moveright.state &= ~2;
		in_attack2.state &= ~2;
		in_reload.state &= ~2;
		in_alt1.state &= ~2;
		in_score.state &= ~2;
		in_ducktap.state &= ~2;
	}

	return bits;
}

void CL_ResetButtonBits(int bits)
{
	int bitsNew = CL_ButtonBits(0) ^ bits;

	if (bitsNew & IN_ATTACK)
	{
		if (bits & IN_ATTACK)
		{
			KeyDown(&in_attack);
		}
		else
		{
			in_attack.state &= ~7;
		}
	}
}

void InitInput(void)
{
	gEngfuncs.pfnAddCommand("+moveup", IN_UpDown);
	gEngfuncs.pfnAddCommand("-moveup", IN_UpUp);
	gEngfuncs.pfnAddCommand("+movedown", IN_DownDown);
	gEngfuncs.pfnAddCommand("-movedown", IN_DownUp);
	gEngfuncs.pfnAddCommand("+left", IN_LeftDown);
	gEngfuncs.pfnAddCommand("-left", IN_LeftUp);
	gEngfuncs.pfnAddCommand("+right", IN_RightDown);
	gEngfuncs.pfnAddCommand("-right", IN_RightUp);
	gEngfuncs.pfnAddCommand("+forward", IN_ForwardDown);
	gEngfuncs.pfnAddCommand("-forward", IN_ForwardUp);
	gEngfuncs.pfnAddCommand("+back", IN_BackDown);
	gEngfuncs.pfnAddCommand("-back", IN_BackUp);
	gEngfuncs.pfnAddCommand("+lookup", IN_LookupDown);
	gEngfuncs.pfnAddCommand("-lookup", IN_LookupUp);
	gEngfuncs.pfnAddCommand("+lookdown", IN_LookdownDown);
	gEngfuncs.pfnAddCommand("-lookdown", IN_LookdownUp);
	gEngfuncs.pfnAddCommand("+strafe", IN_StrafeDown);
	gEngfuncs.pfnAddCommand("-strafe", IN_StrafeUp);
	gEngfuncs.pfnAddCommand("+moveleft", IN_MoveleftDown);
	gEngfuncs.pfnAddCommand("-moveleft", IN_MoveleftUp);
	gEngfuncs.pfnAddCommand("+moveright", IN_MoverightDown);
	gEngfuncs.pfnAddCommand("-moveright", IN_MoverightUp);
	gEngfuncs.pfnAddCommand("+speed", IN_SpeedDown);
	gEngfuncs.pfnAddCommand("-speed", IN_SpeedUp);
	gEngfuncs.pfnAddCommand("+attack", IN_AttackDown);
	gEngfuncs.pfnAddCommand("-attack", IN_AttackUp);
	gEngfuncs.pfnAddCommand("+attack2", IN_Attack2Down);
	gEngfuncs.pfnAddCommand("-attack2", IN_Attack2Up);
	gEngfuncs.pfnAddCommand("+use", IN_UseDown);
	gEngfuncs.pfnAddCommand("-use", IN_UseUp);
	gEngfuncs.pfnAddCommand("+jump", IN_JumpDown);
	gEngfuncs.pfnAddCommand("-jump", IN_JumpUp);
	gEngfuncs.pfnAddCommand("+ljump", IN_LongJumpDown);
	gEngfuncs.pfnAddCommand("-ljump", IN_LongJumpUp);
	gEngfuncs.pfnAddCommand("impulse", IN_Impulse);
	gEngfuncs.pfnAddCommand("+klook", IN_KLookDown);
	gEngfuncs.pfnAddCommand("-klook", IN_KLookUp);
	gEngfuncs.pfnAddCommand("+mlook", IN_MLookDown);
	gEngfuncs.pfnAddCommand("-mlook", IN_MLookUp);
	gEngfuncs.pfnAddCommand("+jlook", IN_JLookDown);
	gEngfuncs.pfnAddCommand("-jlook", IN_JLookUp);
	gEngfuncs.pfnAddCommand("+duck", IN_DuckDown);
	gEngfuncs.pfnAddCommand("-duck", IN_DuckUp);
	gEngfuncs.pfnAddCommand("+reload", IN_ReloadDown);
	gEngfuncs.pfnAddCommand("-reload", IN_ReloadUp);
	gEngfuncs.pfnAddCommand("+alt1", IN_Alt1Down);
	gEngfuncs.pfnAddCommand("-alt1", IN_Alt1Up);
	gEngfuncs.pfnAddCommand("+score", IN_ScoreDown);
	gEngfuncs.pfnAddCommand("-score", IN_ScoreUp);
	gEngfuncs.pfnAddCommand("+showscores", IN_ScoreDown);
	gEngfuncs.pfnAddCommand("-showscores", IN_ScoreUp);
	gEngfuncs.pfnAddCommand("+graph", IN_GraphDown);
	gEngfuncs.pfnAddCommand("-graph", IN_GraphUp);
	gEngfuncs.pfnAddCommand("+break", IN_BreakDown);
	gEngfuncs.pfnAddCommand("-break", IN_BreakUp);
	gEngfuncs.pfnAddCommand("+ducktap", IN_DucktapDown);
	gEngfuncs.pfnAddCommand("-ducktap", IN_DucktapUp);

	lookstrafe = gEngfuncs.pfnRegisterVariable("lookstrafe", "0", FCVAR_ARCHIVE);
	lookspring = gEngfuncs.pfnRegisterVariable("lookspring", "0", FCVAR_ARCHIVE);
	cl_anglespeedkey = gEngfuncs.pfnRegisterVariable("cl_anglespeedkey", "0.67", 0);
	cl_yawspeed = gEngfuncs.pfnRegisterVariable("cl_yawspeed", "210", 0);
	cl_pitchspeed = gEngfuncs.pfnRegisterVariable("cl_pitchspeed", "225", 0);
	cl_upspeed = gEngfuncs.pfnRegisterVariable("cl_upspeed", "320", 0);
	cl_forwardspeed = gEngfuncs.pfnRegisterVariable("cl_forwardspeed", "400", FCVAR_ARCHIVE);
	cl_backspeed = gEngfuncs.pfnRegisterVariable("cl_backspeed", "400", FCVAR_ARCHIVE);
	cl_sidespeed = gEngfuncs.pfnRegisterVariable("cl_sidespeed", "400", 0);
	cl_movespeedkey = gEngfuncs.pfnRegisterVariable("cl_movespeedkey", "0.3", 0);
	cl_pitchup = gEngfuncs.pfnRegisterVariable("cl_pitchup", "89", 0);
	cl_pitchdown = gEngfuncs.pfnRegisterVariable("cl_pitchdown", "89", 0);

	cl_vsmoothing = gEngfuncs.pfnRegisterVariable("cl_vsmoothing", "0.05", FCVAR_ARCHIVE);
	cl_jumptype = gEngfuncs.pfnRegisterVariable("cl_jumptype", "1", FCVAR_ARCHIVE);

	m_pitch = gEngfuncs.pfnRegisterVariable("m_pitch", "0.022", FCVAR_ARCHIVE);
	m_yaw = gEngfuncs.pfnRegisterVariable("m_yaw", "0.022", FCVAR_ARCHIVE);
	m_forward = gEngfuncs.pfnRegisterVariable("m_forward", "1", FCVAR_ARCHIVE);
	m_side = gEngfuncs.pfnRegisterVariable("m_side", "0.8", FCVAR_ARCHIVE);

	CAM_Init();
	IN_Init();
	KB_Init();
	V_Init();
}

void ShutdownInput(void)
{
	IN_Shutdown();
	KB_Shutdown();
}
