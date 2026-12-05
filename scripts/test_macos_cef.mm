#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#import <Foundation/Foundation.h>

#include "html_backend_abi.h"

static bool exercise(const HtmlBackendVTable &api, HtmlBackend *backend)
{
    constexpr uint32_t width = 320, height = 200;
    const char url[] = "asset://garrysmod/html/macos-cef-test.html";
    const char page[] = R"HTML(<!doctype html><meta charset="utf-8">
<body style="background:#2d5577;margin:0">
<input id="field" style="position:absolute;top:10px;left:10px">
<script>
document.getElementById('field').addEventListener('input', function () {
  probe.report('input:' + this.value);
});
probe.report('ready', result => probe.report('reply:' + result));
</script>)HTML";

    HtmlView *view = api.view_create(backend, width, height);
    if (!view)
        return false;
    api.register_js(view, "probe", "report");
    api.navigate(view, url);
    bool asset = false, replied = false, painted = false, sentKey = false, typed = false;
    const auto deadline = SDL_GetTicks64() + 20000;
    while (SDL_GetTicks64() < deadline && !(asset && replied && painted && typed)) {
        @autoreleasepool {
            SDL_PumpEvents();
            api.pump(backend);
            HtmlEvent event;
            while (api.poll(view, &event)) {
                if (event.type == HTML_EVENT_ASSET_REQUEST) {
                    const bool match = !std::strcmp(event.a, url);
                    asset |= match;
                    api.asset_reply(view, event.id, match ? 200 : 404, "text/html; charset=utf-8",
                        reinterpret_cast<const uint8_t *>(page), match ? sizeof(page) - 1 : 0);
                } else if (event.type == HTML_EVENT_JS_CALL) {
                    if (std::strstr(event.a, "\"ready\""))
                        api.reply(view, event.id, "[42]");
                    replied |= std::strstr(event.a, "\"reply:42\"") != nullptr;
                    typed |= std::strstr(event.a, "\"input:a\"") != nullptr;
                } else if (event.type == HTML_EVENT_LOAD_ERROR || event.type == HTML_EVENT_CONSOLE) {
                    std::fprintf(stderr, "CEF event %u (%d): %s\n", event.type, event.code, event.a);
                }
            }
            HtmlFrame frame;
            if (api.lock_frame(view, &frame)) {
                if (frame.width == width && frame.height == height && frame.stride >= width * 4) {
                    const auto *pixel = frame.pixels + 150 * frame.stride + 300 * 4;
                    painted |= pixel[0] == 0x77 && pixel[1] == 0x55 && pixel[2] == 0x2d && pixel[3] == 255;
                }
                api.unlock_frame(view);
            }
            if (painted && replied && !sentKey) {
                api.mouse(view, HTML_MOUSE_DOWN, 20, 20, 0, HTML_MOD_LEFT_MOUSE, 1, 0);
                api.mouse(view, HTML_MOUSE_UP, 20, 20, 0, 0, 1, 0);
                constexpr int macA = 0, virtualA = 0x41;
                api.key(view, HTML_KEY_DOWN, macA, virtualA, 0, 0);
                api.key(view, HTML_KEY_CHAR, macA, virtualA, 0, 'a');
                api.key(view, HTML_KEY_UP, macA, virtualA, 0, 0);
                sentKey = true;
            }
        }
        SDL_Delay(10);
    }
    std::printf("macOS CEF asset=%d reply=%d pixels=%d input=%d\n", asset, replied, painted, typed);
    std::fflush(stdout);
    api.view_destroy(view);
    return asset && replied && painted && typed;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        std::fprintf(stderr, "Usage: %s BRIDGE HELPER PROFILE\n", argv[0]);
        return 2;
    }
    @autoreleasepool {
        SDL_SetMainReady();
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            std::fprintf(stderr, "SDL Cocoa initialization failed: %s\n", SDL_GetError());
            return 1;
        }
        std::fprintf(stderr, "SDL video driver: %s\n", SDL_GetCurrentVideoDriver());
        void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        if (!library) {
            std::fprintf(stderr, "Cannot load CEF bridge: %s\n", dlerror());
            return 1;
        }
        auto entry = reinterpret_cast<HtmlGetBackendFn>(dlsym(library, "hl2sb_html_get_backend"));
        const auto *api = entry ? entry() : nullptr;
        if (!api || api->abi_version != HL2SB_HTML_ABI_VERSION || api->struct_size < sizeof(*api)) {
            std::fprintf(stderr, "Invalid CEF bridge ABI\n");
            return 1;
        }
        std::fprintf(stderr, "Starting packaged CEF backend\n");
        auto *backend = api->create(argv[3], argv[2]);
        if (!backend) {
            std::fprintf(stderr, "CEF initialization failed\n");
            return 1;
        }
        std::fprintf(stderr, "CEF backend created; exercising browser view\n");
        const bool passed = exercise(*api, backend);
        api->destroy(backend);
        SDL_Quit();
        return passed ? 0 : 1;
    }
}
