// ViceEditor - hiding the game's HUD without ReShade (see hudhide.h).
#include "hudhide.h"
#include "paths.h"
#include "../runner.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace ve::hudhide {
namespace {

// Interface pixel shaders (CRC32 of the bytecode; see hudhide.h).
constexpr uint32_t kHudShaders[] = {0xEFE4FFFAu, 0x72F3CBB3u};

// vtable slots (d3d12.h order).
constexpr int kDevCreateGraphicsPso = 10; // ID3D12Device
constexpr int kDevCreatePipelineLibrary = 44; // ID3D12Device1
constexpr int kDevCreatePso = 47;         // ID3D12Device2
constexpr int kLibLoadGraphics = 9;       // ID3D12PipelineLibrary
constexpr int kLibLoadPipeline = 13;      // ID3D12PipelineLibrary1
constexpr int kDevCreateList = 12;        // ID3D12Device::CreateCommandList
constexpr int kDevCreateHeap = 14;        // ID3D12Device::CreateDescriptorHeap
constexpr int kDevCreateRootSig = 16;     // ID3D12Device::CreateRootSignature
constexpr int kDevCreateSrv = 18;         // ID3D12Device::CreateShaderResourceView
constexpr int kDevCreateList1 = 51;       // ID3D12Device4::CreateCommandList1
constexpr int kListReset = 10;            // ID3D12GraphicsCommandList
constexpr int kListDraw = 12;
constexpr int kListDrawIndexed = 13;
constexpr int kListSetPso = 25;
constexpr int kDevCreateRtv = 20;         // ID3D12Device::CreateRenderTargetView
constexpr int kListSetTargets = 46;       // ID3D12GraphicsCommandList::OMSetRenderTargets

using CreateGraphicsPsoFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device *, const D3D12_GRAPHICS_PIPELINE_STATE_DESC *,
                                                         REFIID, void **);
using CreatePsoFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device2 *, const D3D12_PIPELINE_STATE_STREAM_DESC *, REFIID,
                                                 void **);
using LoadGraphicsFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12PipelineLibrary *, LPCWSTR,
                                                    const D3D12_GRAPHICS_PIPELINE_STATE_DESC *, REFIID, void **);
using LoadPipelineFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12PipelineLibrary1 *, LPCWSTR,
                                                    const D3D12_PIPELINE_STATE_STREAM_DESC *, REFIID, void **);
using ResetFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12GraphicsCommandList *, ID3D12CommandAllocator *,
                                             ID3D12PipelineState *);
using DrawFn = void(STDMETHODCALLTYPE *)(ID3D12GraphicsCommandList *, UINT, UINT, UINT, UINT);
using DrawIndexedFn = void(STDMETHODCALLTYPE *)(ID3D12GraphicsCommandList *, UINT, UINT, UINT, INT, UINT);
using SetPsoFn = void(STDMETHODCALLTYPE *)(ID3D12GraphicsCommandList *, ID3D12PipelineState *);
using CreateRtvFn = void(STDMETHODCALLTYPE *)(ID3D12Device *, ID3D12Resource *, const D3D12_RENDER_TARGET_VIEW_DESC *,
                                              D3D12_CPU_DESCRIPTOR_HANDLE);
using SetTargetsFn = void(STDMETHODCALLTYPE *)(ID3D12GraphicsCommandList *, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE *, BOOL,
                                               const D3D12_CPU_DESCRIPTOR_HANDLE *);

CreateGraphicsPsoFn g_createGraphicsPso = nullptr;
CreatePsoFn g_createPso = nullptr;
LoadGraphicsFn g_loadGraphics = nullptr;
LoadPipelineFn g_loadPipeline = nullptr;
CreateRtvFn g_createRtv = nullptr;
using CreateListFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device *, UINT, D3D12_COMMAND_LIST_TYPE, ID3D12CommandAllocator *,
                                                  ID3D12PipelineState *, REFIID, void **);
using CreateList1Fn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device4 *, UINT, D3D12_COMMAND_LIST_TYPE, D3D12_COMMAND_LIST_FLAGS,
                                                   REFIID, void **);
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device *, const D3D12_DESCRIPTOR_HEAP_DESC *, REFIID, void **);
using CreateRootSigFn = HRESULT(STDMETHODCALLTYPE *)(ID3D12Device *, UINT, const void *, SIZE_T, REFIID, void **);
using CreateSrvFn = void(STDMETHODCALLTYPE *)(ID3D12Device *, ID3D12Resource *, const D3D12_SHADER_RESOURCE_VIEW_DESC *,
                                              D3D12_CPU_DESCRIPTOR_HANDLE);
CreateListFn g_createList = nullptr;
CreateList1Fn g_createList1 = nullptr;
CreateHeapFn g_createHeap = nullptr;
CreateRootSigFn g_createRootSig = nullptr;
CreateSrvFn g_createSrv = nullptr;

// The functions behind each kind of command list. The game's lists don't share
// their function table with a list we make ourselves (the hooks on ours never
// ran), so every table met at list creation is hooked, with its own originals.
struct ListTable {
  void **vt = nullptr;
  ResetFn reset = nullptr;
  DrawFn draw = nullptr;
  DrawIndexedFn drawIndexed = nullptr;
  SetPsoFn setPso = nullptr;
  SetTargetsFn setTargets = nullptr;
};
constexpr uint32_t kMaxListTables = 64;
ListTable g_lists[kMaxListTables];
std::atomic<uint32_t> g_listTables{0};
SRWLOCK g_listLock = SRWLOCK_INIT;
const ListTable &tableOf(ID3D12GraphicsCommandList *l) {
  void **vt = *reinterpret_cast<void ***>(l);
  uint32_t n = g_listTables.load(std::memory_order_acquire);
  for (uint32_t i = 0; i < n; ++i)
    if (g_lists[i].vt == vt) return g_lists[i];
  return g_lists[0]; // a copy made of a hooked table
}

std::atomic<bool> g_hide{false};
std::atomic<uint32_t> g_pipes{0}, g_hudPipes{0}, g_skipped{0};
std::atomic<uint32_t> g_planePipes{0}, g_planeDraws{0}, g_planeSkipped{0}, g_setPsoCalls{0}, g_drawCalls{0};
std::atomic<uint32_t> g_planeOpaque{0}, g_planeBlanked{0};
// The descriptors VODKA's plane pass views its planes through (mode 8).
std::atomic<SIZE_T> g_planeViews{0}, g_planeViewsEnd{0};
std::atomic<uint32_t> g_planePair{1}; // views a draw has there: 1, or 2 (Tequila: the plane, then the scene)
std::atomic<uint32_t> g_planeStep{1};
std::atomic<uint32_t> g_sinceDeep{1000}, g_planeKept{0}; // see interfaceView
std::string g_status = "not installed";

// Every pipeline: CRC32 of its pixel shader and whether render target 0 blends.
// The interface is told apart two ways: by known shader hashes (HudShaders), or,
// since those change when the shaders are rebuilt (VODKA translates the Xbox
// shaders, so a new VODKA can mean new bytecode), as blended draws straight into
// the swap chain's image: the HUD is drawn last, over the finished picture.
struct PipeInfo {
  uint32_t crc = 0;
  bool blend = false;
  bool hasPs = false;
  bool plane = false; // VODKA's own shader that lays the interface plane over the scene
  bool graded = false; // Tequila's: the scene itself, made ready for an HDR display
  bool lit = false;   // the same, but it mixes with the scene itself (HDR at 4K), unblended
};
SRWLOCK g_pipeLock = SRWLOCK_INIT;
std::unordered_map<void *, PipeInfo> g_pipeInfo;
std::vector<uint32_t> g_hudCrcs(std::begin(kHudShaders), std::end(kHudShaders));
int g_mode = 12; // HudHideMode bits: 1 hashes, 2 blended draws into the screen image, 4 VODKA's interface plane, 8 its view

// Render-target views -> resources, and the swap chain's images.
SRWLOCK g_rtvLock = SRWLOCK_INIT;
std::unordered_map<SIZE_T, ID3D12Resource *> g_rtv;
std::unordered_set<ID3D12Resource *> g_back;
std::atomic<uint32_t> g_backDraws{0};
// Shaders seen drawing into the screen image (for the log).
SRWLOCK g_seenLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, uint32_t> g_seen; // crc | blend << 32 -> draws

// This thread's command list: its pipeline and whether it targets the screen image.
thread_local ID3D12GraphicsCommandList *tl_list = nullptr;
thread_local PipeInfo tl_pipe;
thread_local bool tl_back = false;

uint32_t crc32(const uint8_t *p, size_t n) {
  static uint32_t table[256];
  static std::once_flag once;
  std::call_once(once, [] {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  });
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 255] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

uint32_t psCrc(const D3D12_SHADER_BYTECODE *ps) {
  if (!ps || !ps->pShaderBytecode || ps->BytecodeLength == 0) return 0;
  return crc32(static_cast<const uint8_t *>(ps->pShaderBytecode), ps->BytecodeLength);
}

// VODKA compiles its plane shader (crates/larp-gpu/src/planes.rs) from source at
// run time, so the names of its constants and sampler are in the bytecode. Its
// overlay shader (F9 / F10) has the first but calls no sampler "stretch".
// Tequila has another that reads the scene, "scene", and lays the interface over
// it as light: that one isn't blended, but is the interface all the same.
bool isPlaneShader(const D3D12_SHADER_BYTECODE *ps, bool *lit = nullptr) {
  if (!ps || !ps->pShaderBytecode || ps->BytecodeLength < 32 || ps->BytecodeLength > 16384) return false;
  const char *b = static_cast<const char *>(ps->pShaderBytecode), *e = b + ps->BytecodeLength;
  if (memcmp(b, "DXBC", 4) != 0) return false;
  auto has = [&](const char *s) { return std::search(b, e, s, s + strlen(s) + 1) != e; }; // with its NUL
  if (!has("paper_white_nits") || !has("stretch")) return false;
  if (lit) *lit = has("scene");
  return true;
}
// Tequila's RenoDX HDR reads the scene through the same views as the interface.
bool isGradedShader(const D3D12_SHADER_BYTECODE *ps) {
  if (!ps || !ps->pShaderBytecode || ps->BytecodeLength < 32 || ps->BytecodeLength > 16384) return false;
  const char *b = static_cast<const char *>(ps->pShaderBytecode), *e = b + ps->BytecodeLength;
  if (memcmp(b, "DXBC", 4) != 0) return false;
  auto has = [&](const char *s) { return std::search(b, e, s, s + strlen(s) + 1) != e; };
  return has("paper_white_nits") && has("peak_nits") && has("plane") && !has("stretch");
}
// Bounded counters: enough to tell in the log that a hook runs, without
// every recording thread fighting over one cache line.
void tick(std::atomic<uint32_t> &c) {
  if (c.load(std::memory_order_relaxed) < 1000) c.fetch_add(1, std::memory_order_relaxed);
}

void note(void *obj, const D3D12_SHADER_BYTECODE *ps, bool blend) {
  if (!obj) return;
  PipeInfo pi;
  pi.hasPs = ps && ps->pShaderBytecode && ps->BytecodeLength;
  pi.crc = psCrc(ps);
  pi.blend = blend;
  pi.plane = isPlaneShader(ps, &pi.lit);
  if (pi.plane) g_planePipes.fetch_add(1, std::memory_order_relaxed);
  pi.graded = !pi.plane && isGradedShader(ps);
  // These draw the scene through the views the interface has too.
  if ((pi.plane && !blend && !pi.lit) || pi.graded) g_planeOpaque.fetch_add(1);
  g_pipes.fetch_add(1, std::memory_order_relaxed);
  if (pi.hasPs && std::find(g_hudCrcs.begin(), g_hudCrcs.end(), pi.crc) != g_hudCrcs.end())
    g_hudPipes.fetch_add(1, std::memory_order_relaxed);
  AcquireSRWLockExclusive(&g_pipeLock);
  g_pipeInfo[obj] = pi; // a freed pipeline's address can come back: overwrite
  ReleaseSRWLockExclusive(&g_pipeLock);
}

PipeInfo infoOf(ID3D12PipelineState *p) {
  PipeInfo pi;
  if (!p) return pi;
  AcquireSRWLockShared(&g_pipeLock);
  auto it = g_pipeInfo.find(p);
  if (it != g_pipeInfo.end()) pi = it->second;
  ReleaseSRWLockShared(&g_pipeLock);
  return pi;
}

// The pixel shader of a pipeline state stream, or null. Each subobject is
// { TYPE; inner } aligned to a pointer (CD3DX12_PIPELINE_STATE_STREAM_SUBOBJECT).
template <typename T> struct Sub {
  struct alignas(void *) S {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
    T inner;
  };
  static constexpr size_t size = sizeof(S);
  static constexpr size_t inner = offsetof(S, inner);
};
const D3D12_SHADER_BYTECODE *streamPs(const D3D12_PIPELINE_STATE_STREAM_DESC *d, bool *blend) {
  *blend = false;
  if (!d || !d->pPipelineStateSubobjectStream) return nullptr;
  const D3D12_SHADER_BYTECODE *found = nullptr;
  const uint8_t *p = static_cast<const uint8_t *>(d->pPipelineStateSubobjectStream), *end = p + d->SizeInBytes;
  while (p + sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE) <= end) {
    auto type = *reinterpret_cast<const D3D12_PIPELINE_STATE_SUBOBJECT_TYPE *>(p);
    size_t sz = 0;
    switch (type) {
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS:
      found = reinterpret_cast<const D3D12_SHADER_BYTECODE *>(p + Sub<D3D12_SHADER_BYTECODE>::inner);
      sz = Sub<D3D12_SHADER_BYTECODE>::size;
      break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE: sz = Sub<ID3D12RootSignature *>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS: sz = Sub<D3D12_SHADER_BYTECODE>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT: sz = Sub<D3D12_STREAM_OUTPUT_DESC>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND:
      *blend = reinterpret_cast<const D3D12_BLEND_DESC *>(p + Sub<D3D12_BLEND_DESC>::inner)->RenderTarget[0].BlendEnable != 0;
      sz = Sub<D3D12_BLEND_DESC>::size;
      break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK:
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK: sz = Sub<UINT>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER: sz = Sub<D3D12_RASTERIZER_DESC>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL: sz = Sub<D3D12_DEPTH_STENCIL_DESC>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT: sz = Sub<D3D12_INPUT_LAYOUT_DESC>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE:
      sz = Sub<D3D12_INDEX_BUFFER_STRIP_CUT_VALUE>::size;
      break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY:
      sz = Sub<D3D12_PRIMITIVE_TOPOLOGY_TYPE>::size;
      break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS: sz = Sub<D3D12_RT_FORMAT_ARRAY>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT: sz = Sub<DXGI_FORMAT>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC: sz = Sub<DXGI_SAMPLE_DESC>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO: sz = Sub<D3D12_CACHED_PIPELINE_STATE>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS: sz = Sub<D3D12_PIPELINE_STATE_FLAGS>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1: sz = Sub<D3D12_DEPTH_STENCIL_DESC1>::size; break;
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VIEW_INSTANCING: sz = Sub<D3D12_VIEW_INSTANCING_DESC>::size; break;
    default: return found; // a subobject this SDK doesn't size: stop rather than misread
    }
    p += sz;
  }
  return found;
}

HRESULT STDMETHODCALLTYPE hkCreateGraphicsPso(ID3D12Device *dev, const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,
                                              REFIID riid, void **out) {
  HRESULT hr = g_createGraphicsPso(dev, d, riid, out);
  if (SUCCEEDED(hr) && out && d) note(*out, &d->PS, d->BlendState.RenderTarget[0].BlendEnable != 0);
  return hr;
}
HRESULT STDMETHODCALLTYPE hkCreatePso(ID3D12Device2 *dev, const D3D12_PIPELINE_STATE_STREAM_DESC *d, REFIID riid,
                                      void **out) {
  HRESULT hr = g_createPso(dev, d, riid, out);
  if (SUCCEEDED(hr) && out) {
    bool blend = false;
    const D3D12_SHADER_BYTECODE *ps = streamPs(d, &blend);
    note(*out, ps, blend);
  }
  return hr;
}
HRESULT STDMETHODCALLTYPE hkLoadGraphics(ID3D12PipelineLibrary *lib, LPCWSTR name,
                                         const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d, REFIID riid, void **out) {
  HRESULT hr = g_loadGraphics(lib, name, d, riid, out);
  if (SUCCEEDED(hr) && out && d) note(*out, &d->PS, d->BlendState.RenderTarget[0].BlendEnable != 0);
  return hr;
}
HRESULT STDMETHODCALLTYPE hkLoadPipeline(ID3D12PipelineLibrary1 *lib, LPCWSTR name,
                                         const D3D12_PIPELINE_STATE_STREAM_DESC *d, REFIID riid, void **out) {
  HRESULT hr = g_loadPipeline(lib, name, d, riid, out);
  if (SUCCEEDED(hr) && out) {
    bool blend = false;
    const D3D12_SHADER_BYTECODE *ps = streamPs(d, &blend);
    note(*out, ps, blend);
  }
  return hr;
}

void STDMETHODCALLTYPE hkCreateRtv(ID3D12Device *dev, ID3D12Resource *res, const D3D12_RENDER_TARGET_VIEW_DESC *d,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
  g_createRtv(dev, res, d, h);
  AcquireSRWLockExclusive(&g_rtvLock);
  g_rtv[h.ptr] = res; // not owned; only compared against the swap chain's images
  ReleaseSRWLockExclusive(&g_rtvLock);
}

bool isBack(SIZE_T handle) {
  AcquireSRWLockShared(&g_rtvLock);
  bool b = false;
  auto it = g_rtv.find(handle);
  if (it != g_rtv.end()) b = g_back.count(it->second) != 0;
  ReleaseSRWLockShared(&g_rtvLock);
  return b;
}

void STDMETHODCALLTYPE hkSetTargets(ID3D12GraphicsCommandList *l, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE *rt,
                                    BOOL single, const D3D12_CPU_DESCRIPTOR_HANDLE *ds) {
  tl_list = l;
  tl_back = n > 0 && rt && isBack(rt[0].ptr);
  tableOf(l).setTargets(l, n, rt, single, ds);
}

HRESULT STDMETHODCALLTYPE hkReset(ID3D12GraphicsCommandList *l, ID3D12CommandAllocator *a, ID3D12PipelineState *p) {
  tl_list = l;
  tl_pipe = infoOf(p);
  tl_back = false;
  return tableOf(l).reset(l, a, p);
}
void STDMETHODCALLTYPE hkSetPso(ID3D12GraphicsCommandList *l, ID3D12PipelineState *p) {
  if (tl_list != l) tl_back = false; // another list on this thread: targets unknown
  tl_list = l;
  tl_pipe = infoOf(p);
  tick(g_setPsoCalls);
  tableOf(l).setPso(l, p);
}

bool skip(ID3D12GraphicsCommandList *l) {
  tick(g_drawCalls);
  if (tl_list != l) return false;
  // Blended = the interface over the scene. Unblended is the scene itself (frame generation): keep it.
  if (tl_pipe.plane && (tl_pipe.blend || tl_pipe.lit)) {
    g_planeDraws.fetch_add(1, std::memory_order_relaxed);
    if ((g_mode & 4) && g_hide.load(std::memory_order_relaxed)) {
      g_planeSkipped.fetch_add(1, std::memory_order_relaxed);
      return true;
    }
  }
  bool back = tl_back && tl_pipe.hasPs;
  if (back) {
    g_backDraws.fetch_add(1, std::memory_order_relaxed);
    uint64_t key = uint64_t(tl_pipe.crc) | (uint64_t(tl_pipe.blend) << 32);
    AcquireSRWLockExclusive(&g_seenLock);
    if (g_seen.size() < 4096) ++g_seen[key];
    ReleaseSRWLockExclusive(&g_seenLock);
  }
  if (!g_hide.load(std::memory_order_relaxed)) return false;
  bool byHash = (g_mode & 1) && tl_pipe.hasPs &&
                std::find(g_hudCrcs.begin(), g_hudCrcs.end(), tl_pipe.crc) != g_hudCrcs.end();
  bool byTarget = (g_mode & 2) && back && tl_pipe.blend;
  if (!byHash && !byTarget) return false;
  g_skipped.fetch_add(1, std::memory_order_relaxed);
  return true;
}
void STDMETHODCALLTYPE hkDraw(ID3D12GraphicsCommandList *l, UINT a, UINT b, UINT c, UINT d) {
  if (!skip(l)) tableOf(l).draw(l, a, b, c, d);
}
void STDMETHODCALLTYPE hkDrawIndexed(ID3D12GraphicsCommandList *l, UINT a, UINT b, UINT c, INT d, UINT e) {
  if (!skip(l)) tableOf(l).drawIndexed(l, a, b, c, d, e);
}

bool patch(void *obj, int slot, void *hook, void **original) {
  void **vt = *reinterpret_cast<void ***>(obj);
  if (vt[slot] == hook) return true; // already ours
  DWORD old = 0;
  if (!VirtualProtect(&vt[slot], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return false;
  *original = vt[slot];
  vt[slot] = hook;
  VirtualProtect(&vt[slot], sizeof(void *), old, &old);
  return true;
}
// Hooks the function table of a list just created, once per table.
void hookList(void *obj) {
  void **vt = *reinterpret_cast<void ***>(obj);
  if (vt[kListDraw] == reinterpret_cast<void *>(hkDraw)) return;
  AcquireSRWLockExclusive(&g_listLock);
  uint32_t n = g_listTables.load();
  if (vt[kListDraw] != reinterpret_cast<void *>(hkDraw) && n < kMaxListTables) {
    ListTable &t = g_lists[n];
    t.reset = reinterpret_cast<ResetFn>(vt[kListReset]);
    t.draw = reinterpret_cast<DrawFn>(vt[kListDraw]);
    t.drawIndexed = reinterpret_cast<DrawIndexedFn>(vt[kListDrawIndexed]);
    t.setPso = reinterpret_cast<SetPsoFn>(vt[kListSetPso]);
    t.setTargets = reinterpret_cast<SetTargetsFn>(vt[kListSetTargets]);
    t.vt = vt;
    g_listTables.store(n + 1, std::memory_order_release); // originals first: another thread may draw at once
    void *was = nullptr;
    patch(obj, kListReset, reinterpret_cast<void *>(hkReset), &was);
    patch(obj, kListSetPso, reinterpret_cast<void *>(hkSetPso), &was);
    patch(obj, kListSetTargets, reinterpret_cast<void *>(hkSetTargets), &was);
    patch(obj, kListDrawIndexed, reinterpret_cast<void *>(hkDrawIndexed), &was);
    patch(obj, kListDraw, reinterpret_cast<void *>(hkDraw), &was);
  }
  ReleaseSRWLockExclusive(&g_listLock);
}
HRESULT STDMETHODCALLTYPE hkCreateList(ID3D12Device *dev, UINT node, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator *a,
                                       ID3D12PipelineState *p, REFIID riid, void **out) {
  HRESULT hr = g_createList(dev, node, type, a, p, riid, out);
  if (SUCCEEDED(hr) && out && *out && type == D3D12_COMMAND_LIST_TYPE_DIRECT) hookList(*out);
  return hr;
}
HRESULT STDMETHODCALLTYPE hkCreateList1(ID3D12Device4 *dev, UINT node, D3D12_COMMAND_LIST_TYPE type,
                                        D3D12_COMMAND_LIST_FLAGS flags, REFIID riid, void **out) {
  HRESULT hr = g_createList1(dev, node, type, flags, riid, out);
  if (SUCCEEDED(hr) && out && *out && type == D3D12_COMMAND_LIST_TYPE_DIRECT) hookList(*out);
  return hr;
}

// Tequila's native version draws the scene and the interface in one go, so there
// is no draw to leave out. Its pass has a root signature of 32-bit constants
// (21) and a buffer, one sampler, shaders that index the heap directly, and right
// after it a small heap: pairs of views, the scene and then the interface. An
// empty second view reads as nothing, and the scene is shown as it is.
bool isNativeRoot(const void *blob, SIZE_T size) {
  ID3D12VersionedRootSignatureDeserializer *de = nullptr;
  if (!blob || size >= 1024 || FAILED(D3D12CreateVersionedRootSignatureDeserializer(blob, size, IID_PPV_ARGS(&de)))) return false;
  const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *v = nullptr;
  bool is = false;
  if (SUCCEEDED(de->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &v)) && v) {
    const D3D12_ROOT_SIGNATURE_DESC1 &d = v->Desc_1_1;
    is = d.NumParameters == 2 && d.NumStaticSamplers == 1 && (d.Flags & D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED) &&
         d.pParameters[0].ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS &&
         d.pParameters[0].Constants.Num32BitValues >= 12 && d.pParameters[0].Constants.Num32BitValues <= 40 &&
         d.pParameters[1].ParameterType == D3D12_ROOT_PARAMETER_TYPE_SRV;
  }
  de->Release();
  return is;
}
bool g_native = false;
std::atomic<SIZE_T> g_nativeViews{0}, g_nativeViewsEnd{0};
SIZE_T g_nativeStep = 0;
thread_local bool tl_nativeRoot = false;
HRESULT STDMETHODCALLTYPE hkNativeRootSig(ID3D12Device *dev, UINT node, const void *blob, SIZE_T size, REFIID riid, void **out) {
  HRESULT hr = g_createRootSig(dev, node, blob, size, riid, out);
  tl_nativeRoot = SUCCEEDED(hr) && isNativeRoot(blob, size);
  return hr;
}
HRESULT STDMETHODCALLTYPE hkNativeHeap(ID3D12Device *dev, const D3D12_DESCRIPTOR_HEAP_DESC *d, REFIID riid, void **out) {
  HRESULT hr = g_createHeap(dev, d, riid, out);
  if (tl_nativeRoot && SUCCEEDED(hr) && out && *out && d && d->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV &&
      d->NumDescriptors >= 4 && d->NumDescriptors <= 256 && d->NumDescriptors % 4 == 0 &&
      (d->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) {
    SIZE_T at = static_cast<ID3D12DescriptorHeap *>(*out)->GetCPUDescriptorHandleForHeapStart().ptr;
    g_nativeViewsEnd.store(0); // none, while the rest is written
    g_nativeStep = dev->GetDescriptorHandleIncrementSize(d->Type);
    g_nativeViews.store(at);
    g_nativeViewsEnd.store(at + d->NumDescriptors * g_nativeStep);
  }
  tl_nativeRoot = false;
  return hr;
}
void STDMETHODCALLTYPE hkNativeSrv(ID3D12Device *dev, ID3D12Resource *res, const D3D12_SHADER_RESOURCE_VIEW_DESC *d,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
  if (h.ptr < g_nativeViewsEnd.load(std::memory_order_acquire) && h.ptr >= g_nativeViews.load(std::memory_order_relaxed) &&
      ((h.ptr - g_nativeViews.load(std::memory_order_relaxed)) / g_nativeStep) % 2 == 1 && res && d) {
    g_planeDraws.fetch_add(1, std::memory_order_relaxed);
    if (g_mode && g_hide.load(std::memory_order_relaxed)) {
      g_planeBlanked.fetch_add(1, std::memory_order_relaxed);
      res = nullptr;
    }
  }
  g_createSrv(dev, res, d, h);
}

// The second way, without command lists (mode 8). VODKA's plane pass makes its
// root signature (one view, 2 constants - 3 since 0.9.0 - and 1 sampler) and then a 64-view heap on
// the same thread, and writes a view of the interface there for each draw. An
// empty view in its place reads as transparent, so the scene shows through.
// Tequila's has 128: two views a draw, the interface and then the scene under it.
thread_local bool tl_planeRoot = false;
HRESULT STDMETHODCALLTYPE hkCreateRootSig(ID3D12Device *dev, UINT node, const void *blob, SIZE_T size, REFIID riid, void **out) {
  HRESULT hr = g_createRootSig(dev, node, blob, size, riid, out);
  tl_planeRoot = false;
  ID3D12RootSignatureDeserializer *de = nullptr;
  if (SUCCEEDED(hr) && blob && size < 1024 && SUCCEEDED(D3D12CreateRootSignatureDeserializer(blob, size, IID_PPV_ARGS(&de)))) {
    const D3D12_ROOT_SIGNATURE_DESC *d = de->GetRootSignatureDesc();
    tl_planeRoot = d && d->NumParameters == 2 && d->NumStaticSamplers == 1 &&
                   d->pParameters[0].ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE &&
                   d->pParameters[1].ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS &&
                   (d->pParameters[1].Constants.Num32BitValues == 2 || d->pParameters[1].Constants.Num32BitValues == 3);
    de->Release();
  }
  return hr;
}
HRESULT STDMETHODCALLTYPE hkCreateHeap(ID3D12Device *dev, const D3D12_DESCRIPTOR_HEAP_DESC *d, REFIID riid, void **out) {
  HRESULT hr = g_createHeap(dev, d, riid, out);
  if (tl_planeRoot && SUCCEEDED(hr) && out && *out && d && d->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV &&
      (d->NumDescriptors == 64 || d->NumDescriptors == 128) && (d->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) {
    SIZE_T at = static_cast<ID3D12DescriptorHeap *>(*out)->GetCPUDescriptorHandleForHeapStart().ptr;
    const UINT step = dev->GetDescriptorHandleIncrementSize(d->Type);
    g_planeViewsEnd.store(0); // none, while the rest is written
    g_planeStep.store(step);
    g_planePair.store(d->NumDescriptors / 64);
    g_planeViews.store(at);
    g_planeViewsEnd.store(at + SIZE_T(d->NumDescriptors) * step);
  }
  tl_planeRoot = false;
  return hr;
}
// Is what this view shows the interface? As long as the pass has only pipelines
// that lay it over the scene: yes. Once it has one that draws the scene itself
// (frame generation, RenoDX HDR) a view alone doesn't say which. VODKA: left to
// the draw hook. On Tequila that one doesn't see the draws; there the interface
// has 8 bits a color, and on an HDR display the scene has more: with scenes like
// that passing through, 8 bits is the interface. Otherwise it stays on screen,
// better than a black picture.
bool interfaceView(const D3D12_SHADER_RESOURCE_VIEW_DESC &d, uint32_t pair) {
  if (!g_planeOpaque.load()) return true;
  if (pair != 2) return false;
  switch (d.Format) {
  case DXGI_FORMAT_R8G8B8A8_UNORM:
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8A8_UNORM:
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    if (g_sinceDeep.fetch_add(1) < 32) return true;
    g_planeKept.fetch_add(1, std::memory_order_relaxed);
    return false;
  default: g_sinceDeep.store(0); return false;
  }
}
void STDMETHODCALLTYPE hkCreateSrv(ID3D12Device *dev, ID3D12Resource *res, const D3D12_SHADER_RESOURCE_VIEW_DESC *d,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
  if (h.ptr < g_planeViewsEnd.load(std::memory_order_acquire) && h.ptr >= g_planeViews.load(std::memory_order_relaxed) &&
      (g_mode & 8) && g_hide.load(std::memory_order_relaxed) && d && res) {
    const uint32_t pair = g_planePair.load(std::memory_order_relaxed);
    const SIZE_T slot = (h.ptr - g_planeViews.load(std::memory_order_relaxed)) / g_planeStep.load(std::memory_order_relaxed);
    if (slot % pair == 0 && interfaceView(*d, pair)) {
      g_planeBlanked.fetch_add(1, std::memory_order_relaxed);
      res = nullptr;
    }
  }
  g_createSrv(dev, res, d, h);
}

template <typename T> void release(T *&p) {
  if (p) p->Release();
  p = nullptr;
}

} // namespace

bool install() {
  static bool s_done = false, s_ok = false;
  if (s_done) return s_ok;
  s_done = true;
  ID3D12Device *dev = nullptr;
  ID3D12Device2 *dev2 = nullptr;
  ID3D12Device1 *dev1 = nullptr;
  ID3D12PipelineLibrary *lib = nullptr;
  ID3D12PipelineLibrary1 *lib1 = nullptr;
  char buf[200];
  if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) {
    g_status = "HUD hiding off: no D3D12 device to find the hooks on";
    return false;
  }
  g_mode = paths::iniInt("HudHideMode", 12);
  g_native = nativeRunner() != nullptr;
  if (g_native) { // nothing of the rest is of use there
    s_ok = patch(dev, kDevCreateRootSig, reinterpret_cast<void *>(hkNativeRootSig), reinterpret_cast<void **>(&g_createRootSig)) &&
           patch(dev, kDevCreateHeap, reinterpret_cast<void *>(hkNativeHeap), reinterpret_cast<void **>(&g_createHeap)) &&
           patch(dev, kDevCreateSrv, reinterpret_cast<void *>(hkNativeSrv), reinterpret_cast<void **>(&g_createSrv));
    release(dev);
    g_status = s_ok ? "HUD hiding hooked (Tequila native)" : "HUD hiding only partly hooked (Tequila native)";
    return s_ok;
  }
  {
    std::string extra = paths::iniString("HudShaders", "");
    for (const char *p = extra.c_str(); *p;) {
      char *end = nullptr;
      unsigned long v = strtoul(p, &end, 16);
      if (end == p) { ++p; continue; }
      g_hudCrcs.push_back(uint32_t(v));
      p = end;
    }
  }
  patch(dev, kDevCreateRtv, reinterpret_cast<void *>(hkCreateRtv), reinterpret_cast<void **>(&g_createRtv));
  bool ok = patch(dev, kDevCreateGraphicsPso, reinterpret_cast<void *>(hkCreateGraphicsPso),
                  reinterpret_cast<void **>(&g_createGraphicsPso));
  bool stream = SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev2))) &&
                patch(dev2, kDevCreatePso, reinterpret_cast<void *>(hkCreatePso), reinterpret_cast<void **>(&g_createPso));
  bool library = false;
  if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev1))) &&
      SUCCEEDED(dev1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&lib)))) {
    library = patch(lib, kLibLoadGraphics, reinterpret_cast<void *>(hkLoadGraphics),
                    reinterpret_cast<void **>(&g_loadGraphics));
    if (SUCCEEDED(lib->QueryInterface(IID_PPV_ARGS(&lib1))))
      patch(lib1, kLibLoadPipeline, reinterpret_cast<void *>(hkLoadPipeline), reinterpret_cast<void **>(&g_loadPipeline));
  }
  ID3D12Device4 *dev4 = nullptr;
  ok = patch(dev, kDevCreateList, reinterpret_cast<void *>(hkCreateList), reinterpret_cast<void **>(&g_createList)) && ok;
  if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev4))))
    patch(dev4, kDevCreateList1, reinterpret_cast<void *>(hkCreateList1), reinterpret_cast<void **>(&g_createList1));
  release(dev4);
  patch(dev, kDevCreateRootSig, reinterpret_cast<void *>(hkCreateRootSig), reinterpret_cast<void **>(&g_createRootSig));
  patch(dev, kDevCreateHeap, reinterpret_cast<void *>(hkCreateHeap), reinterpret_cast<void **>(&g_createHeap));
  patch(dev, kDevCreateSrv, reinterpret_cast<void *>(hkCreateSrv), reinterpret_cast<void **>(&g_createSrv));
  release(lib1);
  release(lib);
  release(dev1);
  release(dev2);
  release(dev);
  snprintf(buf, sizeof(buf), "HUD hiding %s (pipelines%s%s, draws)", ok ? "hooked" : "only partly hooked",
           stream ? " + streams" : "", library ? " + library" : "");
  g_status = buf;
  s_ok = ok;
  return ok;
}

void setHidden(bool hide) { g_hide.store(hide); }
bool hidden() { return g_hide.load(); }

void notePresent(void *swapChain) {
  static void *s_last = nullptr;
  static uint32_t s_count = 0;
  if (!swapChain) return;
  if (swapChain == s_last && (++s_count % 300) != 0) return; // re-read now and then (resizes)
  s_last = swapChain;
  auto *sc = static_cast<IDXGISwapChain *>(swapChain);
  DXGI_SWAP_CHAIN_DESC d{};
  if (FAILED(sc->GetDesc(&d))) return;
  std::unordered_set<ID3D12Resource *> back;
  for (UINT i = 0; i < d.BufferCount && i < 8; ++i) {
    ID3D12Resource *r = nullptr;
    if (SUCCEEDED(sc->GetBuffer(i, IID_PPV_ARGS(&r))) && r) {
      back.insert(r);
      r->Release(); // the swap chain keeps them alive; we only compare pointers
    }
  }
  AcquireSRWLockExclusive(&g_rtvLock);
  g_back.swap(back);
  ReleaseSRWLockExclusive(&g_rtvLock);
}

std::string status() {
  char buf[512];
  if (g_native) {
    snprintf(buf, sizeof(buf), "%s; mode %d; its views %s, %u views of the interface, %u left empty", g_status.c_str(), g_mode,
             g_nativeViewsEnd.load() ? "found" : "NOT found", g_planeDraws.load(), g_planeBlanked.load());
    return buf;
  }
  size_t backs = 0;
  AcquireSRWLockShared(&g_rtvLock);
  backs = g_back.size();
  ReleaseSRWLockShared(&g_rtvLock);
  snprintf(buf, sizeof(buf),
           "%s; mode %d; %u pipelines seen, %u match a HUD shader; %zu screen images known, %u draws into them; "
           "%u interface draws skipped; interface plane: %u pipelines, %u draws, %u skipped, views %s (%u a draw), %u blanked, %u left as they may be the scene; list hooks: "
           "%u kinds of list, %u+ pipeline sets, %u+ draws",
           g_status.c_str(), g_mode, g_pipes.load(), g_hudPipes.load(), backs, g_backDraws.load(), g_skipped.load(),
           g_planePipes.load(), g_planeDraws.load(), g_planeSkipped.load(),
           g_planeViewsEnd.load() ? "found" : "not found", g_planePair.load(), g_planeBlanked.load(), g_planeKept.load(), g_listTables.load(), g_setPsoCalls.load(), g_drawCalls.load());
  std::string out = buf;
  // The shaders drawing into the screen image, most used first: where the HUD is.
  std::vector<std::pair<uint64_t, uint32_t>> seen;
  AcquireSRWLockShared(&g_seenLock);
  seen.assign(g_seen.begin(), g_seen.end());
  ReleaseSRWLockShared(&g_seenLock);
  std::sort(seen.begin(), seen.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
  if (!seen.empty()) out += "; screen-image shaders (crc/blend:draws)";
  for (size_t i = 0; i < seen.size() && i < 16; ++i) {
    snprintf(buf, sizeof(buf), " %08X/%d:%u", uint32_t(seen[i].first), int(seen[i].first >> 32), seen[i].second);
    out += buf;
  }
  return out;
}

} // namespace ve::hudhide
