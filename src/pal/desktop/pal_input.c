/*
 * pal_input.c — desktop input backend (SDL2).
 *
 * Replaces DirectInput + the Win32 message pump (PROJECT-SPEC §4.1 input row;
 * hexen2 in_win.c IN_Init, GPL-derived). SDL events are translated to the PAL's
 * portable key codes and dispatched to the engine's registered handlers during
 * PAL_Input_Pump. The engine maps PAL_KEY_* to its own Quake-derived key enum
 * (menu-ui.md console/chat key grab).
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"

#include <string.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

static struct {
    pal_key_fn on_key;
    pal_char_fn on_char;
    pal_mouse_fn on_mouse;
    int grab;
    int text; /* somebody writes a line meanwhile (PAL_Input_SetText) */
    int buttons; /* accumulated mouse button mask */
    int inited;
} in;

#ifdef PAL_HAVE_SDL2
/* Map an SDL scancode to the PAL portable key code. Printable letters/digits map
 * to their PAL_KEY_* letters; the engine's text path uses the char callback for
 * the actual glyph. */
static pal_key map_keycode(Sint32 sym)
{
    if (sym >= SDLK_a && sym <= SDLK_z)
        return (pal_key)(PAL_KEY_A + (sym - SDLK_a));
    if (sym >= SDLK_0 && sym <= SDLK_9)
        return (pal_key)(PAL_KEY_0 + (sym - SDLK_0));
    switch (sym) {
    case SDLK_ESCAPE:    return PAL_KEY_ESCAPE;
    case SDLK_RETURN:    return PAL_KEY_ENTER;
    case SDLK_SPACE:     return PAL_KEY_SPACE;
    case SDLK_TAB:       return PAL_KEY_TAB;
    case SDLK_BACKSPACE: return PAL_KEY_BACKSPACE;
    case SDLK_INSERT:    return PAL_KEY_INSERT;
    case SDLK_DELETE:    return PAL_KEY_DELETE;
    case SDLK_HOME:      return PAL_KEY_HOME;
    case SDLK_END:       return PAL_KEY_END;
    case SDLK_PAGEUP:    return PAL_KEY_PAGEUP;
    case SDLK_PAGEDOWN:  return PAL_KEY_PAGEDOWN;
    case SDLK_UP:        return PAL_KEY_UP;
    case SDLK_DOWN:      return PAL_KEY_DOWN;
    case SDLK_LEFT:      return PAL_KEY_LEFT;
    case SDLK_RIGHT:     return PAL_KEY_RIGHT;
    case SDLK_F1:        return PAL_KEY_F1;
    case SDLK_F2:        return PAL_KEY_F2;
    case SDLK_F3:        return PAL_KEY_F3;
    case SDLK_F4:        return PAL_KEY_F4;
    case SDLK_F5:        return PAL_KEY_F5;
    case SDLK_F6:        return PAL_KEY_F6;
    case SDLK_F7:        return PAL_KEY_F7;
    case SDLK_F8:        return PAL_KEY_F8;
    case SDLK_F9:        return PAL_KEY_F9;
    case SDLK_F10:       return PAL_KEY_F10;
    case SDLK_F11:       return PAL_KEY_F11;
    case SDLK_F12:       return PAL_KEY_F12;
    case SDLK_LSHIFT:    return PAL_KEY_LSHIFT;
    case SDLK_RSHIFT:    return PAL_KEY_RSHIFT;
    case SDLK_LCTRL:     return PAL_KEY_LCTRL;
    case SDLK_RCTRL:     return PAL_KEY_RCTRL;
    case SDLK_LALT:      return PAL_KEY_LALT;
    case SDLK_RALT:      return PAL_KEY_RALT;
    case SDLK_MINUS:     return PAL_KEY_MINUS;
    case SDLK_EQUALS:    return PAL_KEY_EQUALS;
    case SDLK_LEFTBRACKET:  return PAL_KEY_LBRACKET;
    case SDLK_RIGHTBRACKET: return PAL_KEY_RBRACKET;
    case SDLK_SEMICOLON: return PAL_KEY_SEMICOLON;
    case SDLK_QUOTE:     return PAL_KEY_APOSTROPHE;
    case SDLK_BACKQUOTE: return PAL_KEY_BACKQUOTE;
    case SDLK_COMMA:     return PAL_KEY_COMMA;
    case SDLK_PERIOD:    return PAL_KEY_PERIOD;
    case SDLK_SLASH:     return PAL_KEY_SLASH;
    case SDLK_BACKSLASH: return PAL_KEY_BACKSLASH;
    default:             return PAL_KEY_NONE;
    }
}
#endif /* PAL_HAVE_SDL2 */

pal_result PAL_Input_Init(void)
{
    memset(&in, 0, sizeof(in));
#ifdef PAL_HAVE_SDL2
    if (!(SDL_WasInit(SDL_INIT_EVENTS) & SDL_INIT_EVENTS))
        SDL_InitSubSystem(SDL_INIT_EVENTS);
    SDL_StartTextInput();
#endif
    in.inited = 1;
    return PAL_OK;
}

void PAL_Input_Shutdown(void)
{
#ifdef PAL_HAVE_SDL2
    SDL_StopTextInput();
#endif
    in.inited = 0;
}

void PAL_Input_SetKeyHandler(pal_key_fn fn)   { in.on_key = fn; }
void PAL_Input_SetCharHandler(pal_char_fn fn) { in.on_char = fn; }
void PAL_Input_SetMouseHandler(pal_mouse_fn fn) { in.on_mouse = fn; }

void PAL_Input_SetGrab(int on)
{
    in.grab = on ? 1 : 0;
#ifdef PAL_HAVE_SDL2
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
    if (on)
        SDL_StopTextInput();   /* console/chat grab releases text input (menu-ui.md) */
    else
        SDL_StartTextInput();
#endif
}

void PAL_Input_SetText(int on)
{
    in.text = on != 0;
#ifdef PAL_HAVE_SDL2
    if (on || !in.grab)
        SDL_StartTextInput();
    else
        SDL_StopTextInput();
#endif
}

void PAL_Desktop_ToggleFullscreen(void);          /* pal_video.c */
static int g_quit;                       /* window closed */
int PAL_QuitRequested(void) { return g_quit; }

void PAL_Input_Pump(void)
{
    if (!in.inited)
        return;
#ifdef PAL_HAVE_SDL2
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            int down = (e.type == SDL_KEYDOWN);
            if (down && e.key.keysym.sym == SDLK_ESCAPE && in.grab && !in.text)
                PAL_Input_SetGrab(0); /* Esc releases the grab, like the console */
            if (down && !e.key.repeat && (e.key.keysym.mod & KMOD_ALT) &&
                (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER)) {
                PAL_Desktop_ToggleFullscreen();
                break;
            }
            pal_key k = map_keycode(e.key.keysym.sym);
            if (k != PAL_KEY_NONE && in.on_key)
                in.on_key(k, down);
            break;
        }
        case SDL_TEXTINPUT:
            if (in.on_char && e.text.text[0])
                in.on_char((int)(unsigned char)e.text.text[0]);
            break;
        case SDL_MOUSEMOTION:
            if (in.on_mouse)
                in.on_mouse(e.motion.xrel, e.motion.yrel, in.buttons);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            int down = (e.type == SDL_MOUSEBUTTONDOWN);
            pal_key mb = PAL_KEY_NONE;
            int bit = 0;
            if (e.button.button == SDL_BUTTON_LEFT)   { mb = PAL_KEY_MOUSE1; bit = 1; }
            else if (e.button.button == SDL_BUTTON_RIGHT)  { mb = PAL_KEY_MOUSE2; bit = 2; }
            else if (e.button.button == SDL_BUTTON_MIDDLE) { mb = PAL_KEY_MOUSE3; bit = 4; }
            if (mb != PAL_KEY_NONE) {
                if (down) in.buttons |= bit; else in.buttons &= ~bit;
                if (in.on_key) in.on_key(mb, down);
            }
            break;
        }
        case SDL_WINDOWEVENT:
            /* SDL lets go of the keys when the focus goes, but not of the buttons. */
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                static const pal_key button[3] = { PAL_KEY_MOUSE1, PAL_KEY_MOUSE2, PAL_KEY_MOUSE3 };
                const int            was = in.buttons;

                in.buttons = 0;
                for (int i = 0; i < 3; i++)
                    if ((was >> i & 1) && in.on_key)
                        in.on_key(button[i], 0);
            }
            break;
        case SDL_QUIT:
            g_quit = 1;
            break;
        default:
            break;
        }
    }
#endif
}

int PAL_Input_Touch(int *x, int *y) { (void)x; (void)y; return 0; }
int PAL_Input_Keyboard(const char *hint, char *text, size_t cap, int digits) { (void)hint; (void)text; (void)cap; (void)digits; return -1; }
int PAL_Input_KeyboardOpen(const char *hint, size_t most) { (void)hint; (void)most; return -1; }
int PAL_Input_KeyboardDone(char *text, size_t cap) { (void)text; (void)cap; return 0; }
int PAL_Video_Away(void) { return 0; }

int PAL_Input_Gamepad(int index, float axes[6], unsigned int *buttons)
{
#ifdef PAL_HAVE_SDL2
    /* Cache the open handle per slot: polling every frame must not re-open the
     * device (that leaks an SDL_GameController reference each call). */
    static SDL_GameController *g_gc[4];
    static SDL_JoystickID      g_gc_id[4] = { -1, -1, -1, -1 };

    if (index < 0 || index >= 4)
        return 0;
    if (!(SDL_WasInit(SDL_INIT_GAMECONTROLLER) & SDL_INIT_GAMECONTROLLER)) {
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
            return 0;
    }
    int n = SDL_NumJoysticks();
    int seen = 0;
    for (int i = 0; i < n; i++) {
        if (!SDL_IsGameController(i))
            continue;
        if (seen != index) { seen++; continue; }
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
        if (g_gc[index] != NULL &&
            (!SDL_GameControllerGetAttached(g_gc[index]) || g_gc_id[index] != id)) {
            SDL_GameControllerClose(g_gc[index]);
            g_gc[index] = NULL;
            g_gc_id[index] = -1;
        }
        if (g_gc[index] == NULL) {
            g_gc[index] = SDL_GameControllerOpen(i);
            if (!g_gc[index])
                return 0;
            g_gc_id[index] = id;
        }
        SDL_GameController *gc = g_gc[index];
        if (axes) {
            axes[0] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX)  / 32767.0f;
            axes[1] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY)  / 32767.0f;
            axes[2] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.0f;
            axes[3] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.0f;
            axes[4] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT)  / 32767.0f;
            axes[5] = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.0f;
        }
        if (buttons) {
            unsigned b = 0;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A)) b |= 1u << 0;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B)) b |= 1u << 1;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X)) b |= 1u << 2;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y)) b |= 1u << 3;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  b |= 1u << 4;
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= 1u << 5;
            *buttons = b;
        }
        return 1;
    }
    (void)index; (void)axes; (void)buttons;
    return 0;
#else
    (void)index; (void)axes; (void)buttons;
    return 0;
#endif
}
