// HLE-owned D3D8-shaped resources over native CPU storage.
//
// The D3D8 HLE used to keep a host Direct3D 8 resource (DXVK d3d8.dll)
// behind every guest resource and reach it through the IDirect3D*8
// interfaces: about 210 member call sites (locks, descs, releases). These
// classes implement the same vendored DXSDK interfaces in process, so those
// call sites keep working while the pixels live in HLE-owned memory and no
// d3d8.dll is loaded.
//
// Semantics mirror what the HLE observed through the host runtime:
//  - a container's reference count is independent of its level surfaces
//    (a level surface keeps its level's storage alive through a shared
//    image, never a reference on the container);
//  - render-target and depth-stencil usage resources refuse direct locks;
//    their content moves through the device's CopyRects, which the backend
//    hooks serve;
//  - a lock returns the level's storage with a row pitch (texel rows padded
//    to 4 bytes) and starts at the requested rectangle's origin.
//
// The module owns no backend or HLE knowledge: render-target reads, writes
// and clears go through the hooks installed on the device (native_device.h).
#ifndef CXBX_HLE_D3D8_NATIVE_RESOURCE_H
#define CXBX_HLE_D3D8_NATIVE_RESOURCE_H

// The vendored DirectX SDK basetsd.h shadows the Windows SDK one and does
// not define POINTER_64, which winnt.h requires (same workaround as the
// other windows.h consumers in this tree).
#define POINTER_64 __ptr64

#define DIRECT3D_VERSION 0x0800
#include <d3d8.h>
#include <d3d8types.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// The vendored COM interfaces declare every method __declspec(nothrow) in
// C++ (STDMETHOD under MS extensions). The overrides below are plain
// virtual functions and none of them throws; the mismatch is not actionable.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmicrosoft-exception-spec"

namespace cxbx
{
namespace d3d8
{
namespace native
{

class Device;

// Reference counting without COM: each resource forwards its IUnknown
// AddRef/Release here. The object destroys itself when the count reaches 0.
class RefCounted
{
  public:
    virtual ~RefCounted() = default;

    ULONG AddRef()
    {
        return ++m_references;
    }

    ULONG Release()
    {
        const ULONG remaining = --m_references;
        if(remaining == 0)
        {
            delete this;
        }
        return remaining;
    }

    ULONG References() const
    {
        return m_references.load();
    }

  protected:
    RefCounted() = default;

  private:
    std::atomic<ULONG> m_references{ 1 };
};

// Texel layout of a host D3DFORMAT as the HLE's converted resources use it.
struct FormatLayout
{
    UINT texelBytes = 0; // 0 for block-compressed formats, 0 when unknown
    UINT blockWidth = 1; // texels per block (1 for plain formats)
    UINT blockHeight = 1;
    UINT blockBytes = 0; // bytes per block (== texelBytes when plain)
    bool depthStencil = false;

    bool IsKnown() const
    {
        return blockBytes != 0;
    }
};

FormatLayout LayoutOf(D3DFORMAT format);

// Byte size of one mip level's image, 0 when the format is unknown.
std::size_t LevelByteSize(D3DFORMAT format, UINT width, UINT height, UINT depth);

UINT MipDimension(UINT dimension, UINT level);

// The level count a texture gets: the requested count, or the complete
// chain down to 1x1x1 when zero was requested (capped at 16).
UINT ResolveLevelCount(UINT requestedLevels, UINT width, UINT height, UINT depth);

// One mip level's CPU image. Storage appears on first use, so description
// reads (GetLevelDesc, the bind pull's geometry check) never pay for it.
struct LevelImage
{
    UINT width = 0;
    UINT height = 0;
    UINT depth = 1;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    INT pitch = 0;      // bytes between rows
    INT slicePitch = 0; // bytes between slices (volumes)
    std::atomic<UINT> locks{ 0 };
    // Guest code can issue MOVNTPS directly into a full level lock.
    // Align the allocation, leaving row pitches and subrect offsets intact.
    struct alignas(16) StorageBlock
    {
        std::uint8_t data[16];
    };
    std::vector<StorageBlock> storage;

    // Sizes and allocates the storage on the first call. False when the
    // format has no CPU layout.
    bool EnsureStorage();

    // Byte offset of a texel (or block) position inside the storage.
    std::size_t OffsetOf(UINT x, UINT y, UINT z) const;

    void* Bytes()
    {
        return storage.data();
    }
};

// A resource's live registration: lets the device detach survivors when it
// shuts down and lets the HLE test what a pointer refers to.
class Resource
{
  public:
    virtual ~Resource();

    Resource(const Resource&) = delete;
    Resource& operator=(const Resource&) = delete;

    Device* Owner() const
    {
        return m_device;
    }

    D3DRESOURCETYPE Kind() const
    {
        return m_kind;
    }

    // True for a resource the device created (as opposed to a raw pointer
    // the guest handed around).
    bool IsNative() const
    {
        return m_native;
    }

    // The interface pointer the device binds this resource under (an
    // IDirect3DSurface8*, IDirect3DVertexBuffer8*, ...). Null until the
    // concrete class's constructor has run.
    void* Interface() const
    {
        return m_interface;
    }

  protected:
    Resource(Device* device, D3DRESOURCETYPE kind);

    void* m_interface = nullptr;

  private:
    friend class Device;
    Device* m_device;
    D3DRESOURCETYPE m_kind;
    bool m_native = true;
};

// IDirect3DSurface8 over one LevelImage. Created standalone by the device
// (image, render-target and depth-stencil surfaces) or as a view of a
// texture level that outlives its texture.
class Surface final : public ::IDirect3DSurface8, private RefCounted, public Resource
{
  public:
    // Standalone surface; the image is created on first lock.
    Surface(Device* device, const D3DSURFACE_DESC& description, bool lockable);

    // Level view sharing `image`.
    Surface(Device* device, const D3DSURFACE_DESC& description, bool lockable,
            const std::shared_ptr<LevelImage>& image);
    ~Surface() override;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID riid, void** container) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* description) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* lockedRect, const RECT* rect,
                                       DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect() override;

    // HLE-facing.
    const D3DSURFACE_DESC& Description() const
    {
        return m_description;
    }

    // Rewrites the geometry (a device reset re-sizes the backbuffer).
    void Resize(const D3DSURFACE_DESC& description);

    // The image, with storage ensured; null for an unknown format.
    LevelImage* Image();

    // Identity the backend knows this surface's render target under.
    void* TargetKey() const
    {
        return m_targetKey.load(std::memory_order_acquire);
    }

    // Makes the surface a backend render target addressed by `key` (a null
    // key is the backend's main target, so it is a valid key). The guest
    // thread sets this while the device reads it, hence the atomics.
    void SetBackendTarget(void* key)
    {
        m_targetKey.store(key, std::memory_order_release);
        m_backendTarget.store(true, std::memory_order_release);
    }

    void ClearBackendTarget()
    {
        m_backendTarget.store(false, std::memory_order_release);
        m_targetKey.store(nullptr, std::memory_order_release);
    }

    bool IsLockable() const
    {
        return m_lockable;
    }

    // True when the surface's content lives in a backend render target
    // rather than CPU storage: the device then serves its copies and clears
    // through the hooks.
    bool IsBackendTarget() const
    {
        return m_backendTarget.load(std::memory_order_acquire);
    }

  private:
    D3DSURFACE_DESC m_description;
    bool m_lockable;
    std::shared_ptr<LevelImage> m_image;
    std::atomic<void*> m_targetKey{ nullptr };
    std::atomic<bool> m_backendTarget{ false };
};

// IDirect3DVolume8 over one LevelImage (a volume texture level).
class Volume final : public ::IDirect3DVolume8, private RefCounted, public Resource
{
  public:
    Volume(Device* device, const D3DVOLUME_DESC& description,
           const std::shared_ptr<LevelImage>& image);
    ~Volume() override;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID riid, void** container) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVOLUME_DESC* description) override;
    HRESULT STDMETHODCALLTYPE LockBox(D3DLOCKED_BOX* lockedBox, const D3DBOX* box,
                                      DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockBox() override;

    const D3DVOLUME_DESC& Description() const
    {
        return m_description;
    }

    LevelImage* Image();

  private:
    D3DVOLUME_DESC m_description;
    std::shared_ptr<LevelImage> m_image;
};

// Shared implementation of IDirect3DResource8 / IDirect3DBaseTexture8 for
// the three texture kinds. The concrete class supplies the level geometry
// and the lock entry points.
class TextureBase : public Resource, private RefCounted
{
  public:
    ~TextureBase() override;

    // IUnknown and IDirect3DResource8 (the derived interface's overrides
    // forward here).
    HRESULT QueryInterface(REFIID riid, void** object);
    ULONG AddRef();
    ULONG Release();
    HRESULT GetDevice(::IDirect3DDevice8** device);
    HRESULT SetPrivateData(REFGUID guid, const void* data, DWORD size, DWORD flags);
    HRESULT GetPrivateData(REFGUID guid, void* data, DWORD* size);
    HRESULT FreePrivateData(REFGUID guid);
    DWORD SetPriority(DWORD priorityNew);
    DWORD GetPriority() const;
    void PreLoad();
    // IDirect3DBaseTexture8
    DWORD SetLOD(DWORD lodNew);
    DWORD GetLOD() const;
    DWORD GetLevelCount() const;

    // HLE-facing: the level count per face (m_levels holds every face's).
    UINT Levels() const
    {
        return m_levelCount;
    }

    // The image of a level (storage not ensured); null for a bad level.
    const std::shared_ptr<LevelImage>& Level(UINT level) const;

    DWORD Usage() const
    {
        return m_usage;
    }

    D3DFORMAT Format() const
    {
        return m_format;
    }

    D3DPOOL Pool() const
    {
        return m_pool;
    }

    // True when every level has its image: false for a format without a CPU
    // layout, which the device's factories refuse.
    bool Built() const;

    // Bytes of one level's image as GetLevelDesc reports it.
    UINT LevelSize(UINT level) const;

    // Locks a level's 2D image (a face for cubes). The rectangle is
    // validated against the level and positions the returned pointer.
    HRESULT LockLevel(UINT level, UINT face, const RECT* rect, D3DLOCKED_RECT* locked);
    HRESULT UnlockLevel(UINT level, UINT face);

  protected:
    TextureBase(Device* device, D3DRESOURCETYPE kind, UINT levels, DWORD usage,
                D3DFORMAT format, D3DPOOL pool, UINT faces);

    // Builds the per-level images for the given base dimensions; false
    // when the format has no CPU layout.
    bool BuildLevels(UINT width, UINT height, UINT depth, UINT faces);

    // Render-target and depth-stencil textures refuse locks, as the host
    // runtime refused them.
    bool LocksRefused() const;

    std::vector<std::shared_ptr<LevelImage>> m_levels;

  private:
    UINT m_levelCount = 0;
    DWORD m_usage;
    D3DFORMAT m_format;
    D3DPOOL m_pool;
    UINT m_faces;
    DWORD m_priority = 0;
    DWORD m_lod = 0;
};

class Texture final : public ::IDirect3DTexture8, public TextureBase
{
  public:
    Texture(Device* device, UINT width, UINT height, UINT levels, DWORD usage,
            D3DFORMAT format, D3DPOOL pool);

    // IUnknown / IDirect3DResource8 / IDirect3DBaseTexture8
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priorityNew) override;
    DWORD STDMETHODCALLTYPE GetPriority() override;
    void STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lodNew) override;
    DWORD STDMETHODCALLTYPE GetLOD() override;
    DWORD STDMETHODCALLTYPE GetLevelCount() override;
    // IDirect3DTexture8
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* description) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level,
                                              ::IDirect3DSurface8** surfaceLevel) override;
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* lockedRect,
                                       const RECT* rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT* dirtyRect) override;

    // The level-0 surface (created on demand) for code that holds a
    // surface pointer to a texture level.
    Surface* LevelSurface(UINT level);

  private:
    void FillLevelDesc(UINT level, D3DSURFACE_DESC* description) const;
};

class CubeTexture final : public ::IDirect3DCubeTexture8, public TextureBase
{
  public:
    CubeTexture(Device* device, UINT edgeLength, UINT levels, DWORD usage,
                D3DFORMAT format, D3DPOOL pool);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priorityNew) override;
    DWORD STDMETHODCALLTYPE GetPriority() override;
    void STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lodNew) override;
    DWORD STDMETHODCALLTYPE GetLOD() override;
    DWORD STDMETHODCALLTYPE GetLevelCount() override;
    // IDirect3DCubeTexture8
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* description) override;
    HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level,
                                                ::IDirect3DSurface8** cubeMapSurface) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES face, UINT level,
                                       D3DLOCKED_RECT* lockedRect, const RECT* rect,
                                       DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES face, UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES face,
                                           const RECT* dirtyRect) override;
};

class VolumeTexture final : public ::IDirect3DVolumeTexture8, public TextureBase
{
  public:
    VolumeTexture(Device* device, UINT width, UINT height, UINT depth, UINT levels,
                  DWORD usage, D3DFORMAT format, D3DPOOL pool);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priorityNew) override;
    DWORD STDMETHODCALLTYPE GetPriority() override;
    void STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lodNew) override;
    DWORD STDMETHODCALLTYPE GetLOD() override;
    DWORD STDMETHODCALLTYPE GetLevelCount() override;
    // IDirect3DVolumeTexture8
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DVOLUME_DESC* description) override;
    HRESULT STDMETHODCALLTYPE GetVolumeLevel(UINT level,
                                             ::IDirect3DVolume8** volumeLevel) override;
    HRESULT STDMETHODCALLTYPE LockBox(UINT level, D3DLOCKED_BOX* lockedBox,
                                      const D3DBOX* box, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockBox(UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyBox(const D3DBOX* dirtyBox) override;

    // Locks a level as a volume image.
    HRESULT LockVolumeLevel(UINT level, const D3DBOX* box, D3DLOCKED_BOX* locked);
};

// IDirect3DVertexBuffer8 / IDirect3DIndexBuffer8 over one byte block.
class BufferBase : public Resource, private RefCounted
{
  public:
    ~BufferBase() override;

    // IUnknown and IDirect3DResource8 (the derived interface's overrides
    // forward here).
    ULONG AddRef();
    ULONG Release();
    HRESULT GetDevice(::IDirect3DDevice8** device);
    HRESULT SetPrivateData(REFGUID guid, const void* data, DWORD size, DWORD flags);
    HRESULT GetPrivateData(REFGUID guid, void* data, DWORD* size);
    HRESULT FreePrivateData(REFGUID guid);
    DWORD SetPriority(DWORD priorityNew);
    DWORD GetPriority() const;
    void PreLoad();
    D3DRESOURCETYPE GetType() const;
    DWORD SetLOD(DWORD lodNew);
    DWORD GetLOD() const;
    DWORD GetLevelCount() const;

    // Buffer lock: `size` 0 means "to the end".
    HRESULT LockBuffer(UINT offset, UINT size, BYTE** data, DWORD flags);
    HRESULT UnlockBuffer();

    UINT Size() const
    {
        return m_bytes.size();
    }

    const std::vector<std::uint8_t>& Bytes() const
    {
        return m_bytes;
    }

  private:
    template <typename Description>
    void FillDesc(Description* description) const;

  protected:
    BufferBase(Device* device, D3DRESOURCETYPE kind, UINT length, DWORD usage,
               D3DPOOL pool, DWORD format);

    std::vector<std::uint8_t> m_bytes;
    DWORD m_usage;
    D3DPOOL m_pool;
    DWORD m_format; // D3DFMT_INDEX16 for index buffers, the FVF for vertex buffers
    DWORD m_priority = 0;
    std::atomic<UINT> m_locks{ 0 };
};

class VertexBuffer final : public ::IDirect3DVertexBuffer8, public BufferBase
{
  public:
    VertexBuffer(Device* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool);
    VertexBuffer(Device* device, UINT registeredLength);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priorityNew) override;
    DWORD STDMETHODCALLTYPE GetPriority() override;
    void STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC* description) override;
    HRESULT STDMETHODCALLTYPE Lock(UINT offsetToLock, UINT sizeToLock, BYTE** data,
                                   DWORD flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;

  private:
    UINT m_registeredLength = 0;
};

class IndexBuffer final : public ::IDirect3DIndexBuffer8, public BufferBase
{
  public:
    IndexBuffer(Device* device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(::IDirect3DDevice8** device) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                             DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data,
                                             DWORD* size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priorityNew) override;
    DWORD STDMETHODCALLTYPE GetPriority() override;
    void STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC* description) override;
    HRESULT STDMETHODCALLTYPE Lock(UINT offsetToLock, UINT sizeToLock, BYTE** data,
                                   DWORD flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
};

// What a native resource pointer refers to; null when it is not one.
Resource* AsResource(::IDirect3DResource8* resource);
Surface* AsSurface(::IDirect3DSurface8* surface);

} // namespace native
} // namespace d3d8
} // namespace cxbx

#pragma clang diagnostic pop

#endif // CXBX_HLE_D3D8_NATIVE_RESOURCE_H
