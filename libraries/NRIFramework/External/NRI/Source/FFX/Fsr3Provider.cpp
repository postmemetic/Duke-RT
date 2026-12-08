#include "ffx_provider_fsr3upscale.h"
#include <FidelityFX/host/backends/vk/ffx_vk.h>

ffxReturnCode_t ffxCreateContext(ffxContext* context, ffxCreateContextDescHeader* desc, const ffxAllocationCallbacks* callbacks) {
    Allocator allocator{callbacks};
    return ffxProvider_FSR3Upscale::Instance.CreateContext(context, desc, allocator);
}

ffxReturnCode_t ffxDestroyContext(ffxContext* context, const ffxAllocationCallbacks* callbacks) {
    Allocator allocator{callbacks};
    return ffxProvider_FSR3Upscale::Instance.DestroyContext(context, allocator);
}

ffxReturnCode_t ffxDispatch(ffxContext* context, const ffxDispatchDescHeader* desc) {
    return ffxProvider_FSR3Upscale::Instance.Dispatch(context, desc);
}

// The backend's interface table requires this entry. Duke-RT owns presentation
// on Linux and the port excludes the Win32 frame-interpolation swapchain.
FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(const FfxFrameGenerationConfig*) {
    return FFX_ERROR_INCOMPLETE_INTERFACE;
}
