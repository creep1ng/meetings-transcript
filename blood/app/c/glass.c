// Translucent toplevels: `ui` asks for an opaque swapchain on standard windows. The executable's
// definitions win over libwgpu_native's, so these calls pass through here on their way there.
// Displays without alpha (some X11 servers) keep the opaque swapchain and its own background.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <webgpu/webgpu.h>

static bool glass;

WGPUStatus wgpuSurfaceGetCapabilities(WGPUSurface surface, WGPUAdapter adapter, WGPUSurfaceCapabilities *caps) {
    static WGPUStatus (*next)(WGPUSurface, WGPUAdapter, WGPUSurfaceCapabilities *);
    if (!next) next = (WGPUStatus (*)(WGPUSurface, WGPUAdapter, WGPUSurfaceCapabilities *))dlsym(RTLD_NEXT, "wgpuSurfaceGetCapabilities");
    WGPUStatus status = next(surface, adapter, caps);
    glass = false;
    if (status == WGPUStatus_Success)
        for (size_t i = 0; i < caps->alphaModeCount; i++) glass |= caps->alphaModes[i] == WGPUCompositeAlphaMode_Premultiplied;
    return status;
}

void wgpuSurfaceConfigure(WGPUSurface surface, const WGPUSurfaceConfiguration *config) {
    static void (*next)(WGPUSurface, const WGPUSurfaceConfiguration *);
    if (!next) next = (void (*)(WGPUSurface, const WGPUSurfaceConfiguration *))dlsym(RTLD_NEXT, "wgpuSurfaceConfigure");
    WGPUSurfaceConfiguration c = *config;
    if (glass && c.alphaMode == WGPUCompositeAlphaMode_Opaque) c.alphaMode = WGPUCompositeAlphaMode_Premultiplied;
    next(surface, &c);
}

WGPURenderPassEncoder wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder enc, const WGPURenderPassDescriptor *d) {
    static WGPURenderPassEncoder (*next)(WGPUCommandEncoder, const WGPURenderPassDescriptor *);
    if (!next) next = (WGPURenderPassEncoder (*)(WGPUCommandEncoder, const WGPURenderPassDescriptor *))dlsym(RTLD_NEXT, "wgpuCommandEncoderBeginRenderPass");
    if (glass && d->colorAttachmentCount == 1 && d->colorAttachments[0].loadOp == WGPULoadOp_Clear) {
        WGPURenderPassColorAttachment ca = d->colorAttachments[0];
        WGPURenderPassDescriptor c = *d;
        ca.clearValue = (WGPUColor){ 0 };
        c.colorAttachments = &ca;
        return next(enc, &c);
    }
    return next(enc, d);
}
