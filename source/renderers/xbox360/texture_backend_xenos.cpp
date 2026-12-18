#include "renderers/xbox360/texture_backend_xenos.hpp"

#ifdef SE_SMART_TEXTURES

#ifdef __XBOX360__
#include <xsdk/kernel.h>
#endif

namespace se {

PlatformMemoryStatus XenosTextureBackend::queryPlatformMemory() const {
    PlatformMemoryStatus st{};
#ifdef __XBOX360__
    // Pages are 4 KB on Xbox 360 kernel (xsdk/kernel.h).
    MM_QUERY_STATISTICS_RESULT ms{};
    ms.size = sizeof(ms);
    if (MmQueryStatistics(&ms) == STATUS_SUCCESS) {
        st.valid = true;
        st.totalPhysicalBytes = static_cast<size_t>(ms.total_physical_pages) * 4096u;
        st.availableBytes = static_cast<size_t>(ms.title.available_pages) * 4096u;
        st.recommendedHeadroomBytes = 32u * 1024u * 1024u;
    }
#endif
    return st;
}

void XenosTextureBackend::onProjectUnload() {
    // Xbox 360 TexturedQuadXbox360 destructors synchronize cleanly via existing XSDK GPU fence
    // semantics without speculative deferred retirement.
}

} // namespace se

#endif // SE_SMART_TEXTURES
