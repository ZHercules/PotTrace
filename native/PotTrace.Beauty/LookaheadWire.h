#pragma once
#include "Lookahead.h"

namespace pottrace::beauty::lookahead {
// One private, page-file backed mapping inherited only by this worker.
// Only the broker touches the source handle. Neither the file identity nor
// any user, clock, or authorization data is accepted back from the worker.
struct Wire {
    static constexpr unsigned signature=0x50444c31;
    static constexpr unsigned chunk=256*1024;
    unsigned magic;
    HANDLE readDone,frameDone;
    int64_t size;
    volatile LONG64 mediaUs,leadUs,durationUs;
    volatile LONG stopped;
    // Serialized IStream producer and a single broker consumer.
    volatile LONG requested;
    int64_t offset;
    unsigned count;
    unsigned char bytes[chunk];
    // Single output slot. The worker releases its decode sample before
    // posting, even if the broker is busy with a disk request.
    volatile LONG ready;
    Frame frame;
};
}
