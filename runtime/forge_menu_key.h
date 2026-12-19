// Desktop/physical-key input for the Forge menu. The Mods tab is independent of it.
#pragma once
#include "config.h"
#include "keymap.h"

#ifdef MHGU_NO_FORGE_MENU_KEY
static inline int forge_menu_key_live(void) { return 0; }
static inline bool forge_menu_key_matches(int key, int code, SDL_Keymod mods) {
    (void)mods;
    return key && key == code;
}
#else
#define FORGE_MENU_DEFAULT SDL_SCANCODE_INSERT
static inline int forge_menu_key_parse(const char *name) {
    int key = (int)SDL_GetScancodeFromName(name);
    // Leave Enter for pause/resume and Alt+Enter for the fullscreen shortcut.
    return key_reserved(key) || key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER ? 0 : key;
}
static inline bool forge_menu_key_matches(int key, int code, SDL_Keymod mods) {
    if (!key) return false;
    if (key == code) return true;
    if (mods & SDL_KMOD_NUM) return false;
    switch (code) {
    case SDL_SCANCODE_KP_0: return key == SDL_SCANCODE_INSERT;
    case SDL_SCANCODE_KP_1: return key == SDL_SCANCODE_END;
    case SDL_SCANCODE_KP_2: return key == SDL_SCANCODE_DOWN;
    case SDL_SCANCODE_KP_3: return key == SDL_SCANCODE_PAGEDOWN;
    case SDL_SCANCODE_KP_4: return key == SDL_SCANCODE_LEFT;
    case SDL_SCANCODE_KP_6: return key == SDL_SCANCODE_RIGHT;
    case SDL_SCANCODE_KP_7: return key == SDL_SCANCODE_HOME;
    case SDL_SCANCODE_KP_8: return key == SDL_SCANCODE_UP;
    case SDL_SCANCODE_KP_9: return key == SDL_SCANCODE_PAGEUP;
    case SDL_SCANCODE_KP_PERIOD: return key == SDL_SCANCODE_DELETE;
    default: return false;
    }
}
#endif
