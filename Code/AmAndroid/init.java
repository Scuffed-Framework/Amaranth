package com.amaranth.engine;

import org.libsdl.app.SDLActivity;

public class AmaranthActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // Load order matters: dependencies first, your engine last (last one holds SDL_main)
        return new String[] { "SDL3", "AmaranthEngine" };
    }
}