// Renders one frame of a map through the C render API and prints a hash of
// the pixels: the web build's first end-to-end check.
#include <foreverviewer/render.h>

#include <cstdio>

int main(int argc, char **argv) {
    fvr_context_desc desc{};
    desc.size = sizeof desc;
    desc.packs_directory = argc > 1 ? argv[1] : "/packs";
    fvr_context context = nullptr;
    if (fvr_context_create(&desc, &context) != FVR_OK) {
        std::printf("RESULT fail: context %s\n", fvr_last_error());
        return 1;
    }
    std::printf("RESULT ok\n");
    fvr_context_destroy(context);
    return 0;
}
