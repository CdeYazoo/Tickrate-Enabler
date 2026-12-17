#include <cstdlib>
#include <cstdio>
#include <cstring>
#include "memutils.h"
#include "limitspatch.h"
#include "patchexceptions.h"

// The patched instruction embeds a raw 32-bit pointer.
static_assert(sizeof(void *) == 4, "limitspatch only supports 32-bit x86 (absolute-address patching)");

// Replaces the step read in SetPerformanceSettings. The patched instruction embeds this variable's address.
static double g_LimitStep = 0.015;

// cvtsd2ss xmm0, qword ptr [ebx+0xb0]   reads the step from the environment
static const BYTE kOriginal[8] = { 0xF2, 0x0F, 0x5A, 0x83, 0xB0, 0x00, 0x00, 0x00 };
// cvtsd2ss xmm0, qword ptr [abs32]      same length and register; the 4 address bytes follow
static const BYTE kReplacementHead[4] = { 0xF2, 0x0F, 0x5A, 0x05 };
// The code around the read must still compute PSI * maxAngularVelocity * (pi/180) and store it in limits[+0x10]:
//   -5:  mulss xmm1,[eax+0xc]    pi/180 (already in xmm1) * maxAngularVelocity
//   +8:  mulss xmm0,xmm1
//   +20: movss [edx+0x10],xmm0
static const BYTE kExpectedBefore[5] = { 0xF3, 0x0F, 0x59, 0x48, 0x0C };
static const BYTE kExpectedAfter[4] = { 0xF3, 0x0F, 0x59, 0xC1 };
static const BYTE kExpectedStore[5] = { 0xF3, 0x0F, 0x11, 0x42, 0x10 };
static const int kStoreOffset = 20;

static void HexBytes(char * out, size_t outLen, const BYTE * p, int n)
{
	size_t used = 0;
	out[0] = '\0';
	for(int i = 0; i < n && used + 4 <= outLen; i++)
		used += snprintf(out + used, outLen - used, "%s%02x", i ? " " : "", p[i]);
}

AngularLimitPatch::AngularLimitPatch(void * vphysicsAnchor, float solverStep)
	: m_pPatch(NULL)
{
#if defined (_LINUX)
	if(!vphysicsAnchor)
	{
		throw PatchException("Angular limit: couldn't find the loaded vphysics library (vphysics_srv.so).");
	}
	BYTE * pFunction = (BYTE *)g_MemUtils.SimpleResolve(vphysicsAnchor, LIN_PerfSettings_SYMBOL);
	const int funcOffset = LIN_PerfSettings_Offset;
#else
	BYTE * pFunction = NULL;
	const int funcOffset = 0;
	throw PatchException("The CPhysicsEnvironment::SetPerformanceSettings() patch has no Windows signature yet (see sigs.h).");
#endif
	DevMsg("SetPerformanceSettings at %p\n", pFunction);
	if(!pFunction)
	{
		throw PatchException("Angular limit: couldn't find CPhysicsEnvironment::SetPerformanceSettings() in vphysics.");
	}

	BYTE * pTarget = pFunction + funcOffset;
	if(memcmp(pTarget - sizeof(kExpectedBefore), kExpectedBefore, sizeof(kExpectedBefore)) != 0
		|| memcmp(pTarget, kOriginal, sizeof(kOriginal)) != 0
		|| memcmp(pTarget + sizeof(kOriginal), kExpectedAfter, sizeof(kExpectedAfter)) != 0
		|| memcmp(pTarget + kStoreOffset, kExpectedStore, sizeof(kExpectedStore)) != 0)
	{
		const int dumpLen = (int)sizeof(kExpectedBefore) + kStoreOffset + (int)sizeof(kExpectedStore);
		char found[(sizeof(kExpectedBefore) + kStoreOffset + sizeof(kExpectedStore)) * 3 + 1];
		HexBytes(found, sizeof(found), pTarget - sizeof(kExpectedBefore), dumpLen);
		throw PatchException::Format(
			"Angular limit: unexpected code at SetPerformanceSettings+0x%x (function at %p, target %p). "
			"Bytes from target-5: %s. vphysics was probably updated; re-derive LIN_PerfSettings_Offset in sigs.h.",
			funcOffset, pFunction, pTarget, found);
	}

	g_LimitStep = (double)solverStep;

	BYTE instr_buf[sizeof(kOriginal)];
	memcpy(instr_buf, kReplacementHead, sizeof(kReplacementHead));
	const double * pNewConst = &g_LimitStep;
	memcpy(instr_buf + sizeof(kReplacementHead), &pNewConst, sizeof(pNewConst));
	m_pPatch = new BasicStaticBinPatch<8>(pTarget, instr_buf);

	Msg("Tickrate_Enabler: physics angular speed cap now computed with a %.4fs step (takes effect when a level loads)\n", solverStep);
}

AngularLimitPatch::~AngularLimitPatch()
{
	delete m_pPatch;
}

void AngularLimitPatch::Patch()
{
	if(m_pPatch) m_pPatch->Patch();
}

void AngularLimitPatch::Unpatch()
{
	if(m_pPatch) m_pPatch->Unpatch();
}
