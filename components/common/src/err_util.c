#include "err_util.h"

#include "esp_err.h"

const char *err_util_to_name(esp_err_t err)
{
    return esp_err_to_name(err);
}
