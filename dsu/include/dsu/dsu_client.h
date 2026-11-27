#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <dsu/dsu_server.h>

typedef struct {
    const char *server_address;
    uint16_t server_port;
    uint32_t client_id;
    uint8_t controller_slot;
} DsuClientConfig;

typedef struct {
    void (*controller_state)(void *context, const DsuControllerState *state,
        uint32_t packet_number);
} DsuClientCallbacks;

typedef struct {
    void *internal;
} DsuClient;

bool dsu_client_init(DsuClient *client, const DsuClientConfig *config,
    const DsuClientCallbacks *callbacks, void *callback_context);
void dsu_client_close(DsuClient *client);
void dsu_client_poll(DsuClient *client);
