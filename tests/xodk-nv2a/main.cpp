#include <cstring>
#include <platforms/xodk/pbkit/pbkit.h>
#include <renderers/xbox/swizzle.h>
namespace gpu = xodk::graphics::gpu;
namespace shader = xodk::graphics::shader;
int main() {
    if (!XVideoSetMode(640, 480, 32, 0)) return 1;
    pb_size(1024 * 1024);
    pb_set_color_format(NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8, false);
    if (pb_init()) return 2;
    pb_show_front_screen();
    auto *tex = static_cast<uint32_t *>(MmAllocateContiguousMemoryEx(64, 0, MAXRAM, 0, PAGE_WRITECOMBINE));
    if (!tex) return 3;
    const auto fill = [&] {uint32_t linear[16];for(int y=0;y<4;++y)for(int x=0;x<4;++x)linear[y*4+x]=y<2?(x<2?0x800000ff:0x8000ff00):(x<2?0x80ffffff:0x80000000);
 swizzle_rect(reinterpret_cast<const uint8_t*>(linear),4,4,reinterpret_cast<uint8_t*>(tex),16,4); };
    fill();
    shader::VertexProgram program;
    shader::PixelSetup pixels;
    if (program.Assemble("vs.1.1\nmov oPos, v0\nmov oT0, v9\n") != shader::AssembleResult::SUCCESS) return 4;
    if (pixels.Assemble("ps.1.1\ntex t0\nmov r0, t0\n") != shader::AssembleResult::SUCCESS) return 5;
    if (!program.Load()) return 6;
    program.Bind();
    pixels.Bind();
    for (int frame = 0;; ++frame) {
        pb_wait_for_vbl();
        pb_reset();
        pb_target_back_buffer();
        pb_fill(0, 0, 640, 480, 0xffff0000);
        auto *p = pb_begin();
        gpu::PushBuffer push(p);
        for (unsigned i = 0; i < 16; ++i)
            push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(i), gpu::VertexFormat::FLOAT, 0, 0);
        push.SetCullFaceEnabled(false).SetAlphaTestEnabled(false).SetDepthTestEnabled(false).SetBlendEnabled(true).SetBlendSourceFactor(gpu::BlendFactor::SOURCE_ALPHA).SetBlendDestinationFactor(gpu::BlendFactor::ONE_MINUS_SOURCE_ALPHA);
        push.SetTextureOffset(0, static_cast<uint32_t>(MmGetPhysicalAddress(tex)))
            .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, 2, 2, 0)
            .SetTexturePitch(0, 16)
            .SetTextureImageRectangle(0, 4, 4)
            .SetTextureAddress(0, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false, false)
            .SetTextureControl0(0, true, 0, 0xfff)
            .Method(NV097_SET_TEXTURE_FILTER, 0x02022000);
        for (unsigned i = 1; i < 4; ++i)
            push.SetTextureControl0(i, false, 0, 0xfff);
        push.Method(NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_QUADS);
        const float v[4][4] = {{-0.5f, -0.5f, 0, 0}, {0.5f, -0.5f, 1, 0}, {0.5f, 0.5f, 1, 1}, {-0.5f, 0.5f, 0, 1}};
        for (auto &a : v) {
            push.SetVertexData(gpu::VertexAttribute::TEXTURE0, a[2], a[3]);
            push.SetVertexData(gpu::VertexAttribute::POSITION, a[0], a[1], 0.0f, 1.0f);
        }
        push.Method(NV097_SET_BEGIN_END, 0);
        pb_end(push.Cursor());
        pb_wait_until_gr_not_busy();
        const auto fence = gpu::InsertFence();
        bool synced = gpu::WaitForFence(fence, 1000);
        gpu::ClearOverlay();
        gpu::PrintOverlay("NV2A adapter: frame %d\n", frame);
        gpu::PrintOverlay("swizzled texture + alpha blend\n");
        gpu::PrintOverlay("fence sync: %s\n", synced ? "PASS" : "FAIL");
        gpu::DrawOverlay();
        while (pb_finished()) {
        }
        if (frame == 60) {
            pb_wait_until_gr_not_busy();
            MmFreeContiguousMemory(tex);
            tex = static_cast<uint32_t *>(MmAllocateContiguousMemoryEx(64, 0, MAXRAM, 0, PAGE_WRITECOMBINE));
            if (!tex) return 7;
            fill();
        }
    }
}
