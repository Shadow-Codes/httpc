#include "http_error_codes.h"
#include <stddef.h>

const codemap_t code_registry[] = {
    {200, "OK"},
    {400, "Bad Request"},
    {403, "Forbidden"},
    {404, "Not Found"},
    {405, "Method Not Allowed"},
    {408, "Request Timeout"},
    {431, "Request Header Fields Too Large"},
    {500, "Internal Server Error"},
    {503, "Service Unavailable"},
    {505, "HTTP Version Not Supported"},
};

const size_t registry_len = sizeof(code_registry) / sizeof(code_registry[0]);
