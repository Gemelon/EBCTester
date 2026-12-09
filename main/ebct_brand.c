/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Project module "brand": the EBCTester skin (logo colors, logo in the
 * header), the shared stylesheet of the EBCTester pages
 * (/ui/ebct/ebct.css) and the German texts of the project modules in main.
 */

#include <stdint.h>

#include "eng_core.h"
#include "eng_i18n.h"
#include "eng_skins.h"
#include "eng_web.h"
#include "esp_http_server.h"

extern const char skin_css_start[] asm("_binary_ebctester_css_start");
extern const char skin_css_end[] asm("_binary_ebctester_css_end");
extern const uint8_t icon_start[] asm("_binary_brand_icon_png_start");
extern const uint8_t icon_end[] asm("_binary_brand_icon_png_end");
extern const uint8_t logo_start[] asm("_binary_brand_logo_png_start");
extern const uint8_t logo_end[] asm("_binary_brand_logo_png_end");
extern const uint8_t pages_css_start[] asm("_binary_ebct_css_start");
extern const uint8_t pages_css_end[] asm("_binary_ebct_css_end");
extern const char main_de_start[] asm("_binary_ebct_de_json_start");
extern const char main_de_end[] asm("_binary_ebct_de_json_end");

typedef struct {
    const uint8_t *start;
    const uint8_t *end;
    const char *type;
} image_t;

static const image_t icon = {icon_start, icon_end, "image/png"};
static const image_t logo = {logo_start, logo_end, "image/png"};
static const image_t pages_css = {pages_css_start, pages_css_end, "text/css; charset=utf-8"};

/* Serves an embedded file (images, stylesheet). */
static esp_err_t send_image(httpd_req_t *req)
{
    const image_t *image = req->user_ctx;
    httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=86400");
    httpd_resp_set_type(req, image->type);
    return httpd_resp_send(req, (const char *)image->start, image->end - image->start);
}

static const eng_web_route_t routes[] = {
    /* No /favicon.ico here: eng_web registers it itself, and a second
     * handler for the same URI makes the web server fail to start. */
    {.uri = "/ui/ebct/icon.png", .method = HTTP_GET, .handler = send_image, .access = ENG_WEB_ACCESS_PUBLIC,
     .user_ctx = (void *)&icon},
    {.uri = "/ui/ebct/ebct.css", .method = HTTP_GET, .handler = send_image, .access = ENG_WEB_ACCESS_PUBLIC,
     .user_ctx = (void *)&pages_css},
    {.uri = "/ui/ebct/logo.png", .method = HTTP_GET, .handler = send_image, .access = ENG_WEB_ACCESS_PUBLIC,
     .user_ctx = (void *)&logo},
};

static esp_err_t brand_init(void)
{
    esp_err_t err = eng_skins_add_builtin("ebctester", "EBCTester", skin_css_start,
                                          (size_t)(skin_css_end - skin_css_start));
    if (err == ESP_OK) {
        err = eng_i18n_add_catalog("de", main_de_start, (size_t)(main_de_end - main_de_start));
    }
    for (size_t i = 0; err == ESP_OK && i < ENG_ARRAY_SIZE(routes); ++i) {
        err = eng_web_register_route(&routes[i]);
    }
    return err;
}

static const char *const deps[] = {"web", "skins", "i18n", NULL};

static eng_module_t brand_module = {
    .name = "brand",
    .title = "EBCTester design",
    .depends = deps,
    .init = brand_init,
};
ENG_MODULE_REGISTER(brand_module);
