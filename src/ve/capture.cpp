// ViceEditor - grabbing the game's finished frames (see capture.h).
#include "capture.h"
#include "hudhide.h"
#include "game.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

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

// The direct queues seen submitting work, the last used first (each AddRef'd).
// The picture has to be copied on the one the swap chain presents on: on any
// other it may come too early, or never, if that queue waits for something.
struct Seen {
  ID3D12CommandQueue *q = nullptr;
  bool stalled = false; // a copy on it didn't finish
};
std::mutex g_queueLock;
std::vector<Seen> g_queues;
constexpr size_t kMaxQueues = 8;
size_t g_queueAt = 0;             // where a swap chain keeps its queue; 0 = not found
void *g_chainVt = nullptr, *g_queueVt = nullptr;
std::atomic<bool> g_sawPresent{false};

// Request state: 0 idle, 1 wanted, 2 done.
std::atomic<int> g_state{0};
std::atomic<bool> g_ok{false};
std::vector<uint8_t> g_pixels;
uint32_t g_w = 0, g_h = 0;
const char *g_error = "";
std::atomic<unsigned> g_ask{0}; // counts requests: a copy made for an earlier one is no use

// One copy under way, with everything the graphics card uses for it. If it
// never finishes, none of that may be used again: the next copy gets its own.
struct Copy {
  ID3D12Device *device = nullptr;
  ID3D12CommandAllocator *alloc = nullptr;
  ID3D12GraphicsCommandList *list = nullptr;
  ID3D12Fence *fence = nullptr;
  ID3D12Resource *readback = nullptr;
  UINT64 size = 0, value = 0; // of the buffer; what the fence reaches
  ID3D12CommandQueue *queue = nullptr;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
  D3D12_RESOURCE_DESC desc{};
  double at = 0; // when it was handed over; 0 = not in use
  unsigned ask = 0;
};
Copy g_copy;
std::vector<Copy> g_left; // given up on, until the card is done with them
std::mutex g_grabLock;
HANDLE g_fenceEvent = nullptr;
int g_tries = 0; // for this request
constexpr double kStall = 2.0; // s
constexpr int kMaxTries = 5;

template <class T> void release(T *&p) {
  if (p) p->Release();
  p = nullptr;
}

void drop(Copy &c) {
  release(c.readback);
  release(c.list);
  release(c.alloc);
  release(c.fence);
  release(c.queue);
  release(c.device);
  c = Copy{};
}

bool finished(const Copy &c) { return !c.fence || c.fence->GetCompletedValue() >= c.value; }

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
  static std::atomic<ID3D12CommandQueue *> s_last{nullptr};
  if (q && q != s_last.load(std::memory_order_relaxed)) {
    if (q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
      std::lock_guard<std::mutex> lock(g_queueLock);
      s_last = q;
      auto it = std::find_if(g_queues.begin(), g_queues.end(), [&](const Seen &e) { return e.q == q; });
      if (it != g_queues.end()) {
        std::rotate(g_queues.begin(), it, it + 1);
      } else {
        if (g_queues.size() >= kMaxQueues) {
          g_queues.back().q->Release();
          g_queues.pop_back();
        }
        q->AddRef();
        g_queues.insert(g_queues.begin(), Seen{q, false});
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

bool readPtr(const void *at, void **out) {
  __try {
    *out = *static_cast<void *const *>(at);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Where in a swap chain its queue is, from one of our own with a known queue.
size_t queueOffset(void *chain, void *queue) {
  for (size_t at = sizeof(void *); at < 0x800; at += sizeof(void *)) {
    void *p = nullptr;
    if (!readPtr(static_cast<uint8_t *>(chain) + at, &p)) return 0;
    if (p == queue) return at;
  }
  return 0;
}

// The queue this swap chain presents on, AddRef'd; null if it can't be told.
ID3D12CommandQueue *queueOf(IDXGISwapChain *sc) {
  void *vt = nullptr, *q = nullptr, *qvt = nullptr;
  if (!g_queueAt || !readPtr(sc, &vt) || vt != g_chainVt) return nullptr; // another class: laid out differently
  if (!readPtr(reinterpret_cast<uint8_t *>(sc) + g_queueAt, &q) || !q || !readPtr(q, &qvt) || qvt != g_queueVt) return nullptr;
  auto *queue = static_cast<ID3D12CommandQueue *>(q);
  queue->AddRef();
  return queue;
}

bool usable(ID3D12CommandQueue *q, ID3D12Device *dev) {
  if (q->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return false;
  ID3D12Device *d = nullptr;
  q->GetDevice(IID_PPV_ARGS(&d));
  const bool same = d == dev;
  release(d);
  return same;
}

// The queue to copy on: the swap chain's own, else the last used one; past any
// a copy got stuck on. AddRef'd.
ID3D12CommandQueue *pickQueue(IDXGISwapChain *sc, ID3D12Device *dev, const char **how) {
  std::lock_guard<std::mutex> lock(g_queueLock);
  auto stalled = [&](ID3D12CommandQueue *q) {
    for (const Seen &e : g_queues)
      if (e.q == q) return e.stalled;
    return false;
  };
  for (int pass = 0; pass < 2; ++pass) {
    if (ID3D12CommandQueue *q = queueOf(sc)) {
      if (!stalled(q) && usable(q, dev)) {
        *how = "the swap chain's";
        return q;
      }
      q->Release();
    }
    for (const Seen &e : g_queues)
      if (!e.stalled && usable(e.q, dev)) {
        *how = "a recently used";
        e.q->AddRef();
        return e.q;
      }
    for (Seen &e : g_queues) e.stalled = false; // all of them have been: start over
  }
  return nullptr;
}

void markStalled(ID3D12CommandQueue *q) {
  std::lock_guard<std::mutex> lock(g_queueLock);
  for (Seen &e : g_queues)
    if (e.q == q) {
      e.stalled = true;
      return;
    }
  if (g_queues.size() >= kMaxQueues) return;
  q->AddRef();
  g_queues.push_back(Seen{q, true});
}

// Things known to add queues and swap chains of their own, for the log.
void logSetup() {
  static bool s_said = false;
  if (s_said) return;
  s_said = true;
  std::string on;
  for (const char *m : {"sl.interposer.dll", "sl.dlss_g.dll", "nvngx_dlssg.dll", "dlssg_to_fsr3_amd_is_better.dll",
                        "amd_fidelityfx_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll", "libxess_fg.dll", "OptiScaler.dll",
                        "ReShade64.dll", "winevulkan.dll"})
    if (GetModuleHandleA(m)) on += std::string(on.empty() ? "" : ", ") + m;
  game::log("capture: queue %s in the swap chain; loaded: %s", g_queueAt ? "found" : "NOT found", on.empty() ? "no known frame generation or overlays" : on.c_str());
}

// Hands the copy over to the graphics card. False: it failed for good (said so).
bool submit(IDXGISwapChain *sc) {
  logSetup();
  IDXGISwapChain3 *sc3 = nullptr;
  if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) return fail("swapchain is not DXGI 1.4"), false;
  ID3D12Resource *bb = nullptr;
  HRESULT hr = sc3->GetBuffer(sc3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb));
  sc3->Release();
  if (FAILED(hr) || !bb) return fail("back buffer unavailable"), false;
  ID3D12Device *dev = nullptr;
  bb->GetDevice(IID_PPV_ARGS(&dev));
  const char *how = "";
  ID3D12CommandQueue *queue = dev ? pickQueue(sc, dev, &how) : nullptr;
  auto stop = [&](const char *why) {
    release(bb);
    release(dev);
    release(queue);
    fail(why);
    return false;
  };
  if (!queue) return stop("the game's render queue isn't known yet");
  static void *s_queue = nullptr;
  if (queue != s_queue) {
    s_queue = queue;
    std::lock_guard<std::mutex> lock(g_queueLock);
    game::log("capture: copying on %s queue %p (last submitting %p, %d known)", how, (void *)queue,
              g_queues.empty() ? nullptr : (void *)g_queues[0].q, int(g_queues.size()));
  }

  Copy &c = g_copy;
  if (c.device != dev) {
    drop(c);
    c.device = dev;
    dev->AddRef();
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&c.alloc))) ||
        FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.alloc, nullptr, IID_PPV_ARGS(&c.list))) ||
        FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&c.fence)))) {
      drop(c);
      return stop("couldn't create copy objects");
    }
    c.list->Close();
  }
  c.desc = bb->GetDesc();
  UINT64 total = 0;
  dev->GetCopyableFootprints(&c.desc, 0, 1, 0, &c.fp, nullptr, nullptr, &total);
  if (!c.readback || c.size < total) {
    release(c.readback);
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
                                            IID_PPV_ARGS(&c.readback))))
      return stop("couldn't create the readback buffer");
    c.size = total;
  }

  if (FAILED(c.alloc->Reset()) || FAILED(c.list->Reset(c.alloc, nullptr))) return stop("couldn't reuse the copy objects");
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = bb;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
  b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
  c.list->ResourceBarrier(1, &b);
  D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
  dst.pResource = c.readback;
  dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  dst.PlacedFootprint = c.fp;
  src.pResource = bb;
  src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  src.SubresourceIndex = 0;
  c.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
  std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
  c.list->ResourceBarrier(1, &b);
  if (FAILED(c.list->Close())) return stop("couldn't record the copy");
  ID3D12CommandList *lists[] = {c.list};
  g_execute(queue, 1, lists); // the original: not through our own hook
  if (FAILED(queue->Signal(c.fence, ++c.value))) return stop("the graphics device was lost");
  release(c.queue);
  c.queue = queue; // kept
  c.at = game::now();
  c.ask = g_ask.load();
  release(bb);
  release(dev);
  return true;
}

// The copied picture, out of the graphics card's hands.
void take(Copy &c) {
  const double took = game::now() - c.at;
  c.at = 0;
  if (c.ask != g_ask.load()) return; // for a request that was dropped
  if (c.fence->GetCompletedValue() == UINT64_MAX) return fail("the graphics device was lost");
  const UINT64 total = c.fp.Offset + UINT64(c.fp.Footprint.RowPitch) * c.desc.Height;
  uint8_t *mapped = nullptr;
  D3D12_RANGE range{0, SIZE_T(total < c.size ? total : c.size)};
  if (FAILED(c.readback->Map(0, &range, reinterpret_cast<void **>(&mapped))) || !mapped) return fail("couldn't read the copied frame");
  bool good = true;
  g_w = uint32_t(c.desc.Width);
  g_h = c.desc.Height;
  g_pixels.resize(size_t(g_w) * g_h * 4);
  for (uint32_t y = 0; y < g_h && good; ++y)
    good = convertRow(c.desc.Format, mapped + c.fp.Offset + size_t(y) * c.fp.Footprint.RowPitch, &g_pixels[size_t(y) * g_w * 4], g_w);
  D3D12_RANGE none{0, 0};
  c.readback->Unmap(0, &none);
  if (!good) return fail("unsupported back-buffer format");
  // Identical grabs in a row mean the copy isn't seeing new frames: say so.
  uint64_t sum = 1469598103934665603ull;
  for (size_t i = 0; i < g_pixels.size(); i += 4093) sum = (sum ^ g_pixels[i]) * 1099511628211ull;
  static uint64_t s_last = 0;
  static int s_same = 0, s_grabs = 0;
  ++s_grabs;
  if (sum == s_last) {
    if (++s_same == 30) game::log("capture: the last 30 grabs were identical (queue %p)", (void *)c.queue);
  } else {
    s_same = 0;
  }
  s_last = sum;
  if (s_grabs == 1 || s_grabs % 300 == 0)
    game::log("capture: grab %d, %ux%u format %d, took %.0f ms", s_grabs, g_w, g_h, int(c.desc.Format), took * 1000.0);
  g_error = "";
  g_ok = true;
  g_state = 2;
}

// Each Present while a picture is wanted. The copy is nearly always done within
// a few milliseconds. If not, the game goes on and later Presents look again:
// holding it here could hold up the very thing the queue is waiting for.
void grab(IDXGISwapChain *sc) {
  Copy &c = g_copy;
  for (size_t i = g_left.size(); i-- > 0;)
    if (finished(g_left[i])) {
      drop(g_left[i]);
      g_left.erase(g_left.begin() + ptrdiff_t(i));
    }
  if (c.at > 0) {
    if (finished(c)) {
      take(c);
      if (g_state.load() != 1) return;
    } else {
      const bool stuck = game::now() - c.at > kStall;
      if (!stuck && c.ask == g_ask.load()) return; // give it time
      if (stuck) {
        game::log("capture: a copy on queue %p didn't finish in %.0f s; trying another way", (void *)c.queue, kStall);
        markStalled(c.queue);
      }
      if (g_left.size() >= 16) return fail("the graphics card isn't finishing the frame copies");
      g_left.push_back(c); // its things stay with it
      c = Copy{};
    }
  }
  static unsigned s_for = 0;
  if (s_for != g_ask.load()) {
    s_for = g_ask.load();
    g_tries = 0;
  }
  if (++g_tries > kMaxTries) return fail("the frame copy didn't finish, on any of the game's queues");
  if (!submit(sc)) return;
  if (!finished(c)) {
    if (!g_fenceEvent) g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ResetEvent(g_fenceEvent);
    c.fence->SetEventOnCompletion(c.value, g_fenceEvent);
    WaitForSingleObject(g_fenceEvent, 100);
  }
  if (finished(c)) take(c);
}

void onPresent(IDXGISwapChain *sc, UINT flags) {
  g_sawPresent = true;
  hudhide::notePresent(sc);
  if ((flags & DXGI_PRESENT_TEST) || g_state.load() != 1) return;
  std::unique_lock<std::mutex> one(g_grabLock, std::try_to_lock);
  if (one && g_state.load() == 1) grab(sc);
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
    g_chainVt = scVt;
    g_queueVt = qVt;
    g_queueAt = queueOffset(sc, queue);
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
  return g_installed && g_sawPresent && !g_queues.empty();
}

void request() {
  g_ok = false;
  ++g_ask;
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
