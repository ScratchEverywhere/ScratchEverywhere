#pragma once
#include <platforms/xbox/compat.hpp>
namespace se_gpu = xodk::graphics::gpu;
struct s_CtxDma {
    uint32_t ChannelID, Inst, Class, isGr;
};
constexpr uintptr_t MAXRAM = 0x03ffafff;
constexpr uint32_t DMA_CLASS_3D = 0x3d, DMA_CHANNEL_PIXEL_RENDERER = 9;
extern "C" unsigned int pb_ColorFmt;
inline void pb_size(size_t n) {
    if (!se_gpu::SetPushBufferSize(n)) std::abort();
}
inline void pb_set_color_format(unsigned f, bool) {
    pb_ColorFmt = f;
    se_gpu::SetColorFormat(f);
}
inline int pb_init() {
    auto r = se_gpu::Initialize();
    return r == se_gpu::InitializeResult::SUCCESS ? 0 : -1;
}
inline void pb_kill() { se_gpu::Shutdown(); }
inline uint32_t *pb_begin() { return se_gpu::BeginPush().Cursor(); }
inline void pb_end(uint32_t *p) { se_gpu::EndPush(se_gpu::PushBuffer(p)); }
inline void pb_push(uint32_t *p, uint32_t cmd, unsigned n) { *p = (n << 18) | cmd; }
inline uint32_t *pb_push1(uint32_t *p, uint32_t cmd, uint32_t v) {
    pb_push(p++, cmd, 1);
    *p++ = v;
    return p;
}
inline bool pb_busy() { return se_gpu::IsBusy(); }
inline void pb_wait_until_gr_not_busy() { se_gpu::WaitForIdle(); }
inline void pb_reset() { se_gpu::RewindPushBuffer(); }
inline unsigned pb_back_buffer_width() { return se_gpu::GetFramebufferWidth(); }
inline unsigned pb_back_buffer_height() { return se_gpu::GetFramebufferHeight(); }
inline unsigned pb_back_buffer_pitch() { return se_gpu::GetFramebufferPitch(); }
inline void pb_target_back_buffer() { se_gpu::TargetBackBuffer(); }
inline void pb_show_front_screen() { se_gpu::ShowFrontBuffer(); }
inline void pb_wait_for_vbl() { (void)se_gpu::WaitForVerticalBlank(); }
inline bool pb_finished() { return !se_gpu::FinishFrame(); }
inline void pb_fill(int x, int y, int w, int h, uint32_t c) { se_gpu::Fill(x, y, w, h, c); }
inline void pb_erase_depth_stencil_buffer(int x, int y, int w, int h) { se_gpu::ClearDepthStencil(x, y, w, h); }
inline void pb_create_dma_ctx(uint32_t handle, uint32_t cls, uint32_t base, uint32_t limit, s_CtxDma *p) {
    auto o = se_gpu::CreateDmaObject(handle == 3 ? 0x5345 : handle, cls, base, limit);
    *p = {o.handle, o.instance, o.objectClass, o.isGraphics};
}
inline void pb_bind_channel(s_CtxDma *p) { se_gpu::BindObject({p->ChannelID, p->Inst, p->Class, p->isGr}); }
