// A bounded byte-exact vertex cache in a ring buffer's reserved prefix. Pages are immutable until
// every submission reading them has finished. Guest writes need no journal or new code-library ABI:
// every lookup compares all source bytes, including writes without a flush. With mapped cached
// storage the resident bytes themselves are the snapshot: one copy on a miss, none on a hit.
#pragma once

#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mh4n/types.h"

namespace mh4n::gpu::native {

class ResidentVertices {
public:
    static constexpr size_t kTail = 16;  // VertexBuffer::CopyTo's zero tail
    static constexpr size_t kPageBytes = 256 * 1024;
    struct Allocation {
        size_t offset = 0;
        bool uploaded = false;
    };

    explicit ResidentVertices(size_t bytes, size_t page_bytes = kPageBytes)
        : page_bytes_(std::max<size_t>(page_bytes, 16) & ~size_t{15}),
          pages_(bytes / page_bytes_), owned_(pages_.size() * page_bytes_), snapshot_(owned_) {}

    // Storage must outlive the cache and may only be read by the GPU. Callers flush
    // uploaded allocations; the page lifetime rules protect neighbouring cache atoms.
    explicit ResidentVertices(std::span<u8> storage, size_t page_bytes = kPageBytes)
        : page_bytes_(std::max<size_t>(page_bytes, 16) & ~size_t{15}),
          pages_(storage.size() / page_bytes_), snapshot_(storage.first(pages_.size() * page_bytes_)) {}

    ResidentVertices(const ResidentVertices&) = delete;
    ResidentVertices& operator=(const ResidentVertices&) = delete;

    // Between BeginRecording and Submitted, Get pins every returned page to the current recording.
    // A full cache falls back to streaming; it never waits for the GPU. Offsets refer to the prefix.
    std::optional<Allocation> Get(std::span<const u8> source, u64 completed) {
        return Acquire(source, completed, 0, 0);
    }

    struct IndexAllocation {
        size_t offset, bytes;
        u32 triangles;
        bool uploaded;
    };

    // Store the aligned raw list, its triangle table and the kept count in one immutable allocation.
    // The table depends only on these bytes, topology and index width, never on uniforms or base vertex.
    template <class Build>
    std::optional<IndexAllocation> GetIndices(std::span<const u8> source, u64 completed, u32 form,
                                               u32 max_triangles, Build build) {
        if (source.size() > page_bytes_ || max_triangles > page_bytes_ / 4) return std::nullopt;
        const size_t padded = (source.size() + 3) & ~size_t{3};
        const size_t bytes = padded + 4 * size_t{max_triangles};
        // Use the first word of the reserved tail for the count, outside both shader inputs.
        const auto allocation = Acquire(source, completed, form + 1, bytes - source.size());
        if (!allocation) return std::nullopt;
        u8* const data = snapshot_.data() + allocation->offset;
        u32 kept;
        if (allocation->uploaded) {
            kept = build(static_cast<const u8*>(data), reinterpret_cast<u32*>(data + padded));
            std::memcpy(data + bytes, &kept, sizeof(kept));
        } else {
            std::memcpy(&kept, data + bytes, sizeof(kept));
        }
        return IndexAllocation{allocation->offset, bytes + sizeof(kept), kept, allocation->uploaded};
    }

private:
    std::optional<Allocation> Acquire(std::span<const u8> source, u64 completed, u32 tag, size_t extra) {
        if (source.empty() || pages_.empty() || source.size() > page_bytes_ - kTail ||
            extra > page_bytes_ - kTail - source.size()) return std::nullopt;
        const Key key{source.data(), source.size(), tag, extra};
        if (const auto it = entries_.find(key); it != entries_.end()) {
            const size_t offset = it->second;
            if (std::memcmp(snapshot_.data() + offset, source.data(), source.size()) == 0) {
                pages_[offset / page_bytes_].pending = true;
                return Allocation{offset, false};
            }
        }
        const size_t size = (source.size() + extra + kTail + 15) & ~size_t{15};
        if (size > page_bytes_) return std::nullopt;
        if (pages_[current_].used + size > page_bytes_) current_ = (current_ + 1) % pages_.size();
        for (size_t tried = 0; tried < pages_.size(); ++tried) {
            Page& page = pages_[current_];
            // Flush may cover neighbouring noncoherent memory atoms. Do not append
            // to a page while an earlier submission can still read any of its bytes.
            if (page.ready > completed) {
                current_ = (current_ + 1) % pages_.size();
                continue;
            }
            if (page.used + size > page_bytes_) {
                if (page.pending) {
                    current_ = (current_ + 1) % pages_.size();
                    continue;
                }
                // A key can now name a newer allocation on another page. Only erase this page's.
                for (const auto& [old_key, offset] : page.keys) {
                    const auto it = entries_.find(old_key);
                    if (it != entries_.end() && it->second == offset) entries_.erase(it);
                }
                page.keys.clear();
                page.used = 0;
            }
            const size_t offset = current_ * page_bytes_ + page.used;
            std::memcpy(snapshot_.data() + offset, source.data(), source.size());
            std::memset(snapshot_.data() + offset + source.size(), 0, size - source.size());
            page.used += size;
            page.pending = true;
            page.keys.emplace_back(key, offset);
            entries_[key] = offset;
            return Allocation{offset, true};
        }
        return std::nullopt;
    }

public:
    // Stamp hits too: reusing a buffer in a later submission extends its GPU lifetime.
    void Submitted(u64 ready) {
        for (Page& page : pages_) {
            if (page.pending) page.ready = std::max(page.ready, ready);
            page.pending = false;
        }
    }

    std::span<const u8> Data(size_t offset, size_t bytes) const {
        return std::span<const u8>(snapshot_).subspan(offset, bytes);
    }
    size_t Size() const { return snapshot_.size(); }

private:
    struct Key {
        const u8* source = nullptr;
        size_t bytes = 0;
        u32 tag = 0;
        size_t extra = 0;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        size_t operator()(const Key& key) const {
            return std::hash<const u8*>{}(key.source) ^ (key.bytes * size_t{0x9e3779b9}) ^ key.tag ^ (key.extra << 8);
        }
    };
    struct Page {
        size_t used = 0;
        u64 ready = 0;
        bool pending = false;
        std::vector<std::pair<Key, size_t>> keys;
    };
    const size_t page_bytes_;
    std::vector<Page> pages_;
    std::vector<u8> owned_;
    std::span<u8> snapshot_;
    std::unordered_map<Key, size_t, Hash> entries_;
    size_t current_ = 0;
};

}  // namespace mh4n::gpu::native
