#include "renderers/xbox/texture_backend_nv2a.hpp"

#ifdef SE_SMART_TEXTURES

#ifdef __XBOX__
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#endif

namespace se {

PlatformMemoryStatus Nv2aTextureBackend::queryPlatformMemory() const {
    PlatformMemoryStatus st{};
#ifdef __XBOX__
    MM_STATISTICS mm{};
    mm.Length = sizeof(mm);
    if (NT_SUCCESS(MmQueryStatistics(&mm))) {
        st.valid = true;
        st.totalPhysicalBytes = static_cast<size_t>(mm.TotalPhysicalPages) * 4096u;
        st.availableBytes = static_cast<size_t>(mm.AvailablePages) * 4096u;
        // Preserve conservative contiguous/driver headroom on 64 MiB retail consoles
        // without interfering with normal 128 MiB headroom or inducing spurious evictions.
        st.recommendedHeadroomBytes = (st.totalPhysicalBytes <= 64u * 1024u * 1024u)
                                          ? (8u * 1024u * 1024u)
                                          : (4u * 1024u * 1024u);
    }
#endif
    return st;
}

void Nv2aTextureBackend::onProjectUnload() {
    // Renderer-owned deferred NV2A texture retirement (s_retiredTextures) outlives project
    // teardown safely and drains at the next GPU sync point.
}

} // namespace se

#endif // SE_SMART_TEXTURES
