// Opaque casters' depth needs no fragment work; without ShadowFragmentShader's
// discard the GL tests and writes their depth before shading.
#version 330 core
void main() {}
