#include "../hv/hvmem.hpp"

#include <cassert>
#include <cstdio>

namespace {
    struct backing {
            unsigned pages{};
            bool ready{}, release_allowed{true}, retain_allowed{true}, fail_prepare{}, fail_release{};
            unsigned prepares{}, releases{};
    };

    bool prepare(void *ctx) {
        auto &b = *static_cast<backing *>(ctx);
        ++b.prepares;
        b.pages = 3;
        b.ready = !b.fail_prepare;
        return b.ready;
    }
}  // namespace

int main() {
    backing data;
    syle::mem_coord consumers({&data, &data,
                               [](void *ctx) {
                                   return static_cast<backing *>(ctx)->release_allowed;
                               },
                               [](void *ctx) {
                                   return static_cast<backing *>(ctx)->retain_allowed;
                               }});
    assert(consumers.bind_provider(&data));
    syle::hvmem memory({&data,
                        [](void *ctx) {
                            return static_cast<backing *>(ctx)->pages == 0;
                        },
                        [](void *ctx) {
                            return static_cast<backing *>(ctx)->ready;
                        },
                        [](void *) {
                            return false;
                        },
                        [](void *ctx) {
                            auto &b = *static_cast<backing *>(ctx);
                            ++b.releases;
                            if (b.fail_release) {
                                b.pages = 1;
                                return false;
                            }
                            b.pages = 0;
                            b.ready = false;
                            return true;
                        }},
                       consumers);
    assert(memory.closed());
    data.fail_prepare = true;
    assert(!memory.open(prepare, &data));
    assert(memory.query().phase == syle::memory_phase::failed && data.pages == 3);
    data.fail_release = true;
    assert(!memory.try_close() && data.pages == 1);
    data.fail_release = false;
    assert(memory.try_close() && memory.closed());
    data.fail_prepare = false;
    assert(memory.open(prepare, &data) && memory.publish());
    assert(memory.query().generation == 2 && memory.query().published);
    data.release_allowed = false;
    const auto releases = data.releases;
    assert(!memory.try_close() && data.releases == releases);
    data.retain_allowed = false;
    assert(!memory.retain());
    data.retain_allowed = true;
    assert(memory.retain() && memory.reinitialize(prepare, &data));
    assert(memory.query().generation == 3 && memory.query().published);
    assert(!memory.try_close());
    assert(memory.publish() && memory.retain());
    data.fail_prepare = true;
    assert(!memory.reinitialize(prepare, &data));
    assert(memory.query().generation == 4 && memory.query().published);
    assert(memory.query().phase == syle::memory_phase::failed);
    assert(!memory.try_close());
    data.release_allowed = true;
    assert(memory.try_close() && !memory.query().published && memory.closed());
    std::puts(
        "hvmem: independent backing lifecycle, partial failure, consumer exclusion and retained reinitialization PASS");
}
