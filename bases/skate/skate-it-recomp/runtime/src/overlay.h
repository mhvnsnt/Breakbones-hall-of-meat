#pragma once
#include <SDL3/SDL.h>

// In-game settings menu (Esc / controller chord), drawn with Dear ImGui over
// the presented frame.
namespace overlay {

void init(SDL_Window* window, void* gl_context);
void shutdown();
// Returns true if the event was consumed by the menu.
bool process_event(const SDL_Event& e);
bool is_open();
bool is_visible();  // the menu or the start-up hint is on screen
void pump();  // main thread: apply window changes made in the menu
void toggle();
// Draws the menu (if open) into the current default framebuffer.
void render();

}  // namespace overlay
