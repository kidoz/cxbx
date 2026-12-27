// HLE-owned D3D8-shaped resources over native CPU storage (see
// native_resource.h). Nothing here throws across the interface boundary:
// allocations that fail report D3DERR_OUTOFVIDEOMEMORY instead.
#include "native_resource.h"

#include "native_device.h"

#include <cstring>
#include <limits>

namespace cxbx
{
namespace d3d8
{
namespace native
{

namespace
{

constexpr UINT kStorageAlignment = 4;
constexpr UINT kMaxLevels = 16;

std::size_t AlignTo(std::size_t value, std::size_t alignment)
{
    return (value + (alignment - 1)) & ~(alignment - 1);
}

bool IsRenderTargetUsage(DWORD usage)
{
    return (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) != 0;
}

// Row and slice pitch of a level image; false when the format has no CPU
// layout or the geometry overflows the INT pitch fields.
bool LevelPitches(D3DFORMAT format, UINT width, UINT height, INT* pitch, INT* slicePitch)
{
    const FormatLayout layout = LayoutOf(format);
    if(!layout.IsKnown() || width == 0 || height == 0)
    {
        return false;
    }
    const std::size_t columns =
        (static_cast<std::size_t>(width) + layout.blockWidth - 1) / layout.blockWidth;
    const std::size_t rows =
        (static_cast<std::size_t>(height) + layout.blockHeight - 1) / layout.blockHeight;
    const std::size_t rowPitch = AlignTo(columns * layout.blockBytes, kStorageAlignment);
    const std::size_t slice = rowPitch * rows;
    if(rowPitch > static_cast<std::size_t>((std::numeric_limits<INT>::max)()) ||
       slice > static_cast<std::size_t>((std::numeric_limits<INT>::max)()))
    {
        return false;
    }
    *pitch = static_cast<INT>(rowPitch);
    *slicePitch = static_cast<INT>(slice);
    return true;
}

bool RectInside(const RECT* rect, UINT width, UINT height)
{
    return rect->left >= 0 && rect->top >= 0 && rect->right > rect->left &&
           rect->bottom > rect->top &&
           static_cast<UINT>(rect->right) <= width &&
           static_cast<UINT>(rect->bottom) <= height;
}

} // namespace

FormatLayout LayoutOf(D3DFORMAT format)
{
    switch(format)
    {
        case D3DFMT_D24S8:
        case D3DFMT_D24X8:
        case D3DFMT_D24X4S4:
        case D3DFMT_D32:
            return { 4, 1, 1, 4, true };
        case D3DFMT_D16:
        case D3DFMT_D16_LOCKABLE:
        case D3DFMT_D15S1:
            return { 2, 1, 1, 2, true };
        case D3DFMT_A8R8G8B8:
        case D3DFMT_X8R8G8B8:
        case D3DFMT_A2B10G10R10:
        case D3DFMT_G16R16:
        case D3DFMT_Q8W8V8U8:
        case D3DFMT_V16U16:
        case D3DFMT_W11V11U10:
        case D3DFMT_A2W10V10U10:
            return { 4, 1, 1, 4, false };
        case D3DFMT_R8G8B8:
            return { 3, 1, 1, 3, false };
        case D3DFMT_R5G6B5:
        case D3DFMT_X1R5G5B5:
        case D3DFMT_A1R5G5B5:
        case D3DFMT_A4R4G4B4:
        case D3DFMT_A8L8:
        case D3DFMT_A8P8:
        case D3DFMT_V8U8:
        case D3DFMT_L6V5U5:
        case D3DFMT_X8L8V8U8:
        case D3DFMT_UYVY:
        case D3DFMT_YUY2:
            return { 2, 1, 1, 2, false };
        case D3DFMT_A8:
        case D3DFMT_P8:
        case D3DFMT_L8:
        case D3DFMT_A4L4:
        case D3DFMT_R3G3B2:
        case D3DFMT_A8R3G3B2:
        case D3DFMT_X4R4G4B4:
            return { 1, 1, 1, 1, false };
        case D3DFMT_DXT1:
            return { 0, 4, 4, 8, false };
        case D3DFMT_DXT2:
        case D3DFMT_DXT3:
        case D3DFMT_DXT4:
        case D3DFMT_DXT5:
            return { 0, 4, 4, 16, false };
        default:
            return {};
    }
}

std::size_t LevelByteSize(D3DFORMAT format, UINT width, UINT height, UINT depth)
{
    INT pitch = 0;
    INT slicePitch = 0;
    if(!LevelPitches(format, width, height, &pitch, &slicePitch))
    {
        return 0;
    }
    return static_cast<std::size_t>(slicePitch) * (depth == 0 ? 1 : depth);
}

UINT MipDimension(UINT dimension, UINT level)
{
    if(level >= 32 || (dimension >> level) == 0)
    {
        return 1;
    }
    return dimension >> level;
}

UINT ResolveLevelCount(UINT requestedLevels, UINT width, UINT height, UINT depth)
{
    if(requestedLevels != 0)
    {
        return requestedLevels > kMaxLevels ? kMaxLevels : requestedLevels;
    }
    // A complete chain down to 1x1x1.
    UINT largest = width > height ? width : height;
    largest = largest > depth ? largest : depth;
    UINT levels = 1;
    while(largest > 1 && levels < kMaxLevels)
    {
        largest >>= 1u;
        ++levels;
    }
    return levels;
}

bool LevelImage::EnsureStorage()
{
    if(!storage.empty())
    {
        return true;
    }
    if(!LevelPitches(format, width, height, &pitch, &slicePitch))
    {
        return false;
    }
    const std::size_t slices = depth == 0 ? 1 : depth;
    if(slicePitch <= 0 ||
       static_cast<std::size_t>(slicePitch) > (std::numeric_limits<std::size_t>::max)() / slices)
    {
        return false;
    }
    const std::size_t total = static_cast<std::size_t>(slicePitch) * slices;
    try
    {
        storage.resize(1 + (total - 1) / sizeof(StorageBlock));
    }
    catch(...)
    {
        storage.clear();
        return false;
    }
    return true;
}

std::size_t LevelImage::OffsetOf(UINT x, UINT y, UINT z) const
{
    const FormatLayout layout = LayoutOf(format);
    const UINT blockWidth = layout.blockWidth == 0 ? 1 : layout.blockWidth;
    const UINT blockHeight = layout.blockHeight == 0 ? 1 : layout.blockHeight;
    return static_cast<std::size_t>(z) * static_cast<std::size_t>(slicePitch) +
           static_cast<std::size_t>(y / blockHeight) * static_cast<std::size_t>(pitch) +
           static_cast<std::size_t>(x / blockWidth) * layout.blockBytes;
}

Resource::Resource(Device* device, D3DRESOURCETYPE kind) : m_device(device), m_kind(kind)
{
    if(m_device != nullptr)
    {
        m_device->RegisterResource(this);
    }
}

Resource::~Resource()
{
    if(m_device != nullptr)
    {
        m_device->UnregisterResource(this);
    }
}

Surface::Surface(Device* device, const D3DSURFACE_DESC& description, bool lockable)
    : Resource(device, D3DRTYPE_SURFACE), m_description(description), m_lockable(lockable),
      m_image(std::make_shared<LevelImage>())
{
    m_interface = static_cast<::IDirect3DSurface8*>(this);
    m_image->width = description.Width;
    m_image->height = description.Height;
    m_image->depth = 1;
    m_image->format = description.Format;
}

Surface::Surface(Device* device, const D3DSURFACE_DESC& description, bool lockable,
                 const std::shared_ptr<LevelImage>& image)
    : Resource(device, D3DRTYPE_SURFACE), m_description(description), m_lockable(lockable),
      m_image(image)
{
    m_interface = static_cast<::IDirect3DSurface8*>(this);
}

Surface::~Surface() = default;

HRESULT STDMETHODCALLTYPE Surface::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Surface::AddRef()
{
    return RefCounted::AddRef();
}

ULONG STDMETHODCALLTYPE Surface::Release()
{
    return RefCounted::Release();
}

HRESULT STDMETHODCALLTYPE Surface::GetDevice(::IDirect3DDevice8** device)
{
    if(device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *device = Owner() == nullptr ? nullptr : Owner()->Interface();
    if(*device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    (*device)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::SetPrivateData(REFGUID, const void*, DWORD, DWORD)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Surface::GetPrivateData(REFGUID, void*, DWORD* size)
{
    if(size != nullptr)
    {
        *size = 0;
    }
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Surface::FreePrivateData(REFGUID)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Surface::GetContainer(REFIID, void** container)
{
    if(container != nullptr)
    {
        *container = nullptr;
    }
    return E_NOINTERFACE;
}

HRESULT STDMETHODCALLTYPE Surface::GetDesc(D3DSURFACE_DESC* description)
{
    if(description == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *description = m_description;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::LockRect(D3DLOCKED_RECT* lockedRect, const RECT* rect, DWORD)
{
    if(lockedRect == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    lockedRect->pBits = nullptr;
    lockedRect->Pitch = 0;
    if(!m_lockable)
    {
        return D3DERR_INVALIDCALL;
    }
    LevelImage* image = Image();
    if(image == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    UINT x = 0;
    UINT y = 0;
    if(rect != nullptr)
    {
        if(!RectInside(rect, image->width, image->height))
        {
            return D3DERR_INVALIDCALL;
        }
        x = static_cast<UINT>(rect->left);
        y = static_cast<UINT>(rect->top);
    }
    lockedRect->pBits = static_cast<std::uint8_t*>(image->Bytes()) + image->OffsetOf(x, y, 0);
    lockedRect->Pitch = image->pitch;
    ++image->locks;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::UnlockRect()
{
    if(m_image->locks > 0)
    {
        --m_image->locks;
    }
    return D3D_OK;
}

void Surface::Resize(const D3DSURFACE_DESC& description)
{
    m_description = description;
    m_image = std::make_shared<LevelImage>();
    m_image->width = description.Width;
    m_image->height = description.Height;
    m_image->depth = 1;
    m_image->format = description.Format;
}

LevelImage* Surface::Image()
{
    if(!m_image->EnsureStorage())
    {
        return nullptr;
    }
    return m_image.get();
}

Volume::Volume(Device* device, const D3DVOLUME_DESC& description,
               const std::shared_ptr<LevelImage>& image)
    : Resource(device, D3DRTYPE_VOLUME), m_description(description), m_image(image)
{
    m_interface = static_cast<::IDirect3DVolume8*>(this);
}

Volume::~Volume() = default;

HRESULT STDMETHODCALLTYPE Volume::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Volume::AddRef()
{
    return RefCounted::AddRef();
}

ULONG STDMETHODCALLTYPE Volume::Release()
{
    return RefCounted::Release();
}

HRESULT STDMETHODCALLTYPE Volume::GetDevice(::IDirect3DDevice8** device)
{
    if(device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *device = Owner() == nullptr ? nullptr : Owner()->Interface();
    if(*device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    (*device)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Volume::SetPrivateData(REFGUID, const void*, DWORD, DWORD)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Volume::GetPrivateData(REFGUID, void*, DWORD* size)
{
    if(size != nullptr)
    {
        *size = 0;
    }
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Volume::FreePrivateData(REFGUID)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Volume::GetContainer(REFIID, void** container)
{
    if(container != nullptr)
    {
        *container = nullptr;
    }
    return E_NOINTERFACE;
}

HRESULT STDMETHODCALLTYPE Volume::GetDesc(D3DVOLUME_DESC* description)
{
    if(description == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *description = m_description;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Volume::LockBox(D3DLOCKED_BOX* lockedBox, const D3DBOX* box, DWORD)
{
    if(lockedBox == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    lockedBox->pBits = nullptr;
    lockedBox->RowPitch = 0;
    lockedBox->SlicePitch = 0;
    LevelImage* image = Image();
    if(image == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    UINT x = 0;
    UINT y = 0;
    UINT z = 0;
    // A null box, or one spanning the whole volume, locks the full image;
    // any other box must lie inside it and offsets the returned pointer.
    const bool whole = box == nullptr ||
                       (box->Left == 0 && box->Top == 0 && box->Front == 0 &&
                        static_cast<UINT>(box->Right) == image->width &&
                        static_cast<UINT>(box->Bottom) == image->height &&
                        static_cast<UINT>(box->Back) == image->depth);
    if(!whole)
    {
        if(box->Left < 0 || box->Top < 0 || box->Front < 0 || box->Right <= box->Left ||
           box->Bottom <= box->Top || box->Back <= box->Front ||
           static_cast<UINT>(box->Right) > image->width ||
           static_cast<UINT>(box->Bottom) > image->height ||
           static_cast<UINT>(box->Back) > image->depth)
        {
            return D3DERR_INVALIDCALL;
        }
        x = static_cast<UINT>(box->Left);
        y = static_cast<UINT>(box->Top);
        z = static_cast<UINT>(box->Front);
    }
    lockedBox->pBits = static_cast<std::uint8_t*>(image->Bytes()) + image->OffsetOf(x, y, z);
    lockedBox->RowPitch = image->pitch;
    lockedBox->SlicePitch = image->slicePitch;
    ++image->locks;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Volume::UnlockBox()
{
    if(m_image->locks > 0)
    {
        --m_image->locks;
    }
    return D3D_OK;
}

LevelImage* Volume::Image()
{
    if(!m_image->EnsureStorage())
    {
        return nullptr;
    }
    return m_image.get();
}

TextureBase::TextureBase(Device* device, D3DRESOURCETYPE kind, UINT levels, DWORD usage,
                         D3DFORMAT format, D3DPOOL pool, UINT faces)
    : Resource(device, kind), m_levelCount(levels), m_usage(usage), m_format(format),
      m_pool(pool), m_faces(faces)
{
    m_levels.resize(static_cast<std::size_t>(levels) * faces);
}

TextureBase::~TextureBase() = default;

bool TextureBase::BuildLevels(UINT width, UINT height, UINT depth, UINT faces)
{
    const UINT levels = Levels();
    if(levels == 0 || faces != m_faces || !LayoutOf(m_format).IsKnown() || width == 0 ||
       height == 0 || depth == 0)
    {
        return false;
    }
    for(UINT face = 0; face < faces; ++face)
    {
        for(UINT level = 0; level < levels; ++level)
        {
            INT pitch = 0;
            INT slicePitch = 0;
            const UINT levelWidth = MipDimension(width, level);
            const UINT levelHeight = MipDimension(height, level);
            const UINT levelDepth = MipDimension(depth, level);
            if(!LevelPitches(m_format, levelWidth, levelHeight, &pitch, &slicePitch))
            {
                return false;
            }
            m_levels[static_cast<std::size_t>(face) * levels + level] =
                std::make_shared<LevelImage>();
            LevelImage& image = *m_levels[static_cast<std::size_t>(face) * levels + level];
            image.width = levelWidth;
            image.height = levelHeight;
            image.depth = levelDepth;
            image.format = m_format;
            image.pitch = pitch;
            image.slicePitch = slicePitch;
        }
    }
    return true;
}

bool TextureBase::LocksRefused() const
{
    return IsRenderTargetUsage(m_usage);
}

bool TextureBase::Built() const
{
    if(m_levels.empty())
    {
        return false;
    }
    for(const std::shared_ptr<LevelImage>& image : m_levels)
    {
        if(image == nullptr)
        {
            return false;
        }
    }
    return true;
}

HRESULT TextureBase::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG TextureBase::AddRef()
{
    return RefCounted::AddRef();
}

ULONG TextureBase::Release()
{
    return RefCounted::Release();
}

HRESULT TextureBase::GetDevice(::IDirect3DDevice8** device)
{
    if(device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *device = Owner() == nullptr ? nullptr : Owner()->Interface();
    if(*device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    (*device)->AddRef();
    return D3D_OK;
}

HRESULT TextureBase::SetPrivateData(REFGUID, const void*, DWORD, DWORD)
{
    return E_NOTIMPL;
}

HRESULT TextureBase::GetPrivateData(REFGUID, void*, DWORD* size)
{
    if(size != nullptr)
    {
        *size = 0;
    }
    return E_NOTIMPL;
}

HRESULT TextureBase::FreePrivateData(REFGUID)
{
    return E_NOTIMPL;
}

DWORD TextureBase::SetPriority(DWORD priorityNew)
{
    const DWORD previous = m_priority;
    m_priority = priorityNew;
    return previous;
}

DWORD TextureBase::GetPriority() const
{
    return m_priority;
}

void TextureBase::PreLoad()
{
}

DWORD TextureBase::SetLOD(DWORD lodNew)
{
    const DWORD previous = m_lod;
    m_lod = lodNew < Levels() ? lodNew : Levels() - 1;
    return previous;
}

DWORD TextureBase::GetLOD() const
{
    return m_lod;
}

DWORD TextureBase::GetLevelCount() const
{
    return Levels();
}

const std::shared_ptr<LevelImage>& TextureBase::Level(UINT level) const
{
    static const std::shared_ptr<LevelImage> none;
    if(level >= Levels())
    {
        return none;
    }
    return m_levels[level];
}

UINT TextureBase::LevelSize(UINT level) const
{
    const std::shared_ptr<LevelImage>& image = Level(level);
    if(image == nullptr)
    {
        return 0;
    }
    return static_cast<UINT>(LevelByteSize(m_format, image->width, image->height, image->depth));
}

HRESULT TextureBase::LockLevel(UINT level, UINT face, const RECT* rect, D3DLOCKED_RECT* locked)
{
    if(locked == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    locked->pBits = nullptr;
    locked->Pitch = 0;
    const UINT levels = Levels();
    if(level >= levels || face >= m_faces || LocksRefused())
    {
        return D3DERR_INVALIDCALL;
    }
    const std::shared_ptr<LevelImage>& slot =
        m_levels[static_cast<std::size_t>(face) * levels + level];
    LevelImage& image = *slot;
    if(!image.EnsureStorage())
    {
        return D3DERR_INVALIDCALL;
    }
    UINT x = 0;
    UINT y = 0;
    if(rect != nullptr)
    {
        if(!RectInside(rect, image.width, image.height))
        {
            return D3DERR_INVALIDCALL;
        }
        x = static_cast<UINT>(rect->left);
        y = static_cast<UINT>(rect->top);
    }
    locked->pBits = static_cast<std::uint8_t*>(image.Bytes()) + image.OffsetOf(x, y, 0);
    locked->Pitch = image.pitch;
    ++image.locks;
    return D3D_OK;
}

HRESULT TextureBase::UnlockLevel(UINT level, UINT face)
{
    const UINT levels = Levels();
    if(level >= levels || face >= m_faces)
    {
        return D3DERR_INVALIDCALL;
    }
    LevelImage& image = *m_levels[static_cast<std::size_t>(face) * levels + level];
    if(image.locks > 0)
    {
        --image.locks;
    }
    return D3D_OK;
}

Texture::Texture(Device* device, UINT width, UINT height, UINT levels, DWORD usage,
                 D3DFORMAT format, D3DPOOL pool)
    : TextureBase(device, D3DRTYPE_TEXTURE, ResolveLevelCount(levels, width, height, 1), usage,
                  format, pool, 1)
{
    m_interface = static_cast<::IDirect3DTexture8*>(this);
    BuildLevels(width, height, 1, 1);
}

HRESULT STDMETHODCALLTYPE Texture::QueryInterface(REFIID riid, void** object)
{
    return TextureBase::QueryInterface(riid, object);
}

ULONG STDMETHODCALLTYPE Texture::AddRef()
{
    return TextureBase::AddRef();
}

ULONG STDMETHODCALLTYPE Texture::Release()
{
    return TextureBase::Release();
}

HRESULT STDMETHODCALLTYPE Texture::GetDevice(::IDirect3DDevice8** device)
{
    return TextureBase::GetDevice(device);
}

HRESULT STDMETHODCALLTYPE Texture::SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                                  DWORD flags)
{
    return TextureBase::SetPrivateData(guid, data, size, flags);
}

HRESULT STDMETHODCALLTYPE Texture::GetPrivateData(REFGUID guid, void* data, DWORD* size)
{
    return TextureBase::GetPrivateData(guid, data, size);
}

HRESULT STDMETHODCALLTYPE Texture::FreePrivateData(REFGUID guid)
{
    return TextureBase::FreePrivateData(guid);
}

DWORD STDMETHODCALLTYPE Texture::SetPriority(DWORD priorityNew)
{
    return TextureBase::SetPriority(priorityNew);
}

DWORD STDMETHODCALLTYPE Texture::GetPriority()
{
    return TextureBase::GetPriority();
}

void STDMETHODCALLTYPE Texture::PreLoad()
{
    TextureBase::PreLoad();
}

D3DRESOURCETYPE STDMETHODCALLTYPE Texture::GetType()
{
    return Kind();
}

DWORD STDMETHODCALLTYPE Texture::SetLOD(DWORD lodNew)
{
    return TextureBase::SetLOD(lodNew);
}

DWORD STDMETHODCALLTYPE Texture::GetLOD()
{
    return TextureBase::GetLOD();
}

DWORD STDMETHODCALLTYPE Texture::GetLevelCount()
{
    return TextureBase::GetLevelCount();
}

void Texture::FillLevelDesc(UINT level, D3DSURFACE_DESC* description) const
{
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    *description = {};
    description->Format = Format();
    description->Type = D3DRTYPE_SURFACE;
    description->Usage = Usage();
    description->Pool = Pool();
    description->MultiSampleType = D3DMULTISAMPLE_NONE;
    if(image != nullptr)
    {
        description->Width = image->width;
        description->Height = image->height;
        description->Size = LevelSize(level);
    }
}

HRESULT STDMETHODCALLTYPE Texture::GetLevelDesc(UINT level, D3DSURFACE_DESC* description)
{
    if(description == nullptr || level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    FillLevelDesc(level, description);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Texture::GetSurfaceLevel(UINT level, ::IDirect3DSurface8** surfaceLevel)
{
    if(surfaceLevel == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *surfaceLevel = nullptr;
    if(level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    // The new surface carries the caller's reference.
    *surfaceLevel = LevelSurface(level);
    return *surfaceLevel != nullptr ? D3D_OK : D3DERR_OUTOFVIDEOMEMORY;
}

Surface* Texture::LevelSurface(UINT level)
{
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    if(image == nullptr)
    {
        return nullptr;
    }
    D3DSURFACE_DESC description = {};
    FillLevelDesc(level, &description);
    try
    {
        return new Surface(Owner(), description, !LocksRefused(), image);
    }
    catch(...)
    {
        return nullptr;
    }
}

HRESULT STDMETHODCALLTYPE Texture::LockRect(UINT level, D3DLOCKED_RECT* lockedRect,
                                            const RECT* rect, DWORD flags)
{
    return LockLevel(level, 0, rect, lockedRect);
}

HRESULT STDMETHODCALLTYPE Texture::UnlockRect(UINT level)
{
    return UnlockLevel(level, 0);
}

HRESULT STDMETHODCALLTYPE Texture::AddDirtyRect(const RECT*)
{
    return D3D_OK;
}

CubeTexture::CubeTexture(Device* device, UINT edgeLength, UINT levels, DWORD usage,
                         D3DFORMAT format, D3DPOOL pool)
    : TextureBase(device, D3DRTYPE_CUBETEXTURE,
                  ResolveLevelCount(levels, edgeLength, edgeLength, 1), usage, format, pool, 6)
{
    m_interface = static_cast<::IDirect3DCubeTexture8*>(this);
    BuildLevels(edgeLength, edgeLength, 1, 6);
}

HRESULT STDMETHODCALLTYPE CubeTexture::QueryInterface(REFIID riid, void** object)
{
    return TextureBase::QueryInterface(riid, object);
}

ULONG STDMETHODCALLTYPE CubeTexture::AddRef()
{
    return TextureBase::AddRef();
}

ULONG STDMETHODCALLTYPE CubeTexture::Release()
{
    return TextureBase::Release();
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetDevice(::IDirect3DDevice8** device)
{
    return TextureBase::GetDevice(device);
}

HRESULT STDMETHODCALLTYPE CubeTexture::SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                                      DWORD flags)
{
    return TextureBase::SetPrivateData(guid, data, size, flags);
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetPrivateData(REFGUID guid, void* data, DWORD* size)
{
    return TextureBase::GetPrivateData(guid, data, size);
}

HRESULT STDMETHODCALLTYPE CubeTexture::FreePrivateData(REFGUID guid)
{
    return TextureBase::FreePrivateData(guid);
}

DWORD STDMETHODCALLTYPE CubeTexture::SetPriority(DWORD priorityNew)
{
    return TextureBase::SetPriority(priorityNew);
}

DWORD STDMETHODCALLTYPE CubeTexture::GetPriority()
{
    return TextureBase::GetPriority();
}

void STDMETHODCALLTYPE CubeTexture::PreLoad()
{
    TextureBase::PreLoad();
}

D3DRESOURCETYPE STDMETHODCALLTYPE CubeTexture::GetType()
{
    return Kind();
}

DWORD STDMETHODCALLTYPE CubeTexture::SetLOD(DWORD lodNew)
{
    return TextureBase::SetLOD(lodNew);
}

DWORD STDMETHODCALLTYPE CubeTexture::GetLOD()
{
    return TextureBase::GetLOD();
}

DWORD STDMETHODCALLTYPE CubeTexture::GetLevelCount()
{
    return TextureBase::GetLevelCount();
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetLevelDesc(UINT level, D3DSURFACE_DESC* description)
{
    if(description == nullptr || level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    *description = {};
    description->Format = Format();
    description->Type = D3DRTYPE_SURFACE;
    description->Usage = Usage();
    description->Pool = Pool();
    description->MultiSampleType = D3DMULTISAMPLE_NONE;
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    if(image != nullptr)
    {
        description->Width = image->width;
        description->Height = image->height;
        description->Size = LevelSize(level);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level,
                                                         ::IDirect3DSurface8** cubeMapSurface)
{
    if(cubeMapSurface == nullptr || level >= Levels() ||
       static_cast<UINT>(face) > static_cast<UINT>(D3DCUBEMAP_FACE_NEGATIVE_Z))
    {
        return D3DERR_INVALIDCALL;
    }
    *cubeMapSurface = nullptr;
    const UINT levels = Levels();
    const std::shared_ptr<LevelImage>& image =
        m_levels[static_cast<std::size_t>(face) * levels + level];
    D3DSURFACE_DESC description = {};
    GetLevelDesc(level, &description);
    try
    {
        *cubeMapSurface = new Surface(Owner(), description, !LocksRefused(), image);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE CubeTexture::LockRect(D3DCUBEMAP_FACES face, UINT level,
                                                D3DLOCKED_RECT* lockedRect, const RECT* rect,
                                                DWORD flags)
{
    return LockLevel(level, static_cast<UINT>(face), rect, lockedRect);
}

HRESULT STDMETHODCALLTYPE CubeTexture::UnlockRect(D3DCUBEMAP_FACES face, UINT level)
{
    return UnlockLevel(level, static_cast<UINT>(face));
}

HRESULT STDMETHODCALLTYPE CubeTexture::AddDirtyRect(D3DCUBEMAP_FACES, const RECT*)
{
    return D3D_OK;
}

VolumeTexture::VolumeTexture(Device* device, UINT width, UINT height, UINT depth, UINT levels,
                             DWORD usage, D3DFORMAT format, D3DPOOL pool)
    : TextureBase(device, D3DRTYPE_VOLUMETEXTURE,
                  ResolveLevelCount(levels, width, height, depth), usage, format, pool, 1)
{
    m_interface = static_cast<::IDirect3DVolumeTexture8*>(this);
    BuildLevels(width, height, depth, 1);
}

HRESULT STDMETHODCALLTYPE VolumeTexture::QueryInterface(REFIID riid, void** object)
{
    return TextureBase::QueryInterface(riid, object);
}

ULONG STDMETHODCALLTYPE VolumeTexture::AddRef()
{
    return TextureBase::AddRef();
}

ULONG STDMETHODCALLTYPE VolumeTexture::Release()
{
    return TextureBase::Release();
}

HRESULT STDMETHODCALLTYPE VolumeTexture::GetDevice(::IDirect3DDevice8** device)
{
    return TextureBase::GetDevice(device);
}

HRESULT STDMETHODCALLTYPE VolumeTexture::SetPrivateData(REFGUID guid, const void* data, DWORD size,
                                                        DWORD flags)
{
    return TextureBase::SetPrivateData(guid, data, size, flags);
}

HRESULT STDMETHODCALLTYPE VolumeTexture::GetPrivateData(REFGUID guid, void* data, DWORD* size)
{
    return TextureBase::GetPrivateData(guid, data, size);
}

HRESULT STDMETHODCALLTYPE VolumeTexture::FreePrivateData(REFGUID guid)
{
    return TextureBase::FreePrivateData(guid);
}

DWORD STDMETHODCALLTYPE VolumeTexture::SetPriority(DWORD priorityNew)
{
    return TextureBase::SetPriority(priorityNew);
}

DWORD STDMETHODCALLTYPE VolumeTexture::GetPriority()
{
    return TextureBase::GetPriority();
}

void STDMETHODCALLTYPE VolumeTexture::PreLoad()
{
    TextureBase::PreLoad();
}

D3DRESOURCETYPE STDMETHODCALLTYPE VolumeTexture::GetType()
{
    return Kind();
}

DWORD STDMETHODCALLTYPE VolumeTexture::SetLOD(DWORD lodNew)
{
    return TextureBase::SetLOD(lodNew);
}

DWORD STDMETHODCALLTYPE VolumeTexture::GetLOD()
{
    return TextureBase::GetLOD();
}

DWORD STDMETHODCALLTYPE VolumeTexture::GetLevelCount()
{
    return TextureBase::GetLevelCount();
}

HRESULT STDMETHODCALLTYPE VolumeTexture::GetLevelDesc(UINT level, D3DVOLUME_DESC* description)
{
    if(description == nullptr || level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    *description = {};
    description->Format = Format();
    description->Type = D3DRTYPE_VOLUME;
    description->Usage = Usage();
    description->Pool = Pool();
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    if(image != nullptr)
    {
        description->Width = image->width;
        description->Height = image->height;
        description->Depth = image->depth;
        description->Size = LevelSize(level);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE VolumeTexture::GetVolumeLevel(UINT level,
                                                        ::IDirect3DVolume8** volumeLevel)
{
    if(volumeLevel == nullptr || level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    *volumeLevel = nullptr;
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    if(image == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    D3DVOLUME_DESC description = {};
    GetLevelDesc(level, &description);
    try
    {
        *volumeLevel = new Volume(Owner(), description, image);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT VolumeTexture::LockVolumeLevel(UINT level, const D3DBOX* box, D3DLOCKED_BOX* locked)
{
    ::IDirect3DVolume8* volumeInterface = nullptr;
    const HRESULT result = GetVolumeLevel(level, &volumeInterface);
    if(FAILED(result))
    {
        return result;
    }
    Volume* volume = static_cast<Volume*>(volumeInterface);
    const HRESULT lockResult = volume->LockBox(locked, box, 0);
    volume->Release();
    return lockResult;
}

HRESULT STDMETHODCALLTYPE VolumeTexture::LockBox(UINT level, D3DLOCKED_BOX* lockedBox,
                                                 const D3DBOX* box, DWORD)
{
    if(lockedBox == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    lockedBox->pBits = nullptr;
    lockedBox->RowPitch = 0;
    lockedBox->SlicePitch = 0;
    if(level >= Levels() || LocksRefused())
    {
        return D3DERR_INVALIDCALL;
    }
    return LockVolumeLevel(level, box, lockedBox);
}

HRESULT STDMETHODCALLTYPE VolumeTexture::UnlockBox(UINT level)
{
    if(level >= Levels())
    {
        return D3DERR_INVALIDCALL;
    }
    const std::shared_ptr<LevelImage>& image = TextureBase::Level(level);
    if(image != nullptr && image->locks > 0)
    {
        --image->locks;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE VolumeTexture::AddDirtyBox(const D3DBOX*)
{
    return D3D_OK;
}

BufferBase::BufferBase(Device* device, D3DRESOURCETYPE kind, UINT length, DWORD usage,
                       D3DPOOL pool, DWORD format)
    : Resource(device, kind), m_bytes(length), m_usage(usage), m_pool(pool), m_format(format)
{
}

BufferBase::~BufferBase() = default;

ULONG BufferBase::AddRef()
{
    return RefCounted::AddRef();
}

ULONG BufferBase::Release()
{
    return RefCounted::Release();
}

HRESULT BufferBase::GetDevice(::IDirect3DDevice8** device)
{
    if(device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *device = Owner() == nullptr ? nullptr : Owner()->Interface();
    if(*device == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    (*device)->AddRef();
    return D3D_OK;
}

HRESULT BufferBase::SetPrivateData(REFGUID, const void*, DWORD, DWORD)
{
    return E_NOTIMPL;
}

HRESULT BufferBase::GetPrivateData(REFGUID, void*, DWORD* size)
{
    if(size != nullptr)
    {
        *size = 0;
    }
    return E_NOTIMPL;
}

HRESULT BufferBase::FreePrivateData(REFGUID)
{
    return E_NOTIMPL;
}

DWORD BufferBase::SetPriority(DWORD priorityNew)
{
    const DWORD previous = m_priority;
    m_priority = priorityNew;
    return previous;
}

DWORD BufferBase::GetPriority() const
{
    return m_priority;
}

void BufferBase::PreLoad()
{
}

D3DRESOURCETYPE BufferBase::GetType() const
{
    return Kind();
}

DWORD BufferBase::SetLOD(DWORD)
{
    return 0;
}

DWORD BufferBase::GetLOD() const
{
    return 0;
}

DWORD BufferBase::GetLevelCount() const
{
    return 1;
}

HRESULT BufferBase::LockBuffer(UINT offset, UINT size, BYTE** data, DWORD)
{
    if(data == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *data = nullptr;
    const std::size_t length = m_bytes.size();
    if(static_cast<std::size_t>(offset) > length)
    {
        return D3DERR_INVALIDCALL;
    }
    std::size_t span = size;
    if(span == 0)
    {
        span = length - offset;
    }
    if(span > length - static_cast<std::size_t>(offset))
    {
        return D3DERR_INVALIDCALL;
    }
    *data = m_bytes.data() + offset;
    ++m_locks;
    return D3D_OK;
}

HRESULT BufferBase::UnlockBuffer()
{
    if(m_locks > 0)
    {
        --m_locks;
    }
    return D3D_OK;
}

VertexBuffer::VertexBuffer(Device* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool)
    : BufferBase(device, D3DRTYPE_VERTEXBUFFER, length, usage, pool, fvf)
{
    m_interface = static_cast<::IDirect3DVertexBuffer8*>(this);
}

VertexBuffer::VertexBuffer(Device* device, UINT registeredLength)
    : BufferBase(device, D3DRTYPE_VERTEXBUFFER, 0, 0, D3DPOOL_MANAGED, 0),
      m_registeredLength(registeredLength)
{
    m_interface = static_cast<::IDirect3DVertexBuffer8*>(this);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE VertexBuffer::AddRef()
{
    return BufferBase::AddRef();
}

DWORD STDMETHODCALLTYPE VertexBuffer::SetPriority(DWORD priorityNew)
{
    return BufferBase::SetPriority(priorityNew);
}

DWORD STDMETHODCALLTYPE VertexBuffer::GetPriority()
{
    return BufferBase::GetPriority();
}

void STDMETHODCALLTYPE VertexBuffer::PreLoad()
{
    BufferBase::PreLoad();
}

D3DRESOURCETYPE STDMETHODCALLTYPE VertexBuffer::GetType()
{
    return BufferBase::GetType();
}

ULONG STDMETHODCALLTYPE VertexBuffer::Release()
{
    return BufferBase::Release();
}

HRESULT STDMETHODCALLTYPE VertexBuffer::GetDevice(::IDirect3DDevice8** device)
{
    return BufferBase::GetDevice(device);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::SetPrivateData(REFGUID guid, const void* data,
                                                       DWORD size, DWORD flags)
{
    return BufferBase::SetPrivateData(guid, data, size, flags);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::GetPrivateData(REFGUID guid, void* data, DWORD* size)
{
    return BufferBase::GetPrivateData(guid, data, size);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::FreePrivateData(REFGUID guid)
{
    return BufferBase::FreePrivateData(guid);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::GetDesc(D3DVERTEXBUFFER_DESC* description)
{
    if(description == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *description = {};
    description->Format = static_cast<D3DFORMAT>(m_format);
    description->Type = Kind();
    description->Usage = m_usage;
    description->Pool = m_pool;
    description->Size = m_registeredLength != 0 ? m_registeredLength : Size();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE VertexBuffer::Lock(UINT offsetToLock, UINT sizeToLock, BYTE** data,
                                             DWORD flags)
{
    if(m_registeredLength != 0)
    {
        if(data != nullptr)
            *data = nullptr;
        return D3DERR_INVALIDCALL;
    }
    return LockBuffer(offsetToLock, sizeToLock, data, flags);
}

HRESULT STDMETHODCALLTYPE VertexBuffer::Unlock()
{
    return UnlockBuffer();
}

IndexBuffer::IndexBuffer(Device* device, UINT length, DWORD usage, D3DFORMAT format,
                         D3DPOOL pool)
    : BufferBase(device, D3DRTYPE_INDEXBUFFER, length, usage, pool,
                 static_cast<DWORD>(format))
{
    m_interface = static_cast<::IDirect3DIndexBuffer8*>(this);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE IndexBuffer::AddRef()
{
    return BufferBase::AddRef();
}

DWORD STDMETHODCALLTYPE IndexBuffer::SetPriority(DWORD priorityNew)
{
    return BufferBase::SetPriority(priorityNew);
}

DWORD STDMETHODCALLTYPE IndexBuffer::GetPriority()
{
    return BufferBase::GetPriority();
}

void STDMETHODCALLTYPE IndexBuffer::PreLoad()
{
    BufferBase::PreLoad();
}

D3DRESOURCETYPE STDMETHODCALLTYPE IndexBuffer::GetType()
{
    return BufferBase::GetType();
}

ULONG STDMETHODCALLTYPE IndexBuffer::Release()
{
    return BufferBase::Release();
}

HRESULT STDMETHODCALLTYPE IndexBuffer::GetDevice(::IDirect3DDevice8** device)
{
    return BufferBase::GetDevice(device);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::SetPrivateData(REFGUID guid, const void* data,
                                                      DWORD size, DWORD flags)
{
    return BufferBase::SetPrivateData(guid, data, size, flags);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::GetPrivateData(REFGUID guid, void* data, DWORD* size)
{
    return BufferBase::GetPrivateData(guid, data, size);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::FreePrivateData(REFGUID guid)
{
    return BufferBase::FreePrivateData(guid);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::GetDesc(D3DINDEXBUFFER_DESC* description)
{
    if(description == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *description = {};
    description->Format = static_cast<D3DFORMAT>(m_format);
    description->Type = Kind();
    description->Usage = m_usage;
    description->Pool = m_pool;
    description->Size = static_cast<UINT>(m_bytes.size());
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE IndexBuffer::Lock(UINT offsetToLock, UINT sizeToLock, BYTE** data,
                                            DWORD flags)
{
    return LockBuffer(offsetToLock, sizeToLock, data, flags);
}

HRESULT STDMETHODCALLTYPE IndexBuffer::Unlock()
{
    return UnlockBuffer();
}

Resource* AsResource(::IDirect3DResource8* resource)
{
    return resource == nullptr ? nullptr : dynamic_cast<Resource*>(resource);
}

Surface* AsSurface(::IDirect3DSurface8* surface)
{
    return surface == nullptr ? nullptr : dynamic_cast<Surface*>(surface);
}

} // namespace native
} // namespace d3d8
} // namespace cxbx
