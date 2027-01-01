// Written by tools/native/rhi_patches.py apply. Do not edit.
#pragma once

namespace mh4n_rhi_plume {
inline constexpr const char* kPlumeCommit = "0ce184b19270e49236afbb74052a6b267494b86b";
inline constexpr unsigned kPatchCount = 26;
inline constexpr const char* kPatchFiles[] = {
    "01-p7-mutable-format-zero-attachment.diff",
    "02-p2-fragment-shader-interlock.diff",
    "03-p3-per-wait-stage-mask.diff",
    "04-p7b-general-attachment-layout.diff",
    "05-p3b-timeline-semaphores.diff",
    "06-p4-pipeline-cache-renderpass-cache.diff",
    "07-p5-blend-constants.diff",
    "08-surfaces-and-device-requirements.diff",
    "09-device-and-enabled-features.diff",
    "10-dynamic-stencil-state.diff",
    "11-formats-and-format-query.diff",
    "12-custom-border-colour.diff",
    "13-dynamic-uniform-buffers.diff",
    "14-host-vulkan-loader.diff",
    "15-render-area.diff",
    "16-shared-memory-extensions.diff",
    "17-depth-clear-load-op.diff",
    "18-allocator-block-size.diff",
    "19-queue-global-priority.diff",
    "20-color-clear-load-op.diff",
    "21-implied-transfer-queue.diff",
    "22-pipeline-results.diff",
    "23-submit-result.diff",
    "24-vulkan-1.1-instance.diff",
    "25-win32-shared-memory.diff",
    "26-negotiate-vulkan-instance-version.diff"
};
}  // namespace mh4n_rhi_plume
