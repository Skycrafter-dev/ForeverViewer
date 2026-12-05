void materialMain() {
    if (uDebugInstance) {
        if (uUseAlpha && uHasTexture &&
            texture(uTexture, vUv).a < (1.0 / 255.0)) {
            if (uNoDiscard == 0) discard;
        }
#ifdef FV_TRIANGLE_IDS
        // Instance (low 16 bits of index + 1) in red and green, the
        // triangle (low 16 bits) in blue and alpha.
        uint triangle = uint(gl_PrimitiveID);
        fragColor = vec4(uDebugInstanceColor.rg, float(triangle & 255u) / 255.0,
                         float((triangle >> 8u) & 255u) / 255.0);
#else
        fragColor = vec4(uDebugInstanceColor, 1.0);
#endif
        return;
    }
    if (uGhostOverlay) {
        fragColor = vGhostOverlayColor;
        return;
    }
