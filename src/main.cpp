#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <fstream>
#include <sstream>
#include <vector>

#include "draw_helpers.c"
#include "raylib.h"
#include "raymath.h"
#define WIN_W 1920
#define WIN_H 1080

struct Vec3 {
    float x, y, z;
};
struct Quat {
    float x, y, z, w;
};
struct Pose {
    uint32_t frame;
    Vec3 position;
    Quat rotation;
};

int parse_pose_csv(const char* fname, std::vector<Pose>& poses) {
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
            poses.push_back(pose);
        }
    }

    file.close();
    return EXIT_SUCCESS;
}

int main(int argc, char** argv) {
    std::vector<Pose> poses;
    if (parse_pose_csv("ot_poses.csv", poses) != EXIT_SUCCESS) {
        return EXIT_FAILURE;
    }

    InitWindow(WIN_W, WIN_H, "Orientation");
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
    while (!WindowShouldClose()) {
        Pose* pose = &poses[frame % poses.size()];
        original_qrot.x = pose->rotation.x;
        original_qrot.y = pose->rotation.y;
        original_qrot.z = pose->rotation.z;
        original_qrot.w = pose->rotation.w;
        original = QuaternionToMatrix(original_qrot);

        corrected_qrot.x = -pose->rotation.z;
        corrected_qrot.y = -pose->rotation.y;
        corrected_qrot.z = pose->rotation.x;
        corrected_qrot.w = pose->rotation.w;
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
