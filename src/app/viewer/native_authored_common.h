#pragma once

#include <string_view>

namespace foreverviewer {

// CPlugFileGPU::sGetStringCatToCommon's generated declarations. The remaining
// Common.VHlsl/PHlsl text is read from the user's installed Resource.pak.
inline std::string_view NativeAuthoredVertexCommonPrefix() {
    return R"hlsl(#ifdef DVersion_vs_2_0
const bool GbxV2CameraIsOrtho : register(b15);
const bool GbxV2Fog_Enable : register(b14);
const bool GbxV2Fog_UseLength : register(b13);
const bool GbxV2Fog_UseExp : register(b12);
const bool GbxV2Fog_UseRangeY : register(b11);
const float4 GbxV2Fog_DepthST_Exp : register(c255);
const float4 GbxV2Fog_MulY_Out_MinMax : register(c254);
const float4 GbxV2LightAmbient : register(c253);
#define GbxLightAmbient GbxV2LightAmbient
const float4 GbxV2LightDirRgb0 : register(c252);
#define GbxLightDirRgb0 GbxV2LightDirRgb0
const float4 GbxV2LightDirRgbDblSided0 : register(c251);
#define GbxLightDirRgbDblSided0 GbxV2LightDirRgbDblSided0
#endif
#ifndef DVersion_vs_2_0
const float4	GbxLightAmbient;
const float4	GbxLightDirRgb0;
const float4	GbxLightDirRgbDblSided0;
#endif
const float4	GbxLightDirDir0;
const float4	GbxVisualToFogTnL;
const float4	GbxPrelight_ScaleTrans;
const float4	GbxFog_VisualToHeight;
float GetFogInvIntens(float4 _PosInV, float3 _EyeInV, float4 _HPosition)
{
	float	FogInvIntens;
#ifdef DVersion_vs_2_0
	if (GbxV2Fog_Enable)
	{
		float	Depth01;
		if (GbxV2Fog_UseLength) {
			Depth01 = length((float3)_PosInV-_EyeInV);
		}
		else {
			if (GbxV2CameraIsOrtho) {Depth01 = _HPosition.z;}
			else 			{Depth01 = _HPosition.w;}
		}
		float2	DepthST = GbxV2Fog_DepthST_Exp.xy;
		Depth01 = Depth01*DepthST.x + DepthST.y;
		if (GbxV2Fog_UseExp) {
			Depth01 = pow(max(0,Depth01), GbxV2Fog_DepthST_Exp.z);
		}
		if (GbxV2Fog_UseRangeY) {
			float2	MulYMinMax = GbxV2Fog_MulY_Out_MinMax.xy;
			float HeightF = dot(_PosInV, GbxFog_VisualToHeight);
			HeightF = clamp(HeightF, MulYMinMax.x, MulYMinMax.y);
			Depth01 *= HeightF;
		}
		float2	OutMinMax = GbxV2Fog_MulY_Out_MinMax.zw;
		Depth01 = saturate(Depth01)*OutMinMax.x + OutMinMax.y;
		FogInvIntens = 1-Depth01;
	}
	else
#endif
	{
		FogInvIntens = dot(_PosInV, GbxVisualToFogTnL);
	}
	return FogInvIntens;
}
)hlsl";
}

inline std::string_view NativeAuthoredPixelCommonPrefix() {
    return R"hlsl(#ifdef DVersion_ps_3_0
const float4 GbxP3Fog_RGB : register(c223);
const float4x3 GbxP3WorldToCamera : register(c220);
#define GbxWorldToCamera GbxP3WorldToCamera
#endif
#ifndef DVersion_ps_3_0
const float4x3	GbxWorldToCamera;
#endif
)hlsl";
}

} // namespace foreverviewer
