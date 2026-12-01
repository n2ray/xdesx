#include <SDL.h>
#include <stdio.h>
#include <string.h>

static int controller_cycle(void)
{
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 2, 2, 0);
    if (index < 0) return 0;
    SDL_Joystick *js = SDL_JoystickOpen(index);
    if (!js) return 0;
    SDL_JoystickID id = SDL_JoystickInstanceID(js);
    SDL_JoystickSetVirtualAxis(js, 0, 12345);
    SDL_JoystickUpdate();
    int moved = SDL_JoystickGetAxis(js, 0) == 12345;
    SDL_Event e;
    int added = 0, removed = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_JOYDEVICEADDED && e.jdevice.which == index) added++;
    }
    int detached = SDL_JoystickDetachVirtual(index) == 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_JOYDEVICEREMOVED && e.jdevice.which == id) removed++;
    }
    SDL_JoystickClose(js);
    return moved && detached && added && removed;
}

int main(void)
{
    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS) < 0) return 1;
    SDL_Event e = {0};
    e.type = SDL_KEYDOWN;
    e.key.keysym.sym = SDLK_w;
    if (SDL_PushEvent(&e) != 1) return 2;
    e.type = SDL_MOUSEBUTTONDOWN;
    e.button.button = SDL_BUTTON_LEFT;
    if (SDL_PushEvent(&e) != 1) return 3;
    int keyboard = 0, mouse = 0;
    while (SDL_PollEvent(&e)) {
        keyboard |= e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_w;
        mouse |= e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT;
    }
    int ok = keyboard && mouse && controller_cycle() && controller_cycle();
    if (!ok) fprintf(stderr, "SDL input regression: %s\n", SDL_GetError());
    SDL_Quit();
    return !ok;
}
