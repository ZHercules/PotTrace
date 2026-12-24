#include "StudioFeedFixture.h"
static Fixture fixture;
extern "C" __declspec(dllexport) Fixture* GetFixture() noexcept { return &fixture; }
extern "C" __declspec(dllexport) int PotTrace_StudioSampleV1(
    void* owner, const unsigned char* data, unsigned w, unsigned h, unsigned stride,
    int matrix, int64_t pts, int64_t duration, int64_t stream) noexcept {
    if (!data) {
        if (h == 1) ++fixture.queries;
        if (h == 2 && owner == fixture.owner) {++fixture.starts;fixture.stream=stream;}
        if (!h && owner == fixture.owner) ++fixture.closes;
        if (!h && w==1 && owner==fixture.owner) ++fixture.flushes;
    } else {
        ++fixture.frames;
        fixture.owner = owner;
        fixture.width = w;
        fixture.height = h;
        fixture.stride = stride;
        fixture.matrix = matrix;
        fixture.pts = pts;
        fixture.duration = duration;
        fixture.stream = stream;
        fixture.marker = *data;
    }
    return fixture.depth;
}
