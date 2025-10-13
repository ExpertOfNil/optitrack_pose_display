#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include "common.h"
#include "draw_helpers.c"
#include "network.c"
#include "raylib.h"
#include "raymath.h"

#define DEFAULT_ARRAY_CAPACITY 256

#define WIN_W 1920
#define WIN_H 1080

struct PoseArray {
    Pose* items;
    uint32_t count;
    uint32_t capacity;
};

int PoseArray_reserve(PoseArray* arr, size_t capacity) {
    if (capacity > arr->capacity) {
        if (arr->capacity == 0) {
            arr->capacity = DEFAULT_ARRAY_CAPACITY;
        }
        while (capacity > arr->capacity) {
            arr->capacity *= 2;
        }
        arr->items = (Pose*)realloc(arr->items, arr->capacity * sizeof(Pose));
        if (arr->items == NULL) {
            fprintf(stderr, "Out of Memory");
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

int PoseArray_push(PoseArray* arr, Pose new_pose) {
    if (PoseArray_reserve(arr, arr->count + 1) != EXIT_SUCCESS) {
        return EXIT_FAILURE;
    }
    memcpy(&arr->items[arr->count], &new_pose, sizeof(Pose));
    arr->count++;
    return EXIT_SUCCESS;
}

void PoseArray_clear(PoseArray* arr) {
    memset(arr->items, 0, arr->count);
    arr->count = 0;
}

void PoseArray_free(PoseArray* arr) {
    free(arr->items);
    arr->count = 0;
    arr->capacity = 0;
}

struct AppState {
    bool network_enabled;
    struct sockaddr_in sender_addr;
    size_t sender_len;
    int socket_fd;
    uint8_t pose_buffer[DEFAULT_ARRAY_CAPACITY];
};

static AppState g_state = {};

void AppState_init(AppState* app_state) {
    app_state->network_enabled = false;
    app_state->socket_fd = -1;
}

int parse_pose_csv(const char* fname, PoseArray* poses) {
    printf("Parsing %s...\n", fname);
    std::ifstream file(fname);

    if (!file.is_open()) {
        fprintf(stderr, "Failed to open CSV file: %s\n", fname);
        return EXIT_FAILURE;
    }

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty()) continue;

        std::stringstream ss(line);
        std::string token;
        std::vector<std::string> tokens;

        // Parse comma-separated values
        while (std::getline(ss, token, ',')) {
            tokens.push_back(token);
        }

        // Expected format: frame,x,y,z,qx,qy,qz,qw (8 values)
        if (tokens.size() == 8) {
            uint32_t token_idx = 0;
            Pose pose = {};
            pose.frame = std::stoi(tokens[token_idx++]);
            pose.position.x = std::stof(tokens[token_idx++]);
            pose.position.y = std::stof(tokens[token_idx++]);
            pose.position.z = std::stof(tokens[token_idx++]);
            pose.rotation.x = std::stof(tokens[token_idx++]);
            pose.rotation.y = std::stof(tokens[token_idx++]);
            pose.rotation.z = std::stof(tokens[token_idx++]);
            pose.rotation.w = std::stof(tokens[token_idx]);
            PoseArray_push(poses, pose);
        }
    }

    file.close();
    printf("Done parsing %s.\n", fname);
    return EXIT_SUCCESS;
}

int network_setup(char* ip_str, AppState* app_state) {
    IpV4Addr ip = {};
    if (parse_ip(&ip, ip_str) != EXIT_SUCCESS) {
        return EXIT_FAILURE;
    }
    struct sockaddr_in listen_addr = {};
    listen_addr.sin_family = AF_INET;
    listen_addr.sin_addr.s_addr = htonl(ip.addr);
    listen_addr.sin_port = htons(ip.port);

    char ip_addr_str[INET_ADDRSTRLEN] = {};
    if (inet_ntop(
            listen_addr.sin_family,
            &(listen_addr.sin_addr),
            ip_addr_str,
            INET_ADDRSTRLEN
        ) == NULL) {
        LOG_ERROR("Malformed IP address.");
        return EXIT_FAILURE;
    }

    app_state->socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (app_state->socket_fd < 0) {
        LOG_ERROR("Failed to create socket for %s:%d.", ip_addr_str, ip.port);
        return EXIT_FAILURE;
    }
    int reuse = 1;
    if (setsockopt(
            app_state->socket_fd,
            SOL_SOCKET,
            SO_REUSEADDR,
            &reuse,
            sizeof(reuse)
        ) < 0) {
        fprintf(stderr, "Failed to set SO_REUSEADDR");
    }
    app_state->sender_len = sizeof(app_state->sender_addr);
    int bind_err = bind(
        app_state->socket_fd,
        (const struct sockaddr*)&listen_addr,
        sizeof(listen_addr)
    );
    if (bind_err < 0) {
        LOG_ERROR(
            "[%d] Failed to bind to %s:%d.", bind_err, ip_addr_str, ip.port
        );
        return EXIT_FAILURE;
    }
    memset(app_state->pose_buffer, 0, DEFAULT_ARRAY_CAPACITY);
    LOG_INFO("Listening at %s:%d", ip_addr_str, ip.port);
    return EXIT_SUCCESS;
}

// This assumes that a valid pose is being passed in
int32_t recv_pose(Pose* pose, AppState* app_state) {
    if (pose == NULL) {
        fprintf(stderr, "Cannot use a NULL pose.\n");
        return EXIT_FAILURE;
    }
    int recv_bytes = recvfrom(
        app_state->socket_fd,
        &app_state->pose_buffer,
        sizeof(app_state->pose_buffer),
        MSG_DONTWAIT,
        (struct sockaddr*)&app_state->sender_addr,
        (socklen_t*)&app_state->sender_len
    );
    // Received incomplete packet.  Can be handled, but fail for now.
    if (recv_bytes < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return EXIT_SUCCESS;
        } else {
            LOG_ERROR("Failed recvfrom");
            return EXIT_FAILURE;
        }
    }
    // There is nothing to update
    if (recv_bytes == 0) return EXIT_SUCCESS;
    // Iterate to last complete packet.  We only care about the most recent
    // pose.
    int32_t buffer_index = 0;
    bool pose_updated = false;
    while (recv_bytes >= sizeof(Pose)) {
        pose_updated = true;
        memcpy(pose, &app_state->pose_buffer[buffer_index], sizeof(Pose));
        buffer_index += sizeof(Pose);
        recv_bytes -= sizeof(Pose);
    }

    // TODO (mmckenna): Remove this.  For debugging only.
    if (pose_updated) {
        printf(
            POSE_PRINT_FORMAT,
            pose->frame,
            pose->position.x,
            pose->position.y,
            pose->position.z,
            pose->rotation.x,
            pose->rotation.y,
            pose->rotation.z,
            pose->rotation.w
        );
    }

    uint8_t remainder[sizeof(Pose)] = {};
    if (recv_bytes != 0) {
        LOG_DEBUG("Incomplete packet remaining: %d\n", recv_bytes);
        // TODO (mmckenna): Use a ring buffer
        memcpy(remainder, &app_state->pose_buffer[buffer_index], recv_bytes);
        memset(&app_state->pose_buffer, 0, DEFAULT_ARRAY_CAPACITY);
        memcpy(&app_state->pose_buffer, remainder, recv_bytes);
    }
    return EXIT_SUCCESS;
}

int main(int argc, char** argv) {
    PoseArray poses = {0};
    AppState_init(&g_state);
    g_state.network_enabled = argc > 1 && (strcmp(argv[1], "-l") == 0 ||
                                           strcmp(argv[1], "--live") == 0);
    LOG_INFO(
        "Network enabled: %s\n", g_state.network_enabled ? "true" : "false"
    );
    if (!g_state.network_enabled) {
        if (parse_pose_csv("ot_poses.csv", &poses) != EXIT_SUCCESS) {
            return EXIT_FAILURE;
        }
    } else {
        char ip_str[IP_ADDR_MAX_SIZE] = {};
        snprintf(
            ip_str,
            IP_ADDR_MAX_SIZE,
            "%s:%d",
            DEFAULT_POSE_ADDR,
            DEFAULT_POSE_PORT
        );
        network_setup(ip_str, &g_state);
    }

    InitWindow(WIN_W, WIN_H, "Orientation");
    printf("Window initialized.\n");
    SetConfigFlags(FLAG_VSYNC_HINT | FLAG_WINDOW_HIGHDPI);
    Camera3D unmod_camera = {
        .position = {50.0f, 50.0f, 50.0f},
        .target = {0.0f, 0.0f, 0.0f},
        .up = {0.0f, 1.0f, 0.0f},
        .fovy = 60.0f,
        .projection = CAMERA_PERSPECTIVE,
    };
    RenderTexture unmod_texture = LoadRenderTexture(WIN_W / 2, WIN_H);

    Camera3D mod_camera = {
        .position = {50.0f, 50.0f, 50.0f},
        .target = {0.0f, 0.0f, 0.0f},
        .up = {0.0f, 1.0f, 0.0f},
        .fovy = 60.0f,
        .projection = CAMERA_PERSPECTIVE,
    };
    RenderTexture mod_texture = LoadRenderTexture(WIN_W / 2, WIN_H);

    Rectangle split_rect = {
        0.0f,
        0.0f,
        (float)unmod_texture.texture.width,
        (float)-unmod_texture.texture.height
    };
    Rectangle split_border = {
        .x = 0.0f,
        .y = 0.0f,
        .width = split_rect.width,
        .height = -split_rect.height
    };

    Matrix world = MatrixIdentity();
    Matrix original = MatrixIdentity();
    Quaternion original_qrot = QuaternionIdentity();
    Matrix corrected = MatrixIdentity();
    Quaternion corrected_qrot = QuaternionIdentity();

    int font_size = 20;
    Color font_color = Color{0xd7, 0x42, 0xf5, 0xff};
    const char* unmod_text = "Unmodified Rotation";
    int unmod_size = MeasureText(unmod_text, 20);
    const char* mod_text = "Modified Rotation";
    int mod_size = MeasureText(mod_text, 20);

    SetTargetFPS(60);
    uint32_t frame = 0;
    float offset = 15.0f;
    Pose pose = {
        .frame = 0,
        .position = {0.0f, 0.0f, 0.0f},
        .rotation = {0.0f, 0.0f, 0.0f, 1.0f},
    };
    LOG_DEBUG("Starting render loop...");
    while (!WindowShouldClose()) {
        if (!g_state.network_enabled) {
            pose = poses.items[frame % poses.count];
        } else {
            recv_pose(&pose, &g_state);
        }
        original_qrot.x = pose.rotation.x;
        original_qrot.y = pose.rotation.y;
        original_qrot.z = pose.rotation.z;
        original_qrot.w = pose.rotation.w;
        original = QuaternionToMatrix(original_qrot);

        corrected_qrot.x = -pose.rotation.z;
        corrected_qrot.y = -pose.rotation.y;
        corrected_qrot.z = pose.rotation.x;
        corrected_qrot.w = pose.rotation.w;
        corrected = QuaternionToMatrix(corrected_qrot);

        BeginTextureMode(unmod_texture);
        {
            ClearBackground(BLACK);
            BeginMode3D(unmod_camera);
            {
                draw_axis_system(world, 5.0f, 0.3f);
                draw_axis_system(original, 20.0f, 1.0f);
            }
            EndMode3D();
            DrawText(
                unmod_text,
                WIN_W / 4.0f - unmod_size / 2.0f,
                200,
                20,
                font_color
            );
            DrawRectangleLinesEx(split_border, 5.0f, LIGHTGRAY);
        }
        EndTextureMode();

        BeginTextureMode(mod_texture);
        {
            ClearBackground(BLACK);
            BeginMode3D(mod_camera);
            {
                draw_axis_system(world, 5.0f, 0.3f);
                draw_axis_system(corrected, 20.0f, 1.0f);
            }
            EndMode3D();
            DrawText(
                mod_text, WIN_W / 4.0f - mod_size / 2.0f, 200, 20, font_color
            );
            DrawRectangleLinesEx(split_border, 5.0f, LIGHTGRAY);
        }
        EndTextureMode();

        BeginDrawing();
        {
            ClearBackground(BLACK);
            DrawTextureRec(
                unmod_texture.texture, split_rect, {0.0f, 0.0f}, WHITE
            );
            DrawTextureRec(
                mod_texture.texture, split_rect, {WIN_W / 2.0f, 0.0f}, WHITE
            );
        }
        EndDrawing();
        frame++;
    }

    UnloadRenderTexture(unmod_texture);
    UnloadRenderTexture(mod_texture);
    CloseWindow();
    return EXIT_SUCCESS;
}
