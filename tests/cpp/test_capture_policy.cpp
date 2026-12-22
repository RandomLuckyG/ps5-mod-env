#include "capture_policy.hpp"

#include <stdio.h>

using ps5mod::capture_policy::deletable;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

int main() {
    CHECK(deletable("/user/av_contents/photo/NPXS40087/shot_001.jxr", true));
    CHECK(deletable("/user/av_contents/sdr/a/b/c.png", true));
    CHECK(deletable("/user/av_contents/photo/x.jpg", true));
    CHECK(!deletable("/user/av_contents/photo/x.jxr", false));               // not created by this call: the user's own
    CHECK(!deletable("/user/av_contents/photo/x.mp4", true));                // wrong type
    CHECK(!deletable("/user/av_contents/photo/", true));                     // the folder itself
    CHECK(!deletable("/user/av_contents/photo", true));
    CHECK(!deletable("/user/av_contents/photo/../../system/x.png", true));   // traversal
    CHECK(!deletable("/user/av_contents/photo//x.png", true));
    CHECK(!deletable("/user/av_contents/video/x.png", true));                // other content folder
    CHECK(!deletable("/user/av_contents/photoX/x.png", true));               // prefix trick
    CHECK(!deletable("/data/x.png", true) && !deletable("", true) && !deletable("x.png", true));
    {
        auto v = ps5mod::capture_policy::sidecars("/user/av_contents/photo/N/C/1/a_b.jxr", true);
        CHECK(v.size() == 2 && v[0] == "/user/av_contents/photo/N/C/1/a_b.meta" && v[1] == "/user/av_contents/photo/N/C/1/a_b.dat");
        CHECK(ps5mod::capture_policy::sidecars("/user/av_contents/photo/N/C/1/a_b.jxr", false).empty());
        CHECK(ps5mod::capture_policy::sidecars("/data/a.jxr", true).empty());
    }
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
