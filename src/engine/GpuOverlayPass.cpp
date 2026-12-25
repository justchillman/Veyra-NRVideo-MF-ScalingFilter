#include "veyra/engine/GpuOverlayPass.h"
#include "veyra/Log.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace veyra::engine {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kBlurMaxRadiusPx = 96.0f;
// How far outside its rectangle the blur fades out (pixels): the edge melts into the picture instead of being cut.
float blurFeatherPx(float radius) { return std::clamp(radius * 0.75f, 3.0f, 24.0f); }

struct OverlayRootConstants {
    float dstRect[4];
    float rtSize[2];
    float bgOrigin[2];
    uint32_t mode;
    float hdrOverlayNits;
    uint32_t reserved[2];
    float inner[4]; // blur second pass: the rectangle that is blurred fully (the quad drawn is this plus the feather)
};
static_assert(sizeof(OverlayRootConstants) == 16 * sizeof(uint32_t));

DXGI_FORMAT overlayDxgiFormat(OverlayPixelFormat fmt) noexcept {
    return fmt == OverlayPixelFormat::Bgra8Premultiplied
        ? DXGI_FORMAT_B8G8R8A8_UNORM
        : DXGI_FORMAT_R8G8B8A8_UNORM;
}

D3D12_SHADER_RESOURCE_VIEW_DESC makeTexture2DSrvDesc(DXGI_FORMAT fmt) noexcept {
    D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = fmt;
    desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    desc.Texture2D.MostDetailedMip = 0;
    desc.Texture2D.MipLevels = 1;
    desc.Texture2D.PlaneSlice = 0;
    desc.Texture2D.ResourceMinLODClamp = 0.0f;
    return desc;
}

D3D12_RESOURCE_BARRIER makeTransition(ID3D12Resource* resource,
                                      D3D12_RESOURCE_STATES before,
                                      D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

} // namespace

GpuOverlayCompositor::FrameOverlays GpuOverlayCompositor::capture(const OverlayStack* stack) {
    FrameOverlays out;
    if (!stack) return out;
    if (auto sub = stack->subtitles.snapshot(); sub && sub->valid()) {
        out.subtitles = std::move(sub);
    }
    if (auto hud = stack->gameSubHud.snapshot(); hud && hud->valid()) {
        out.gameSubHud = std::move(hud);
    }
    if (auto dm = stack->danmakuChat.snapshot(); dm && dm->valid()) {
        out.danmakuChat = std::move(dm);
    }
    const float nits = stack->hdrOverlayNits.load(std::memory_order_relaxed);
    out.hdrOverlayNits = (std::isfinite(nits) && nits >= 100.0f && nits <= 500.0f) ? nits : 203.0f;
    return out;
}

void GpuOverlayCompositor::reset() {
    device_ = nullptr;
    outputFormat_ = DXGI_FORMAT_UNKNOWN;
    failed_ = false;
    rootSig_.Reset();
    blendPso_.Reset();
    pqOpaquePso_.Reset();
    blurPso_.Reset();
    blurFeatherPso_.Reset();
    blurRtvHeap_.Reset();
    blurCopy_.Reset();
    blurPass_.Reset();
    blurW_ = blurH_ = 0;
    blurFailed_ = false;
    visibleHeap_.Reset();
    descriptorIncrement_ = 0;
    stager_ = {};
    for (auto& layer : layers_) {
        layer = {};
    }
    hdrBgScratch_.Reset();
    hdrBgScratchW_ = 0;
    hdrBgScratchH_ = 0;
    slotStates_.clear();
    activeCommandSlot_ = 0;
    hasActiveSlot_ = false;
}

bool GpuOverlayCompositor::ensurePipeline(ID3D12Device* device, DXGI_FORMAT outputFormat) {
    if (!device || outputFormat == DXGI_FORMAT_UNKNOWN) return false;
    if (device_ == nullptr) {
        device_ = device;
        outputFormat_ = outputFormat;
    } else if (device_ != device || outputFormat_ != outputFormat) {
        return false;
    }
    if (blendPso_) return true;
    if (failed_) return false;

    std::vector<uint8_t> vs, ps;
    if (!pipeline::loadShaderBytes("OverlayComposite_vs.dxil", vs) ||
        !pipeline::loadShaderBytes("OverlayComposite_ps.dxil", ps)) {
        failed_ = true;
        log::warn("gpu-overlay", "OverlayComposite shader bytecode unavailable");
        return false;
    }

    D3D12_DESCRIPTOR_RANGE1 srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 2;
    srvRange.BaseShaderRegister = 0;
    srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE;

    D3D12_ROOT_PARAMETER1 params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = 16;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &srvRange;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    rsDesc.Desc_1_1.NumParameters = 2;
    rsDesc.Desc_1_1.pParameters = params;
    rsDesc.Desc_1_1.NumStaticSamplers = 1;
    rsDesc.Desc_1_1.pStaticSamplers = &sampler;

    ComPtr<ID3DBlob> sigBlob, errBlob;
    HRESULT hr = D3D12SerializeVersionedRootSignature(&rsDesc, &sigBlob, &errBlob);
    if (FAILED(hr)) {
        log::error("gpu-overlay", std::format("root signature serialize failed hr=0x{:08X}", unsigned(hr)));
        failed_ = true;
        return false;
    }
    hr = device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                     IID_PPV_ARGS(&rootSig_));
    if (FAILED(hr)) {
        log::error("gpu-overlay", std::format("CreateRootSignature failed hr=0x{:08X}", unsigned(hr)));
        failed_ = true;
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = rootSig_.Get();
    psoDesc.VS = { vs.data(), vs.size() };
    psoDesc.PS = { ps.data(), ps.size() };
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = outputFormat;
    psoDesc.SampleDesc.Count = 1;

    auto& rt = psoDesc.BlendState.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D12_BLEND_ONE;
    rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D12_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D12_BLEND_ONE;
    rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&blendPso_));
    if (FAILED(hr)) {
        log::error("gpu-overlay", std::format("blend PSO creation failed fmt={} hr=0x{:08X}",
                                              unsigned(outputFormat), unsigned(hr)));
        rootSig_.Reset();
        failed_ = true;
        return false;
    }

    if (outputFormat == DXGI_FORMAT_R10G10B10A2_UNORM) {
        rt.BlendEnable = FALSE;
        hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pqOpaquePso_));
        if (FAILED(hr)) {
            log::error("gpu-overlay", std::format("PQ opaque PSO creation failed hr=0x{:08X}", unsigned(hr)));
            blendPso_.Reset();
            rootSig_.Reset();
            failed_ = true;
            return false;
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = kDescriptorRingSlots * kDescriptorsPerSlot;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&visibleHeap_));
    if (FAILED(hr) || !stager_.initialize(device, 32)) {
        log::error("gpu-overlay", std::format("descriptor heap/stager init failed hr=0x{:08X}", unsigned(hr)));
        pqOpaquePso_.Reset();
        blendPso_.Reset();
        rootSig_.Reset();
        visibleHeap_.Reset();
        stager_ = {};
        failed_ = true;
        return false;
    }
    descriptorIncrement_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // The blur under the overlay is optional: without it the overlay still works and its owner draws a box instead.
    {
        std::vector<uint8_t> blurPs;
        D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
        rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvDesc.NumDescriptors = 1;
        if (!pipeline::loadShaderBytes("OverlayBlur_ps.dxil", blurPs)) {
            blurFailed_ = true;
            log::warn("gpu-overlay", "OverlayBlur shader bytecode unavailable; no blur under overlays");
        } else if (FAILED(device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&blurRtvHeap_)))) {
            blurFailed_ = true;
        } else {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC blurDesc = psoDesc;
            blurDesc.PS = { blurPs.data(), blurPs.size() };
            blurDesc.BlendState.RenderTarget[0].BlendEnable = FALSE;
            HRESULT blurHr = device->CreateGraphicsPipelineState(&blurDesc, IID_PPV_ARGS(&blurPso_));
            if (SUCCEEDED(blurHr)) {
                // the second pass fades the blurred picture in over the original at the rectangle's edge
                auto& fade = blurDesc.BlendState.RenderTarget[0];
                fade.BlendEnable = TRUE;
                fade.SrcBlend = D3D12_BLEND_SRC_ALPHA;
                fade.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
                fade.BlendOp = D3D12_BLEND_OP_ADD;
                fade.SrcBlendAlpha = D3D12_BLEND_ZERO;
                fade.DestBlendAlpha = D3D12_BLEND_ONE;
                fade.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                fade.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
                blurHr = device->CreateGraphicsPipelineState(&blurDesc, IID_PPV_ARGS(&blurFeatherPso_));
            }
            if (FAILED(blurHr)) {
                blurPso_.Reset();
                log::warn("gpu-overlay", std::format("blur PSO creation failed fmt={} hr=0x{:08X}", unsigned(outputFormat), unsigned(blurHr)));
                blurRtvHeap_.Reset();
                blurFailed_ = true;
            }
        }
    }
    return true;
}

bool GpuOverlayCompositor::ensureBlurTargets(uint32_t width, uint32_t height) {
    if (blurCopy_ && blurPass_ && blurW_ >= width && blurH_ >= height) return true;
    const uint32_t newW = std::max(width, blurW_), newH = std::max(height, blurH_);
    auto make = [&](bool renderTarget) -> Microsoft::WRL::ComPtr<ID3D12Resource> {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = newW;
        desc.Height = newH;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = outputFormat_;
        desc.SampleDesc.Count = 1;
        desc.Flags = renderTarget ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource))))
            return nullptr;
        return resource;
    };
    auto copy = make(false);
    auto pass = make(true);
    if (!copy || !pass) return false;
    if (blurCopy_ && activeCommandSlot_ < slotStates_.size()) slotStates_[activeCommandSlot_].retired.push_back(std::move(blurCopy_));
    if (blurPass_ && activeCommandSlot_ < slotStates_.size()) slotStates_[activeCommandSlot_].retired.push_back(std::move(blurPass_));
    blurCopy_ = std::move(copy);
    blurPass_ = std::move(pass);
    blurW_ = newW;
    blurH_ = newH;
    device_->CreateRenderTargetView(blurPass_.Get(), nullptr, blurRtvHeap_->GetCPUDescriptorHandleForHeapStart());
    return true;
}

bool GpuOverlayCompositor::drawBlur(ID3D12GraphicsCommandList* list, ID3D12Resource* targetResource,
                                    D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned bufferWidth, unsigned bufferHeight,
                                    const std::vector<BlurJob>& jobs) {
    if (jobs.empty()) return true;
    if (!blurPso_ || !blurFeatherPso_ || blurFailed_ || !targetResource || !hasActiveSlot_) return false;
    {
        // The copy needs the same format family as the picture it is taken from.
        const auto targetDesc = targetResource->GetDesc();
        if (targetDesc.Format != outputFormat_ || targetDesc.SampleDesc.Count != 1 ||
            targetDesc.Width < bufferWidth || targetDesc.Height < bufferHeight) {
            log::warn("gpu-overlay", std::format("blur needs a plain {} target (got format {}); blur off",
                                                 unsigned(outputFormat_), unsigned(targetDesc.Format)));
            return false;
        }
    }
    // The area copied is the union of the rectangles and the reach of the blur around it.
    LONG left = LONG(bufferWidth), top = LONG(bufferHeight), right = 0, bottom = 0;
    LONG margin = 0;
    for (const auto& job : jobs) {
        left = std::min(left, job.left);
        top = std::min(top, job.top);
        right = std::max(right, job.right);
        bottom = std::max(bottom, job.bottom);
        margin = std::max(margin, LONG(std::ceil(job.radius + blurFeatherPx(job.radius))) + 2);
    }
    left = std::max<LONG>(0, left - margin);
    top = std::max<LONG>(0, top - margin);
    right = std::min<LONG>(LONG(bufferWidth), right + margin);
    bottom = std::min<LONG>(LONG(bufferHeight), bottom + margin);
    if (right <= left || bottom <= top) return true;
    const uint32_t width = uint32_t(right - left), height = uint32_t(bottom - top);
    // (the target must be big enough: a smaller buffer than the overlay's canvas is clamped by the caller)
    if (!ensureBlurTargets(width, height)) {
        blurFailed_ = true;
        log::warn("gpu-overlay", "blur scratch texture allocation failed; blur off");
        return false;
    }

    const UINT slotBase = (activeCommandSlot_ % kDescriptorRingSlots) * kDescriptorsPerSlot;
    const auto srvDesc = makeTexture2DSrvDesc(outputFormat_);
    stager_.stageSrv(blurCopy_.Get(), &srvDesc, visibleHeap_.Get(), slotBase + kBlurDescriptorBase);
    stager_.stageSrv(nullptr, &srvDesc, visibleHeap_.Get(), slotBase + kBlurDescriptorBase + 1u);
    stager_.stageSrv(blurPass_.Get(), &srvDesc, visibleHeap_.Get(), slotBase + kBlurDescriptorBase + 2u);
    stager_.stageSrv(nullptr, &srvDesc, visibleHeap_.Get(), slotBase + kBlurDescriptorBase + 3u);

    // 1. a copy of the picture under the overlay
    {
        const D3D12_RESOURCE_BARRIER pre[2]{
            makeTransition(targetResource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
            makeTransition(blurCopy_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST),
        };
        list->ResourceBarrier(2, pre);
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = targetResource;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = blurCopy_.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{ UINT(left), UINT(top), 0u, UINT(right), UINT(bottom), 1u };
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        const D3D12_RESOURCE_BARRIER post[3]{
            makeTransition(targetResource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
            makeTransition(blurCopy_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            makeTransition(blurPass_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET),
        };
        list->ResourceBarrier(3, post);
    }

    ID3D12DescriptorHeap* heaps[] = { visibleHeap_.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(rootSig_.Get());
    list->SetPipelineState(blurPso_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto table = [&](UINT slot) {
        const D3D12_GPU_DESCRIPTOR_HANDLE handle{
            visibleHeap_->GetGPUDescriptorHandleForHeapStart().ptr + size_t(slot) * descriptorIncrement_ };
        list->SetGraphicsRootDescriptorTable(1, handle);
    };
    auto drawQuad = [&](float x, float y, float w, float h, float rtW, float rtH, float originX, float originY, uint32_t pass, float radius,
                        float feather, const float* inner) {
        OverlayRootConstants constants{};
        constants.dstRect[0] = x; constants.dstRect[1] = y; constants.dstRect[2] = w; constants.dstRect[3] = h;
        constants.rtSize[0] = rtW; constants.rtSize[1] = rtH;
        constants.bgOrigin[0] = originX; constants.bgOrigin[1] = originY;
        constants.mode = pass;
        std::memcpy(&constants.reserved[0], &radius, sizeof(radius));
        std::memcpy(&constants.reserved[1], &feather, sizeof(feather));
        if (inner) std::memcpy(constants.inner, inner, sizeof(constants.inner));
        list->SetGraphicsRoot32BitConstants(0, 16, &constants, 0);
        list->DrawInstanced(6, 1, 0, 0);
    };

    // 2. horizontal pass into the second texture, over each rectangle and the rows the vertical pass will read
    {
        const auto passRtv = blurRtvHeap_->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &passRtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, float(blurW_), float(blurH_), 0.0f, 1.0f };
        const D3D12_RECT scissor{ 0, 0, LONG(blurW_), LONG(blurH_) };
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        table(slotBase + kBlurDescriptorBase);
        for (const auto& job : jobs) {
            if (job.smudge) continue; // filled from the colours around it in one pass
            const LONG feather = LONG(std::ceil(blurFeatherPx(job.radius)));
            const LONG reach = LONG(std::ceil(job.radius)) + 2 + feather;
            const LONG x0 = std::max<LONG>(left, job.left - feather), x1 = std::min<LONG>(right, job.right + feather);
            const LONG y0 = std::max<LONG>(top, job.top - reach), y1 = std::min<LONG>(bottom, job.bottom + reach);
            if (x1 <= x0 || y1 <= y0) continue;
            drawQuad(float(x0 - left), float(y0 - top), float(x1 - x0), float(y1 - y0),
                     float(blurW_), float(blurH_), 0.0f, 0.0f, 4u, job.radius, 0.0f, nullptr);
        }
    }
    {
        const D3D12_RESOURCE_BARRIER between[1]{
            makeTransition(blurPass_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        };
        list->ResourceBarrier(1, between);
    }

    // 3. vertical pass back onto the picture, replacing what is under each rectangle
    {
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, float(bufferWidth), float(bufferHeight), 0.0f, 1.0f };
        const D3D12_RECT scissor{ 0, 0, LONG(bufferWidth), LONG(bufferHeight) };
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->SetPipelineState(blurFeatherPso_.Get());
        for (const auto& job : jobs) {
            if (job.right <= job.left || job.bottom <= job.top) continue;
            table(slotBase + kBlurDescriptorBase + (job.smudge ? 0u : 2u)); // smudge reads the copy of the picture, blur the horizontal pass
            const float feather = blurFeatherPx(job.radius);
            // the quad is the rectangle plus the feather (kept inside what was copied); the shader fades the blur out over the feather
            const float x0 = std::max(float(left), float(job.left) - feather), x1 = std::min(float(right), float(job.right) + feather);
            const float y0 = std::max(float(top), float(job.top) - feather), y1 = std::min(float(bottom), float(job.bottom) + feather);
            const float inner[4]{ float(job.left), float(job.top), float(job.right - job.left), float(job.bottom - job.top) };
            drawQuad(x0, y0, x1 - x0, y1 - y0, float(bufferWidth), float(bufferHeight), float(left), float(top), job.smudge ? 6u : 5u, job.radius, feather, inner);
        }
    }
    {
        const D3D12_RESOURCE_BARRIER done[2]{
            makeTransition(blurCopy_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
            makeTransition(blurPass_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        };
        list->ResourceBarrier(2, done);
    }
    return true;
}

bool GpuOverlayCompositor::prepareAndUpload(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                                            uint32_t commandSlot, DXGI_FORMAT outputFormat,
                                            const FrameOverlays& overlays) {
    if (!device || !list) return false;
    if ((device_ != nullptr && device_ != device) ||
        (outputFormat_ != DXGI_FORMAT_UNKNOWN && outputFormat_ != outputFormat)) {
        reset();
    }
    if (slotStates_.size() <= commandSlot) {
        slotStates_.resize(size_t(commandSlot) + 1u);
    }
    // Re-acquiring a previously submitted commandSlot guarantees its GPU fence has
    // completed (and every older submission on the same queue), so retired resources
    // from that slot are now safe to release.
    if (slotStates_[commandSlot].submitted) {
        slotStates_[commandSlot].retired.clear();
        slotStates_[commandSlot].submitted = false;
    }
    activeCommandSlot_ = commandSlot;
    hasActiveSlot_ = true;

    for (auto& layer : layers_) {
        layer.pendingSerial = 0;
    }
    if (overlays.empty()) return true;
    if (!ensurePipeline(device, outputFormat)) return false;

    const std::array<const GpuOverlayImage*, kLayerCount> inputs{
        overlays.subtitles.get(),
        overlays.gameSubHud.get(),
        overlays.danmakuChat.get(),
    };
    const UINT uiBaseOffset = kLayerCount * 2u;
    const UINT slotBase = (commandSlot % kDescriptorRingSlots) * kDescriptorsPerSlot;
    const auto nullBgSrv = makeTexture2DSrvDesc(
        outputFormat == DXGI_FORMAT_R10G10B10A2_UNORM
            ? DXGI_FORMAT_R10G10B10A2_UNORM
            : DXGI_FORMAT_R8G8B8A8_UNORM);
    const auto nullOverlaySrv = makeTexture2DSrvDesc(DXGI_FORMAT_R8G8B8A8_UNORM);

    for (UINT i = 0; i < kLayerCount; ++i) {
        auto& layer = layers_[i];
        const GpuOverlayImage* img = inputs[i];
        if (!img || !img->valid()) {
            stager_.stageSrv(nullptr, &nullOverlaySrv, visibleHeap_.Get(), slotBase + i * 2u);
            stager_.stageSrv(nullptr, &nullBgSrv, visibleHeap_.Get(), slotBase + i * 2u + 1u);
            stager_.stageSrv(nullptr, &nullOverlaySrv, visibleHeap_.Get(), slotBase + uiBaseOffset + i * 2u);
            stager_.stageSrv(nullptr, &nullBgSrv, visibleHeap_.Get(), slotBase + uiBaseOffset + i * 2u + 1u);
            continue;
        }

        const DXGI_FORMAT texFmt = overlayDxgiFormat(img->format);
        if (!layer.texture || layer.width != img->rectW || layer.height != img->rectH || layer.format != texFmt) {
            if (layer.texture) {
                slotStates_[commandSlot].retired.push_back(std::move(layer.texture));
            }
            layer.texture = pipeline::makeTexture(device, img->rectW, img->rectH, texFmt, false);
            if (!layer.texture) {
                layer.width = 0;
                layer.height = 0;
                layer.format = DXGI_FORMAT_UNKNOWN;
                layer.uploadedSerial = 0;
                return false;
            }
            layer.width = img->rectW;
            layer.height = img->rectH;
            layer.format = texFmt;
            layer.uploadedSerial = 0;
        }

        if (layer.uploadedSerial != img->serial) {
            const size_t rowBytes = size_t(img->rectW) * 4u;
            const UINT pitch = (UINT(rowBytes) + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
                               ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
            const uint64_t requiredBytes = uint64_t(pitch) * uint64_t(img->rectH);

            if (layer.uploadSlots.size() <= commandSlot) {
                layer.uploadSlots.resize(size_t(commandSlot) + 1u);
            }
            auto& upload = layer.uploadSlots[commandSlot];
            if (!upload || upload->GetDesc().Width < requiredBytes) {
                if (upload) {
                    slotStates_[commandSlot].retired.push_back(std::move(upload));
                }
                const uint64_t allocBytes = (requiredBytes + 65535ull) & ~65535ull;
                upload = pipeline::makeUploadBuffer(device, std::max<uint64_t>(allocBytes, 65536ull));
                if (!upload) return false;
            }

            void* mapped = nullptr;
            const D3D12_RANGE noRead{ 0, 0 };
            if (FAILED(upload->Map(0, &noRead, &mapped)) || !mapped) {
                return false;
            }
            auto* dst = static_cast<uint8_t*>(mapped);
            const uint8_t* src = img->pixels.data();
            for (uint32_t y = 0; y < img->rectH; ++y) {
                std::memcpy(dst + size_t(pitch) * y, src + rowBytes * y, rowBytes);
            }
            const D3D12_RANGE written{ 0, size_t(requiredBytes) };
            upload->Unmap(0, &written);

            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = upload.Get();
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint.Footprint = { texFmt, img->rectW, img->rectH, 1, pitch };

            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = layer.texture.Get();
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

            const auto toCopy = makeTransition(layer.texture.Get(),
                                               D3D12_RESOURCE_STATE_COMMON,
                                               D3D12_RESOURCE_STATE_COPY_DEST);
            list->ResourceBarrier(1, &toCopy);
            list->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
            const auto toCommon = makeTransition(layer.texture.Get(),
                                                 D3D12_RESOURCE_STATE_COPY_DEST,
                                                 D3D12_RESOURCE_STATE_COMMON);
            list->ResourceBarrier(1, &toCommon);
            layer.pendingSerial = img->serial;
        }

        const auto srvDesc = makeTexture2DSrvDesc(texFmt);
        stager_.stageSrv(layer.texture.Get(), &srvDesc, visibleHeap_.Get(), slotBase + i * 2u);
        stager_.stageSrv(nullptr, &nullBgSrv, visibleHeap_.Get(), slotBase + i * 2u + 1u);
        stager_.stageSrv(layer.texture.Get(), &srvDesc, visibleHeap_.Get(), slotBase + uiBaseOffset + i * 2u);
        stager_.stageSrv(nullptr, &nullBgSrv, visibleHeap_.Get(), slotBase + uiBaseOffset + i * 2u + 1u);
    }

    return true;
}

void GpuOverlayCompositor::draw(ID3D12GraphicsCommandList* list, ID3D12Resource* targetResource,
                                D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned bufferWidth, unsigned bufferHeight,
                                DXGI_FORMAT outputFormat, const FrameOverlays& overlays,
                                bool uiTarget) {
    if (!list || !blendPso_ || !visibleHeap_ || overlays.empty() ||
        bufferWidth == 0 || bufferHeight == 0 || !hasActiveSlot_ ||
        outputFormat != outputFormat_) {
        return;
    }

    struct LayerDraw {
        bool active = false;
        float left = 0.0f;
        float top = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        LONG scLeft = 0;
        LONG scTop = 0;
        LONG scRight = 0;
        LONG scBottom = 0;
    };

    const std::array<const GpuOverlayImage*, kLayerCount> inputs{
        overlays.subtitles.get(),
        overlays.gameSubHud.get(),
        overlays.danmakuChat.get(),
    };
    std::array<LayerDraw, kLayerCount> draws{};
    uint32_t maxBgW = 0;
    uint32_t maxBgH = 0;
    LONG maxScRight = 0;
    LONG maxScBottom = 0;
    bool anyActive = false;

    for (UINT i = 0; i < kLayerCount; ++i) {
        const GpuOverlayImage* img = inputs[i];
        if (!img || !img->valid() || !layers_[i].texture) continue;

        const float scaleX = float(bufferWidth) / float(img->canvasWidth);
        const float scaleY = float(bufferHeight) / float(img->canvasHeight);
        const float left = std::clamp(float(img->rectX) * scaleX, 0.0f, float(bufferWidth));
        const float top = std::clamp(float(img->rectY) * scaleY, 0.0f, float(bufferHeight));
        const float right = std::clamp(float(img->rectX + img->rectW) * scaleX, left, float(bufferWidth));
        const float bottom = std::clamp(float(img->rectY + img->rectH) * scaleY, top, float(bufferHeight));
        const float w = right - left;
        const float h = bottom - top;
        if (w <= 0.0f || h <= 0.0f) continue;

        const LONG scLeft = std::clamp<LONG>(LONG(std::floor(left)), 0, LONG(bufferWidth));
        const LONG scTop = std::clamp<LONG>(LONG(std::floor(top)), 0, LONG(bufferHeight));
        const LONG scRight = std::clamp<LONG>(LONG(std::ceil(right)), scLeft, LONG(bufferWidth));
        const LONG scBottom = std::clamp<LONG>(LONG(std::ceil(bottom)), scTop, LONG(bufferHeight));
        if (scRight <= scLeft || scBottom <= scTop) continue;

        draws[i] = { true, left, top, w, h, scLeft, scTop, scRight, scBottom };
        maxBgW = std::max<uint32_t>(maxBgW, uint32_t(scRight - scLeft));
        maxBgH = std::max<uint32_t>(maxBgH, uint32_t(scBottom - scTop));
        maxScRight = std::max(maxScRight, scRight);
        maxScBottom = std::max(maxScBottom, scBottom);
        anyActive = true;
    }
    if (!anyActive) return;

    // Blur under the overlay (live translation over its source): before the overlay is drawn, on the picture itself.
    // Not on the XeSS UI-only surface (there is no picture under it).
    if (!uiTarget && targetResource && !blurFailed_) {
        std::vector<BlurJob> jobs;
        for (UINT i = 0; i < kLayerCount; ++i) {
            const GpuOverlayImage* img = inputs[i];
            if (!draws[i].active || !img || img->blurRects.empty()) continue;
            const float scaleX = float(bufferWidth) / float(img->canvasWidth);
            const float scaleY = float(bufferHeight) / float(img->canvasHeight);
            for (const auto& r : img->blurRects) {
                if (!(r.w > 0 && r.h > 0 && r.radius > 0)) continue;
                const LONG l = std::clamp<LONG>(LONG(std::floor(r.x * scaleX)), 0, LONG(bufferWidth));
                const LONG t = std::clamp<LONG>(LONG(std::floor(r.y * scaleY)), 0, LONG(bufferHeight));
                const LONG rr = std::clamp<LONG>(LONG(std::ceil((r.x + r.w) * scaleX)), l, LONG(bufferWidth));
                const LONG b = std::clamp<LONG>(LONG(std::ceil((r.y + r.h) * scaleY)), t, LONG(bufferHeight));
                if (rr > l && b > t) jobs.push_back({ l, t, rr, b, std::clamp(r.radius * 0.5f * (scaleX + scaleY), 1.0f, kBlurMaxRadiusPx), r.mode == 1 });
            }
        }
        if (!jobs.empty() && !drawBlur(list, targetResource, rtv, bufferWidth, bufferHeight, jobs)) blurFailed_ = true;
    }

    bool pqBgMode = (outputFormat == DXGI_FORMAT_R10G10B10A2_UNORM) &&
                    !uiTarget && (targetResource != nullptr) && (pqOpaquePso_ != nullptr);
    if (pqBgMode) {
        const auto targetDesc = targetResource->GetDesc();
        if (targetDesc.Format != DXGI_FORMAT_R10G10B10A2_UNORM ||
            targetDesc.Width < UINT64(maxScRight) ||
            targetDesc.Height < UINT(maxScBottom)) {
            pqBgMode = false;
        }
    }

    const UINT slotBase = (activeCommandSlot_ % kDescriptorRingSlots) * kDescriptorsPerSlot;
    if (pqBgMode) {
        if (!hdrBgScratch_ || hdrBgScratchW_ < maxBgW || hdrBgScratchH_ < maxBgH) {
            const uint32_t newW = std::max(maxBgW, hdrBgScratchW_);
            const uint32_t newH = std::max(maxBgH, hdrBgScratchH_);
            if (hdrBgScratch_) {
                slotStates_[activeCommandSlot_].retired.push_back(std::move(hdrBgScratch_));
            }
            hdrBgScratch_ = pipeline::makeTexture(device_, newW, newH, DXGI_FORMAT_R10G10B10A2_UNORM, false);
            if (!hdrBgScratch_) {
                hdrBgScratchW_ = 0;
                hdrBgScratchH_ = 0;
                return;
            }
            hdrBgScratchW_ = newW;
            hdrBgScratchH_ = newH;
        }
        const auto bgSrvDesc = makeTexture2DSrvDesc(DXGI_FORMAT_R10G10B10A2_UNORM);
        for (UINT i = 0; i < kLayerCount; ++i) {
            if (draws[i].active) {
                stager_.stageSrv(hdrBgScratch_.Get(), &bgSrvDesc, visibleHeap_.Get(), slotBase + i * 2u + 1u);
            }
        }
    }

    uint32_t mode = 0u;
    if (outputFormat == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        mode = 1u;
    } else if (outputFormat == DXGI_FORMAT_R10G10B10A2_UNORM) {
        mode = pqBgMode ? 2u : 3u;
    }

    const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, float(bufferWidth), float(bufferHeight), 0.0f, 1.0f };
    ID3D12DescriptorHeap* heaps[] = { visibleHeap_.Get() };

    for (UINT i = 0; i < kLayerCount; ++i) {
        const auto& d = draws[i];
        if (!d.active) continue;
        ID3D12Resource* overlayTex = layers_[i].texture.Get();

        if (pqBgMode) {
            const D3D12_RESOURCE_BARRIER preCopy[3]{
                makeTransition(overlayTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                makeTransition(targetResource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                makeTransition(hdrBgScratch_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST),
            };
            list->ResourceBarrier(3, preCopy);

            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = targetResource;
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = hdrBgScratch_.Get();
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

            const D3D12_BOX srcBox{
                UINT(d.scLeft), UINT(d.scTop), 0u,
                UINT(d.scRight), UINT(d.scBottom), 1u,
            };
            list->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &srcBox);

            const D3D12_RESOURCE_BARRIER postCopy[2]{
                makeTransition(targetResource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                makeTransition(hdrBgScratch_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            };
            list->ResourceBarrier(2, postCopy);
        } else {
            const auto toPsr = makeTransition(overlayTex, D3D12_RESOURCE_STATE_COMMON,
                                              D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            list->ResourceBarrier(1, &toPsr);
        }

        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->RSSetViewports(1, &viewport);
        const D3D12_RECT scissor{ d.scLeft, d.scTop, d.scRight, d.scBottom };
        list->RSSetScissorRects(1, &scissor);
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(rootSig_.Get());
        list->SetPipelineState(pqBgMode ? pqOpaquePso_.Get() : blendPso_.Get());

        OverlayRootConstants constants{};
        constants.dstRect[0] = d.left;
        constants.dstRect[1] = d.top;
        constants.dstRect[2] = d.width;
        constants.dstRect[3] = d.height;
        constants.rtSize[0] = float(bufferWidth);
        constants.rtSize[1] = float(bufferHeight);
        constants.bgOrigin[0] = float(d.scLeft);
        constants.bgOrigin[1] = float(d.scTop);
        constants.mode = mode;
        constants.hdrOverlayNits = (std::isfinite(overlays.hdrOverlayNits) &&
                                    overlays.hdrOverlayNits >= 100.0f &&
                                    overlays.hdrOverlayNits <= 500.0f)
            ? overlays.hdrOverlayNits
            : 203.0f;
        list->SetGraphicsRoot32BitConstants(0, 16, &constants, 0);

        const UINT tableSlot = slotBase + (uiTarget ? (kLayerCount * 2u) : 0u) + i * 2u;
        const D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle{
            visibleHeap_->GetGPUDescriptorHandleForHeapStart().ptr + size_t(tableSlot) * descriptorIncrement_
        };
        list->SetGraphicsRootDescriptorTable(1, gpuHandle);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(6, 1, 0, 0);

        if (pqBgMode) {
            const D3D12_RESOURCE_BARRIER postDraw[2]{
                makeTransition(overlayTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
                makeTransition(hdrBgScratch_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
            };
            list->ResourceBarrier(2, postDraw);
        } else {
            const auto toCommon = makeTransition(overlayTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                 D3D12_RESOURCE_STATE_COMMON);
            list->ResourceBarrier(1, &toCommon);
        }
    }
}

void GpuOverlayCompositor::commitUploads() {
    for (auto& layer : layers_) {
        if (layer.pendingSerial != 0) {
            layer.uploadedSerial = layer.pendingSerial;
            layer.pendingSerial = 0;
        }
    }
    if (hasActiveSlot_ && activeCommandSlot_ < slotStates_.size()) {
        slotStates_[activeCommandSlot_].submitted = true;
    }
    hasActiveSlot_ = false;
}

void GpuOverlayCompositor::discardUploads() {
    for (auto& layer : layers_) {
        layer.pendingSerial = 0;
    }
    hasActiveSlot_ = false;
}

} // namespace veyra::engine
