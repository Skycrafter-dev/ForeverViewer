void materialMain() {
    if (uDebugInstance) {
        if (uUseAlpha && uHasTexture &&
            texture(uTexture, vUv).a < (1.0 / 255.0)) {
            if (uNoDiscard == 0) discard;
        }
        fragColor = vec4(uDebugInstanceColor, 1.0);
        return;
    }
    if (uGhostOverlay) {
        fragColor = vGhostOverlayColor;
        return;
    }
