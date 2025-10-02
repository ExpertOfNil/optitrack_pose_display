#include <raylib.h>
#include <raymath.h>
#include <stdio.h>

void print_Vector2(Vector2 v) { printf("[%10.4f, %10.4f]\n", v.x, v.y); }

void print_Matrix(Matrix m) {
    float *x = (float *)&m;
    printf("[\n");
    printf("    [%10.4f, %10.4f, %10.4f, %10.4f]\n", x[0], x[1], x[2], x[3]);
    float *y = x + 4;
    printf("    [%10.4f, %10.4f, %10.4f, %10.4f]\n", y[0], y[1], y[2], y[3]);
    float *z = y + 4;
    printf("    [%10.4f, %10.4f, %10.4f, %10.4f]\n", z[0], z[1], z[2], z[3]);
    float *w = z + 4;
    printf("    [%10.4f, %10.4f, %10.4f, %10.4f]\n", w[0], w[1], w[2], w[3]);
    printf("]\n");
}

void draw_arrow_between(Vector3 start, Vector3 end, float thk, Color color) {
    DrawCylinderEx(start, end, thk/2.0f, thk/2.0f, 10, color);
}

void draw_arrow(Vector3 position, Vector3 direction, float scale, float thk,
                Color color) {
    direction = Vector3Scale(Vector3Normalize(direction), scale);
    Vector3 end = {position.x + direction.x, position.y + direction.y,
                   position.z + direction.z};
    draw_arrow_between(position, end, thk, color);
}

void draw_axis_system(Matrix xform, float scale, float thk) {
    Vector3 origin = {xform.m12, xform.m13, xform.m14};
    Vector3 x_axis_end = Vector3Transform((Vector3){scale, 0.0f, 0.0f}, xform);
    Vector3 y_axis_end = Vector3Transform((Vector3){0.0f, scale, 0.0f}, xform);
    Vector3 z_axis_end = Vector3Transform((Vector3){0.0f, 0.0f, scale}, xform);

    draw_arrow_between(origin, x_axis_end, thk, RED);
    draw_arrow_between(origin, y_axis_end, thk, GREEN);
    draw_arrow_between(origin, z_axis_end, thk, BLUE);

    DrawSphere(origin, 1.5f * thk, LIGHTGRAY);
}
