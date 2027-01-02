#include <doctest/doctest.h>

#include <array>
#include <vector>

#include "gpu/native/resident_vertices.h"

using mh4n::u8;
using mh4n::gpu::native::ResidentVertices;

TEST_CASE("resident_vertices/index_tables_are_exact_typed_and_pinned_with_their_lists") {
    ResidentVertices cache(256, 128);
    std::array<u8, 3> indices{1, 2, 3};
    unsigned builds = 0;
    auto build = [&](const u8* bytes, mh4n::u32* table) {
        ++builds;
        table[0] = 0;
        return bytes[0] == bytes[1] ? 0u : 1u;
    };
    const auto first = cache.GetIndices(indices, 0, 17, 1, build);
    REQUIRE(first.has_value());
    CHECK(first->triangles == 1);
    CHECK(first->bytes == 12);
    CHECK(cache.Data(first->offset, 4)[3] == 0);
    cache.Submitted(1);
    const auto hit = cache.GetIndices(indices, 0, 17, 1, build);
    REQUIRE(hit.has_value());
    CHECK_FALSE(hit->uploaded);
    CHECK(hit->offset == first->offset);
    CHECK(builds == 1);
    const auto other = cache.GetIndices(indices, 0, 21, 1, build);
    REQUIRE(other.has_value());
    CHECK(other->offset != first->offset);
    indices[0] = 2;
    const auto changed = cache.GetIndices(indices, 0, 17, 1, build);
    REQUIRE(changed.has_value());
    CHECK(changed->triangles == 0);
    CHECK(cache.Data(first->offset, 1)[0] == 1);
    CHECK(builds == 3);
    cache.Submitted(2);
    indices[0] = 3;
    CHECK_FALSE(cache.GetIndices(indices, 1, 17, 1, build));  // hit extended the first page's lifetime
    CHECK_FALSE(cache.GetIndices(indices, 2, 17, 32, build)); // table plus tail cannot fit
    CHECK(cache.GetIndices(indices, 2, 17, 1, build).has_value());
}

TEST_CASE("resident_vertices/mapped_storage_is_written_once_and_tracks_exact_guest_changes") {
    std::array<u8, 256> mapped;
    mapped.fill(0xCD);
    ResidentVertices cache(std::span<u8>(mapped), 128);
    std::array<u8, 32> guest{};
    guest[7] = 42;
    const auto first = cache.Get(guest, 0);
    REQUIRE(first);
    CHECK(first->uploaded);
    CHECK(mapped[first->offset + 7] == 42);
    for (size_t i = 0; i < ResidentVertices::kTail; ++i) CHECK(mapped[first->offset + guest.size() + i] == 0);
    const auto before = mapped;
    const auto hit = cache.Get(guest, 0);
    REQUIRE(hit);
    CHECK_FALSE(hit->uploaded);
    CHECK(mapped == before);
    cache.Submitted(2);
    guest[7] = 99;
    const auto changed = cache.Get(guest, 0);
    REQUIRE(changed);
    CHECK(changed->offset != first->offset);
    CHECK(mapped[first->offset + 7] == 42);
    CHECK(mapped[changed->offset + 7] == 99);
    cache.Submitted(3);
    std::array<u8, 32> other{};
    CHECK_FALSE(cache.Get(other, 0));  // both pages are in flight, including the mapped version
}

TEST_CASE("resident_vertices/exact_checks_detect_unflushed_guest_writes_and_keep_old_versions") {
    ResidentVertices cache(256, 128);
    std::array<u8, 32> guest{};
    const auto first = cache.Get(guest, 0);
    REQUIRE(first);
    CHECK(first->uploaded);
    const auto hit = cache.Get(guest, 0);
    REQUIRE(hit);
    CHECK_FALSE(hit->uploaded);
    CHECK(hit->offset == first->offset);
    guest[17] = 42;  // no flush notification
    const auto changed = cache.Get(guest, 0);
    REQUIRE(changed);
    CHECK(changed->uploaded);
    CHECK(changed->offset != first->offset);
    CHECK(cache.Data(first->offset, guest.size())[17] == 0);
    CHECK(cache.Data(changed->offset, guest.size())[17] == 42);
    for (const u8 byte : cache.Data(changed->offset + guest.size(), ResidentVertices::kTail)) CHECK(byte == 0);
}

TEST_CASE("resident_vertices/reuse_extends_lifetime_and_full_cache_streams_without_waiting") {
    ResidentVertices cache(128, 64);
    std::array<u8, 32> a{}, b{}, c{};
    a[0] = 1; b[0] = 2; c[0] = 3;
    REQUIRE(cache.Get(a, 0));
    cache.Submitted(1);
    REQUIRE(cache.Get(b, 0));
    cache.Submitted(2);
    CHECK_FALSE(cache.Get(c, 0));  // both pages still in use
    const auto hit = cache.Get(a, 1);
    REQUIRE(hit);
    CHECK_FALSE(hit->uploaded);
    CHECK_FALSE(cache.Get(c, 1));  // even though a's old submission finished: this recording uses it
    cache.Submitted(3);
    CHECK_FALSE(cache.Get(c, 1));
    const auto next = cache.Get(c, 2);  // b is now reusable
    REQUIRE(next);
    CHECK(next->uploaded);
    CHECK(next->offset != hit->offset);
    CHECK(cache.Data(hit->offset, 1)[0] == 1);
}

TEST_CASE("resident_vertices/page_eviction_does_not_erase_a_newer_version_on_another_page") {
    ResidentVertices cache(128, 64);
    std::array<u8, 32> a{}, b{};
    REQUIRE(cache.Get(a, 0));
    cache.Submitted(1);
    a[0] = 99;
    const auto newer = cache.Get(a, 0);
    REQUIRE(newer);
    cache.Submitted(2);
    REQUIRE(cache.Get(b, 1));  // evicts a's older page
    const auto hit = cache.Get(a, 1);
    REQUIRE(hit);
    CHECK_FALSE(hit->uploaded);
    CHECK(hit->offset == newer->offset);
}

TEST_CASE("resident_vertices/in_flight_pages_are_not_appended_to_even_when_space_remains") {
    ResidentVertices cache(128, 128);
    std::array<u8, 16> a{}, b{};
    const auto first = cache.Get(a, 0);
    REQUIRE(first);
    cache.Submitted(1);
    CHECK_FALSE(cache.Get(b, 0));
    const auto hit = cache.Get(a, 0);
    REQUIRE(hit);
    CHECK_FALSE(hit->uploaded);
    const auto next = cache.Get(b, 1);
    REQUIRE(next);
    CHECK(next->uploaded);
    CHECK(next->offset != first->offset);
}

TEST_CASE("resident_vertices/capacity_and_alignment_are_bounded") {
    ResidentVertices disabled(0);
    std::array<u8, 1> a{};
    CHECK_FALSE(disabled.Get(a, 0));
    ResidentVertices cache(128, 64);
    CHECK_FALSE(cache.Get({}, 0));
    std::array<u8, 49> too_big{};
    CHECK_FALSE(cache.Get(too_big, 0));
    std::vector<std::array<u8, 1>> sources(4);
    for (auto& source : sources) {
        const auto alloc = cache.Get(source, 0);
        REQUIRE(alloc);
        CHECK(alloc->offset % 16 == 0);
        CHECK(alloc->offset + 1 + ResidentVertices::kTail <= cache.Size());
    }
    CHECK_FALSE(cache.Get(a, 0));  // all pages belong to the unsubmitted recording
    cache.Submitted(0);  // an abandoned/failed submission releases the pages
    CHECK(cache.Get(a, 0));
}
