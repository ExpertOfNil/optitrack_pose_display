#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include "common.h"

#define IP_ADDR_MAX_SIZE 22

struct IpV4Addr {
    uint32_t addr;
    uint16_t port;
};

void IpV4Addr_print(IpV4Addr* ip) {
    uint8_t parts[4] = {0};
    parts[0] = (uint8_t)(ip->addr >> 24);
    parts[1] = (uint8_t)(ip->addr >> 16);
    parts[2] = (uint8_t)(ip->addr >> 8);
    parts[3] = (uint8_t)(ip->addr);
    printf("IP: %d.%d.%d.%d:%d\n", parts[0], parts[1], parts[2], parts[3],
           ip->port);
}

uint16_t StringView_to_u16(StringView* str) {
    uint32_t result = 0;
    for (uint32_t i = 0; i < str->count; ++i) {
        char c = str->base[i];
        if (c < '0' || c > '9') {
            fprintf(stderr, "Found invalid char %c in IP address %*.s\n", c,
                    str->count, str->base);
            return -1;
        }
        result = result * 10 + (str->base[i] - '0');
        if (result > 65535) {
            fprintf(stderr, "Overflow Error: result = %d", result);
            return -1;
        }
    }
    return (uint16_t)result;
}

uint8_t StringView_to_u8(StringView* str) {
    uint16_t result = StringView_to_u16(str);
    if (result > 255) {
        fprintf(stderr, "Overflow Error: result = %d", result);
        return -1;
    }
    return (uint8_t)result;
}

int32_t parse_ip(IpV4Addr* ip_addr, char* ip_str) {
    uint32_t size = strlen(ip_str);
    if (size < 12 || size > 20) {
        fprintf(stderr, "Invalid IP address: %s\n", ip_str);
        return -1;
    }
    uint32_t addr_part = 3;
    StringView ip_str_view = {
        .base = ip_str,
    };
    for (uint32_t i = 0; i < size; ++i) {
        char c = ip_str[i];
        // Reached the end of an address component
        if (c == '.') {
            ip_addr->addr |=
                (uint32_t)(StringView_to_u8(&ip_str_view) << (8 * addr_part--));
            // Advance to the char after the period
            ip_str_view.base = &ip_str[i + 1];
            ip_str_view.count = 0;
            continue;
        }
        // Reached the end of an address component.  Rest is port.
        if (c == ':') {
            // Ensure we are ready for the last part of the address and the port
            if (addr_part != 0) {
                fprintf(stderr, "Invalid IP address: %s\n", ip_str);
                return -1;
            }
            // Ensure there are 4 chars left to be parsed
            uint32_t chars_left = size - (i + 1);
            if (chars_left != 4) {
                fprintf(stderr, "Invalid IP address: %s\n", ip_str);
                return -1;
            }

            // Extract the last part of the address
            ip_addr->addr |= (uint32_t)StringView_to_u8(&ip_str_view);
            ip_str_view.base = &ip_str[i + 1];
            ip_str_view.count = chars_left;
            addr_part--;

            // Extract the port
            ip_addr->port = StringView_to_u16(&ip_str_view);
            break;
        }
        if (addr_part < 0) {
            fprintf(stderr, "Invalid IP address: %s\n", ip_str);
            return -1;
        }
        ip_str_view.count++;
    }
    return 0;
}
