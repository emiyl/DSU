#pragma once

#include <stdbool.h>

#include <SDL.h>
#include <dsu/dsu_server.h>

typedef struct SdlDisplay SdlDisplay;

SdlDisplay *sdl_display_create(void);
void sdl_display_destroy(SdlDisplay *display);
void sdl_display_status(SdlDisplay *display, const DsuServer *server,
    const DsuControllerState *controller, const char *platform_name,
    const char *ip_address, uint64_t raw_buttons);
bool sdl_display_process_events(SdlDisplay *display);
bool sdl_display_touch(const SdlDisplay *display, unsigned index,
    bool *active, uint8_t *id, uint16_t *x, uint16_t *y);
