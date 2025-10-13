#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>
#include <time.h>
#include <stdio.h>
#include <stdarg.h>

#ifndef LOG_LEVEL
#define LOG_LEVEL 1
#endif

#ifndef DEFAULT_POSE_ADDR
#define DEFAULT_POSE_ADDR "127.0.0.1"
#endif

#ifndef DEFAULT_POSE_PORT
#define DEFAULT_POSE_PORT 5353
#endif

#define POSE_PRINT_FORMAT \
    "[%010d] %9.3f, %9.3f, %9.3f,%9.3f, %9.3f, %9.3f, %9.3f\n"

struct Vec3 {
    float x, y, z;
};

struct Quat {
    float x, y, z, w;
};

struct StringView {
    char* base;
    uint32_t count;
};

struct Pose {
    uint32_t frame;
    Vec3 position;
    Quat rotation;
};

inline const char* get_timestamp() {
    static char timestamp[20];
    time_t now = time(nullptr);
    struct tm* timeinfo = localtime(&now);
    strftime(timestamp, sizeof(timestamp), "%H:%M:%S", timeinfo);
    return timestamp;
}

inline void log_message(
    int log_level, const char* level_str, const char* format, ...
) {
    if (log_level < LOG_LEVEL) return;

    va_list args;
    va_start(args, format);

    printf("[%s] %s: ", get_timestamp(), level_str);
    vprintf(format, args);
    printf("\n");
    fflush(stdout);

    va_end(args);
}

#define LOG_TRACE(format, ...) log_message(0, "TRACE", format, ##__VA_ARGS__)
#define LOG_DEBUG(format, ...) log_message(1, "DEBUG", format, ##__VA_ARGS__)
#define LOG_INFO(format, ...) log_message(2, "INFO", format, ##__VA_ARGS__)
#define LOG_WARN(format, ...) log_message(3, "WARN", format, ##__VA_ARGS__)
#define LOG_ERROR(format, ...) log_message(4, "ERROR", format, ##__VA_ARGS__)

#endif /* COMMON_H */
