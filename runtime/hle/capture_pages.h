// Every tracked page of the linear heap is a memory mapping of its own (capture.cpp, issue #331).
// Without this a change of a page's protection splits a mapping or merges two, and that, not the
// pages covered, is what an mprotect costs: a benchmark on the RG DS (kernel 6.1.141), one run of
// one page inside a read-only span, 8 to 14 us either way when the mappings merge, and about 2 us
// when they cannot; a write fault 27 us and 14 us. In return a call over a span costs about 0.34 us
// for every page in it, also for one whose protection stays (270 us for 800 pages): a call covers
// the pages it changes and no others.
#ifndef RUNTIME_HLE_CAPTURE_PAGES_H_
#define RUNTIME_HLE_CAPTURE_PAGES_H_

#include <stdint.h>
#include <sys/mman.h>

namespace capture_pages {

// Keeps page `index` of a region, at `page`, apart from its neighbours for good: every other page
// gets MADV_DONTDUMP (man7.org madvise(2)), a flag the protection does not touch, and mappings
// whose flags differ never merge. Nothing else reads the flag here (no core dumps of the guest are
// wanted). One mapping a page: 32768 for the whole linear heap, under the RG DS's
// vm.max_map_count of 65530. False if the kernel refused.
inline bool apart(uint32_t index, void* page) { return (index & 1) == 0 || madvise(page, 4096, MADV_DONTDUMP) == 0; }

}  // namespace capture_pages

#endif  // RUNTIME_HLE_CAPTURE_PAGES_H_
