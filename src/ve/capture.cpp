// ViceEditor - grabbing the game's finished frames (see capture.h).
#include "capture.h"
#include "hudhide.h"
#include "game.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

void hostLog(const char *fmt, ...);

namespace ve::capture {
namespace {

// vtable slots (IUnknown 0-2, IDXGIObject 3-6, IDXGIDeviceSubObject 7, IDXGISwapChain 8..).
constexpr int kPresentSlot = 8;          // IDXGISwapChain::Present
constexpr int kPresent1Slot = 22;        // IDXGISwapChain1::Present1
constexpr int kExecuteSlot = 10;         // ID3D12CommandQueue::ExecuteCommandLists

using PresentFn = HRESULT(STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE *)(IDXGISwapChain1 *, UINT, UINT, const DXGI_PRESENT_PARAMETERS *);
using ExecuteFn = void(STDMETHODCALLTYPE *)(ID3D12CommandQueue *, UINT, ID3D12CommandList *const *);

PresentFn g_present = nullptr;
Present1Fn g_present1 = nullptr;
ExecuteFn g_execute = nullptr;
bool g_installed = false, g_tried = false;

std::mutex g_queueLock;
ID3D12CommandQueue *g_queue = nullptr;     // the game's direct queue (AddRef'd)
std::atomic<bool> g_sawPresent{false};

// Request state: 0 idle, 1 wanted, 2 done.
std::atomic<int> g_state{0};
std::atomic<bool> g_ok{false};
std::vector<uint8_t> g_pixels;
uint32_t g_w = 0, g_h = 0;
const char *g_error = "";

// Copy resources, made for the device the swapchain lives on.
ID3D12Device *g_device = nullptr;
ID3D12CommandAllocator *g_alloc = nullptr;
ID3D12GraphicsCommandList *g_list = nullptr;
ID3D12Fence *g_fence = nullptr;
HANDLE g_fenceEvent = nullptr;
UINT64 g_fenceValue = 0;
ID3D12Resource *g_readback = nullptr;
UINT64 g_readbackSize = 0;

template <class T> void release(T *&p) {
  if (p) p->Release();
  p = nullptr;
}

void dropCopyState() {
  release(g_readback);
  release(g_list);
  release(g_alloc);
  release(g_fence);
  release(g_device);
  g_readbackSize = 0;
}

bool patchSlot(void **vtable, int slot, void *hook, void **original) {
  DWORD old = 0;
  if (!VirtualProtect(&vtable[slot], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return false;
  *original = vtable[slot];
  vtable[slot] = hook;
  VirtualProtect(&vtable[slot], sizeof(void *), old, &old);
  FlushInstructionCache(GetCurrentProcess(), &vtable[slot], sizeof(void *));
  return true;
}

void STDMETHODCALLTYPE hkExecute(ID3D12CommandQueue *q, UINT n, ID3D12CommandList *const *lists) {
  // Remember a direct queue: the one the game renders and presents with.
  if (q) {
    D3D12_COMMAND_QUEUE_DESC d = q->GetDesc();
    if (d.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
      std::lock_guard<std::mutex> lock(g_queueLock);
      if (g_queue != q) {
        if (g_queue) g_queue->Release();
        g_queue = q;
        q->AddRef();
      }
    }
  }
  g_execute(q, n, lists);
}

// 8-bit RGBA from a mapped row of the back buffer.
bool convertRow(DXGI_FORMAT f, const uint8_t *src, uint8_t *dst, uint32_t w) {
  switch (f) {
  case DXGI_FORMAT_R8G8B8A8_UNORM:
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    for (uint32_t x = 0; x < w; ++x) {
      memcpy(dst + x * 4, src + x * 4, 3);
      dst[x * 4 + 3] = 255;
    }
    return true;
  case DXGI_FORMAT_B8G8R8A8_UNORM:
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8X8_UNORM:
    for (uint32_t x = 0; x < w; ++x) {
      dst[x * 4 + 0] = src[x * 4 + 2];
      dst[x * 4 + 1] = src[x * 4 + 1];
      dst[x * 4 + 2] = src[x * 4 + 0];
      dst[x * 4 + 3] = 255;
    }
    return true;
  case DXGI_FORMAT_R10G10B10A2_UNORM:
    for (uint32_t x = 0; x < w; ++x) {
      uint32_t v;
      memcpy(&v, src + x * 4, 4);
      dst[x * 4 + 0] = uint8_t((v & 0x3FF) >> 2);
      dst[x * 4 + 1] = uint8_t(((v >> 10) & 0x3FF) >> 2);
      dst[x * 4 + 2] = uint8_t(((v >> 20) & 0x3FF) >> 2);
      dst[x * 4 + 3] = 255;
    }
    return true;
  case DXGI_FORMAT_R16G16B16A16_FLOAT: {
    // scRGB (HDR output): linear, 1.0 = 80 nits. Clamp and encode sRGB for an SDR file.
    auto half = [](uint16_t h) {
      uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
      float v = e == 0 ? m / 1024.f / 16384.f : (e == 31 ? 65504.f : ldexpf(1.f + m / 1024.f, int(e) - 15));
      return s ? -v : v;
    };
    for (uint32_t x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c) {
        uint16_t h;
        memcpy(&h, src + x * 8 + c * 2, 2);
        float v = fminf(fmaxf(half(h), 0.f), 1.f);
        v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.f / 2.4f) - 0.055f;
        dst[x * 4 + c] = uint8_t(v * 255.f + 0.5f);
        dst[x * 4 + 3] = 255;
      }
    return true;
  }
  default:
    return false;
  }
}

void fail(const char *why) {
  g_error = why;
  g_ok = false;
  g_state = 2;
}

void grab(IDXGISwapChain *sc) {
  IDXGISwapChain3 *sc3 = nullptr;
  if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) return fail("swapchain is not DXGI 1.4");
  ID3D12Resource *bb = nullptr;
  HRESULT hr = sc3->GetBuffer(sc3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb));
  sc3->Release();
  if (FAILED(hr) || !bb) return fail("back buffer unavailable");

  ID3D12Device *dev = nullptr;
  bb->GetDevice(IID_PPV_ARGS(&dev));
  // The queue the swap chain presents on (a D3D12 swap chain's "device" is its
  // queue): the copy then runs after the frame's own work. The queue that last
  // submitted work can be another one (VODKA's), which left every export one frozen frame.
  ID3D12CommandQueue *queue = nullptr;
  bool fromChain = SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&queue))) && queue;
  if (!fromChain) {
    std::lock_guard<std::mutex> lock(g_queueLock);
    queue = g_queue;
    if (queue) queue->AddRef();
  }
  static bool s_saidQueue = false;
  if (!s_saidQueue) {
    s_saidQueue = true;
    D3D12_COMMAND_QUEUE_DESC qd = queue ? queue->GetDesc() : D3D12_COMMAND_QUEUE_DESC{};
    game::log("capture: copying on the %s queue %p (type %d); last submitting queue %p", fromChain ? "swap chain's" : "last-used",
              (void *)queue, int(qd.Type), (void *)g_queue);
  }
  auto cleanup = [&] {
    release(bb);
    release(dev);
    release(queue);
  };
  if (!dev || !queue) {
    cleanup();
    return fail("the game's render queue isn't known yet");
  }
  ID3D12Device *qdev = nullptr;
  queue->GetDevice(IID_PPV_ARGS(&qdev));
  bool sameDevice = qdev == dev;
  release(qdev);
  if (!sameDevice) {
    cleanup();
    return fail("render queue and swapchain are on different devices");
  }

  if (g_device != dev) {
    dropCopyState();
    g_device = dev;
    dev->AddRef();
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_alloc))) ||
        FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc, nullptr, IID_PPV_ARGS(&g_list))) ||
        FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) {
      dropCopyState();
      cleanup();
      return fail("couldn't create copy objects");
    }
    g_list->Close();
    if (!g_fenceEvent) g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }

  D3D12_RESOURCE_DESC desc = bb->GetDesc();
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
  UINT64 total = 0;
  dev->GetCopyableFootprints(&desc, 0, 1, 0, &fp, nullptr, nullptr, &total);
  if (!g_readback || g_readbackSize < total) {
    release(g_readback);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = total;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                            IID_PPV_ARGS(&g_readback)))) {
      cleanup();
      return fail("couldn't create the readback buffer");
    }
    g_readbackSize = total;
  }

  g_alloc->Reset();
  g_list->Reset(g_alloc, nullptr);
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = bb;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
  b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
  g_list->ResourceBarrier(1, &b);
  D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
  dst.pResource = g_readback;
  dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  dst.PlacedFootprint = fp;
  src.pResource = bb;
  src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  src.SubresourceIndex = 0;
  g_list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
  std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
  g_list->ResourceBarrier(1, &b);
  g_list->Close();
  ID3D12CommandList *lists[] = {g_list};
  g_execute(queue, 1, lists); // the original: not through our own hook
  queue->Signal(g_fence, ++g_fenceValue);
  if (g_fence->GetCompletedValue() < g_fenceValue) {
    g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent);
    WaitForSingleObject(g_fenceEvent, 2000);
  }
  if (g_fence->GetCompletedValue() < g_fenceValue) { // never read a copy that hasn't happened
    cleanup();
    return fail("the frame copy didn't finish in 2 s");
  }

  uint8_t *mapped = nullptr;
  D3D12_RANGE range{0, SIZE_T(total)};
  bool good = SUCCEEDED(g_readback->Map(0, &range, reinterpret_cast<void **>(&mapped))) && mapped;
  if (good) {
    g_w = uint32_t(desc.Width);
    g_h = desc.Height;
    g_pixels.resize(size_t(g_w) * g_h * 4);
    for (uint32_t y = 0; y < g_h && good; ++y)
      good = convertRow(desc.Format, mapped + fp.Offset + size_t(y) * fp.Footprint.RowPitch, &g_pixels[size_t(y) * g_w * 4], g_w);
    D3D12_RANGE none{0, 0};
    g_readback->Unmap(0, &none);
    // Identical grabs in a row mean the copy isn't seeing new frames: say so.
    uint64_t sum = 1469598103934665603ull;
    for (size_t i = 0; i < g_pixels.size(); i += 4093) sum = (sum ^ g_pixels[i]) * 1099511628211ull;
    static uint64_t s_last = 0;
    static int s_same = 0, s_grabs = 0;
    ++s_grabs;
    if (sum == s_last) {
      if (++s_same == 30) game::log("capture: the last 30 grabs were identical (swap chain %p, buffer %u)", (void *)sc, 0u);
    } else {
      s_same = 0;
    }
    s_last = sum;
    if (s_grabs == 1 || s_grabs % 300 == 0)
      game::log("capture: grab %d, %ux%u format %d", s_grabs, g_w, g_h, int(desc.Format));
  }
  cleanup();
  if (!good) return fail("unsupported back-buffer format");
  g_error = "";
  g_ok = true;
  g_state = 2;
}

void onPresent(IDXGISwapChain *sc, UINT flags) {
  g_sawPresent = true;
  hudhide::notePresent(sc);
  if ((flags & DXGI_PRESENT_TEST) || g_state.load() != 1) return;
  grab(sc);
}

HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain *sc, UINT sync, UINT flags) {
  onPresent(sc, flags);
  return g_present(sc, sync, flags);
}
HRESULT STDMETHODCALLTYPE hkPresent1(IDXGISwapChain1 *sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS *p) {
  onPresent(sc, flags);
  return g_present1(sc, sync, flags, p);
}

} // namespace

bool install() {
  if (g_installed) return true;
  if (g_tried) return false;
  g_tried = true;
  // A throwaway device, queue and swapchain on a hidden window, only to read
  // the vtables (shared by every object of those classes in the process).
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"ViceEditorCaptureProbe";
  RegisterClassW(&wc);
  HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
  ID3D12Device *dev = nullptr;
  ID3D12CommandQueue *queue = nullptr;
  IDXGIFactory4 *factory = nullptr;
  IDXGISwapChain1 *sc = nullptr;
  bool ok = false;
  do {
    if (!wnd || FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) break;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) break;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) break;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = sd.Height = 64;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(queue, wnd, &sd, nullptr, nullptr, &sc))) break;
    void **scVt = *reinterpret_cast<void ***>(sc);
    void **qVt = *reinterpret_cast<void ***>(queue);
    ok = patchSlot(qVt, kExecuteSlot, reinterpret_cast<void *>(&hkExecute), reinterpret_cast<void **>(&g_execute)) &&
         patchSlot(scVt, kPresentSlot, reinterpret_cast<void *>(&hkPresent), reinterpret_cast<void **>(&g_present)) &&
         patchSlot(scVt, kPresent1Slot, reinterpret_cast<void *>(&hkPresent1), reinterpret_cast<void **>(&g_present1));
  } while (false);
  if (sc) sc->Release();
  if (factory) factory->Release();
  if (queue) queue->Release();
  if (dev) dev->Release();
  if (wnd) DestroyWindow(wnd);
  g_installed = ok;
  hostLog("capture: %s", ok ? "frame grab hooked (DXGI Present)" : "couldn't hook DXGI Present; export is off");
  return ok;
}

bool ready() {
  std::lock_guard<std::mutex> lock(g_queueLock);
  return g_installed && g_sawPresent && g_queue;
}

void request() {
  g_ok = false;
  g_state = 1;
}
void cancel() {
  int wanted = 1;
  g_state.compare_exchange_strong(wanted, 0);
}
bool done() { return g_state.load() == 2; }
bool ok() { return g_ok.load(); }
const std::vector<uint8_t> &pixels() { return g_pixels; }
uint32_t width() { return g_w; }
uint32_t height() { return g_h; }
const char *lastError() { return g_error; }

} // namespace ve::capture
