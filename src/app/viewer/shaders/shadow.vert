// Directional shadow casters. Each instance's index names its slot in
// FvDrawData (seven vec4 per slot, see prepareShadowCasters): the matrix
// (the model, or the whole raster projection for retained and sprite
// casters), flags (bit 0 a prepared sprite, 1 a retained projection, 2
// packed positions, 3 the sprite atlas, 4 native DXT rows, 5 an expanding
// sprite), the sub-visual weight, a sprite's first axis word, the mesh's
// first shared vertex, the packed positions' first float, the sprite atlas
// grid and the remaining axis words. FV_SPRITE_EXPAND builds the programs
// of the prepared sprites, which expand their points' quads.
#version 330 core
#extension GL_ARB_shader_draw_parameters : require
#extension GL_ARB_shader_storage_buffer_object : require
#ifdef FV_SPRITE_EXPAND
#extension GL_ARB_gpu_shader5 : enable
#endif
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 3) in vec2 aUv;
layout(location = 8) in vec3 aPosition1;
layout(std430) readonly buffer FvDrawData { vec4 fvDrawData[]; };
layout(std430) readonly buffer FvPacked { float fvPacked[]; };
uniform mat4 uLightViewProjection;
out vec2 vUv;
#ifdef FV_SPRITE_EXPAND
// NativeSpriteGeometry::Expand's x87 single precision rounds toward zero:
// the rounded-to-nearest result, one step toward zero when its exact error
// (fma, or TwoSum) points there.
float fvTowardZero(float rounded, float error) {
    return error != 0.0 && (error < 0.0) != (rounded < 0.0)
            ? uintBitsToFloat(floatBitsToUint(rounded) - 1u) : rounded;
}
float fvTowardZeroMultiply(float a, float b) {
    precise float product = a * b;
    precise float error = fma(a, b, -product);
    return fvTowardZero(product, error);
}
float fvTowardZeroAdd(float a, float b) {
    precise float sum = a + b;
    precise float bPart = sum - a;
    precise float error = (a - (sum - bPart)) + (b - bPart);
    return fvTowardZero(sum, error);
}
#endif
void main() {
    int base = (gl_BaseInstanceARB + gl_InstanceID) * 7;
    mat4 model = mat4(fvDrawData[base], fvDrawData[base + 1],
            fvDrawData[base + 2], fvDrawData[base + 3]);
    uvec4 words = floatBitsToUint(fvDrawData[base + 4]);
    uvec4 more = floatBitsToUint(fvDrawData[base + 5]);
    bool spritePrepared = (words.x & 1u) != 0u;
    bool retainedProjection = (words.x & 2u) != 0u;
    bool packedPosition = (words.x & 4u) != 0u;
    bool spriteUseAtlas = (words.x & 8u) != 0u;
    bool nativeDxtRows = (words.x & 16u) != 0u;
    float subVisualWeight = uintBitsToFloat(words.y);
    uint vertex = uint(gl_VertexID) - words.w;
    uvec2 spriteAtlasGrid = more.yz;
    vec3 spritePosition = vec3(0.0);
    vec3 packedWorldPosition = vec3(0.0);
#ifdef FV_SPRITE_EXPAND
    if ((words.x & 32u) != 0u) {
        vec4 axes = fvDrawData[base + 6];
        vec3 height = vec3(uintBitsToFloat(words.z), uintBitsToFloat(more.w), axes.x);
        int corner = int(vertex & 3u);
        float widthSize = fvTowardZeroMultiply(aNormal.x, aNormal.z);
        for (int axis = 0; axis < 3; ++axis) {
            float h = fvTowardZeroMultiply(height[axis], aNormal.x);
            float w = fvTowardZeroMultiply(axes[axis + 1], widthSize);
            float first = fvTowardZeroAdd(aPosition[axis], corner < 2 ? -h : h);
            spritePosition[axis] = fvTowardZeroAdd(first, corner == 0 || corner == 3 ? w : -w);
        }
    }
#endif
    if (packedPosition) {
        uint first = more.x + 3u * vertex;
        packedWorldPosition = vec3(fvPacked[first], fvPacked[first + 1u], fvPacked[first + 2u]);
    }
    vec3 position = spritePrepared ? spritePosition :
            packedPosition ? packedWorldPosition :
            mix(aPosition, aPosition1, subVisualWeight);
    vec2 uv = aUv;
    if (spritePrepared) {
        uint tile = spriteUseAtlas ? floatBitsToUint(aNormal.y) : 0u;
        if (tile >= spriteAtlasGrid.x * spriteAtlasGrid.y) tile = 0u;
        uv = (vec2(float(tile % spriteAtlasGrid.x),
                float(tile / spriteAtlasGrid.x)) + uv) / vec2(spriteAtlasGrid);
    }
    vUv = nativeDxtRows ? uv : vec2(uv.x, 1.0 - uv.y);
    gl_Position = (spritePrepared || retainedProjection) ? model * vec4(position, 1.0) :
            uLightViewProjection * model * vec4(position, 1.0);
}
