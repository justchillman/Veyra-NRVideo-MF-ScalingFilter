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

        bool empty() const noexcept { return !subtitles && !gameSubHud; }
        uint64_t subtitleSerial() const noexcept { return subtitles ? subtitles->serial : 0; }
        uint64_t gameSubSerial() const noexcept { return gameSubHud ? gameSubHud->serial : 0; }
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
    static constexpr UINT kLayerCount = 2;
    static constexpr UINT kDescriptorRingSlots = 32;
    // Per command slot: [0,1] layer0 normal, [2,3] layer1 normal,
    //                   [4,5] layer0 uiTarget, [6,7] layer1 uiTarget.
    // [8,9] blur source (picture copy), [10,11] blur second pass source.
    static constexpr UINT kDescriptorsPerSlot = 12;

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
