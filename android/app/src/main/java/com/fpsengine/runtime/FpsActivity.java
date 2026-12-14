package com.fpsengine.runtime;

import org.libsdl.app.SDLActivity;

public class FpsActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "main"
        };
    }
}
