#pragma once

struct LatteReg_t
{
	union
	{
		float f[4];
		uint32 u32[4];
		sint32 s32[4];
	};
};

void LatteSoftware_setupVertexShader(struct LatteFetchShader* fetchShader, void* shaderPtr, sint32 size);
void LatteSoftware_executeVertex(sint32 index);

LatteReg_t& LatteSoftware_getPositionExport();