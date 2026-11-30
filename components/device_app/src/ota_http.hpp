#pragma once

#include "esp_http_server.h"

namespace c3::device
{
esp_err_t ota_http_request(httpd_req_t* request);
void ota_http_stopped();
}
