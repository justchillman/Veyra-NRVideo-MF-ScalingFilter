#pragma once
#include "veyra/engine/GpuOverlay.h"
#include "veyra/pipeline/GpuPassUtils.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace veyra::engine {

class GpuOverlayCompositor {
public:
    struct FrameOverlays {
        std::shared_ptr<const GpuOverlayImage> subtitles;
        std::shared_ptr<const GpuOverlayImage> gameSubHud;
        std::shared_ptr<const GpuOverlayImage> danmakuChat;
        float hdrOverlayNits = 203.0f;

        bool empty() const noexcept { return !subtitles && !gameSubHud && !danmakuChat; }
        uint64_t subtitleSerial() const noexcept { return subtitles ? subtitles->serial : 0; }
        uint64_t gameSubSerial() const noexcept { return gameSubHud ? gameSubHud->serial : 0; }
        uint64_t danmakuSerial() const noexcept { return danmakuChat ? danmakuChat->serial : 0; }
    };

    static FrameOverlays capture(const OverlayStack* stack);

    void reset();

    bool prepareAndUpload(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                          uint32_t commandSlot, DXGI_FORMAT outputFormat,
                          const FrameOverlays& overlays);

    void draw(ID3D12GraphicsCommandList* list, ID3D12Resource* targetResource,
              D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned bufferWidth, unsigned bufferHeight,
              DXGI_FORMAT outputFormat, const FrameOverlays& overlays,
              bool uiTarget = false);

    void commitUploads();
    void discardUploads();

    // The blur under overlays that ask for one (GpuOverlayImage::blurRects) can be drawn: the shader is
    // there and the last attempt worked. False: the owner of the overlay draws a dark box instead.
    bool blurAvailable() const noexcept { return !blurFailed_; }

private:
    static constexpr UINT kLayerCount = 3;
    static constexpr UINT kDescriptorRingSlots = 32;
    // Per command slot: [0..5] layers 0..2 normal, [6..11] layers 0..2 uiTarget,
    //                   then [+0,+1] blur source (picture copy), [+2,+3] blur second pass source.
    static constexpr UINT kBlurDescriptorBase = kLayerCount * 4u;
    static constexpr UINT kDescriptorsPerSlot = kBlurDescriptorBase + 4u;

    struct LayerState {
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
        uint32_t width = 0;
        uint32_t height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        uint64_t uploadedSerial = 0;
        uint64_t pendingSerial = 0;
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> uploadSlots;
    };

    struct CommandSlotState {
        bool submitted = false;
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> retired;
    };

    bool ensurePipeline(ID3D12Device* device, DXGI_FORMAT outputFormat);
    bool ensureBlurTargets(uint32_t width, uint32_t height);
    // Blurs the given buffer-pixel rectangles of targetResource (RENDER_TARGET on entry and on exit). False: nothing was
    // changed and blur is switched off for good (blurFailed_).
    struct BlurJob { LONG left, top, right, bottom; float radius; bool smudge; };
    bool drawBlur(ID3D12GraphicsCommandList* list, ID3D12Resource* targetResource, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                  unsigned bufferWidth, unsigned bufferHeight, const std::vector<BlurJob>& jobs);

    ID3D12Device* device_ = nullptr;
    DXGI_FORMAT outputFormat_ = DXGI_FORMAT_UNKNOWN;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> blendPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pqOpaquePso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> blurPso_, blurFeatherPso_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> blurRtvHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> blurCopy_, blurPass_; // the picture under the overlay; after the first pass
    uint32_t blurW_ = 0, blurH_ = 0;
    bool blurFailed_ = false;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> visibleHeap_;
    UINT descriptorIncrement_ = 0;
    pipeline::DescriptorStager stager_;

    std::array<LayerState, kLayerCount> layers_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> hdrBgScratch_;
    uint32_t hdrBgScratchW_ = 0;
    uint32_t hdrBgScratchH_ = 0;

    std::vector<CommandSlotState> slotStates_;
    uint32_t activeCommandSlot_ = 0;
    bool hasActiveSlot_ = false;
};

} // namespace veyra::engine
