
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 8) in vec3 aPosition1;
layout(location = 9) in vec3 aNormal1;
layout(location = 3) in vec2 aUv;
layout(location = 5) in vec2 aUv1;
layout(location = 7) in vec2 aUv2;
uniform mat4 uModel;
uniform mat4 uVehicleWorldToLocal;
uniform vec4 uCameraCenterHalf;
uniform vec2 uCameraDepthCenterHalf;
uniform vec2 uCameraToWhite;
uniform vec2 uRasterOffset;
uniform float uSubVisualWeight;
uniform vec4 uPreLightScaleOffset;
uniform int uPreLightUvIndex;
out vec2 vPreLightUv;
out float vToWhite;
void main() {
    vec3 position = mix(aPosition, aPosition1, uSubVisualWeight);
    vec4 world = uModel * vec4(position, 1.0);
    vec3 vehicleLocal = vec3(uVehicleWorldToLocal * world);
    vec2 ndc = vec2(
            -(vehicleLocal.x - uCameraCenterHalf.x) /
                    uCameraCenterHalf.z,
            (vehicleLocal.z - uCameraCenterHalf.y) /
                    uCameraCenterHalf.w);
    ndc += uRasterOffset;
    float cameraDepth = -vehicleLocal.y;
    float depth = (cameraDepth - uCameraDepthCenterHalf.x) /
                  uCameraDepthCenterHalf.y;
    gl_Position = vec4(ndc, depth, 1.0);
    vec2 preLightSource = uPreLightUvIndex == 1 ? aUv1 :
            (uPreLightUvIndex == 2 ? aUv2 : aUv);
    vec2 nativePreLightUv =
            preLightSource * uPreLightScaleOffset.xy +
            uPreLightScaleOffset.zw;
    vPreLightUv = vec2(nativePreLightUv.x, 1.0 - nativePreLightUv.y);
    vToWhite = cameraDepth * uCameraToWhite.x + uCameraToWhite.y;
}
