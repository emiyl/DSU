#include <dsu/dsu_server.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DSU_PROTOCOL_VERSION 1001
#define DSU_DECLARED_HEADER_SIZE 16
#define DSU_HEADER_SIZE 20
#define DSU_MAX_PACKET_SIZE 1280
#define DSU_MAX_CLIENTS 4
#define DSU_SUBSCRIPTION_TIMEOUT_MS 5000ULL
#define DSU_MSG_VERSION 0x100000U
#define DSU_MSG_PORT_INFO 0x100001U
#define DSU_MSG_PAD_DATA 0x100002U

typedef struct {
    struct sockaddr_in address;
    bool active;
    bool subscribed;
    uint64_t last_seen_ms;
    uint32_t packet_number;
} DsuClient;

static DsuClient g_clients[DSU_MAX_CLIENTS];

static uint64_t clock_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000ULL +
        (uint64_t)now.tv_nsec / 1000000ULL;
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

static void write_u64_le(uint8_t *dst, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i)
        dst[i] = (uint8_t)(value >> (i * 8));
}

static void write_float_le(uint8_t *dst, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    write_u32_le(dst, bits);
}

static uint16_t read_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8);
}

static int32_t read_i32_le(const uint8_t *src)
{
    uint32_t value = (uint32_t)src[0] |
        ((uint32_t)src[1] << 8) |
        ((uint32_t)src[2] << 16) |
        ((uint32_t)src[3] << 24);
    int32_t result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

static uint32_t read_u32_le(const uint8_t *src)
{
    return (uint32_t)src[0] |
        ((uint32_t)src[1] << 8) |
        ((uint32_t)src[2] << 16) |
        ((uint32_t)src[3] << 24);
}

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

static void finish_packet(uint8_t *packet, uint32_t server_id,
    uint32_t type, size_t payload_length)
{
    memcpy(packet, "DSUS", 4);
    write_u16_le(packet + 4, DSU_PROTOCOL_VERSION);
    write_u16_le(packet + 6, (uint16_t)(payload_length + 4));
    write_u32_le(packet + 8, 0);
    write_u32_le(packet + 12, server_id);
    write_u32_le(packet + 16, type);
    write_u32_le(packet + 8,
        packet_crc32(packet, DSU_HEADER_SIZE + payload_length));
}

static bool send_packet(DsuServer *server,
    const struct sockaddr_in *destination,
    const uint8_t *packet, size_t length)
{
    ssize_t sent = sendto(server->socket_fd, packet, length, 0,
        (const struct sockaddr *)destination, sizeof(*destination));
    if (sent == (ssize_t)length) {
        ++server->packets_sent;
        return true;
    }
    return false;
}

static bool address_is_equal(const struct sockaddr_in *a,
    const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr &&
        a->sin_port == b->sin_port;
}

static DsuClient *find_client(const struct sockaddr_in *address)
{
    for (unsigned i = 0; i < DSU_MAX_CLIENTS; ++i) {
        if (g_clients[i].active &&
            address_is_equal(&g_clients[i].address, address))
            return &g_clients[i];
    }
    for (unsigned i = 0; i < DSU_MAX_CLIENTS; ++i) {
        if (!g_clients[i].active) {
            g_clients[i] = (DsuClient){
                .address = *address,
                .active = true,
            };
            return &g_clients[i];
        }
    }
    return NULL;
}

static void set_shared_controller_info(DsuServer *server,
    uint8_t *packet, uint8_t slot, bool connected)
{
    packet[0] = slot;
    packet[1] = connected ? 2 : 0;
    packet[2] = 2;
    packet[3] = 2;
    memcpy(packet + 4, server->controller_mac, 6);
    packet[10] = 5;
}

bool dsu_server_init(DsuServer *server, const DsuServerConfig *config)
{
    if (!server || !config)
        return false;
    memset(server, 0, sizeof(*server));
    memset(g_clients, 0, sizeof(g_clients));
    server->socket_fd = -1;

    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0)
        return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return false;
    }
#ifdef SO_REUSEADDR
    int reuse_address = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
            &reuse_address, sizeof(reuse_address)) < 0) {
        close(fd);
        return false;
    }
#endif
    struct sockaddr_in bind_address = {
        .sin_family = AF_INET,
        .sin_port = htons(DSU_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(fd, (const struct sockaddr *)&bind_address,
            sizeof(bind_address)) < 0) {
        fprintf(stderr, "DSU: could not bind UDP port %d: %s\n",
            DSU_PORT, strerror(errno));
        close(fd);
        return false;
    }
    server->socket_fd = fd;
    server->server_id = config->server_id;
    memcpy(server->controller_mac, config->controller_mac,
        sizeof(server->controller_mac));
    return true;
}

void dsu_server_close(DsuServer *server)
{
    if (!server)
        return;
    if (server->socket_fd >= 0) {
        close(server->socket_fd);
        server->socket_fd = -1;
    }
}

void dsu_server_expire_clients(DsuServer *server)
{
    (void)server;
    uint64_t now = clock_ms();
    for (unsigned i = 0; i < DSU_MAX_CLIENTS; ++i) {
        if (g_clients[i].active &&
            now - g_clients[i].last_seen_ms > DSU_SUBSCRIPTION_TIMEOUT_MS) {
            g_clients[i].subscribed = false;
            if (now - g_clients[i].last_seen_ms >
                DSU_SUBSCRIPTION_TIMEOUT_MS * 2)
                g_clients[i].active = false;
        }
    }
}

static void handle_version(DsuServer *server,
    const struct sockaddr_in *source)
{
    uint8_t packet[DSU_HEADER_SIZE + 4] = {0};
    write_u16_le(packet + DSU_HEADER_SIZE, DSU_PROTOCOL_VERSION);
    finish_packet(packet, server->server_id, DSU_MSG_VERSION, 4);
    send_packet(server, source, packet, sizeof(packet));
}

static void handle_port_info(DsuServer *server,
    const struct sockaddr_in *source, const uint8_t *payload,
    size_t payload_length)
{
    if (payload_length < 5)
        return;
    int32_t count = read_i32_le(payload);
    if (count < 0 || count > 4 ||
        payload_length < (size_t)(4 + count))
        return;
    for (int32_t i = 0; i < count; ++i) {
        uint8_t slot = payload[4 + i];
        if (slot >= 4)
            continue;
        uint8_t packet[DSU_HEADER_SIZE + 12] = {0};
        set_shared_controller_info(server, packet + DSU_HEADER_SIZE,
            slot, slot == 0);
        finish_packet(packet, server->server_id, DSU_MSG_PORT_INFO, 12);
        send_packet(server, source, packet, sizeof(packet));
    }
}

static void handle_subscription(DsuServer *server,
    const struct sockaddr_in *source, const uint8_t *payload,
    size_t payload_length)
{
    if (payload_length < 8)
        return;
    uint8_t flags = payload[0];
    bool selected = flags == 0;
    if ((flags & 1U) != 0 && payload[1] == 0)
        selected = true;
    if ((flags & 2U) != 0 &&
        memcmp(payload + 2, server->controller_mac, 6) == 0)
        selected = true;
    if (!selected)
        return;

    DsuClient *client = find_client(source);
    if (!client)
        return;
    client->subscribed = true;
    client->last_seen_ms = clock_ms();
    char address[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, &source->sin_addr, address, sizeof(address));
    snprintf(server->last_client, sizeof(server->last_client), "%s:%u",
        address, (unsigned)ntohs(source->sin_port));
    ++server->subscriptions;
}

void dsu_server_poll(DsuServer *server, const DsuControllerState *state)
{
    (void)state;
    uint8_t packet[DSU_MAX_PACKET_SIZE];
    for (;;) {
        struct sockaddr_in source;
        socklen_t source_length = sizeof(source);
        ssize_t received = recvfrom(server->socket_fd, packet, sizeof(packet),
            0, (struct sockaddr *)&source, &source_length);
        if (received < 0)
            break;
        if (received < DSU_HEADER_SIZE ||
            source_length != sizeof(source) ||
            memcmp(packet, "DSUC", 4) != 0)
            continue;
        uint16_t payload_length = read_u16_le(packet + 6);
        if (payload_length < 4 ||
            payload_length > DSU_MAX_PACKET_SIZE - 16 ||
            (size_t)received <
                (size_t)DSU_DECLARED_HEADER_SIZE + payload_length)
            continue;
        size_t packet_length =
            (size_t)DSU_DECLARED_HEADER_SIZE + payload_length;
        uint32_t received_crc = read_u32_le(packet + 8);
        uint32_t calculated_crc = packet_crc32(packet, packet_length);
        if (calculated_crc != received_crc)
            continue;
        uint32_t type = read_u32_le(packet + 16);
        const uint8_t *payload = packet + DSU_HEADER_SIZE;
        size_t payload_size = (size_t)payload_length - 4;
        if (type == DSU_MSG_VERSION)
            handle_version(server, &source);
        else if (type == DSU_MSG_PORT_INFO)
            handle_port_info(server, &source, payload, payload_size);
        else if (type == DSU_MSG_PAD_DATA)
            handle_subscription(server, &source, payload, payload_size);
    }
}

void dsu_server_broadcast(DsuServer *server, const DsuControllerState *state)
{
    uint64_t now = clock_ms();
    for (unsigned i = 0; i < DSU_MAX_CLIENTS; ++i) {
        DsuClient *client = &g_clients[i];
        if (!client->active || !client->subscribed ||
            now - client->last_seen_ms > DSU_SUBSCRIPTION_TIMEOUT_MS)
            continue;
        uint8_t packet[DSU_HEADER_SIZE + 80] = {0};
        uint8_t *data = packet + DSU_HEADER_SIZE;
        set_shared_controller_info(server, data, 0, state->connected);
        data[11] = state->connected ? 1 : 0;
        write_u32_le(data + 12, ++client->packet_number);
        data[16] = state->button_masks[0];
        data[17] = state->button_masks[1];
        data[18] = state->home_button;
        data[19] = state->touch_button;
        data[20] = state->left_stick_x;
        data[21] = state->left_stick_y;
        data[22] = state->right_stick_x;
        data[23] = state->right_stick_y;
        memcpy(data + 24, state->analog_buttons, 12);
        for (unsigned touch_index = 0; touch_index < 2; ++touch_index) {
            uint8_t *touch = data + 36 + touch_index * 6;
            const DsuTouch *source = &state->touches[touch_index];
            touch[0] = source->active ? 1 : 0;
            touch[1] = source->id;
            write_u16_le(touch + 2, source->x);
            write_u16_le(touch + 4, source->y);
        }
        write_u64_le(data + 48, state->motion_timestamp_us);
        if (state->motion_valid) {
            write_float_le(data + 56, state->acceleration[0]);
            write_float_le(data + 60, state->acceleration[1]);
            write_float_le(data + 64, state->acceleration[2]);
            write_float_le(data + 68, state->angular_velocity[0]);
            write_float_le(data + 72, state->angular_velocity[1]);
            write_float_le(data + 76, state->angular_velocity[2]);
        }
        finish_packet(packet, server->server_id, DSU_MSG_PAD_DATA, 80);
        send_packet(server, &client->address, packet, sizeof(packet));
    }
}
