#include <dsu/dsu_client.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DSU_PROTOCOL_VERSION 1001
#define DSU_HEADER_SIZE 20
#define DSU_MAX_PACKET_SIZE 1280
#define DSU_MSG_VERSION 0x100000U
#define DSU_MSG_PORT_INFO 0x100001U
#define DSU_MSG_PAD_DATA 0x100002U

typedef struct {
    int socket_fd;
    struct sockaddr_in server_address;
    DsuClientConfig config;
    DsuClientCallbacks callbacks;
    void *callback_context;
    uint64_t last_subscription_ms;
} DsuClientInternal;

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        uint8_t byte = i >= 8 && i < 12 ? 0 : data[i];
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return crc;
}

static uint32_t packet_crc32(const uint8_t *packet, size_t length)
{
    return ~crc32_update(0xFFFFFFFFU, packet, length);
}

static void write_u16_le(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void write_u32_le(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static uint32_t read_u32_le(const uint8_t *src)
{
    return (uint32_t)src[0] |
        ((uint32_t)src[1] << 8) |
        ((uint32_t)src[2] << 16) |
        ((uint32_t)src[3] << 24);
}

static uint64_t read_u64_le(const uint8_t *src)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= (uint64_t)src[i] << (i * 8);
    return value;
}

static float read_float_le(const uint8_t *src)
{
    uint32_t bits = read_u32_le(src);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint16_t read_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8);
}

static uint64_t clock_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000ULL +
        (uint64_t)now.tv_nsec / 1000000ULL;
}

static bool resolve_address(const char *host, uint16_t port,
    struct sockaddr_in *address)
{
    struct addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_DGRAM,
        .ai_protocol = IPPROTO_UDP,
    };
    struct addrinfo *result = NULL;
    if (!host || getaddrinfo(host, NULL, &hints, &result) != 0 || !result)
        return false;
    memcpy(address, result->ai_addr, sizeof(*address));
    freeaddrinfo(result);
    address->sin_port = htons(port);
    return true;
}

static void finish_packet(uint8_t *packet, uint32_t client_id,
    uint32_t type, size_t payload_length)
{
    memcpy(packet, "DSUC", 4);
    write_u16_le(packet + 4, DSU_PROTOCOL_VERSION);
    write_u16_le(packet + 6, (uint16_t)(payload_length + 4));
    write_u32_le(packet + 8, 0);
    write_u32_le(packet + 12, client_id);
    write_u32_le(packet + 16, type);
    write_u32_le(packet + 8,
        packet_crc32(packet, DSU_HEADER_SIZE + payload_length));
}

static bool send_packet(DsuClientInternal *client, uint32_t type,
    const uint8_t *payload, size_t payload_length)
{
    uint8_t packet[DSU_MAX_PACKET_SIZE] = {0};
    if (payload_length > sizeof(packet) - DSU_HEADER_SIZE)
        return false;
    if (payload_length)
        memcpy(packet + DSU_HEADER_SIZE, payload, payload_length);
    finish_packet(packet, client->config.client_id, type, payload_length);
    return sendto(client->socket_fd, packet,
        DSU_HEADER_SIZE + payload_length, 0,
        (const struct sockaddr *)&client->server_address,
        sizeof(client->server_address)) ==
        (ssize_t)(DSU_HEADER_SIZE + payload_length);
}

static void send_subscription(DsuClientInternal *client)
{
    uint8_t selection[8] = {0};
    selection[0] = 1;
    selection[1] = client->config.controller_slot;
    send_packet(client, DSU_MSG_PAD_DATA, selection, sizeof(selection));
}

static DsuClientInternal *client_internal(const DsuClient *client)
{
    return client ? (DsuClientInternal *)client->internal : NULL;
}

static void handle_controller(DsuClientInternal *client,
    const uint8_t *payload, size_t payload_length)
{
    if (payload_length < 80 ||
        payload[0] != client->config.controller_slot ||
        !payload[1] || !payload[11])
        return;
    DsuControllerState state = {0};
    state.connected = true;
    state.button_masks[0] = payload[16];
    state.button_masks[1] = payload[17];
    state.home_button = payload[18];
    state.touch_button = payload[19];
    state.left_stick_x = payload[20];
    state.left_stick_y = payload[21];
    state.right_stick_x = payload[22];
    state.right_stick_y = payload[23];
    memcpy(state.analog_buttons, payload + 24, 12);
    for (unsigned i = 0; i < 2; ++i) {
        const uint8_t *touch = payload + 36 + i * 6;
        state.touches[i].active = touch[0] != 0;
        state.touches[i].id = touch[1];
        state.touches[i].x = read_u16_le(touch + 2);
        state.touches[i].y = read_u16_le(touch + 4);
    }
    state.motion_timestamp_us = read_u64_le(payload + 48);
    state.acceleration[0] = read_float_le(payload + 56);
    state.acceleration[1] = read_float_le(payload + 60);
    state.acceleration[2] = read_float_le(payload + 64);
    state.angular_velocity[0] = read_float_le(payload + 68);
    state.angular_velocity[1] = read_float_le(payload + 72);
    state.angular_velocity[2] = read_float_le(payload + 76);
    state.motion_valid = state.motion_timestamp_us != 0;
    if (client->callbacks.controller_state)
        client->callbacks.controller_state(client->callback_context,
            &state, read_u32_le(payload + 12));
}

bool dsu_client_init(DsuClient *client, const DsuClientConfig *config,
    const DsuClientCallbacks *callbacks, void *callback_context)
{
    if (!client || !config || !config->server_address)
        return false;
    memset(client, 0, sizeof(*client));
    DsuClientInternal *internal = calloc(1, sizeof(*internal));
    if (!internal)
        return false;
    internal->config = *config;
    if (callbacks)
        internal->callbacks = *callbacks;
    internal->callback_context = callback_context;
    if (!resolve_address(config->server_address,
            config->server_port ? config->server_port : DSU_PORT,
            &internal->server_address)) {
        free(internal);
        return false;
    }
    internal->socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (internal->socket_fd < 0) {
        free(internal);
        return false;
    }
    int flags = fcntl(internal->socket_fd, F_GETFL, 0);
    if (flags < 0 ||
        fcntl(internal->socket_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(internal->socket_fd);
        free(internal);
        return false;
    }
    client->internal = internal;
    send_subscription(internal);
    internal->last_subscription_ms = clock_ms();
    return true;
}

void dsu_client_close(DsuClient *client)
{
    DsuClientInternal *internal = client_internal(client);
    if (!internal)
        return;
    close(internal->socket_fd);
    free(internal);
    client->internal = NULL;
}

void dsu_client_poll(DsuClient *client)
{
    DsuClientInternal *internal = client_internal(client);
    if (!internal)
        return;
    uint64_t now = clock_ms();
    if (now - internal->last_subscription_ms >= 1000) {
        send_subscription(internal);
        internal->last_subscription_ms = now;
    }
    uint8_t packet[DSU_MAX_PACKET_SIZE];
    for (;;) {
        struct sockaddr_in source;
        socklen_t source_length = sizeof(source);
        ssize_t received = recvfrom(internal->socket_fd, packet,
            sizeof(packet), 0, (struct sockaddr *)&source, &source_length);
        if (received < 0)
            break;
        if (received < DSU_HEADER_SIZE ||
            memcmp(packet, "DSUS", 4) != 0)
            continue;
        uint16_t payload_length = read_u16_le(packet + 6);
        if (payload_length < 4 ||
            payload_length > DSU_MAX_PACKET_SIZE - 16 ||
            (size_t)received < (size_t)DSU_HEADER_SIZE + payload_length)
            continue;
        size_t packet_length = DSU_HEADER_SIZE + payload_length;
        if (packet_crc32(packet, packet_length) != read_u32_le(packet + 8))
            continue;
        uint32_t type = read_u32_le(packet + 16);
        if (type == DSU_MSG_PAD_DATA) {
            const uint8_t *payload = packet + DSU_HEADER_SIZE;
            handle_controller(internal, payload,
                (size_t)payload_length - 4);
        }
    }
}
