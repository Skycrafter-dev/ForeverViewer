// HLSL literals from original PC3 generators; each verified against the executable.
constexpr std::string_view VertexTreeAlpha =
    "\\\r\n"
    "\tOutput.Color0.a\t= GbxTransTreeMip.x;\\\r\n"
    "\tOutput.Color1.a\t= GbxTransTreeMip.x;";
constexpr std::string_view VertexProjectorPositionNormal =
    "\\\r\n"
    "\tOutput.Position\t  = v.Position;\\\r\n"
    "\tOutput.Normal\t  = v.Normal;\\\r\n"
    "\tOutput.TcProjector = mul(v.Position, GbxVisualPz01Projector0).xyzz;";
constexpr std::string_view PixelShadowSingleLoad =
    "\\\r\n"
    "\tsampler2D MapGbxShadow0;\\\r\n"
    "\tuniform const float4x2 GbxSamplerBilinearCorners_GbxShadow0;\\\r\n"
    "\tuniform const float4   GbxSampler_W_H_0x5_1_GbxShadow0;\\\r\n"
    "\tstatic  const fpart4   GbxShadowInShaderRgb1 = 0.15f;\\\r\n"
    "\tuniform const fpart4   GbxAmbientOccMidGray;";
constexpr std::string_view PixelShadowDeferred =
    "\\\r\n"
    "\tfpart4 ShadowBuffer = tex2Dproj(MapGbxShadow0, v.TcShadowBuffer);\\\r\n"
    "\tfpart  ShadowSpecular = ShadowBuffer.x;\\\r\n"
    "\tfpart4 ShadowDiffus = saturate(GbxShadowInShaderRgb1+(1-GbxShadowInShaderRgb1)*ShadowSpecular);\\\r\n"
    "\tfpart4 VDepAmbOcc = lerp(saturate(ShadowBuffer.a*2-1), saturate(ShadowBuffer.a*2), GbxAmbientOccMidGray);";
constexpr std::string_view PixelShadowDirect =
    "\\\r\n"
    "\tfpart  ShadowSpecular = SoftShadow(MapGbxShadow0, v.TcShadowBuffer, GbxSamplerBilinearCorners_GbxShadow0, GbxSampler_W_H_0x5_1_GbxShadow0);\\\r\n"
    "\tfpart4 ShadowDiffus = saturate(GbxShadowInShaderRgb1+(1-GbxShadowInShaderRgb1)*ShadowSpecular);\\\r\n"
    "\tfpart  VDepAmbOcc = 1;";
constexpr std::string_view PixelShadowArrayInit =
    "\\\r\n"
    "\tfpart3 ShadowDiffs[3] = {fpart3(1,1,1),fpart3(1,1,1),fpart3(1,1,1)};\\\r\n"
    "\tfpart  ShadowSpecs[3] = {1,1,1};";
constexpr std::string_view PixelProjectorDeferredLoad =
    "\\\r\n"
    "\tsampler2D MapProjector;\\\r\n"
    "\tconst fpart GbxProjectorDeferedScale;";
constexpr std::string_view PixelProjectorDeferred =
    "\tfpart4 ProjectorBuffer = tex2Dproj(MapProjector, v.PosInVisual)*GbxProjectorDeferedScale;\\\r\n"
    "\tfpart4 ProjectorDiffus = saturate(fpart4(ProjectorBuffer.rgb, 1));\\\r\n"
    "\tfpart4 ProjectorSpecular = ProjectorBuffer.a;";
constexpr std::string_view PixelProjectorNoDotLoad =
    "\\\r\n"
    "\tsampler2D MapProjector;\\\r\n"
    "\tuniform const float4 GbxProjectorPos_wInvFarZ20;\\\r\n"
    "\tuniform const fpart4 GbxProjectorBaseRgb0;";
constexpr std::string_view PixelProjectorNoDot =
    "\\\r\n"
    "\tfloat3 ProjectorEyeV = GbxProjectorPos_wInvFarZ20-v.PosInVisual;\\\r\n"
    "\tfloat4 ProjectorTc = v.TcProjector;\\\r\n"
    "\tfpart4 ProjectorMask = tex2Dproj(MapProjector, ProjectorTc)*(ProjectorTc.w>0);\\\r\n"
    "\tfpart  ProjectorAtt = saturate(v.PosInVisual.w-GbxProjectorPos_wInvFarZ20.w*dot(ProjectorEyeV,ProjectorEyeV));\\\r\n"
    "\tfpart4 ProjectorTmp = ProjectorMask*GbxProjectorBaseRgb0*ProjectorAtt;\\\r\n"
    "\tfpart4 ProjectorAmbient = ProjectorTmp;\\\r\n"
    "\tfpart4 ProjectorDiffus = ProjectorTmp;\\\r\n"
    "\tfpart4 ProjectorSpecular = ProjectorTmp;";
constexpr std::string_view PixelProjectorTcInPSLoad =
    "\\\r\n"
    "\tsampler2D MapProjector;\\\r\n"
    "\tuniform const float4   GbxProjectorPos_wInvFarZ20;\\\r\n"
    "\tuniform const float4x3 GbxVisualPz01Projector0;\\\r\n"
    "\tuniform const fpart4   GbxProjectorRgb0;";
constexpr std::string_view PixelProjectorTcInPS =
    "\\\r\n"
    "\tfloat3 ProjectorEyeV = GbxProjectorPos_wInvFarZ20-v.PosInVisual;\\\r\n"
    "\tfpart3 ProjectorDir = normalize(ProjectorEyeV);\\\r\n"
    "\tfpart  ProjectorDot = dot(Normal, ProjectorDir);\\\r\n"
    "\tProjectorDot = saturate(ProjectorDot);\\\r\n"
    "\tfloat4 ProjectorTc = mul(v.PosInVisual, GbxVisualPz01Projector0).xyzz;\\\r\n"
    "\tfpart4 ProjectorMask = tex2Dproj(MapProjector, ProjectorTc)*(ProjectorTc.w>0);\\\r\n"
    "\tfpart  ProjectorAtt = saturate(v.PosInVisual.w-GbxProjectorPos_wInvFarZ20.w*dot(ProjectorEyeV,ProjectorEyeV));\\\r\n"
    "\tfpart4 ProjectorTmp = ProjectorMask*GbxProjectorRgb0*ProjectorAtt;\\\r\n"
    "\tfpart4 ProjectorAmbient = ProjectorTmp;\\\r\n"
    "\tfpart4 ProjectorDiffus = saturate(ProjectorTmp*sqrt(ProjectorDot));\\\r\n"
    "\tfpart4 ProjectorSpecular = ProjectorTmp;";
constexpr std::string_view PixelProjectorLoad =
    "\\\r\n"
    "\tsampler2D MapProjector;\\\r\n"
    "\tuniform const float4 GbxProjectorPos_wInvFarZ20;\\\r\n"
    "\tuniform const fpart4 GbxProjectorRgb0;";
constexpr std::string_view PixelProjector =
    "\\\r\n"
    "\tfloat3 ProjectorEyeV = GbxProjectorPos_wInvFarZ20-v.PosInVisual;\\\r\n"
    "\tfpart3 ProjectorDir = normalize(ProjectorEyeV);\\\r\n"
    "\tfpart  ProjectorDot = dot(Normal, ProjectorDir);\\\r\n"
    "\tProjectorDot = saturate(ProjectorDot);\\\r\n"
    "\tfloat4 ProjectorTc = v.TcProjector;\\\r\n"
    "\tfpart4 ProjectorMask = tex2Dproj(MapProjector, ProjectorTc)*(ProjectorTc.w>0);\\\r\n"
    "\tfpart  ProjectorAtt = saturate(v.PosInVisual.w-GbxProjectorPos_wInvFarZ20.w*dot(ProjectorEyeV,ProjectorEyeV));\\\r\n"
    "\tfpart4 ProjectorTmp = ProjectorMask*GbxProjectorRgb0*ProjectorAtt;\\\r\n"
    "\tfpart4 ProjectorAmbient = ProjectorTmp;\\\r\n"
    "\tfpart4 ProjectorDiffus = saturate(ProjectorTmp*sqrt(ProjectorDot));\\\r\n"
    "\tfpart4 ProjectorSpecular = ProjectorTmp;";
constexpr std::string_view PixelWaterFog =
    "\\\r\n"
    "\tfpart4 ShadowSpecular = SoftShadow(MapShadowBuffer, v.TcShadowBuffer);\\\r\n"
    "\tfpart4 ShadowDiffus = saturate(GbxShadowInShaderRgb1+(1-GbxShadowInShaderRgb1)*ShadowSpecular);";
