#include "gpu_capture.hpp"
#include "log.hpp"
#include <windows.h>
#include <d3d9.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

namespace vr::gpu_capture {
namespace {
using Microsoft::WRL::ComPtr;

// Public COM ABI from DXVK v2.5.3 src/d3d9/d3d9_interfaces.h.
// Query the interfaces, never assume a native D3D9 device has them.
MIDL_INTERFACE("d56344f5-8d35-46fd-806d-94c351b472c1") InteropTexture : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetVulkanImageInfo(VkImage*,VkImageLayout*,VkImageCreateInfo*)=0;
};
MIDL_INTERFACE("2eaa4b89-0107-4bdb-87f7-0f541c493ce0") InteropDevice : IUnknown {
    virtual void STDMETHODCALLTYPE GetVulkanHandles(VkInstance*,VkPhysicalDevice*,VkDevice*)=0;
    virtual void STDMETHODCALLTYPE GetSubmissionQueue(VkQueue*,uint32_t*,uint32_t*)=0;
    virtual void STDMETHODCALLTYPE TransitionTextureLayout(InteropTexture*,const VkImageSubresourceRange*,
                                                           VkImageLayout,VkImageLayout)=0;
    virtual void STDMETHODCALLTYPE FlushRenderingCommands()=0;
    virtual void STDMETHODCALLTYPE LockSubmissionQueue()=0;
    virtual void STDMETHODCALLTYPE ReleaseSubmissionQueue()=0;
};

constexpr auto memoryType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
constexpr auto fenceType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT; // includes ID3D11Fence
constexpr VkImageUsageFlags usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
#define CAPTURE_FUNCTIONS(X) \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(GetMemoryWin32HandlePropertiesKHR) \
    X(AllocateMemory) X(FreeMemory) X(BindImageMemory) X(CreateSemaphore) X(DestroySemaphore) \
    X(ImportSemaphoreWin32HandleKHR) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) \
    X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyImage) X(QueueSubmit)

struct Slot {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11Fence> timeline;
    VkSemaphore semaphore{};
    VkImage image{};
    VkDeviceMemory memory{};
    VkCommandBuffer commands{};
    VkFence finished{};
    uint64_t consumed=0;
    bool pending=false;
    UINT width=0,height=0;
};

struct Bridge {
    IDirect3DDevice9* owner=nullptr;
    ID3D11Device* xr=nullptr;
    ComPtr<InteropDevice> api;
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11DeviceContext4> context;
    VkDevice vk{};
    VkQueue queue{};
    uint32_t family=0;
    VkCommandPool pool{};
    VkPhysicalDeviceMemoryProperties heaps{};
    Slot slots[Count];
    const char* failure=nullptr;
    HRESULT error=S_OK;
    bool disabled=false, setup=false;   // setup: a slot could not be created (nothing submitted yet)
#define DECLARE(fn) PFN_vk##fn fn=nullptr;
    CAPTURE_FUNCTIONS(DECLARE)
#undef DECLARE

    bool Fail(const char* why) {
        failure=why;
        return false;
    }

    bool Init(IDirect3DDevice9* d,ID3D11Device* x,ID3D11DeviceContext* c) {
        owner=d; xr=x;
        if (FAILED(d->QueryInterface(IID_PPV_ARGS(&api))) ||
            FAILED(x->QueryInterface(IID_PPV_ARGS(&device))) ||
            FAILED(c->QueryInterface(IID_PPV_ARGS(&context)))) return Fail("DXVK or D3D11 fences unavailable");
        VkInstance instance{};
        VkPhysicalDevice adapter{};
        api->GetVulkanHandles(&instance,&adapter,&vk);
        api->GetSubmissionQueue(&queue,nullptr,&family);
        HMODULE loader=GetModuleHandleW(L"vulkan-1.dll");
        if (!loader || !instance || !adapter || !vk || !queue) return Fail("no Vulkan device");
        const auto get=reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader,"vkGetInstanceProcAddr"));
        if (!get) return Fail("missing Vulkan loader");
#define INSTANCE(fn) const auto fn=reinterpret_cast<PFN_vk##fn>(get(instance,"vk" #fn)); if (!fn) return Fail(#fn);
        INSTANCE(GetDeviceProcAddr)
        INSTANCE(GetPhysicalDeviceProperties2)
        INSTANCE(GetPhysicalDeviceMemoryProperties)
        INSTANCE(GetPhysicalDeviceImageFormatProperties2)
        INSTANCE(GetPhysicalDeviceExternalSemaphoreProperties)
#undef INSTANCE
#define LOAD(fn) fn=reinterpret_cast<PFN_vk##fn>(GetDeviceProcAddr(vk,"vk" #fn)); if (!fn) return Fail(#fn);
        CAPTURE_FUNCTIONS(LOAD)
#undef LOAD
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&id};
        GetPhysicalDeviceProperties2(adapter,&properties);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> gpu;
        DXGI_ADAPTER_DESC desc{};
        if (!id.deviceLUIDValid || properties.properties.apiVersion<VK_API_VERSION_1_2 ||
            FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&gpu)) || FAILED(gpu->GetDesc(&desc)) ||
            memcmp(id.deviceLUID,&desc.AdapterLuid,sizeof(LUID))) return Fail("incompatible graphics adapters");

        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external.handleType=memoryType;
        VkPhysicalDeviceImageFormatInfo2 check{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,&external};
        check.format=VK_FORMAT_B8G8R8A8_UNORM;
        check.type=VK_IMAGE_TYPE_2D; check.tiling=VK_IMAGE_TILING_OPTIMAL; check.usage=usage;
        VkExternalImageFormatProperties props{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 result{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,&props};
        if (GetPhysicalDeviceImageFormatProperties2(adapter,&check,&result)!=VK_SUCCESS ||
            !(props.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT))
            return Fail("cannot import a D3D11 BGRA texture");
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;
        VkPhysicalDeviceExternalSemaphoreInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,&type};
        info.handleType=fenceType;
        VkExternalSemaphoreProperties sem{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        GetPhysicalDeviceExternalSemaphoreProperties(adapter,&info,&sem);
        if (!(sem.externalSemaphoreFeatures&VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT))
            return Fail("cannot import a D3D11 fence");
        GetPhysicalDeviceMemoryProperties(adapter,&heaps);
        VkCommandPoolCreateInfo create{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        create.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        create.queueFamilyIndex=family;
        return CreateCommandPool(vk,&create,nullptr,&pool)==VK_SUCCESS || Fail("command pool");
    }

    bool Allocate(Slot& slot,UINT width,UINT height) {
        // D3D11 owns this allocation. Its legacy KMT handle is borrowed,
        // not an NT handle. Import it explicitly as D3D11 texture memory.
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width; desc.Height=height;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=D3D11_RESOURCE_MISC_SHARED;
        ComPtr<IDXGIResource> resource;
        HANDLE handle=nullptr;
        if (FAILED(error=device->CreateTexture2D(&desc,nullptr,&slot.texture)) ||
            FAILED(error=slot.texture.As(&resource)) || FAILED(error=resource->GetSharedHandle(&handle)) || !handle)
            return Fail("D3D11 shared texture");
        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external.handleTypes=memoryType;
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,&external};
        image.imageType=VK_IMAGE_TYPE_2D; image.format=VK_FORMAT_B8G8R8A8_UNORM;
        image.extent={width,height,1}; image.mipLevels=image.arrayLayers=1;
        image.samples=VK_SAMPLE_COUNT_1_BIT; image.usage=usage;
        if (CreateImage(vk,&image,nullptr,&slot.image)!=VK_SUCCESS) return Fail("Vulkan image");
        VkMemoryRequirements req{};
        GetImageMemoryRequirements(vk,slot.image,&req);
        VkMemoryWin32HandlePropertiesKHR bits{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        if (GetMemoryWin32HandlePropertiesKHR(vk,memoryType,handle,&bits)!=VK_SUCCESS)
            return Fail("D3D11 memory properties");
        VkImportMemoryWin32HandleInfoKHR imported{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        imported.handleType=memoryType; imported.handle=handle;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,&imported};
        dedicated.image=slot.image;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,&dedicated};
        alloc.allocationSize=req.size;
        while (alloc.memoryTypeIndex<heaps.memoryTypeCount &&
               (!(req.memoryTypeBits & bits.memoryTypeBits & (1u<<alloc.memoryTypeIndex)) ||
                !(heaps.memoryTypes[alloc.memoryTypeIndex].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))
            ++alloc.memoryTypeIndex;
        if (alloc.memoryTypeIndex>=heaps.memoryTypeCount ||
            AllocateMemory(vk,&alloc,nullptr,&slot.memory)!=VK_SUCCESS ||
            BindImageMemory(vk,slot.image,slot.memory,0)!=VK_SUCCESS) return Fail("Vulkan texture import");

        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,&type};
        HANDLE fenceHandle=nullptr;
        if (CreateSemaphore(vk,&create,nullptr,&slot.semaphore)!=VK_SUCCESS ||
            FAILED(device->CreateFence(0,D3D11_FENCE_FLAG_SHARED,IID_PPV_ARGS(&slot.timeline))) ||
            FAILED(slot.timeline->CreateSharedHandle(nullptr,GENERIC_ALL,nullptr,&fenceHandle)))
            return Fail("D3D11 shared fence");
        VkImportSemaphoreWin32HandleInfoKHR fence{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
        fence.semaphore=slot.semaphore; fence.handleType=fenceType; fence.handle=fenceHandle;
        const VkResult status=ImportSemaphoreWin32HandleKHR(vk,&fence);
        CloseHandle(fenceHandle);
        if (status!=VK_SUCCESS) return Fail("Vulkan timeline import");
        VkFenceCreateInfo done{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkCommandBufferAllocateInfo buf{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        buf.commandPool=pool; buf.commandBufferCount=1;
        if (CreateFence(vk,&done,nullptr,&slot.finished)!=VK_SUCCESS ||
            AllocateCommandBuffers(vk,&buf,&slot.commands)!=VK_SUCCESS) return Fail("Vulkan command buffer");
        slot.width=width; slot.height=height;
        return true;
    }

    bool Transfer(Slot& slot,IDirect3DSurface9* source,ID3D11Texture2D* destination,UINT w,UINT h,
                  bool paired,UINT x,UINT y,UINT layerIndex) {
        ComPtr<InteropTexture> interop;
        VkImage src{};
        VkImageLayout layout{};
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        if (FAILED(source->QueryInterface(IID_PPV_ARGS(&interop))) ||
            FAILED(interop->GetVulkanImageInfo(&src,&layout,&info)) || !src ||
            info.format!=VK_FORMAT_B8G8R8A8_UNORM || info.samples!=VK_SAMPLE_COUNT_1_BIT ||
            info.extent.width!=w || info.extent.height!=h || info.extent.depth!=1 ||
            !(info.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || info.arrayLayers!=1 || info.mipLevels!=1 ||
            layout==VK_IMAGE_LAYOUT_UNDEFINED) return Fail("source surface layout");
        if (!slot.commands && !Allocate(slot,w,h)) { setup=true; return false; }
        if (slot.pending) {
            // Only reuse our own command buffer once the previous submit
            // completed. The D3D11 read is ordered separately below.
            // A loading hitch can hold the GPU for a while. The old readback
            // waited without limit, so only give up on a real hang.
            if (WaitForFences(vk,1,&slot.finished,VK_TRUE,2000000000)!=VK_SUCCESS)
                return Fail("previous copy has not completed");
            slot.pending=false;
            if (ResetFences(vk,1,&slot.finished)!=VK_SUCCESS || ResetCommandBuffer(slot.commands,0)!=VK_SUCCESS)
                return Fail("reset command buffer");
        }
        const auto cmd=slot.commands;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS) return Fail("record command buffer");
        constexpr VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        constexpr auto ignore=VK_QUEUE_FAMILY_IGNORED;
        constexpr auto other=VK_QUEUE_FAMILY_EXTERNAL;
        constexpr auto read=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,write=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        VkImageMemoryBarrier before[]={
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,
             layout,read,ignore,ignore,src,color},
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_IMAGE_LAYOUT_UNDEFINED,write,other,family,slot.image,color}};
        CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0,0,nullptr,0,nullptr,2,before);
        constexpr VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        VkImageCopy copy{layer,{},layer,{},{w,h,1}};
        CmdCopyImage(cmd,src,read,slot.image,write,1,&copy);
        VkImageMemoryBarrier after[]={
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_READ_BIT,
             VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,read,layout,ignore,ignore,src,color},
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,0,
             write,VK_IMAGE_LAYOUT_GENERAL,family,other,slot.image,color}};
        CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                           0,0,nullptr,0,nullptr,2,after);
        if (EndCommandBuffer(cmd)!=VK_SUCCESS) return Fail("finish command buffer");

        // Even values mean D3D11 finished reading. Odd values mean Vulkan
        // finished writing. No render-thread wait for the current eye.
        const uint64_t ready=slot.consumed+1;
        VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        values.waitSemaphoreValueCount=slot.consumed ? 1u : 0u;
        values.pWaitSemaphoreValues=&slot.consumed;
        values.signalSemaphoreValueCount=1; values.pSignalSemaphoreValues=&ready;
        constexpr VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,&values};
        submit.waitSemaphoreCount=values.waitSemaphoreValueCount;
        submit.pWaitSemaphores=&slot.semaphore; submit.pWaitDstStageMask=&stage;
        submit.commandBufferCount=1; submit.pCommandBuffers=&cmd;
        submit.signalSemaphoreCount=1; submit.pSignalSemaphores=&slot.semaphore;
        // A flush alone only suspends the render pass (DXVK 2.5.3
        // DxvkContext::endCurrentCommands), which leaves a bound target in the
        // attachment layout. An equal-layout transition ends the pass, so the
        // image really is in the layout GetVulkanImageInfo reported.
        api->TransitionTextureLayout(interop.Get(),&color,layout,layout);
        api->FlushRenderingCommands();
        api->LockSubmissionQueue();
        const auto result=QueueSubmit(queue,1,&submit,slot.finished);
        api->ReleaseSubmissionQueue();
        if (result!=VK_SUCCESS) return Fail("Vulkan copy submission");
        slot.pending=true;
        if (FAILED(context->Wait(slot.timeline.Get(),ready))) return Fail("D3D11 producer wait");
        if (paired)
            context->CopySubresourceRegion(destination,layerIndex,x,y,0,slot.texture.Get(),0,nullptr);
        else
            context->CopyResource(destination,slot.texture.Get());
        if (FAILED(context->Signal(slot.timeline.Get(),ready+1))) return Fail("D3D11 consumer signal");
        context->Flush();
        slot.consumed=ready+1;
        return true;
    }

    bool Free() {
        for (auto& s:slots) if (s.pending) {
            const auto status=WaitForFences(vk,1,&s.finished,VK_TRUE,500000000);
            if (status!=VK_SUCCESS && status!=VK_ERROR_DEVICE_LOST) return false;
            s.pending=false;
        }
        if (pool) DestroyCommandPool(vk,pool,nullptr);
        for (auto& s:slots) {
            if (s.finished) DestroyFence(vk,s.finished,nullptr);
            if (s.semaphore) DestroySemaphore(vk,s.semaphore,nullptr);
            if (s.image) DestroyImage(vk,s.image,nullptr);
            if (s.memory) FreeMemory(vk,s.memory,nullptr);
        }
        *this=Bridge{};
        return true;
    }
};
#undef CAPTURE_FUNCTIONS
// Never destroyed: at process exit DXVK and D3D11 may already be gone.
Bridge& bridge=*new Bridge;

// v0.1.138: a failed setup used to leave the slower read-back on until the next device
// reset. Try again a second later, a few times. Other failures still end it at once,
// and so does a lost D3D11 device, which no retry can bring back.
constexpr int kRetries=5;
constexpr ULONGLONG kRetryMs=1000;
int retries=0;
ULONGLONG retryAt=0;

void Release() {
    if (!bridge.Free()) bridge.disabled=true;
}
}

void Reset() {
    Release();
    retries=0; retryAt=0;
}

bool FenceHudDraw() {
    // The draw follows both copies on this immediate context. Advance the
    // right-eye timeline to the next even consumer value before Finish.
    auto& s=bridge.slots[Right];
    if (!bridge.context || !s.timeline || !s.consumed ||
        FAILED(bridge.context->Signal(s.timeline.Get(),s.consumed+2))) return false;
    s.consumed+=2;
    bridge.context->Flush();
    return true;
}

bool Finish(unsigned ms) {
    static const HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    // Not GetTickCount64: it moves in steps of about 16 ms, so an 8 ms wait could end at
    // once (user, Dec 23, Steam Link: up to 5% of right eyes were still unfinished).
    LARGE_INTEGER frequency,start,now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    for (auto& s:bridge.slots) {
        if (!s.timeline || !s.consumed) continue;
        while (s.timeline->GetCompletedValue()<s.consumed) {
            QueryPerformanceCounter(&now);
            const LONGLONG spent=(now.QuadPart-start.QuadPart)*1000/frequency.QuadPart;
            if (spent>=static_cast<LONGLONG>(ms) || !event ||
                FAILED(s.timeline->SetEventOnCompletion(s.consumed,event))) return false;
            // An earlier wait can still set the event, and a wait can end early: the loop
            // always checks the value and the time again.
            WaitForSingleObject(event,static_cast<DWORD>(ms-spent));
        }
    }
    return true;
}

bool Waiting() {
    return !bridge.disabled && retryAt && GetTickCount64()<retryAt;
}

bool Copy(Target target,IDirect3DDevice9* device,IDirect3DSurface9* source,
          ID3D11Device* xrDevice,ID3D11DeviceContext* context,ID3D11Texture2D* destination,Packing mode) {
    if (bridge.disabled || Waiting() || !device || !source || !xrDevice || !context || !destination ||
        unsigned(target)>=Count) return false;
    D3D11_TEXTURE2D_DESC dst{};
    destination->GetDesc(&dst);
    D3DSURFACE_DESC src{};
    const bool paired=mode!=Packing::Single;
    if (FAILED(source->GetDesc(&src)) || (paired && target!=Left && target!=Right)) return false;
    const auto layout=Layout(mode,src.Width,src.Height);
    if (layout.width!=dst.Width || layout.height!=dst.Height || layout.layers!=dst.ArraySize ||
        (src.Format!=D3DFMT_A8R8G8B8 && src.Format!=D3DFMT_X8R8G8B8) ||
        src.MultiSampleType!=D3DMULTISAMPLE_NONE || dst.MipLevels!=1 ||
        dst.SampleDesc.Count!=1 || (dst.Format!=DXGI_FORMAT_B8G8R8A8_UNORM &&
        dst.Format!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB && dst.Format!=DXGI_FORMAT_B8G8R8A8_TYPELESS)) return false;
    auto& slot=bridge.slots[target];
    if ((bridge.owner && (bridge.owner!=device || bridge.xr!=xrDevice)) ||
        (slot.width && (slot.width!=src.Width || slot.height!=src.Height))) Release();
    if (bridge.disabled) return false;
    if ((!bridge.owner && !bridge.Init(device,xrDevice,context)) ||
        !bridge.Transfer(slot,source,destination,src.Width,src.Height,paired,
                         target==Right?layout.rightX:0, target==Right?layout.rightY:0,
                         target==Right?layout.rightLayer:0)) {
        const char* why=bridge.failure;
        const auto error=static_cast<unsigned long>(bridge.error);
        const auto removed=static_cast<unsigned long>(xrDevice->GetDeviceRemovedReason());
        const bool again=bridge.setup && !removed && retries<kRetries;
        Release();
        if (again && !bridge.disabled) {
            ++retries;
            retryAt=GetTickCount64()+kRetryMs;
            VR_LOG_WARN("GPU capture: setup failed (%s, 0x%08lX, device 0x%08lX). Using the readback, retry %d of %d in a second.",
                        why,error,removed,retries,kRetries);
            return false;
        }
        VR_LOG_WARN("GPU capture: %s (0x%08lX, device 0x%08lX). Using original readback until device reset.",why,error,removed);
        bridge.disabled=true;
        return false;
    }
    if (slot.consumed==2)
        VR_LOG_INFO("GPU capture: %s %ux%u BGRA, DXVK to D3D11 shared texture, no scaling.",
                    target==Hud ? "HUD" : target==Left ? "left" : "right",src.Width,src.Height);
    return true;
}
}
